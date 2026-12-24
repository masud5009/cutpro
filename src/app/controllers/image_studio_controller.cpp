#include "controllers/image_studio_controller.h"

#include <cutpro/core/commands/image_commands.h>
#include <cutpro/core/commands/nesting_commands.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/math/viewport_gizmo_mapper.h>
#include <cutpro/core/model/canvas_presets.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/export/pipeline/cover_frame_exporter.h>
#include <cutpro/export/pipeline/still_image_io.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/passes/text_rasterizer.h>

#include <QColor>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QMetaObject>
#include <QRandomGenerator>

#include <algorithm>
#include <array>
#include <cmath>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace cutpro::app {

namespace fs = std::filesystem;

namespace {

constexpr std::uintmax_t kMaxFolderBytes = 1024ULL * 1024ULL * 1024ULL;

[[nodiscard]] QString toQString(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()), static_cast<qsizetype>(u8.size()));
}

[[nodiscard]] fs::path toPath(const QUrl& url) {
    const QByteArray utf8 = (url.isLocalFile() ? url.toLocalFile() : url.toString()).toUtf8();
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.constData()), static_cast<std::size_t>(utf8.size())));
}

[[nodiscard]] QString colorName(const core::ColorRGBA& c) {
    return QColor::fromRgbF(std::clamp(c.r, 0.0f, 1.0f), std::clamp(c.g, 0.0f, 1.0f), std::clamp(c.b, 0.0f, 1.0f)).name().toUpper();
}

[[nodiscard]] core::ImageSize uprightSize(const core::MediaAsset& asset) {
    if (!asset.video.has_value()) return {};
    const bool turned = std::abs(asset.video->rotationDegrees % 180) >= 45;
    return turned ? core::ImageSize{asset.video->height, asset.video->width} : core::ImageSize{asset.video->width, asset.video->height};
}

[[nodiscard]] bool isPicture(const core::MediaAsset& asset) {
    return asset.kind == core::MediaKind::Image && asset.video.has_value() && !asset.filePath.empty();
}

[[nodiscard]] float* amountOf(core::ImageEdit& e, const QString& name) {
    const std::array<std::pair<const char*, float*>, 17> all{{
        {"autoTone", &e.enhance.autoTone},
        {"denoise", &e.enhance.denoise},
        {"detail", &e.enhance.detail},
        {"lowLight", &e.enhance.lowLight},
        {"smooth", &e.face.smooth},
        {"evenTone", &e.face.evenTone},
        {"brighten", &e.face.brighten},
        {"whitenTeeth", &e.face.whitenTeeth},
        {"brightenEyes", &e.face.brightenEyes},
        {"enlargeEyes", &e.face.enlargeEyes},
        {"slimFace", &e.face.slimFace},
        {"slim", &e.body.slim},
        {"waist", &e.body.waist},
        {"legs", &e.body.legs},
        {"shoulders", &e.body.shoulders},
        {"backgroundBlur", &e.background.blur},
        {"backgroundFeather", &e.background.feather},
    }};
    const auto it = std::find_if(all.begin(), all.end(), [&name](const auto& a) { return name == QLatin1String(a.first); });
    return it != all.end() ? it->second : nullptr;
}

[[nodiscard]] core::DesignTextMeasure textMeasure() {
    return [](const core::TextClipSource& source, std::uint32_t w, std::uint32_t h) {
        return render::sharedTextRasterizer().measureNormalizedSize(source, w, h);
    };
}

[[nodiscard]] core::SequenceId freeSequenceId(const core::Project& project, const std::string& prefix) {
    for (std::size_t i = project.sequences.size();; ++i) {
        core::SequenceId id{prefix + std::to_string(i)};
        if (!project.sequences.contains(id)) return id;
    }
}

} // namespace

// Everything needed to make one edited picture, away from the project
struct ImageStudioController::EditJob {
    core::MediaAsset source;
    core::ImageEdit recipe;
    fs::path folder;
    ai::ImageModels models;
    fs::path mattingModel;

    struct Result {
        core::MediaAsset picture;
        QString thumbnail;
        QString note;
    };
    [[nodiscard]] core::Result<Result> run(Workbench& bench, ai::EphemeralModelManager& manager, std::stop_token stop,
                                           const ai::PictureProgress& onProgress) const;
};

// Pictures that are kept between two edits; only touched on the worker
struct ImageStudioController::Workbench {
    fs::path path;
    fs::file_time_type changed;
    ai::Picture original;
    ai::ImageEditCache cache;
    fs::path backdropPath;
    ai::Picture backdrop;
    FinderFactory makeFinders;
    std::unique_ptr<ai::IFaceFinder> faces;
    std::unique_ptr<ai::ITextFinder> texts;

    void clear() {
        path.clear();
        backdropPath.clear();
        original = {};
        backdrop = {};
        cache.clear();
        faces.reset();
        texts.reset();
    }
};

core::Result<ImageStudioController::EditJob::Result> ImageStudioController::EditJob::run(
    Workbench& bench, ai::EphemeralModelManager& manager, std::stop_token stop, const ai::PictureProgress& onProgress) const {
    std::error_code ec;
    const auto changed = fs::last_write_time(source.filePath, ec);
    if (ec) {
        return core::Err(core::ErrorCode::NotFound, "The original picture is missing: " + source.name);
    }
    // The same recipe on the same file always gives the same picture, so it is made only once
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto add = [&hash](const std::string& s) { hash.addData(QByteArrayView(s.data(), static_cast<qsizetype>(s.size()) + 1)); };
    add("1"); // Raise when results change
    add(toQString(source.filePath).toStdString());
    add(std::to_string(fs::file_size(source.filePath, ec)) + "/" + std::to_string(changed.time_since_epoch().count()));
    add(core::imageEditToJson(recipe));
    for (const fs::path& used : {recipe.removeText || !recipe.removeStrokes.empty() ? models.removal : fs::path{},
                                 recipe.upscale > 1 ? models.enlarge : fs::path{},
                                 recipe.background.mode != core::ImageBackgroundMode::Keep ? mattingModel : fs::path{}}) {
        add(toQString(used).toStdString());
    }
    const std::string key = hash.result().toHex().left(24).toStdString();
    const fs::path file = folder / ("edit_" + key + ".png");

    Result out;
    if (!fs::exists(file, ec)) {
        if (bench.path != source.filePath || bench.changed != changed) {
            bench.path.clear();
            bench.cache.clear();
            bench.original = {};
            auto read = export_engine::readStillImage(source.filePath);
            if (!read) return core::Err(read.error().code, read.error().message);
            bench.original = std::move(*read);
            bench.path = source.filePath;
            bench.changed = changed;
        }
        if (bench.faces == nullptr && bench.texts == nullptr) {
            std::tie(bench.faces, bench.texts) = bench.makeFinders();
        }
        ai::ImageEditTools tools;
        tools.faces = bench.faces.get();
        tools.texts = bench.texts.get();
        if (recipe.background.mode == core::ImageBackgroundMode::Picture) {
            if (bench.backdropPath != recipe.background.picture) {
                auto read = export_engine::readStillImage(recipe.background.picture);
                if (!read) return core::Err(read.error().code, read.error().message);
                bench.backdrop = std::move(*read);
                bench.backdropPath = recipe.background.picture;
            }
            tools.backdrop = &bench.backdrop;
        }
        if (!models.removal.empty()) {
            tools.remove = [&](ai::Picture& p, const ai::Plane& mask, std::stop_token s) { return ai::removeAreaWithModel(p, mask, models.removal, manager, s); };
        }
        if (!models.enlarge.empty()) {
            tools.enlarge = [&](const ai::Picture& p, std::stop_token s) { return ai::enlargeWithModel(p, models.enlarge, manager, s); };
        }
        if (!mattingModel.empty()) {
            tools.subject = [&](const ai::Picture& p, std::stop_token s) { return ai::findSubjectWithModel(p, mattingModel, manager, s); };
        }
        const auto edited = ai::applyImageEdit(bench.original, recipe, tools, &bench.cache, stop, onProgress);
        if (!edited) return core::Err(edited.error().code, edited.error().message);
        if (const auto saved = export_engine::writeStillImage(edited->picture, file, {94, true}); !saved) {
            return core::Err(saved.error().code, saved.error().message);
        }
        for (const std::string& n : edited->notes) {
            out.note += (out.note.isEmpty() ? QString() : QStringLiteral(" ")) + QString::fromStdString(n);
        }
        const double scale = 160.0 / std::max(edited->picture.width, edited->picture.height);
        const auto side = [scale](std::uint32_t v) { return std::max(1U, static_cast<std::uint32_t>(std::lround(v * std::min(1.0, scale)))); };
        const fs::path small = folder / "thumbnails" / ("edit_" + key + ".png");
        (void)export_engine::writeStillImage(ai::resizePicture(edited->picture, side(edited->picture.width), side(edited->picture.height)), small);
    } else {
        fs::last_write_time(file, fs::file_time_type::clock::now(), ec); // Recently used
    }
    auto probed = media::MediaProber::probeFile(file, core::AssetId{"edit_" + key});
    if (!probed) return core::Err(probed.error().code, probed.error().message);
    out.picture = std::move(probed->asset);
    out.picture.name = source.name + " (edited)";
    out.picture.licenseNote = source.licenseNote;
    out.picture.imageEdit = recipe;
    out.picture.imageEdit->sourceAssetId = source.id;
    out.thumbnail = QUrl::fromLocalFile(toQString(folder / "thumbnails" / ("edit_" + key + ".png"))).toString();
    return out;
}

