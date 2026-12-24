#include "controllers/library_controller.h"

#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/template_commands.h>
#include <cutpro/core/model/design_catalog.h>
#include <cutpro/core/model/video_template_catalog.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/export/pipeline/still_image_io.h>
#include <cutpro/export/pipeline/stock_media_writer.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/stock/library_preview.h>

#include <QMetaObject>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>
#include <vector>

namespace cutpro::app {

namespace fs = std::filesystem;

namespace {

[[nodiscard]] QString toQString(std::string_view s) {
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

[[nodiscard]] QString toQString(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()), static_cast<qsizetype>(u8.size()));
}

// Makes the file unless it is there already.
[[nodiscard]] core::Result<fs::path> stockFile(const fs::path& folder, const core::StockItem& item, core::StockShape shape,
                                               const std::function<void(double)>& progress, std::stop_token stop) {
    const fs::path file = export_engine::stockFilePath(folder, item, shape);
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        if (const auto made = export_engine::writeStockFile(item, core::stockSize(shape), file, progress, stop); !made) {
            return core::Err(made.error().code, made.error().message);
        }
    }
    return file;
}

[[nodiscard]] std::unique_ptr<core::ICommand> placeStock(const core::SequenceId& sequenceId, const core::MediaAsset& asset,
                                                         bool overlay, double atSeconds) {
    auto edit = [sequenceId, id = asset.id, overlay, atSeconds](core::Project& project) -> core::Result<void> {
        core::Sequence& sequence = project.sequences.at(sequenceId);
        const core::MediaAsset& media = project.assets.at(id);
        const core::Rational fps = sequence.frameRate;
        core::Clip clip;
        clip.id = core::makeUniqueClipId(project, "clip_stock_");
        clip.name = media.name;
        clip.source = core::MediaClipSource{id};
        clip.sourceIn = core::RationalTime{0, fps};
        clip.duration = media.kind == core::MediaKind::Image ? core::RationalTime{std::llround(5.0 * fps.toDouble()), fps}
                                                             : media.duration.rescaledTo(fps, core::RoundingMode::Floor);
        clip.duration = std::max(clip.duration, core::RationalTime{1, fps});
        if (media.video.has_value()) {
            core::fitPhotoToCell(clip, media.video->width, media.video->height, sequence.width, sequence.height,
                                 core::RectF{0.0f, 0.0f, 1.0f, 1.0f}, core::DesignShape::Rectangle, 0.0f);
        }
        if (overlay) {
            clip.blendMode = core::BlendMode::Screen;
            clip.timelineStart = core::RationalTime{std::llround(atSeconds * fps.toDouble()), fps};
        }
        const auto placed = overlay ? core::placeClipOnTop(sequence, std::move(clip)) : core::placeClipAtEnd(sequence, std::move(clip));
        return placed ? core::Result<void>::ok() : core::Result<void>(core::Err(placed.error().code, placed.error().message));
    };
    return std::make_unique<core::EditTracksCommand>(sequenceId, "Add " + asset.name, std::move(edit));
}

} // namespace

LibraryController::LibraryController(ProjectController& projectController,
                                     MediaBinModel& mediaBinModel,
                                     TemplateController& templateController,
                                     std::function<core::RationalTime()> playhead,
                                     QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      templateController_(templateController),
      playhead_(std::move(playhead)) {
    worker_.setMaxThreadCount(1);
    worker_.setThreadPriority(QThread::LowPriority); // Playback comes first
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        ++projectEpoch_;
        cancel();
    });
    const auto share = [this] { previews_->setTemplates(templateController_.templatesFromFiles()); };
    connect(&templateController_, &TemplateController::templatesChanged, this, share);
    share();
}

LibraryController::~LibraryController() {
    shutdown();
}

void LibraryController::shutdown() {
    shutDown_ = true;
    stop_.request_stop();
    worker_.clear();
    worker_.waitForDone();
    previews_->shutdown();
}

QQuickImageProvider* LibraryController::createImageProvider() const {
    return LibraryPreviews::createImageProvider(previews_);
}

// ---- Browsing ---------------------------------------------------------------------------------

void LibraryController::setShowPictures(bool pictures) {
    if (showPictures_ != pictures) {
        showPictures_ = pictures;
        stockCategory_ = QStringLiteral("All");
        Q_EMIT stockChanged();
    }
}

QStringList LibraryController::stockCategories() const {
    QStringList list{QStringLiteral("All")};
    for (const std::string_view c : core::stockCategories(showPictures_ ? core::StockKind::Image : core::StockKind::Video)) {
        list.push_back(toQString(c));
    }
    return list;
}

void LibraryController::setStockCategory(const QString& category) {
    if (stockCategory_ != category) {
        stockCategory_ = category;
        Q_EMIT stockChanged();
    }
}

void LibraryController::setStockSearch(const QString& words) {
    if (stockSearch_ != words) {
        stockSearch_ = words;
        Q_EMIT stockChanged();
    }
}

