#include "controllers/recent_projects_controller.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <system_error>

namespace cutpro::app {

namespace {

[[nodiscard]] std::filesystem::path qStringToFsPath(const QString& str) {
    const QByteArray u8 = str.toUtf8();
    return std::filesystem::path(std::u8string(u8.begin(), u8.end()));
}

} // namespace

RecentProjectsController::RecentProjectsController(const std::filesystem::path& appDataRoot,
                                                   QObject* parent)
    : QObject(parent),
      file_(appDataRoot / "recent_projects.json") {
    probePool_.setMaxThreadCount(1);
    file_.load([this](const QJsonObject& saved) { applyLoaded(saved); });
}

RecentProjectsController::~RecentProjectsController() {
    shutdown();
}

void RecentProjectsController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    activeProbeSerial_.fetch_add(1, std::memory_order_acq_rel);
    probePool_.waitForDone();
    file_.finish();
}

void RecentProjectsController::flush() {
    file_.finish();
}

QString RecentProjectsController::normalizeKey(const QString& path) {
    QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path.trimmed()));
#ifdef _WIN32
    cleaned = cleaned.toLower();
#endif
    return cleaned;
}

QString RecentProjectsController::formatRelativeTime(qint64 epochMs) {
    if (epochMs <= 0) {
        return QString();
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const qint64 deltaSec = std::max<qint64>(0, (nowMs - epochMs) / 1000);
    if (deltaSec < 60) {
        return QStringLiteral("Just now");
    }
    if (deltaSec < 3600) {
        return QStringLiteral("%1m ago").arg(deltaSec / 60);
    }
    if (deltaSec < 86400) {
        return QStringLiteral("%1h ago").arg(deltaSec / 3600);
    }
    const qint64 days = deltaSec / 86400;
    if (days == 1) {
        return QStringLiteral("Yesterday");
    }
    if (days < 7) {
        return QStringLiteral("%1d ago").arg(days);
    }
    return QDateTime::fromMSecsSinceEpoch(epochMs).date().toString(QStringLiteral("MMM d, yyyy"));
}

QString RecentProjectsController::formatDuration(double seconds) {
    if (!std::isfinite(seconds) || seconds <= 0.0) {
        return QStringLiteral("00:00");
    }
    const auto whole = static_cast<qint64>(std::floor(seconds + 0.5));
    const qint64 hrs = whole / 3600;
    const qint64 mins = (whole % 3600) / 60;
    const qint64 secs = whole % 60;
    if (hrs > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hrs)
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(mins, 2, 10, QLatin1Char('0'))
        .arg(secs, 2, 10, QLatin1Char('0'));
}

QString RecentProjectsController::folderDisplay(const QString& filePath) {
    const QFileInfo fi(filePath);
    return QDir::toNativeSeparators(fi.path());
}

void RecentProjectsController::applyLoaded(const QJsonObject& obj) {
    if (shutDown_) {
        return;
    }
    // Preserve any entries already recorded before the async load completed.
    std::vector<Entry> merged = entries_;
    auto hasKey = [&merged](const QString& key) {
        return std::any_of(merged.begin(), merged.end(), [&key](const Entry& e) {
            return e.canonicalKey == key;
        });
    };

    const QJsonArray arr = obj.value(QStringLiteral("projects")).toArray();
    for (const auto& val : arr) {
        if (static_cast<int>(merged.size()) >= kMaxRecentProjects) {
            break;
        }
        const QJsonObject item = val.toObject();
        const QString path = item.value(QStringLiteral("path")).toString().trimmed();
        if (path.isEmpty()) {
            continue;
        }
        const QString key = normalizeKey(path);
        if (hasKey(key)) {
            continue;
        }
        Entry e;
        e.path = QDir::toNativeSeparators(QDir::cleanPath(path));
        e.canonicalKey = key;
        e.name = item.value(QStringLiteral("name")).toString().trimmed();
        if (e.name.isEmpty()) {
            e.name = QFileInfo(path).completeBaseName();
        }
        e.lastOpenedMs = static_cast<qint64>(item.value(QStringLiteral("lastOpenedMs")).toDouble());
        e.width = std::max(0, item.value(QStringLiteral("width")).toInt(1920));
        e.height = std::max(0, item.value(QStringLiteral("height")).toInt(1080));
        e.aspectLabel = item.value(QStringLiteral("aspectLabel")).toString(QStringLiteral("16:9"));
        e.durationSeconds = std::max(0.0, item.value(QStringLiteral("durationSeconds")).toDouble(0.0));
        e.exists = true;
        merged.push_back(std::move(e));
    }

    std::stable_sort(merged.begin(), merged.end(), [](const Entry& a, const Entry& b) {
        return a.lastOpenedMs > b.lastOpenedMs;
    });
    if (static_cast<int>(merged.size()) > kMaxRecentProjects) {
        merged.resize(static_cast<std::size_t>(kMaxRecentProjects));
    }

    entries_ = std::move(merged);
    loaded_ = true;
    const bool hadPreloadRecord = !entries_.empty() &&
                                  arr.size() < static_cast<qsizetype>(entries_.size());
    Q_EMIT changed();
    if (hadPreloadRecord) {
        save();
    }
    startExistenceCheck();
}

void RecentProjectsController::save() {
    QJsonArray arr;
    for (const Entry& e : entries_) {
        QJsonObject item;
        item.insert(QStringLiteral("path"), e.path);
        item.insert(QStringLiteral("name"), e.name);
        item.insert(QStringLiteral("lastOpenedMs"), static_cast<double>(e.lastOpenedMs));
        item.insert(QStringLiteral("width"), e.width);
        item.insert(QStringLiteral("height"), e.height);
        item.insert(QStringLiteral("aspectLabel"), e.aspectLabel);
        item.insert(QStringLiteral("durationSeconds"), e.durationSeconds);
        arr.append(item);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("projects"), arr);
    file_.save(root);
}

int RecentProjectsController::missingCount() const noexcept {
    return static_cast<int>(std::count_if(entries_.begin(), entries_.end(),
                                          [](const Entry& e) { return !e.exists; }));
}

QVariantList RecentProjectsController::items() const {
    QVariantList out;
    out.reserve(static_cast<qsizetype>(entries_.size()));
    for (const Entry& e : entries_) {
        QVariantMap m;
        m.insert(QStringLiteral("path"), e.path);
        m.insert(QStringLiteral("name"), e.name);
        m.insert(QStringLiteral("folder"), folderDisplay(e.path));
        m.insert(QStringLiteral("lastOpenedMs"), e.lastOpenedMs);
        m.insert(QStringLiteral("lastOpenedText"), formatRelativeTime(e.lastOpenedMs));
        m.insert(QStringLiteral("width"), e.width);
        m.insert(QStringLiteral("height"), e.height);
        m.insert(QStringLiteral("aspectLabel"), e.aspectLabel);
        const QString resLabel = (e.height > 0)
                                     ? QStringLiteral("%1 · %2p").arg(e.aspectLabel).arg(e.height)
                                     : e.aspectLabel;
        m.insert(QStringLiteral("resolutionText"), resLabel);
        m.insert(QStringLiteral("durationSeconds"), e.durationSeconds);
        m.insert(QStringLiteral("durationText"), formatDuration(e.durationSeconds));
        m.insert(QStringLiteral("exists"), e.exists);
        out.push_back(std::move(m));
    }
    return out;
}

void RecentProjectsController::recordProject(const QString& filePath,
                                             const QString& name,
                                             int width,
                                             int height,
                                             const QString& aspectLabel,
                                             double durationSeconds) {
    if (shutDown_) {
        return;
    }
    const QString trimmed = filePath.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    const QString key = normalizeKey(trimmed);
    std::erase_if(entries_, [&key](const Entry& e) { return e.canonicalKey == key; });

    Entry entry;
    entry.path = QDir::toNativeSeparators(QDir::cleanPath(trimmed));
    entry.canonicalKey = key;
    entry.name = name.trimmed().isEmpty() ? QFileInfo(trimmed).completeBaseName() : name.trimmed();
    entry.lastOpenedMs = QDateTime::currentMSecsSinceEpoch();
    entry.width = std::max(0, width);
    entry.height = std::max(0, height);
    entry.aspectLabel = aspectLabel.trimmed().isEmpty() ? QStringLiteral("16:9") : aspectLabel.trimmed();
    entry.durationSeconds = std::max(0.0, durationSeconds);
    entry.exists = true;

    entries_.insert(entries_.begin(), std::move(entry));
    if (static_cast<int>(entries_.size()) > kMaxRecentProjects) {
        entries_.resize(static_cast<std::size_t>(kMaxRecentProjects));
    }
    Q_EMIT changed();
    if (loaded_) {
        save();
    }
}

void RecentProjectsController::remove(const QString& filePath) {
    const QString key = normalizeKey(filePath);
    const std::size_t before = entries_.size();
    std::erase_if(entries_, [&key](const Entry& e) { return e.canonicalKey == key; });
    if (entries_.size() != before) {
        Q_EMIT changed();
        save();
    }
}

int RecentProjectsController::removeMissing() {
    const std::size_t before = entries_.size();
    std::erase_if(entries_, [](const Entry& e) { return !e.exists; });
    const int removed = static_cast<int>(before - entries_.size());
    if (removed > 0) {
        Q_EMIT changed();
        save();
    }
    return removed;
}

void RecentProjectsController::clearAll() {
    if (entries_.empty()) {
        return;
    }
    entries_.clear();
    Q_EMIT changed();
    save();
}

void RecentProjectsController::refresh() {
    if (shutDown_ || !loaded_) {
        return;
    }
    startExistenceCheck();
}

void RecentProjectsController::startExistenceCheck() {
    if (shutDown_ || entries_.empty()) {
        return;
    }
    const std::uint64_t serial = ++probeSerial_;
    activeProbeSerial_.store(serial, std::memory_order_release);

    std::vector<std::pair<QString, QString>> targets;
    targets.reserve(entries_.size());
    for (const Entry& e : entries_) {
        targets.emplace_back(e.canonicalKey, e.path);
    }

    QPointer<RecentProjectsController> self(this);
    probePool_.start([self, serial, targets = std::move(targets)]() {
        if (!self || self->activeProbeSerial_.load(std::memory_order_acquire) != serial) {
            return;
        }
        std::vector<std::pair<QString, bool>> results;
        results.reserve(targets.size());
        for (const auto& [key, path] : targets) {
            if (!self || self->activeProbeSerial_.load(std::memory_order_acquire) != serial) {
                return;
            }
            std::error_code ec;
            const bool ok = std::filesystem::is_regular_file(qStringToFsPath(path), ec) && !ec;
            results.emplace_back(key, ok);
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, serial, results = std::move(results)]() {
                if (!self || self->shutDown_ ||
                    self->activeProbeSerial_.load(std::memory_order_acquire) != serial) {
                    return;
                }
                bool anyChanged = false;
                for (const auto& [key, exists] : results) {
                    for (Entry& e : self->entries_) {
                        if (e.canonicalKey == key && e.exists != exists) {
                            e.exists = exists;
                            anyChanged = true;
                        }
                    }
                }
                if (anyChanged) {
                    Q_EMIT self->changed();
                }
            },
            Qt::QueuedConnection);
    });
}

} // namespace cutpro::app