ImageStudioController::ImageStudioController(ProjectController& projectController,
                                             MediaBinModel& mediaBinModel,
                                             PlaybackController& playbackController,
                                             TimelineController& timelineController,
                                             BackgroundRemovalController& backgroundRemovalController,
                                             QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      playbackController_(playbackController),
      timelineController_(timelineController),
      backgroundRemovalController_(backgroundRemovalController),
      makeFinders_([] { return std::pair{ai::makeSystemFaceFinder(), ai::makeSystemTextFinder()}; }),
      workbench_(std::make_shared<Workbench>()) {
    worker_.setMaxThreadCount(1);
    applyTimer_.setSingleShot(true);
    applyTimer_.setInterval(180);
    connect(&applyTimer_, &QTimer::timeout, this, &ImageStudioController::apply);
    idleTimer_.setSingleShot(true);
    idleTimer_.setInterval(60'000);
    connect(&idleTimer_, &QTimer::timeout, this, [this] {
        worker_.start([bench = workbench_] { bench->clear(); });
    });
    connect(&projectController_, &ProjectController::projectMutated, this, &ImageStudioController::refresh);
    connect(&projectController_, &ProjectController::activeSequenceChanged, this, &ImageStudioController::refresh);
    connect(&timelineController_, &TimelineController::selectionChanged, this, &ImageStudioController::refresh);
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        ++projectEpoch_;
        ++editRequest_;
        editStop_.request_stop();
        jobStop_.request_stop();
        jobStop_ = std::stop_source();
        applyTimer_.stop();
        pending_ = false;
        refresh();
        restoreMissingPictures();
    });
}

ImageStudioController::~ImageStudioController() {
    shutdown();
}

void ImageStudioController::shutdown() {
    if (shutDown_) return;
    shutDown_ = true;
    applyTimer_.stop();
    idleTimer_.stop();
    editStop_.request_stop();
    jobStop_.request_stop();
    worker_.waitForDone();
}

void ImageStudioController::setFindersForTesting(FinderFactory factory) {
    makeFinders_ = std::move(factory);
    worker_.start([bench = workbench_] { bench->clear(); });
}

void ImageStudioController::setStatus(const QString& text, bool isError) {
    statusText_ = text;
    statusIsError_ = isError;
    Q_EMIT statusChanged();
}

void ImageStudioController::postToUi(std::function<void()> action) {
    QMetaObject::invokeMethod(this, [action = std::move(action)] { action(); }, Qt::QueuedConnection);
}

void ImageStudioController::reportProgress(double value) {
    postToUi([this, value] {
        progress_ = value;
        Q_EMIT statusChanged();
    });
}

void ImageStudioController::runJob(std::function<void(std::stop_token)> work) {
    ++jobs_;
    idleTimer_.stop();
    progress_ = 0.0;
    worker_.start([this, work = std::move(work), stop = jobStop_.get_token()] {
        work(stop);
        postToUi([this] { endJob(); });
    });
}

void ImageStudioController::endJob() {
    --jobs_;
    if (jobs_ == 0 && !shutDown_) idleTimer_.start();
    Q_EMIT statusChanged();
}

void ImageStudioController::cancel() {
    if (!busy()) return;
    ++editRequest_;
    editStop_.request_stop();
    jobStop_.request_stop();
    jobStop_ = std::stop_source();
    applyTimer_.stop();
    pending_ = false;
    refresh(); // Back to what the project has
    setStatus(QStringLiteral("Cancelled"), false);
}

// ---- The selected picture ---------------------------------------------------------------------

const core::Clip* ImageStudioController::targetClip() const {
    const core::Sequence* seq = projectController_.activeSequence();
    const std::string id = timelineController_.selectedClipId().toStdString();
    if (seq == nullptr || id.empty()) return nullptr;
    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id.value() == id) return t.locked ? nullptr : &c;
        }
    }
    return nullptr;
}

void ImageStudioController::refresh() {
    std::optional<Target> now;
    const auto& assets = projectController_.project().assets;
    const core::Clip* clip = targetClip();
    const auto* media = clip != nullptr ? std::get_if<core::MediaClipSource>(&clip->source) : nullptr;
    const auto shown = media != nullptr ? assets.find(media->assetId) : assets.end();
    if (shown != assets.end() && isPicture(shown->second)) {
        const core::MediaAsset& asset = shown->second;
        const auto source = asset.imageEdit.has_value() ? assets.find(asset.imageEdit->sourceAssetId) : shown;
        if (source != assets.end()) {
            now = Target{projectController_.activeSequenceId(), clip->id, asset.id, source->first, uprightSize(asset), uprightSize(source->second)};
        }
    }
    const bool moved = now != target_;
    if (moved) { // Another clip, or undo changed this one: what was not finished is dropped
        applyTimer_.stop();
        editStop_.request_stop();
        ++editRequest_;
        pending_ = false;
        stroke_.reset();
        const bool sameClip = now.has_value() && target_.has_value() && now->clipId == target_->clipId;
        target_ = now;
        if (!sameClip) setBrushMode(0);
    }
    if (!pending_) {
        recipe_ = target_.has_value() && shown->second.imageEdit.has_value() ? *shown->second.imageEdit : core::ImageEdit{};
        if (target_.has_value()) recipe_.sourceAssetId = target_->sourceId;
    }
    std::vector<core::AssetId> pictures;
    for (const auto& [id, asset] : assets) {
        if (isPicture(asset) && !asset.imageEdit.has_value()) pictures.push_back(id);
    }
    std::sort(pictures.begin(), pictures.end());
    if (pictures != pictureIds_) {
        pictureIds_ = std::move(pictures);
        Q_EMIT picturesChanged();
    }
    Q_EMIT recipeChanged();
    Q_EMIT brushChanged();
    Q_EMIT strokesChanged();
    Q_EMIT designChanged();
}