QVariantList LibraryController::stockItems() const {
    QVariantList list;
    for (const core::StockItem* item : core::searchStock(showPictures_ ? core::StockKind::Image : core::StockKind::Video,
                                                         stockCategory_.toStdString(), stockSearch_.toStdString())) {
        list.push_back(QVariantMap{
            {QStringLiteral("id"), toQString(item->id)},
            {QStringLiteral("name"), toQString(item->name)},
            {QStringLiteral("category"), toQString(item->category)},
            {QStringLiteral("details"), item->kind == core::StockKind::Video ? QStringLiteral("%1 s").arg(item->seconds) : QString()},
            {QStringLiteral("overlay"), item->overlay},
        });
    }
    return list;
}

// ---- Adding -----------------------------------------------------------------------------------

core::StockShape LibraryController::projectShape() const {
    const core::Sequence* sequence = projectController_.activeSequence();
    return sequence != nullptr ? core::stockShapeFor(sequence->width, sequence->height) : core::StockShape::Landscape;
}

fs::path LibraryController::stockFolder() const {
    return projectController_.appDataRoot() / "stock_library";
}

const core::MediaAsset* LibraryController::assetOfFile(const fs::path& file) const {
    for (const auto& [id, asset] : projectController_.project().assets) {
        if (asset.filePath == file) {
            return &asset;
        }
    }
    return nullptr;
}

bool LibraryController::addStock(const QString& id, bool toTimeline) {
    const core::StockItem* item = core::findStockItem(id.toStdString());
    if (item == nullptr || projectController_.activeSequence() == nullptr) {
        return false;
    }
    enqueue(QStringLiteral("Preparing %1...").arg(toQString(item->name)),
            [this, item, toTimeline, shape = projectShape(), folder = stockFolder(), epoch = projectEpoch_,
             sequenceId = projectController_.activeSequenceId(),
             at = playhead_().toSecondsDouble()](std::stop_token stop) -> Finish {
                const auto file = stockFile(folder, *item, shape, [this](double p) { reportProgress(p); }, stop);
                if (!file) {
                    return [this, error = QString::fromStdString(file.error().message)] { setStatus(error, true); };
                }
                return [this, item, toTimeline, epoch, sequenceId, at, path = file.value()] {
                    const QString success = toTimeline ? QStringLiteral("Added %1").arg(toQString(item->name))
                                                       : QStringLiteral("%1 is in your media").arg(toQString(item->name));
                    if (const core::MediaAsset* known = assetOfFile(path)) {
                        const bool done = !toTimeline ||
                                          projectController_.executeCommand(placeStock(sequenceId, *known, item->overlay, at));
                        setStatus(done ? success : projectController_.statusMessage(), !done);
                        return;
                    }
                    MediaBinModel::ImportRequest request;
                    request.path = path;
                    request.name = std::string(item->name);
                    request.licenseNote = std::string(core::kStockLicense);
                    if (toTimeline) {
                        request.place = [this, item, epoch, sequenceId, at](const core::MediaAsset& asset) -> std::unique_ptr<core::ICommand> {
                            return epoch == projectEpoch_ ? placeStock(sequenceId, asset, item->overlay, at) : nullptr;
                        };
                    }
                    request.done = [this, success](const QString& error) { setStatus(error.isEmpty() ? success : error, !error.isEmpty()); };
                    mediaBinModel_.importFile(std::move(request));
                };
            });
    return true;
}

