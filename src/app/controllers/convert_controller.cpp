#include "controllers/convert_controller.h"

#include <cutpro/export/pipeline/file_converter.h>

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QStringList>
#include <QVariantMap>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <system_error>
#include <utility>

namespace cutpro::app {

namespace fs = std::filesystem;

namespace {

[[nodiscard]] fs::path toPath(const QString& text) {
    return fs::path(text.toStdU16String());
}

[[nodiscard]] QString fromPath(const fs::path& path) {
    return QDir::toNativeSeparators(QString::fromStdU16String(path.u16string()));
}

// "holiday_converted.mp4", or with a number when that is taken
[[nodiscard]] fs::path freeName(const fs::path& folder, const fs::path& stem, std::string_view extension) {
    for (int n = 1;; ++n) {
        fs::path name = stem;
        name += n == 1 ? std::string("_converted") : "_converted_" + std::to_string(n);
        name += extension;
        std::error_code ec;
        if (!fs::exists(folder / name, ec) || n == 10000) return folder / name;
    }
}

} // namespace

ConvertController::ConvertController(QObject* parent) : QObject(parent) {
    reader_.setMaxThreadCount(1);
    worker_.setMaxThreadCount(1);
    connect(&options_, &ExportOptionsModel::changed, this, [this] {
        // Also comes when only the source or the known encoders changed
        if (!converting_ && !(options_.options() == lastOptions_)) {
            lastOptions_ = options_.options();
            for (Item& item : items_) { // Can be made again with the new choices
                if (item.readable && (item.state == State::Done || item.state == State::Failed)) {
                    item.state = State::Ready;
                    item.outputPath.clear();
                }
            }
        }
        Q_EMIT itemsChanged();
    });
}

ConvertController::~ConvertController() {
    shutdown();
}

void ConvertController::shutdown() {
    shutDown_ = true;
    reading_.request_stop();
    working_.request_stop();
    options_.shutdown();
    reader_.clear();
    reader_.waitForDone();
    worker_.waitForDone();
}

ConvertController::Item* ConvertController::find(int id) {
    const auto it = std::find_if(items_.begin(), items_.end(), [id](const Item& i) { return i.id == id; });
    return it == items_.end() ? nullptr : &*it;
}

void ConvertController::say(const QString& message) {
    if (message_ != message) {
        message_ = message;
        Q_EMIT stateChanged();
    }
}

bool ConvertController::copies(const Item& item) const {
    return keepQuality_ && export_engine::canCopyStreams(item.asset, options_.options().container);
}

bool ConvertController::canKeepQuality() const {
    return std::any_of(items_.begin(), items_.end(), [this](const Item& i) {
        return i.readable && export_engine::canCopyStreams(i.asset, options_.options().container);
    });
}

void ConvertController::setKeepQuality(bool on) {
    if (keepQuality_ == on || converting_) return;
    keepQuality_ = on;
    for (Item& item : items_) {
        if (item.readable) item.state = State::Ready;
    }
    Q_EMIT itemsChanged();
}

// What will happen to a file with the current choices
QString ConvertController::planOf(const Item& item) const {
    if (copies(item)) {
        return QStringLiteral("Same picture and sound, about %1").arg(fileSizeText(item.bytes));
    }
    const export_engine::ExportOptions& o = options_.options();
    if (o.audioOnly() && !item.asset.audio.has_value()) return QStringLiteral("This file has no sound");
    if (!o.audioOnly() && !item.asset.video.has_value()) return QStringLiteral("This file has no picture. Choose a sound format.");
    const auto settings = export_engine::resolveExport(o, item.source);
    if (!settings) return QString::fromStdString(settings.error().message);
    const QString size = fileSizeText(export_engine::estimatedBytes(settings.value(), item.source.seconds));
    return settings->hasVideo() ? QStringLiteral("To %1 x %2, about %3").arg(settings->width).arg(settings->height).arg(size)
                                : QStringLiteral("To about %1").arg(size);
}

QVariantList ConvertController::items() const {
    static constexpr const char* kStates[] = {"reading", "ready", "waiting", "working", "done", "failed"};
    QVariantList list;
    for (const Item& item : items_) {
        QStringList details;
        if (item.readable) {
            if (item.asset.video.has_value()) {
                details << QStringLiteral("%1 x %2").arg(item.source.width).arg(item.source.height)
                        << QStringLiteral("%1 fps").arg(frameRateText(item.source.frameRate));
            }
            details << durationText(item.source.seconds) << fileSizeText(item.bytes);
        }
        const bool planned = item.state == State::Ready || item.state == State::Waiting;
        list.push_back(QVariantMap{{QStringLiteral("id"), item.id},
                                   {QStringLiteral("name"), QFileInfo(item.path).fileName()},
                                   {QStringLiteral("details"), details.join(QStringLiteral("  /  "))},
                                   {QStringLiteral("state"), QString::fromLatin1(kStates[static_cast<int>(item.state)])},
                                   {QStringLiteral("progress"), item.progress},
                                   {QStringLiteral("text"), planned ? planOf(item) : item.text},
                                   {QStringLiteral("outputPath"), item.outputPath}});
    }
    return list;
}

int ConvertController::readyCount() const {
    return static_cast<int>(std::count_if(items_.begin(), items_.end(), [](const Item& i) { return i.state == State::Ready; }));
}

double ConvertController::progress() const {
    double done = 0.0;
    double all = 0.0;
    for (const Item& item : items_) {
        if (!item.readable || item.state == State::Ready) continue;
        const double weight = std::max(1.0, item.source.seconds);
        all += weight;
        done += weight * (item.state == State::Working ? item.progress : (item.state == State::Waiting ? 0.0 : 1.0));
    }
    return all > 0.0 ? done / all : 0.0;
}

void ConvertController::openWindow() {
    say({});
    updateSource();
    options_.setActive(!converting_);
}

// The shown sizes belong to the first video
void ConvertController::updateSource() {
    const auto it = std::find_if(items_.begin(), items_.end(), [](const Item& i) { return i.readable && i.asset.video.has_value(); });
    const auto any = std::find_if(items_.begin(), items_.end(), [](const Item& i) { return i.readable; });
    options_.setSource(it != items_.end() ? it->source : (any != items_.end() ? any->source : export_engine::ExportSource{}));
}

void ConvertController::addFiles(const QList<QUrl>& files) {
    if (shutDown_) return;
    int skipped = 0;
    for (const QUrl& url : files) {
        const QString path = url.isLocalFile() ? QDir::toNativeSeparators(url.toLocalFile()) : QString();
        const bool known = std::any_of(items_.begin(), items_.end(), [&](const Item& i) { return i.path.compare(path, Qt::CaseInsensitive) == 0; });
        if (path.isEmpty() || known) continue;
        if (static_cast<int>(items_.size()) >= kMaxFiles) {
            ++skipped;
            continue;
        }
        Item item;
        item.id = nextId_++;
        item.path = path;
        item.text = QStringLiteral("Reading...");
        items_.push_back(item);
        reader_.start([this, id = item.id, path, stop = reading_.get_token()] {
            if (stop.stop_requested()) return;
            auto asset = std::make_shared<core::Result<core::MediaAsset>>(export_engine::probeForConversion(toPath(path)));
            std::error_code ec;
            const auto size = fs::file_size(toPath(path), ec);
            QMetaObject::invokeMethod(this, [this, id, asset, bytes = ec ? 0U : static_cast<std::uint64_t>(size)] {
                Item* found = find(id);
                if (found == nullptr) return; // Removed in the meantime
                if (asset->hasValue()) {
                    found->asset = std::move(asset->value());
                    found->bytes = bytes;
                    found->source = export_engine::sourceOf(found->asset, bytes);
                    found->readable = true;
                    found->state = State::Ready;
                } else {
                    found->state = State::Failed;
                    found->text = QStringLiteral("This is not a video or sound file that can be read");
                }
                if (!converting_) updateSource();
                Q_EMIT itemsChanged();
            }, Qt::QueuedConnection);
        });
    }
    say(skipped > 0 ? QStringLiteral("At most %1 files at a time: %2 left out.").arg(kMaxFiles).arg(skipped) : QString());
    Q_EMIT itemsChanged();
}

void ConvertController::removeItem(int id) {
    const Item* item = find(id);
    if (item == nullptr || item->state == State::Working) return;
    std::erase_if(items_, [id](const Item& i) { return i.id == id; });
    if (!converting_) updateSource();
    Q_EMIT itemsChanged();
}

void ConvertController::clear() {
    if (converting_) return;
    items_.clear();
    say({});
    updateSource();
    Q_EMIT itemsChanged();
}

void ConvertController::setOutputFolderUrl(const QUrl& folder) {
    outputFolder_ = folder.isLocalFile() ? QDir::toNativeSeparators(folder.toLocalFile()) : QString();
    Q_EMIT outputFolderChanged();
}

bool ConvertController::start() {
    if (converting_ || shutDown_ || readyCount() == 0) return false;
    if (otherJob_ && otherJob_()) {
        say(QStringLiteral("The project is being exported. Wait until it is done."));
        return false;
    }
    if (beforeStart_) beforeStart_();
    options_.setActive(false);
    working_ = std::stop_source();
    converting_ = true;
    message_.clear();
    for (Item& item : items_) {
        if (item.state == State::Ready) {
            item.state = State::Waiting;
            item.progress = 0.0;
        }
    }
    Q_EMIT stateChanged();
    Q_EMIT itemsChanged();
    runNext();
    return true;
}

void ConvertController::cancel() {
    if (!converting_) return;
    working_.request_stop();
    say(QStringLiteral("Stopping..."));
}

void ConvertController::finish(const QString& message) {
    converting_ = false;
    message_ = message;
    updateSource();
    options_.setActive(true);
    Q_EMIT stateChanged();
    Q_EMIT itemsChanged();
}

void ConvertController::runNext() {
    if (working_.stop_requested()) {
        for (Item& item : items_) {
            if (item.state == State::Waiting) item.state = State::Ready;
        }
        finish(QStringLiteral("Stopped. Finished files were kept."));
        return;
    }
    const auto it = std::find_if(items_.begin(), items_.end(), [](const Item& i) { return i.state == State::Waiting; });
    if (it == items_.end()) {
        finish(QStringLiteral("All files are done."));
        return;
    }
    it->state = State::Working;
    it->text = QStringLiteral("Starting...");
    Q_EMIT itemsChanged();

    worker_.start([this, id = it->id, asset = it->asset, before = it->bytes, copy = copies(*it), options = options_.options(),
                   folder = outputFolder_, stop = working_.get_token()] {
        const fs::path input = asset.filePath;
        const fs::path output = freeName(folder.isEmpty() ? input.parent_path() : toPath(folder), input.stem(), export_engine::extensionOf(options.container));
        auto shown = std::chrono::steady_clock::time_point{};
        const auto report = [this, id, shown](const export_engine::ExportProgress& p) mutable {
            const auto now = std::chrono::steady_clock::now();
            if (now - shown < std::chrono::milliseconds(100)) return;
            shown = now;
            QString text = QStringLiteral("%1%").arg(std::lround(p.progress01 * 100.0));
            if (p.attempt > 1) text += QStringLiteral(", making it smaller (try %1)").arg(p.attempt);
            else if (p.elapsedSeconds > 2.0 && p.progress01 > 0.02) {
                text += QStringLiteral(", about %1 left").arg(durationText(p.elapsedSeconds * (1.0 - p.progress01) / p.progress01));
            }
            QMetaObject::invokeMethod(this, [this, id, text, value = p.progress01] {
                if (Item* item = find(id); item != nullptr && item->state == State::Working) {
                    item->progress = value;
                    item->text = text;
                    Q_EMIT itemsChanged();
                }
            }, Qt::QueuedConnection);
        };
        const auto result = copy ? export_engine::copyStreams(input, output, options.container, report, stop)
                                 : export_engine::convertFile(asset, output, options, report, stop);
        QString text;
        if (result) {
            const std::uint64_t after = result->fileBytes;
            text = QStringLiteral("%1 to %2").arg(fileSizeText(before), fileSizeText(after));
            if (before > 0) {
                const double change = 100.0 * (static_cast<double>(after) / static_cast<double>(before) - 1.0);
                if (change <= -1.0) text += QStringLiteral(" (%1% smaller)").arg(std::lround(-change));
                else if (change >= 1.0) text += QStringLiteral(" (%1% larger)").arg(std::lround(change));
            }
            if (!result->withinMaxFileBytes) text += QStringLiteral(". Smaller was not possible.");
        } else {
            text = QString::fromStdString(result.error().message);
        }
        QMetaObject::invokeMethod(this, [this, id, ok = result.hasValue(), text, path = fromPath(output)] {
            if (shutDown_) return;
            if (Item* item = find(id)) {
                const bool stopped = !ok && working_.stop_requested();
                item->state = ok ? State::Done : (stopped ? State::Ready : State::Failed);
                item->progress = ok ? 1.0 : 0.0;
                item->text = text;
                item->outputPath = ok ? path : QString();
            }
            runNext();
        }, Qt::QueuedConnection);
    });
}

} // namespace cutpro::app