QString ImageStudioController::pictureName() const {
    if (!target_.has_value()) return {};
    const auto it = projectController_.project().assets.find(target_->sourceId);
    return it != projectController_.project().assets.end() ? QString::fromStdString(it->second.name) : QString();
}

QString ImageStudioController::sizeText() const {
    if (!target_.has_value()) return {};
    const auto text = [](const core::ImageSize& s) { return QStringLiteral("%1 x %2").arg(s.width).arg(s.height); };
    return target_->shown == target_->source ? text(target_->source) : text(target_->source) + QStringLiteral("  to  ") + text(target_->shown);
}

QVariantMap ImageStudioController::recipe() const {
    QVariantMap out;
    core::ImageEdit e = recipe_;
    for (const char* name : {"autoTone", "denoise", "detail", "lowLight", "smooth", "evenTone", "brighten", "whitenTeeth", "brightenEyes",
                             "enlargeEyes", "slimFace", "slim", "waist", "legs", "shoulders", "backgroundBlur", "backgroundFeather"}) {
        out.insert(QLatin1String(name), static_cast<double>(*amountOf(e, QLatin1String(name))));
    }
    out.insert(QStringLiteral("removeText"), e.removeText);
    out.insert(QStringLiteral("removeStrokeCount"), static_cast<int>(e.removeStrokes.size()));
    out.insert(QStringLiteral("upscale"), static_cast<int>(e.upscale));
    out.insert(QStringLiteral("resizeWidth"), static_cast<int>(e.resizeWidth));
    out.insert(QStringLiteral("resizeHeight"), static_cast<int>(e.resizeHeight));
    out.insert(QStringLiteral("backgroundMode"), static_cast<int>(e.background.mode));
    out.insert(QStringLiteral("backgroundSubject"), static_cast<int>(e.background.subject));
    out.insert(QStringLiteral("backgroundColor"), colorName(e.background.color));
    out.insert(QStringLiteral("backgroundColor2"), colorName(e.background.color2));
    out.insert(QStringLiteral("backgroundPicture"), toQString(e.background.picture.filename()));
    out.insert(QStringLiteral("keepStrokeCount"), static_cast<int>(e.background.keepStrokes.size()));
    out.insert(QStringLiteral("dropStrokeCount"), static_cast<int>(e.background.dropStrokes.size()));
    return out;
}

bool ImageStudioController::changeRecipe(const QString& what, const std::function<void(core::ImageEdit&)>& change, bool mergeable) {
    if (!target_.has_value() || shutDown_) return false;
    core::ImageEdit next = recipe_;
    change(next);
    core::clampImageEdit(next);
    if (next == recipe_) return false;
    recipe_ = std::move(next);
    pending_ = true;
    pendingWhat_ = what;
    pendingMergeKey_ = mergeable ? "image:" + what.toStdString() + ":" + std::to_string(adjustSerial_) : std::string();
    ++editRequest_;
    editStop_.request_stop(); // Its result would be out of date
    applyTimer_.start();
    Q_EMIT recipeChanged();
    Q_EMIT brushChanged();
    Q_EMIT statusChanged();
    return true;
}

ImageStudioController::EditJob ImageStudioController::makeJob(const core::MediaAsset& source, const core::ImageEdit& recipe) const {
    return EditJob{source, recipe, projectController_.appDataRoot() / "images", imageModels_, backgroundRemovalController_.availableModelPath()};
}

void ImageStudioController::apply() {
    if (!target_.has_value() || !pending_) return;
    const auto& assets = projectController_.project().assets;
    const auto source = assets.find(target_->sourceId);
    if (source == assets.end()) return;
    if (recipe_.changesNothing()) {
        finishEdit(source->second, {}, {});
        Q_EMIT statusChanged();
        return;
    }
    editStop_ = std::stop_source();
    setStatus(QStringLiteral("Working on the picture..."), false);
    workbench_->makeFinders = makeFinders_;
    runJob([this, job = makeJob(source->second, recipe_), bench = workbench_, request = editRequest_, epoch = projectEpoch_,
            edit = editStop_.get_token()](std::stop_token) {
        if (edit.stop_requested()) return;
        const auto made = job.run(*bench, modelManager_, edit, [this](double v) { reportProgress(v); });
        postToUi([this, made, request, epoch] {
            if (request != editRequest_ || epoch != projectEpoch_) return; // Something newer is on its way
            if (!made) {
                pending_ = false;
                refresh();
                setStatus(QString::fromStdString(made.error().message), true);
                return;
            }
            finishEdit(made->picture, made->thumbnail, made->note);
        });
    });
}

void ImageStudioController::finishEdit(const core::MediaAsset& picture, const QString& thumbnail, const QString& note) {
    const Target target = *target_;
    pending_ = false;
    if (!thumbnail.isEmpty()) mediaBinModel_.setThumbnail(picture.id, thumbnail);
    if (picture.id == target.shownId) {
        refresh();
        setStatus(note, !note.isEmpty());
        return;
    }
    std::unique_ptr<core::ICommand> command;
    const core::ImageSize size = uprightSize(picture);
    const core::Clip* clip = targetClip();
    const core::Sequence* seq = design();
    const double before = static_cast<double>(target.shown.width) / std::max(1U, target.shown.height);
    const double after = static_cast<double>(size.width) / std::max(1U, size.height);
    if (seq != nullptr && clip != nullptr && !clip->masks.empty() && std::abs(before / after - 1.0) > 0.01) {
        // Another shape has to be fitted into the cell again
        core::Project scratch;
        scratch.assets = projectController_.project().assets;
        scratch.assets.insert_or_assign(picture.id, picture);
        core::Sequence next = *seq;
        if (core::replaceDesignPhoto(scratch, next, target.clipId, picture.id)) {
            command = std::make_unique<core::ReplaceSequenceCommand>(std::move(next), std::vector<core::MediaAsset>{picture}, pendingMergeKey_,
                                                                     pendingWhat_.toStdString());
        }
    }
    if (command == nullptr) {
        command = std::make_unique<core::SetClipPictureCommand>(target.sequenceId, target.clipId, picture, pendingMergeKey_, pendingWhat_.toStdString());
    }
    const bool done = projectController_.executeCommand(std::move(command));
    if (done) {
        mediaBinModel_.syncFromProject();
        setStatus(note, !note.isEmpty());
    } else {
        refresh();
        setStatus(projectController_.statusMessage(), true);
    }
}

