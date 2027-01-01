#include "controllers/recent_projects_controller.h"

#include <cutpro/core/model/clip.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/export/pipeline/cover_frame_exporter.h>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <optional>
#include <system_error>
#include <unordered_set>
#include <variant>

namespace cutpro::app {

namespace {

constexpr std::uint32_t kMaxThumbLongSide = 480;
constexpr int kThumbJpegQuality = 86;

[[nodiscard]] std::filesystem::path qStringToFsPath(const QString& str) {
    const QByteArray u8 = str.toUtf8();
    return std::filesystem::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] QString fsPathToQString(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

[[nodiscard]] qint64 fileMtimeMs(const std::filesystem::path& p) {
    const QFileInfo fi(fsPathToQString(p));
    return fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : 0;
}

[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> fitThumbnailSize(
    std::uint32_t srcW,
    std::uint32_t srcH) noexcept {
    if (srcW == 0 || srcH == 0) {
        return {480U, 270U};
    }
    const double longSide = static_cast<double>(std::max(srcW, srcH));
    const double scale = (longSide > static_cast<double>(kMaxThumbLongSide))
                             ? (static_cast<double>(kMaxThumbLongSide) / longSide)
                             : 1.0;
    auto makeEven = [](double v) noexcept -> std::uint32_t {
        const auto rounded = static_cast<std::int64_t>(std::llround(v * 0.5)) * 2;
        return static_cast<std::uint32_t>(std::clamp<std::int64_t>(rounded, 64, kMaxThumbLongSide));
    };
    return {makeEven(static_cast<double>(srcW) * scale),
            makeEven(static_cast<double>(srcH) * scale)};
}

[[nodiscard]] std::optional<core::RationalTime> pickPreviewTimestamp(
    const core::SequenceSnapshot& snap) {
    if (snap.coverFrameTimestamp().has_value()) {
        return *snap.coverFrameTimestamp();
    }
    bool found = false;
    core::RationalTime bestStart{0, snap.frameRate()};
    core::RationalTime bestDuration{0, snap.frameRate()};

    for (const auto& track : snap.tracks()) {
        if (track.type() != core::TrackType::Video || !track.visible()) {
            continue;
        }
        for (const auto& clip : track.clips()) {
            if (!clip.enabled || clip.duration.value() <= 0) {
                continue;
            }
            if (std::holds_alternative<core::AdjustmentLayerSource>(clip.source)) {
                continue;
            }
            if (const auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip.source)) {
                const auto* asset = snap.findAsset(mediaSrc->assetId);
                if (asset == nullptr) {
                    continue;
                }
                std::error_code ec;
                if (asset->filePath.empty() || !std::filesystem::is_regular_file(asset->filePath, ec) || ec) {
                    continue;
                }
            }
            if (!found || clip.timelineStart < bestStart) {
                found = true;
                bestStart = clip.timelineStart;
                bestDuration = clip.duration;
            }
        }
    }
    if (!found) {
        return std::nullopt;
    }
    // Nudge slightly inside longer clips to avoid black lead-in frames.
    if (bestDuration.toSecondsDouble() >= 1.2) {
        const core::RationalTime offset =
            core::RationalTime::fromSecondsRational(core::Rational{1, 4});
        return bestStart + offset.rescaledTo(snap.frameRate(), core::RoundingMode::Floor);
    }
    return bestStart;
}

[[nodiscard]] bool renderPreviewThumbnail(const core::SequenceSnapshot& snap,
                                          const std::filesystem::path& outputPath,
                                          const std::filesystem::path& appDataRoot) {
    const auto previewTs = pickPreviewTimestamp(snap);
    if (!previewTs.has_value()) {
        return false;
    }
    const auto [outW, outH] = fitThumbnailSize(snap.width(), snap.height());
    export_engine::CoverExportOptions opts;
    opts.outputPath = outputPath;
    opts.timestampOverride = *previewTs;
    opts.targetWidth = outW;
    opts.targetHeight = outH;
    opts.jpegQuality = kThumbJpegQuality;
    opts.appDataRoot = appDataRoot;
    const auto res = export_engine::CoverFrameExporter::exportCoverImage(snap, opts);
    return res.hasValue();
}

} // namespace

RecentProjectsController::RecentProjectsController(const std::filesystem::path& appDataRoot,
                                                   QObject* parent)
    : QObject(parent),
      appDataRoot_(appDataRoot),
      thumbDir_(appDataRoot / "recent_thumbnails"),
      file_(appDataRoot / "recent_projects.json") {
    probePool_.setMaxThreadCount(1);
    thumbPool_.setMaxThreadCount(1);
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
    activeThumbSerial_.fetch_add(1, std::memory_order_acq_rel);
    probePool_.waitForDone();
    thumbPool_.waitForDone();
    file_.finish();
}

void RecentProjectsController::flush() {
    file_.finish();
}

std::filesystem::path RecentProjectsController::thumbnailPathForKey(
    const QString& canonicalKey) const {
    const QByteArray digest =
        QCryptographicHash::hash(canonicalKey.toUtf8(), QCryptographicHash::Sha256).toHex();
    return thumbDir_ / (digest.left(16).toStdString() + ".jpg");
}

void RecentProjectsController::removeThumbnailFile(const QString& canonicalKey) const {
    std::error_code ec;
    std::filesystem::remove(thumbnailPathForKey(canonicalKey), ec);
}

void RecentProjectsController::pruneOrphanThumbnails() const {
    std::error_code ec;
    if (!std::filesystem::is_directory(thumbDir_, ec) || ec) {
        return;
    }
    std::unordered_set<std::string> keepNames;
    keepNames.reserve(entries_.size());
    for (const Entry& e : entries_) {
        keepNames.insert(thumbnailPathForKey(e.canonicalKey).filename().string());
    }
    for (const auto& dirEntry : std::filesystem::directory_iterator(thumbDir_, ec)) {
        if (ec) {
            break;
        }
        if (!dirEntry.is_regular_file(ec)) {
            continue;
        }
        const std::string name = dirEntry.path().filename().string();
        if (!keepNames.contains(name)) {
            std::error_code rmEc;
            std::filesystem::remove(dirEntry.path(), rmEc);
        }
    }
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
        e.thumbnailMtimeMs =
            static_cast<qint64>(item.value(QStringLiteral("thumbnailMtimeMs")).toDouble(0.0));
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
        if (e.thumbnailMtimeMs > 0) {
            item.insert(QStringLiteral("thumbnailMtimeMs"), static_cast<double>(e.thumbnailMtimeMs));
        }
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
        m.insert(QStringLiteral("hasThumbnail"), e.hasThumbnail);
        QString thumbUrl;
        if (e.hasThumbnail) {
            thumbUrl = QUrl::fromLocalFile(fsPathToQString(thumbnailPathForKey(e.canonicalKey))).toString() +
                       QStringLiteral("?v=%1").arg(e.thumbnailRevision);
        }
        m.insert(QStringLiteral("thumbnailUrl"), thumbUrl);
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
    bool prevHasThumb = false;
    qint64 prevThumbMtime = 0;
    qint64 prevThumbRev = 0;
    for (const Entry& existing : entries_) {
        if (existing.canonicalKey == key) {
            prevHasThumb = existing.hasThumbnail;
            prevThumbMtime = existing.thumbnailMtimeMs;
            prevThumbRev = existing.thumbnailRevision;
            break;
        }
    }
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
    entry.hasThumbnail = prevHasThumb;
    entry.thumbnailMtimeMs = prevThumbMtime;
    entry.thumbnailRevision = prevThumbRev;

    entries_.insert(entries_.begin(), std::move(entry));
    while (static_cast<int>(entries_.size()) > kMaxRecentProjects) {
        removeThumbnailFile(entries_.back().canonicalKey);
        entries_.pop_back();
    }
    Q_EMIT changed();
    if (loaded_) {
        save();
    }
}

void RecentProjectsController::recordProjectWithSnapshot(
    const QString& filePath,
    const QString& name,
    int width,
    int height,
    const QString& aspectLabel,
    double durationSeconds,
    std::shared_ptr<const core::SequenceSnapshot> snapshot) {
    recordProject(filePath, name, width, height, aspectLabel, durationSeconds);
    if (shutDown_ || filePath.trimmed().isEmpty()) {
        return;
    }
    const QString key = normalizeKey(filePath);
    const qint64 mtime = fileMtimeMs(qStringToFsPath(filePath));
    queueThumbnailRender(key, QDir::toNativeSeparators(QDir::cleanPath(filePath.trimmed())),
                         std::move(snapshot), mtime);
}

void RecentProjectsController::remove(const QString& filePath) {
    const QString key = normalizeKey(filePath);
    const std::size_t before = entries_.size();
    std::erase_if(entries_, [&key](const Entry& e) { return e.canonicalKey == key; });
    if (entries_.size() != before) {
        removeThumbnailFile(key);
        Q_EMIT changed();
        save();
    }
}

int RecentProjectsController::removeMissing() {
    std::vector<QString> removedKeys;
    for (const Entry& e : entries_) {
        if (!e.exists) {
            removedKeys.push_back(e.canonicalKey);
        }
    }
    const std::size_t before = entries_.size();
    std::erase_if(entries_, [](const Entry& e) { return !e.exists; });
    const int removed = static_cast<int>(before - entries_.size());
    if (removed > 0) {
        for (const QString& k : removedKeys) {
            removeThumbnailFile(k);
        }
        Q_EMIT changed();
        save();
    }
    return removed;
}

void RecentProjectsController::clearAll() {
    if (entries_.empty()) {
        return;
    }
    for (const Entry& e : entries_) {
        removeThumbnailFile(e.canonicalKey);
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

void RecentProjectsController::queueThumbnailRender(
    const QString& canonicalKey,
    const QString& filePath,
    std::shared_ptr<const core::SequenceSnapshot> snapshot,
    qint64 sourceMtimeMs) {
    if (shutDown_ || canonicalKey.isEmpty() || inFlightThumbs_.contains(canonicalKey)) {
        return;
    }
    inFlightThumbs_.insert(canonicalKey);
    const std::uint64_t serial = activeThumbSerial_.load(std::memory_order_acquire);
    const std::filesystem::path outPath = thumbnailPathForKey(canonicalKey);
    const std::filesystem::path appDataRoot = appDataRoot_;
    const std::filesystem::path projectFsPath = qStringToFsPath(filePath);

    QPointer<RecentProjectsController> self(this);
    thumbPool_.start([self, serial, canonicalKey, projectFsPath, outPath, appDataRoot,
                      snapshot = std::move(snapshot), sourceMtimeMs]() mutable {
        bool ok = false;
        qint64 renderedMtime = sourceMtimeMs;
        if (self && self->activeThumbSerial_.load(std::memory_order_acquire) == serial) {
            if (!snapshot) {
                std::error_code ec;
                if (std::filesystem::is_regular_file(projectFsPath, ec) && !ec) {
                    const auto loaded = core::loadProjectFromFile(projectFsPath);
                    if (loaded) {
                        const auto& proj = loaded.value();
                        core::SequenceId seqId;
                        if (proj.activeSequenceId.has_value() &&
                            proj.sequences.contains(*proj.activeSequenceId)) {
                            seqId = *proj.activeSequenceId;
                        } else if (!proj.sequences.empty()) {
                            seqId = proj.sequences.begin()->first;
                        }
                        if (proj.sequences.contains(seqId)) {
                            const auto built = core::SequenceSnapshot::create(proj, seqId, 1);
                            if (built) {
                                snapshot = built.value();
                            }
                        }
                    }
                    if (renderedMtime <= 0) {
                        renderedMtime = fileMtimeMs(projectFsPath);
                    }
                }
            }
            if (snapshot && self &&
                self->activeThumbSerial_.load(std::memory_order_acquire) == serial) {
                ok = renderPreviewThumbnail(*snapshot, outPath, appDataRoot);
                if (!ok) {
                    std::error_code rmEc;
                    std::filesystem::remove(outPath, rmEc);
                }
            }
        }

        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, serial, canonicalKey, ok, renderedMtime]() {
                if (!self) {
                    return;
                }
                self->inFlightThumbs_.remove(canonicalKey);
                if (self->shutDown_ ||
                    self->activeThumbSerial_.load(std::memory_order_acquire) != serial) {
                    return;
                }
                bool anyChanged = false;
                for (Entry& e : self->entries_) {
                    if (e.canonicalKey != canonicalKey) {
                        continue;
                    }
                    if (ok) {
                        e.hasThumbnail = true;
                        e.thumbnailMtimeMs = renderedMtime;
                        ++e.thumbnailRevision;
                        anyChanged = true;
                    } else if (e.hasThumbnail || e.thumbnailMtimeMs != renderedMtime) {
                        e.hasThumbnail = false;
                        e.thumbnailMtimeMs = renderedMtime;
                        anyChanged = true;
                    }
                }
                if (anyChanged) {
                    Q_EMIT self->changed();
                    self->save();
                }
            },
            Qt::QueuedConnection);
    });
}

void RecentProjectsController::startExistenceCheck() {
    if (shutDown_ || entries_.empty()) {
        return;
    }
    const std::uint64_t serial = ++probeSerial_;
    activeProbeSerial_.store(serial, std::memory_order_release);

    struct Target {
        QString key;
        QString path;
        std::filesystem::path thumbPath;
    };
    std::vector<Target> targets;
    targets.reserve(entries_.size());
    for (const Entry& e : entries_) {
        targets.push_back(Target{e.canonicalKey, e.path, thumbnailPathForKey(e.canonicalKey)});
    }

    struct ProbeResult {
        QString key;
        bool exists = false;
        bool thumbExists = false;
        qint64 mtimeMs = 0;
    };

    QPointer<RecentProjectsController> self(this);
    probePool_.start([self, serial, targets = std::move(targets)]() {
        if (!self || self->activeProbeSerial_.load(std::memory_order_acquire) != serial) {
            return;
        }
        std::vector<ProbeResult> results;
        results.reserve(targets.size());
        for (const auto& t : targets) {
            if (!self || self->activeProbeSerial_.load(std::memory_order_acquire) != serial) {
                return;
            }
            const auto fsPath = qStringToFsPath(t.path);
            std::error_code ec;
            const bool ok = std::filesystem::is_regular_file(fsPath, ec) && !ec;
            std::error_code tEc;
            const bool thumbOk = std::filesystem::is_regular_file(t.thumbPath, tEc) && !tEc;
            const qint64 mtime = ok ? fileMtimeMs(fsPath) : 0;
            results.push_back(ProbeResult{t.key, ok, thumbOk, mtime});
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, serial, results = std::move(results)]() {
                if (!self || self->shutDown_ ||
                    self->activeProbeSerial_.load(std::memory_order_acquire) != serial) {
                    return;
                }
                self->pruneOrphanThumbnails();
                bool anyChanged = false;
                struct ThumbJob {
                    QString key;
                    QString path;
                    qint64 mtimeMs = 0;
                };
                std::vector<ThumbJob> jobs;
                for (const auto& r : results) {
                    for (Entry& e : self->entries_) {
                        if (e.canonicalKey != r.key) {
                            continue;
                        }
                        if (e.exists != r.exists) {
                            e.exists = r.exists;
                            anyChanged = true;
                        }
                        if (e.hasThumbnail != r.thumbExists) {
                            e.hasThumbnail = r.thumbExists;
                            anyChanged = true;
                        }
                        if (r.exists && (!r.thumbExists || (r.mtimeMs > 0 && r.mtimeMs > e.thumbnailMtimeMs))) {
                            jobs.push_back(ThumbJob{e.canonicalKey, e.path, r.mtimeMs});
                        }
                    }
                }
                if (anyChanged) {
                    Q_EMIT self->changed();
                }
                for (const auto& j : jobs) {
                    self->queueThumbnailRender(j.key, j.path, nullptr, j.mtimeMs);
                }
            },
            Qt::QueuedConnection);
    });
}

} // namespace cutpro::app