bool LibraryController::fillTemplateWithSamples() {
    const core::TemplateManifest& manifest = projectController_.project().templateManifest;
    struct Fill {
        core::PlaceholderId slot;
        const core::StockItem* item = nullptr;
    };
    std::vector<Fill> fills;
    std::size_t index = 0;
    for (const core::PlaceholderSlot& slot : manifest.placeholders) {
        const std::string_view sample = render::sampleStockFor(core::browserCategoryOf(manifest), index++);
        if (!slot.filled && slot.expectedMediaType != core::PlaceholderMediaType::Audio) {
            fills.push_back({slot.id, core::findStockItem(sample)});
        }
    }
    if (fills.empty()) {
        setStatus(QStringLiteral("Every place already has media"), false);
        return false;
    }
    enqueue(QStringLiteral("Making sample pictures..."),
            [this, fills, shape = projectShape(), folder = stockFolder(), epoch = projectEpoch_](std::stop_token stop) -> Finish {
                struct Made {
                    core::MediaAsset asset;
                    QString thumbnail;
                };
                std::vector<Made> made; // One for each different picture
                std::string error;
                for (std::size_t i = 0; i < fills.size() && error.empty() && !stop.stop_requested(); ++i) {
                    reportProgress(static_cast<double>(i) / static_cast<double>(fills.size()));
                    const core::StockItem& item = *fills[i].item;
                    const core::AssetId id{"stock_" + std::string(item.id) + "_" + std::string(core::stockShapeName(shape))};
                    if (std::any_of(made.begin(), made.end(), [&](const Made& m) { return m.asset.id == id; })) {
                        continue;
                    }
                    const auto file = stockFile(folder, item, shape, {}, stop);
                    if (!file) {
                        error = file.error().message;
                        break;
                    }
                    auto probed = media::MediaProber::probeFile(file.value(), id);
                    if (!probed) {
                        error = probed.error().message;
                        break;
                    }
                    Made m{std::move(probed->asset), {}};
                    m.asset.name = std::string(item.name);
                    m.asset.licenseNote = std::string(core::kStockLicense);
                    const fs::path small = folder / "thumbnails" / (id.value() + ".png");
                    std::error_code ec;
                    if (!fs::exists(small, ec)) {
                        if (const auto picture = export_engine::readStillImage(file.value())) {
                            const double scale = 160.0 / std::max(picture->width, picture->height);
                            const auto side = [scale](std::uint32_t v) { return std::max(1U, static_cast<std::uint32_t>(std::lround(v * scale))); };
                            (void)export_engine::writeStillImage(ai::resizePicture(*picture, side(picture->width), side(picture->height)), small);
                        }
                    }
                    if (fs::exists(small, ec)) {
                        m.thumbnail = QUrl::fromLocalFile(toQString(small)).toString();
                    }
                    made.push_back(std::move(m));
                }
                return [this, fills, shape, epoch, made = std::move(made), error] {
                    if (!error.empty() || epoch != projectEpoch_) {
                        setStatus(QString::fromStdString(error), !error.empty());
                        return;
                    }
                    auto all = std::make_unique<core::MacroCommand>("Fill Template with Samples");
                    std::vector<core::AssetId> used;
                    for (const Made& m : made) {
                        const core::MediaAsset* known = assetOfFile(m.asset.filePath);
                        used.push_back(known != nullptr ? known->id : m.asset.id);
                        if (known == nullptr) {
                            all->addCommand(std::make_unique<core::AddAssetCommand>(m.asset));
                        }
                    }
                    int filled = 0;
                    for (const Fill& fill : fills) {
                        const core::PlaceholderSlot* slot = projectController_.project().templateManifest.findSlot(fill.slot);
                        if (slot == nullptr || slot->filled) {
                            continue; // Filled by hand in the meantime
                        }
                        const std::string wanted = "stock_" + std::string(fill.item->id) + "_" + std::string(core::stockShapeName(shape));
                        for (std::size_t i = 0; i < made.size(); ++i) {
                            if (made[i].asset.id.value() == wanted) {
                                all->addCommand(std::make_unique<core::ReplacePlaceholderMediaCommand>(fill.slot, used[i]));
                                ++filled;
                            }
                        }
                    }
                    if (filled == 0) {
                        setStatus({}, false);
                        return;
                    }
                    const bool done = projectController_.executeCommand(std::move(all));
                    if (done) {
                        for (std::size_t i = 0; i < made.size(); ++i) {
                            mediaBinModel_.setThumbnail(used[i], made[i].thumbnail);
                        }
                    }
                    setStatus(done ? (filled == 1 ? QStringLiteral("Filled 1 place with a sample picture")
                                                  : QStringLiteral("Filled %1 places with sample pictures").arg(filled))
                                   : projectController_.statusMessage(),
                              !done);
                };
            });
    return true;
}

// ---- Work -------------------------------------------------------------------------------------

void LibraryController::enqueue(const QString& what, std::function<Finish(std::stop_token)> work) {
    if (shutDown_) {
        return;
    }
    ++jobs_;
    progress_ = 0.0;
    setStatus(what, false);
    // `this` outlives the job: the destructor waits for the worker, and Qt drops a queued call to a
    // destroyed receiver.
    worker_.start([this, work = std::move(work), stop = stop_.get_token()] {
        Finish finish = stop.stop_requested() ? Finish{} : work(stop);
        QMetaObject::invokeMethod(
            this,
            [this, finish = std::move(finish), stop] {
                --jobs_;
                if (stop.stop_requested()) {
                    if (jobs_ == 0) {
                        setStatus(QStringLiteral("Cancelled"), false);
                    }
                } else {
                    finish();
                }
                Q_EMIT statusChanged();
            },
            Qt::QueuedConnection);
    });
}

void LibraryController::cancel() {
    if (jobs_ > 0) {
        stop_.request_stop();
        stop_ = std::stop_source();
    }
}

void LibraryController::setStatus(const QString& text, bool isError) {
    statusText_ = text;
    statusIsError_ = isError;
    Q_EMIT statusChanged();
}

void LibraryController::reportProgress(double value) {
    QMetaObject::invokeMethod(
        this,
        [this, value] {
            progress_ = value;
            Q_EMIT statusChanged();
        },
        Qt::QueuedConnection);
}

} // namespace cutpro::app