bool ImageStudioController::setAmount(const QString& name, double value) {
    if (!std::isfinite(value) || amountOf(recipe_, name) == nullptr) return false;
    static const std::map<QString, QString> kNames{{QStringLiteral("autoTone"), QStringLiteral("Light and Color")},
                                                   {QStringLiteral("backgroundFeather"), QStringLiteral("Soft Edge")},
                                                   {QStringLiteral("backgroundBlur"), QStringLiteral("Background Blur")}};
    const auto known = kNames.find(name);
    QString label;
    for (const QChar c : name) label += c.isUpper() ? QStringLiteral(" ") + c : label.isEmpty() ? QString(c.toUpper()) : QString(c);
    return changeRecipe(QStringLiteral("Adjust ") + (known != kNames.end() ? known->second : label),
                        [&](core::ImageEdit& e) { *amountOf(e, name) = static_cast<float>(value); }, true);
}

bool ImageStudioController::enhanceAutomatically() {
    return changeRecipe(QStringLiteral("Enhance Picture"), [](core::ImageEdit& e) { e.enhance = core::ImageEnhance{0.8f, 0.25f, 0.35f, 0.0f}; });
}

bool ImageStudioController::setRemoveText(bool on) {
    return changeRecipe(on ? QStringLiteral("Remove Text") : QStringLiteral("Keep Text"), [on](core::ImageEdit& e) { e.removeText = on; });
}

bool ImageStudioController::setUpscale(int factor) {
    return changeRecipe(QStringLiteral("Upscale Picture"), [factor](core::ImageEdit& e) {
        e.upscale = static_cast<std::uint32_t>(std::clamp(factor, 1, 4));
        e.resizeWidth = e.resizeHeight = 0;
    });
}

bool ImageStudioController::setPictureSize(int width, int height) {
    return changeRecipe(QStringLiteral("Resize Picture"), [=](core::ImageEdit& e) {
        e.resizeWidth = static_cast<std::uint32_t>(std::max(0, width));
        e.resizeHeight = static_cast<std::uint32_t>(std::max(0, height));
        e.upscale = 1;
    });
}

bool ImageStudioController::setBackgroundMode(int mode) {
    if (mode < 0 || mode > static_cast<int>(core::ImageBackgroundMode::Picture)) return false;
    const auto wanted = static_cast<core::ImageBackgroundMode>(mode);
    if (wanted == core::ImageBackgroundMode::Picture && recipe_.background.picture.empty()) return false; // `setBackgroundPicture` does both
    if (wanted == core::ImageBackgroundMode::Keep && brushMode_ > 1) setBrushMode(0);
    return changeRecipe(wanted == core::ImageBackgroundMode::Transparent ? QStringLiteral("Remove Background") : QStringLiteral("Change Background"),
                        [wanted](core::ImageEdit& e) { e.background.mode = wanted; });
}

bool ImageStudioController::setBackgroundSubject(int subject) {
    if (subject < 0 || subject > 1) return false;
    if (subject == 1) setBrushMode(0);
    return changeRecipe(subject == 1 ? QStringLiteral("Cut Out Face") : QStringLiteral("Cut Out Subject"), [subject](core::ImageEdit& e) {
        e.background.subject = static_cast<core::CutoutSubject>(subject);
        if (e.background.mode == core::ImageBackgroundMode::Keep) e.background.mode = core::ImageBackgroundMode::Transparent;
    });
}

bool ImageStudioController::setBackgroundColor(int which, const QString& color) {
    const QColor c = QColor::fromString(color);
    if (!c.isValid() || which < 0 || which > 1) return false;
    const core::ColorRGBA value{c.redF(), c.greenF(), c.blueF(), 1.0f};
    return changeRecipe(QStringLiteral("Background Color"), [&](core::ImageEdit& e) { (which == 0 ? e.background.color : e.background.color2) = value; }, true);
}

bool ImageStudioController::setBackgroundPicture(const QUrl& file) {
    return changeRecipe(QStringLiteral("Background Picture"), [&](core::ImageEdit& e) {
        e.background.picture = toPath(file);
        e.background.mode = core::ImageBackgroundMode::Picture;
    });
}

bool ImageStudioController::clearStrokes(int mode) {
    return changeRecipe(QStringLiteral("Clear Brush"), [mode](core::ImageEdit& e) {
        if (mode == 1) e.removeStrokes.clear();
        if (mode == 2 || mode == 3) {
            e.background.keepStrokes.clear();
            e.background.dropStrokes.clear();
        }
    });
}

bool ImageStudioController::resetPicture() {
    setBrushMode(0);
    return changeRecipe(QStringLiteral("Original Picture"), [](core::ImageEdit& e) {
        const core::AssetId source = e.sourceAssetId;
        e = {};
        e.sourceAssetId = source;
    });
}

void ImageStudioController::savePicture(const QUrl& file) {
    if (!target_.has_value() || shutDown_) return;
    if (pending_) {
        setStatus(QStringLiteral("The picture is still being worked on"), true);
        return;
    }
    fs::path target = toPath(file);
    if (!target.has_extension()) target += ".png";
    setStatus(QStringLiteral("Saving the picture..."), false);
    runJob([this, from = projectController_.project().assets.at(target_->shownId).filePath, target](std::stop_token) {
        const auto read = export_engine::readStillImage(from);
        const auto saved = read ? export_engine::writeStillImage(*read, target) : core::Result<void>(core::Err(read.error().code, read.error().message));
        postToUi([this, saved, target] {
            setStatus(saved ? QStringLiteral("Saved ") + toQString(target.filename()) : QString::fromStdString(saved.error().message), !saved);
            if (saved) Q_EMIT pictureSaved(toQString(target));
        });
    });
}

void ImageStudioController::openPicture(const QUrl& file) {
    if (shutDown_) return;
    MediaBinModel::ImportRequest request;
    request.path = toPath(file);
    const auto clipId = std::make_shared<std::string>();
    request.place = [this, clipId](const core::MediaAsset& asset) -> std::unique_ptr<core::ICommand> {
        const core::ImageSize size = uprightSize(asset);
        if (!isPicture(asset) || size.width == 0 || size.height == 0) return nullptr;
        const double shrink = std::min(1.0, static_cast<double>(core::ImageEdit::kMaxSide) / std::max(size.width, size.height));
        const auto side = [shrink](std::uint32_t v) { return std::max(16U, 2U * static_cast<std::uint32_t>(std::lround(v * shrink / 2.0))); };
        core::Sequence seq;
        seq.id = freeSequenceId(projectController_.project(), "picture_");
        seq.name = asset.name;
        seq.frameRate = core::kRate30;
        seq.width = side(size.width);
        seq.height = side(size.height);
        seq.aspectLabel = core::CanvasPresetCatalog::inferAspectLabel(seq.width, seq.height);
        core::Track track;
        track.id = core::TrackId{"v1"};
        track.name = "Picture";
        core::Clip clip;
        clip.id = core::ClipId{seq.id.value() + "_clip"};
        clip.name = asset.name;
        clip.source = core::MediaClipSource{asset.id};
        clip.timelineStart = clip.sourceIn = core::RationalTime{0, core::kRate30};
        clip.duration = core::RationalTime{150, core::kRate30};
        *clipId = clip.id.value();
        track.clips.push_back(std::move(clip));
        seq.tracks.push_back(std::move(track));
        return std::make_unique<core::CreateSequenceCommand>(std::move(seq), true);
    };
    request.done = [this, clipId](const QString& error) {
        if (!error.isEmpty() || clipId->empty()) {
            setStatus(error.isEmpty() ? QStringLiteral("That file is not a picture") : error, true);
            return;
        }
        timelineController_.selectClip(QString::fromStdString(*clipId));
        setStatus({}, false);
    };
    mediaBinModel_.importFile(std::move(request));
}

void ImageStudioController::restoreMissingPictures() {
    if (shutDown_) return;
    std::vector<std::pair<core::MediaAsset, EditJob>> edited;
    std::unordered_set<std::string> inUse;
    const auto& assets = projectController_.project().assets;
    for (const auto& [id, asset] : assets) {
        if (!asset.imageEdit.has_value()) continue;
        inUse.insert(toQString(asset.filePath.filename()).toStdString());
        if (const auto source = assets.find(asset.imageEdit->sourceAssetId); source != assets.end()) {
            edited.emplace_back(asset, makeJob(source->second, *asset.imageEdit));
        }
    }
    workbench_->makeFinders = makeFinders_;
    runJob([this, edited = std::move(edited), inUse = std::move(inUse), bench = workbench_, epoch = projectEpoch_,
            folder = projectController_.appDataRoot() / "images"](std::stop_token stop) {
        std::error_code ec;
        int failed = 0;
        for (const auto& [asset, job] : edited) {
            if (stop.stop_requested()) return;
            if (fs::exists(asset.filePath, ec)) continue;
            postToUi([this] { setStatus(QStringLiteral("Making edited pictures again..."), false); });
            const auto made = job.run(*bench, modelManager_, stop, {});
            if (!made) {
                ++failed;
                continue;
            }
            postToUi([this, epoch, id = asset.id, file = made->picture.filePath, thumbnail = made->thumbnail] {
                if (epoch != projectEpoch_) return;
                mediaBinModel_.setThumbnail(id, thumbnail);
                (void)projectController_.updateAssetFile(id, file);
                playbackController_.requestFrameRefresh();
            });
        }
        // Pictures of other projects are made again when they are needed
        std::vector<std::pair<fs::file_time_type, fs::directory_entry>> files;
        std::uintmax_t total = 0;
        for (const auto& entry : fs::directory_iterator(folder, ec)) {
            if (entry.is_regular_file(ec) && entry.path().filename().string().starts_with("edit_")) {
                total += entry.file_size(ec);
                files.emplace_back(entry.last_write_time(ec), entry);
            }
        }
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [time, entry] : files) {
            if (total <= kMaxFolderBytes) break;
            if (inUse.contains(toQString(entry.path().filename()).toStdString())) continue;
            const std::uintmax_t size = entry.file_size(ec);
            if (fs::remove(entry.path(), ec)) total -= size;
            fs::remove(folder / "thumbnails" / entry.path().filename(), ec);
        }
        if (!edited.empty()) {
            postToUi([this, epoch, failed] {
                if (epoch != projectEpoch_) return;
                setStatus(failed > 0 ? QStringLiteral("%1 edited pictures could not be made again because the original is missing").arg(failed) : QString(), failed > 0);
            });
        }
    });
}

// ---- Brush ------------------------------------------------------------------------------------

void ImageStudioController::setBrushMode(int mode) {
    mode = std::clamp(mode, 0, 3);
    if (!target_.has_value()) mode = 0;
    if (brushMode_ == mode) return;
    brushMode_ = mode;
    stroke_.reset();
    if (mode > 0) playbackController_.pause();
    Q_EMIT brushChanged();
    Q_EMIT strokesChanged();
}

void ImageStudioController::setBrushSize(double size) {
    size = std::clamp(size, 0.004, 0.15);
    if (size != brushSize_) {
        brushSize_ = size;
        Q_EMIT brushChanged();
    }
}

QString ImageStudioController::brushHint() const {
    if (brushMode_ == 0) return {};
    // These two move the picture, so positions in the viewport are no longer those of the original
    if (recipe_.background.mode != core::ImageBackgroundMode::Keep && recipe_.background.subject == core::CutoutSubject::Face) {
        return QStringLiteral("Switch the cutout to the whole subject to paint");
    }
    if (recipe_.body.legs != 0.0f) return QStringLiteral("Set Legs to 0 to paint");
    return brushMode_ == 1   ? QStringLiteral("Paint over what should disappear")
           : brushMode_ == 2 ? QStringLiteral("Paint over what belongs to the subject")
                             : QStringLiteral("Paint over what belongs to the background");
}

ImageStudioController::Quad ImageStudioController::pictureQuad(double viewportW, double viewportH, double margin) const {
    Quad out;
    const core::Clip* clip = targetClip();
    const core::Sequence* seq = projectController_.activeSequence();
    if (!target_.has_value() || clip == nullptr || seq == nullptr || viewportW < 8.0 || viewportH < 8.0 || seq->width == 0 || seq->height == 0 ||
        target_->shown.width == 0 || target_->shown.height == 0) {
        return out;
    }
    const auto cw = static_cast<float>(seq->width);
    const auto ch = static_cast<float>(seq->height);
    const core::RectF canvas = core::ViewportGizmoMapper::computeLetterboxedCanvasRect(static_cast<float>(viewportW), static_cast<float>(viewportH),
                                                                                       cw / ch, static_cast<float>(margin));
    const core::RationalTime t = std::clamp(playbackController_.currentTime() - clip->timelineStart, core::RationalTime{0, clip->duration.rate()}, clip->duration);
    const core::GizmoTransformInput xf{clip->transform.evaluatePosition(t), clip->transform.evaluateScale(t), clip->transform.rotationDegrees.evaluate(t),
                                       clip->transform.anchor.evaluate(t)};
    const auto pw = static_cast<float>(target_->shown.width);
    const auto ph = static_cast<float>(target_->shown.height);
    const float fit = seq->defaultScalingMode == core::CanvasFitMode::Fill ? std::max(cw / pw, ch / ph) : std::min(cw / pw, ch / ph);
    const core::GizmoBoxGeometry box = core::ViewportGizmoMapper::computeGizmoGeometry(xf, core::Vec2{pw * fit / cw, ph * fit / ch}, canvas);
    const auto& c = box.cornersViewportPx;
    const bool fx = clip->transform.flipHorizontal;
    const bool fy = clip->transform.flipVertical;
    const core::Vec2 origin = c[fx ? (fy ? 2U : 1U) : (fy ? 3U : 0U)];
    const core::Vec2 right = c[fx ? (fy ? 3U : 0U) : (fy ? 2U : 1U)];
    const core::Vec2 down = c[fx ? (fy ? 1U : 2U) : (fy ? 0U : 3U)];
    out.origin = origin;
    out.u = core::Vec2{right.x - origin.x, right.y - origin.y};
    out.v = core::Vec2{down.x - origin.x, down.y - origin.y};
    out.valid = std::abs(out.u.x * out.v.y - out.u.y * out.v.x) > 1.0f;
    return out;
}

std::optional<core::Vec2> ImageStudioController::toPicture(const Quad& q, double x, double y) const {
    if (!q.valid) return std::nullopt;
    const float dx = static_cast<float>(x) - q.origin.x;
    const float dy = static_cast<float>(y) - q.origin.y;
    const float area = q.u.x * q.v.y - q.u.y * q.v.x;
    return core::Vec2{(dx * q.v.y - dy * q.v.x) / area, (q.u.x * dy - q.u.y * dx) / area};
}

QPointF ImageStudioController::toViewport(const Quad& q, core::Vec2 p) const {
    return QPointF(q.origin.x + p.x * q.u.x + p.y * q.v.x, q.origin.y + p.x * q.u.y + p.y * q.v.y);
}

double ImageStudioController::brushRadiusPx(double viewportW, double viewportH, double margin) const {
    const Quad q = pictureQuad(viewportW, viewportH, margin);
    return q.valid ? brushSize_ * std::max(std::hypot(q.u.x, q.u.y), std::hypot(q.v.x, q.v.y)) : 0.0;
}

bool ImageStudioController::strokeBegin(double x, double y, double viewportW, double viewportH, double margin) {
    const auto p = toPicture(pictureQuad(viewportW, viewportH, margin), x, y);
    const bool face = recipe_.background.mode != core::ImageBackgroundMode::Keep && recipe_.background.subject == core::CutoutSubject::Face;
    if (brushMode_ == 0 || !p.has_value() || face || recipe_.body.legs != 0.0f) return false;
    const std::vector<core::ImageStroke>& strokes = brushMode_ == 1   ? recipe_.removeStrokes
                                                    : brushMode_ == 2 ? recipe_.background.keepStrokes
                                                                      : recipe_.background.dropStrokes;
    if (strokes.size() >= core::ImageEdit::kMaxStrokes) {
        setStatus(QStringLiteral("No more brush strokes fit into this picture"), true);
        return false;
    }
    stroke_ = core::ImageStroke{{*p}, static_cast<float>(brushSize_)};
    Q_EMIT strokesChanged();
    return true;
}

void ImageStudioController::strokeMove(double x, double y, double viewportW, double viewportH, double margin) {
    if (!stroke_.has_value() || stroke_->points.size() >= core::ImageStroke::kMaxPoints) return;
    const auto p = toPicture(pictureQuad(viewportW, viewportH, margin), x, y);
    if (!p.has_value()) return;
    const core::Vec2 last = stroke_->points.back();
    if (std::hypot(p->x - last.x, p->y - last.y) < 0.15f * stroke_->radius) return;
    stroke_->points.push_back(*p);
    Q_EMIT strokesChanged();
}

void ImageStudioController::strokeEnd() {
    if (!stroke_.has_value()) return;
    const core::ImageStroke done = *std::exchange(stroke_, std::nullopt);
    const bool touches = std::any_of(done.points.begin(), done.points.end(), [&](const core::Vec2& p) {
        return p.x > -done.radius && p.y > -done.radius && p.x < 1.0f + done.radius && p.y < 1.0f + done.radius;
    });
    if (touches) {
        (void)changeRecipe(brushMode_ == 1 ? QStringLiteral("Remove Object") : QStringLiteral("Correct Cutout"), [&](core::ImageEdit& e) {
            (brushMode_ == 1 ? e.removeStrokes : brushMode_ == 2 ? e.background.keepStrokes : e.background.dropStrokes).push_back(done);
            if (brushMode_ > 1 && e.background.mode == core::ImageBackgroundMode::Keep) e.background.mode = core::ImageBackgroundMode::Transparent;
        });
    }
    Q_EMIT strokesChanged();
}

void ImageStudioController::strokeCancel() {
    stroke_.reset();
    Q_EMIT strokesChanged();
}

QVariantList ImageStudioController::viewportStrokes(double viewportW, double viewportH, double margin) const {
    QVariantList out;
    const Quad q = pictureQuad(viewportW, viewportH, margin);
    if (!q.valid || brushMode_ == 0) return out;
    const double side = std::max(std::hypot(q.u.x, q.u.y), std::hypot(q.v.x, q.v.y));
    const auto add = [&](const core::ImageStroke& s, int mode) {
        QVariantList points;
        for (const core::Vec2& p : s.points) {
            const QPointF v = toViewport(q, p);
            points << v.x() << v.y();
        }
        out.push_back(QVariantMap{{QStringLiteral("mode"), mode}, {QStringLiteral("radius"), s.radius * side}, {QStringLiteral("points"), points}});
    };
    if (brushMode_ == 1) {
        // Finished removals are gone from the picture; only the ones being worked on are drawn
        if (pending_) {
            const auto& assets = projectController_.project().assets;
            const auto shown = assets.find(target_->shownId);
            const std::size_t done = shown != assets.end() && shown->second.imageEdit.has_value() ? shown->second.imageEdit->removeStrokes.size() : 0;
            for (std::size_t i = done; i < recipe_.removeStrokes.size(); ++i) add(recipe_.removeStrokes[i], 1);
        }
    } else {
        for (const core::ImageStroke& s : recipe_.background.keepStrokes) add(s, 2);
        for (const core::ImageStroke& s : recipe_.background.dropStrokes) add(s, 3);
    }
    if (stroke_.has_value()) add(*stroke_, brushMode_);
    return out;
}

// ---- Designs ----------------------------------------------------------------------------------

const core::Sequence* ImageStudioController::design() const {
    const core::Sequence* seq = projectController_.activeSequence();
    return seq != nullptr && seq->design.has_value() ? seq : nullptr;
}

bool ImageStudioController::isDesign() const { return design() != nullptr; }

QString ImageStudioController::designTemplateId() const {
    const core::Sequence* seq = design();
    return seq != nullptr ? QString::fromStdString(seq->design->templateId) : QString();
}

QString ImageStudioController::designPaletteId() const {
    const core::Sequence* seq = design();
    if (seq == nullptr) return {};
    const core::DesignTemplate* t = core::DesignCatalog::find(seq->design->templateId);
    return QString::fromStdString(seq->design->paletteId.empty() && t != nullptr ? t->paletteId : seq->design->paletteId);
}

double ImageStudioController::designGap() const { return design() != nullptr ? static_cast<double>(design()->design->gap) : 0.0; }
double ImageStudioController::designCorner() const { return design() != nullptr ? static_cast<double>(design()->design->corner) : 0.0; }

QStringList ImageStudioController::designTexts() const {
    QStringList out;
    if (const core::Sequence* seq = design()) {
        for (const std::string& t : core::designTexts(*seq)) out << QString::fromStdString(t);
    }
    return out;
}

int ImageStudioController::designPhotoCount() const {
    return design() != nullptr ? static_cast<int>(core::designPhotos(*design()).size()) : 0;
}

int ImageStudioController::openPhotoCount() const {
    int n = 0;
    if (const core::Sequence* seq = design()) {
        for (const core::Track& t : seq->tracks) {
            n += static_cast<int>(std::count_if(t.clips.begin(), t.clips.end(), [](const core::Clip& c) { return core::isOpenDesignPhoto(c); }));
        }
    }
    return n;
}

QVariantList ImageStudioController::designKinds() const {
    QVariantList out;
    for (const auto kind : {core::DesignKind::Collage, core::DesignKind::Combine, core::DesignKind::Poster, core::DesignKind::Thumbnail,
                            core::DesignKind::Meme, core::DesignKind::Logo}) {
        out.push_back(QVariantMap{{QStringLiteral("value"), static_cast<int>(kind)},
                                  {QStringLiteral("label"), QString::fromStdString(core::DesignCatalog::kindName(kind))}});
    }
    return out;
}

QVariantList ImageStudioController::palettes() const {
    QVariantList out;
    for (const core::DesignPalette& p : core::DesignCatalog::palettes()) {
        out.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(p.id)},
                                  {QStringLiteral("name"), QString::fromStdString(p.name)},
                                  {QStringLiteral("background"), colorName(p.background)},
                                  {QStringLiteral("primary"), colorName(p.primary)},
                                  {QStringLiteral("accent"), colorName(p.accent)}});
    }
    return out;
}

QVariantList ImageStudioController::projectPictures() const {
    QVariantList out;
    const auto& assets = projectController_.project().assets;
    for (const core::AssetId& id : pictureIds_) {
        if (const auto it = assets.find(id); it != assets.end()) {
            out.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(id.value())},
                                      {QStringLiteral("name"), QString::fromStdString(it->second.name)},
                                      {QStringLiteral("url"), QUrl::fromLocalFile(toQString(it->second.filePath))}});
        }
    }
    return out;
}

QVariantList ImageStudioController::designTemplates(int kind) const {
    QVariantList out;
    for (const core::DesignTemplate& t : core::DesignCatalog::templates()) {
        if (static_cast<int>(t.kind) != kind) continue;
        const core::DesignPalette& palette = core::DesignCatalog::palette(t.paletteId);
        QVariantList elements;
        for (const core::DesignElement& e : t.elements) {
            elements.push_back(QVariantMap{{QStringLiteral("type"), static_cast<int>(e.type)},
                                           {QStringLiteral("shape"), static_cast<int>(e.shape)},
                                           {QStringLiteral("x"), e.box.x},
                                           {QStringLiteral("y"), e.box.y},
                                           {QStringLiteral("w"), e.box.width},
                                           {QStringLiteral("h"), e.box.height},
                                           {QStringLiteral("rotation"), e.rotation},
                                           {QStringLiteral("opacity"), e.opacity},
                                           {QStringLiteral("color"), colorName(palette.color(e.color))}});
        }
        out.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(t.id)},
                                  {QStringLiteral("name"), QString::fromStdString(t.name)},
                                  {QStringLiteral("width"), static_cast<int>(t.width)},
                                  {QStringLiteral("height"), static_cast<int>(t.height)},
                                  {QStringLiteral("photos"), t.photoCount()},
                                  {QStringLiteral("background"), colorName(palette.background)},
                                  {QStringLiteral("elements"), elements}});
    }
    return out;
}

bool ImageStudioController::createDesign(const QString& templateId) {
    core::DesignRequest request;
    request.settings.templateId = templateId.toStdString();
    auto built = core::buildDesign(projectController_.project(), request, freeSequenceId(projectController_.project(), "design_"), textMeasure());
    if (!built) {
        setStatus(QString::fromStdString(built.error().message), true);
        return false;
    }
    auto both = std::make_unique<core::MacroCommand>("New " + built->sequence.name);
    for (core::MediaAsset& a : built->placeholders) both->addCommand(std::make_unique<core::AddAssetCommand>(std::move(a)));
    both->addCommand(std::make_unique<core::CreateSequenceCommand>(std::move(built->sequence), true));
    if (!projectController_.executeCommand(std::move(both))) return false;
    setStatus({}, false);
    return true;
}

bool ImageStudioController::relayout(const std::function<void(core::DesignRequest&)>& change, const std::string& mergeKey, const std::string& description) {
    const core::Sequence* seq = design();
    if (seq == nullptr) return false;
    core::DesignRequest request;
    request.settings = *seq->design;
    request.photos = core::designPhotos(*seq);
    request.texts = core::designTexts(*seq);
    request.width = seq->width;
    request.height = seq->height;
    change(request);
    auto built = core::buildDesign(projectController_.project(), request, seq->id, textMeasure(), seq);
    if (!built) {
        setStatus(QString::fromStdString(built.error().message), true);
        return false;
    }
    return projectController_.executeCommand(
        std::make_unique<core::ReplaceSequenceCommand>(std::move(built->sequence), std::move(built->placeholders), mergeKey, description));
}

bool ImageStudioController::changeTemplate(const QString& templateId) {
    const core::DesignTemplate* next = core::DesignCatalog::find(templateId.toStdString());
    if (next == nullptr) return false;
    return relayout(
        [next](core::DesignRequest& r) {
            r.settings.templateId = next->id;
            r.width = r.height = 0;
        },
        {}, "Change Design");
}

bool ImageStudioController::setPalette(const QString& paletteId) {
    return relayout(
        [&](core::DesignRequest& r) {
            r.settings.paletteId = paletteId.toStdString();
            r.settings.background.reset();
        },
        {}, "Change Design Colors");
}

bool ImageStudioController::setGap(double gap) {
    return std::isfinite(gap) && relayout([gap](core::DesignRequest& r) { r.settings.gap = static_cast<float>(gap); },
                                          "design_gap_" + std::to_string(adjustSerial_), "Change Spacing");
}

bool ImageStudioController::setCorner(double corner) {
    return std::isfinite(corner) && relayout([corner](core::DesignRequest& r) { r.settings.corner = static_cast<float>(corner); },
                                             "design_corner_" + std::to_string(adjustSerial_), "Round Corners");
}

bool ImageStudioController::setDesignText(int index, const QString& text) {
    return relayout(
        [&](core::DesignRequest& r) {
            if (index >= 0 && static_cast<std::size_t>(index) < r.texts.size()) r.texts[static_cast<std::size_t>(index)] = text.toStdString();
        },
        "design_text_" + std::to_string(index), "Edit Design Text");
}

std::unique_ptr<core::ICommand> ImageStudioController::photoCommand(const core::MediaAsset& photo) const {
    const core::Sequence* seq = design();
    if (seq == nullptr || !photo.video.has_value()) return nullptr;
    const std::vector<core::AssetId> photos = core::designPhotos(*seq);
    const std::string selected = timelineController_.selectedClipId().toStdString();
    const core::Clip* cell = nullptr;
    const core::Clip* open = nullptr;
    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id.value() == selected && std::holds_alternative<core::MediaClipSource>(c.source)) cell = &c;
            if (open == nullptr && core::isOpenDesignPhoto(c)) open = &c;
        }
    }
    if (cell == nullptr || (open != nullptr && !core::isOpenDesignPhoto(*cell))) cell = open;
    if (cell == nullptr) return nullptr;

    core::Project scratch; // With the new photo, which is not in the project yet
    scratch.assets = projectController_.project().assets;
    scratch.assets.insert_or_assign(photo.id, photo);
    const std::string& kind = seq->design->templateId;
    if (kind == "combine_side" || kind == "combine_stack") {
        // The canvas follows the shapes of both pictures
        core::DesignRequest request;
        request.settings = *seq->design;
        request.photos = photos;
        for (std::size_t i = 0; i < request.photos.size(); ++i) {
            if (cell->id.value() == seq->id.value() + "_photo_" + std::to_string(i + 1)) request.photos[i] = photo.id;
        }
        request.texts = core::designTexts(*seq);
        auto built = core::buildDesign(scratch, request, seq->id, textMeasure(), seq);
        if (!built) return nullptr;
        return std::make_unique<core::ReplaceSequenceCommand>(std::move(built->sequence), std::move(built->placeholders), std::string{}, "Add Photo");
    }
    core::Sequence next = *seq;
    if (!core::replaceDesignPhoto(scratch, next, cell->id, photo.id)) return nullptr;
    return std::make_unique<core::ReplaceSequenceCommand>(std::move(next), std::vector<core::MediaAsset>{}, std::string{}, "Add Photo");
}

void ImageStudioController::addPhotos(const QList<QUrl>& files) {
    // Photos that the project already has are used again
    QStringList known;
    const auto& assets = projectController_.project().assets;
    for (const QUrl& file : files) {
        const fs::path path = toPath(file);
        const auto it = std::find_if(assets.begin(), assets.end(), [&path](const auto& a) { return isPicture(a.second) && a.second.filePath == path; });
        if (it != assets.end()) known << QString::fromStdString(it->first.value());
    }
    if (known.size() == files.size()) { // Otherwise importing all of them keeps their order
        for (const QString& id : known) (void)placePhoto(id);
        return;
    }
    for (const QUrl& file : files) {
        MediaBinModel::ImportRequest request;
        request.path = toPath(file);
        request.place = [this](const core::MediaAsset& photo) { return photoCommand(photo); };
        request.done = [this](const QString& error) {
            if (!error.isEmpty()) setStatus(error, true);
        };
        mediaBinModel_.importFile(std::move(request));
    }
}

bool ImageStudioController::placePhoto(const QString& assetId) {
    const auto& assets = projectController_.project().assets;
    const auto it = assets.find(core::AssetId{assetId.toStdString()});
    if (it == assets.end()) return false;
    auto command = photoCommand(it->second);
    if (command == nullptr) {
        setStatus(QStringLiteral("Select a photo in the design to replace it"), false);
        return false;
    }
    return projectController_.executeCommand(std::move(command));
}

bool ImageStudioController::exportDesign(const QUrl& file, bool transparent, double scale) {
    const auto snapshot = projectController_.snapshotPublisher().acquire();
    if (!snapshot || shutDown_ || !std::isfinite(scale)) return false;
    if (pending_) {
        setStatus(QStringLiteral("The picture is still being worked on"), true);
        return false;
    }
    export_engine::CoverExportOptions options;
    options.outputPath = toPath(file);
    if (!options.outputPath.has_extension()) options.outputPath += ".png";
    options.transparentBackground = transparent;
    options.jpegQuality = 95;
    options.timestampOverride = playbackController_.currentTime();
    const double most = static_cast<double>(core::ImageEdit::kMaxSide) / std::max(snapshot->width(), snapshot->height());
    const double factor = std::clamp(scale, 0.1, std::max(0.1, most));
    const auto side = [factor](std::uint32_t v) { return std::max(2U, 2U * static_cast<std::uint32_t>(std::lround(v * factor / 2.0))); };
    options.targetWidth = side(snapshot->width());
    options.targetHeight = side(snapshot->height());
    playbackController_.pause();
    setStatus(QStringLiteral("Saving the picture..."), false);
    runJob([this, snapshot, options, mattes = backgroundRemovalController_.matteCache()](std::stop_token) mutable {
        options.matteCache = mattes.get();
        const auto done = export_engine::CoverFrameExporter::exportCoverImage(*snapshot, options);
        postToUi([this, done] {
            if (!done) {
                setStatus(QString::fromStdString(done.error().message), true);
                return;
            }
            setStatus(QStringLiteral("Saved %1 (%2 x %3)").arg(toQString(done->outputPath.filename())).arg(done->width).arg(done->height), false);
            Q_EMIT pictureSaved(toQString(done->outputPath));
        });
    });
    return true;
}

// ---- Generation -------------------------------------------------------------------------------

QVariantList ImageStudioController::generatorModels() const {
    QVariantList out;
    for (const ai::GeneratorModel& m : generators_) {
        out.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(m.id)}, {QStringLiteral("problem"), QString::fromStdString(m.problem)}});
    }
    return out;
}

void ImageStudioController::setGeneratorModelId(const QString& id) {
    if (generatorModelId_ != id) {
        generatorModelId_ = id;
        Q_EMIT modelsChanged();
    }
}

bool ImageStudioController::canGenerate() const {
    return std::any_of(generators_.begin(), generators_.end(),
                       [this](const ai::GeneratorModel& m) { return m.problem.empty() && m.id == generatorModelId_.toStdString(); });
}

void ImageStudioController::refreshModels() {
    if (shutDown_) return;
    worker_.start([this, root = projectController_.appDataRoot()] {
        postToUi([this, pictures = ai::findImageModels(ai::imageModelsDirectory(root)), generators = ai::findGeneratorModels(ai::generatorModelsDirectory(root))] {
            imageModels_ = pictures;
            generators_ = generators;
            if (!canGenerate()) {
                const auto good = std::find_if(generators_.begin(), generators_.end(), [](const ai::GeneratorModel& m) { return m.problem.empty(); });
                generatorModelId_ = good != generators_.end() ? QString::fromStdString(good->id) : QString();
            }
            Q_EMIT modelsChanged();
        });
    });
}

void ImageStudioController::openModelsFolder(bool generators) {
    const fs::path root = projectController_.appDataRoot();
    const fs::path folder = generators ? ai::generatorModelsDirectory(root) : ai::imageModelsDirectory(root);
    worker_.start([this, folder] {
        std::error_code ec;
        fs::create_directories(folder, ec);
        postToUi([folder] { QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(folder))); });
    });
}

bool ImageStudioController::generate(const QString& prompt, const QString& avoid, int shape, int seed) {
    const auto model = std::find_if(generators_.begin(), generators_.end(), [this](const ai::GeneratorModel& m) { return m.id == generatorModelId_.toStdString(); });
    if (shutDown_ || busy() || model == generators_.end() || !model->problem.empty() || prompt.trimmed().isEmpty()) return false;
    ai::GenerateRequest request;
    request.prompt = prompt.trimmed().toStdString();
    request.avoid = avoid.trimmed().toStdString();
    request.width = shape == 1 ? 768 : 512;
    request.height = shape == 2 ? 768 : 512;
    request.seed = seed >= 0 ? static_cast<std::uint64_t>(seed) : QRandomGenerator::global()->bounded(1'000'000);
    const std::string stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz")).toStdString();
    setStatus(QStringLiteral("Making the picture... This can take minutes without a strong graphics card."), false);
    runJob([this, request, model = *model, epoch = projectEpoch_, file = projectController_.appDataRoot() / "images" / ("generated_" + stamp + ".png")](std::stop_token stop) {
        const auto made = ai::generatePicture(model, request, modelManager_, [this](double v) { reportProgress(v); }, stop);
        const auto saved = made ? export_engine::writeStillImage(*made, file) : core::Result<void>(core::Err(made.error().code, made.error().message));
        postToUi([this, saved, request, id = model.id, epoch, file, stop] {
            if (stop.stop_requested() || epoch != projectEpoch_) return;
            if (!saved) {
                setStatus(QString::fromStdString(saved.error().message), true);
                return;
            }
            MediaBinModel::ImportRequest import;
            import.path = file;
            import.name = QString::fromStdString(request.prompt).simplified().left(40).toStdString();
            import.licenseNote = "Made with AI (" + id + ")";
            const auto asset = std::make_shared<QString>();
            const bool intoDesign = openPhotoCount() > 0;
            import.place = [this, asset, intoDesign](const core::MediaAsset& a) -> std::unique_ptr<core::ICommand> {
                *asset = QString::fromStdString(a.id.value());
                return intoDesign ? photoCommand(a) : nullptr;
            };
            import.done = [this, asset, intoDesign, seed = request.seed](const QString& error) {
                if (error.isEmpty() && !intoDesign) {
                    (void)timelineController_.addAssetToTimeline(*asset, QString(), playbackController_.currentTime().toSecondsDouble());
                }
                setStatus(error.isEmpty() ? QStringLiteral("The picture is ready. Number %1 makes it again.").arg(seed) : error, !error.isEmpty());
            };
            mediaBinModel_.importFile(std::move(import));
        });
    });
    return true;
}

} // namespace cutpro::app
