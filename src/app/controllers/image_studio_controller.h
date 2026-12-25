#pragma once

#include "controllers/background_removal_controller.h"
#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/ai/imaging/finders.h>
#include <cutpro/ai/imaging/image_generator.h>
#include <cutpro/ai/imaging/image_pipeline.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/core/model/design_catalog.h>
#include <cutpro/core/model/image_edit.h>

#include <QObject>
#include <QPointF>
#include <QString>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <vector>

namespace cutpro::app {

// Photo editing, designs, picture export and picture generation.
//
// An edit is a recipe on the original picture. A worker writes its result into `<appData>/images`,
// and the clip then shows that file. The recipe is stored with the project, so every amount stays
// adjustable and a missing file is made again.
class ImageStudioController : public QObject {
    Q_OBJECT

    // The selected picture
    Q_PROPERTY(bool hasPicture READ hasPicture NOTIFY recipeChanged)
    Q_PROPERTY(QString pictureName READ pictureName NOTIFY recipeChanged)
    Q_PROPERTY(QString sizeText READ sizeText NOTIFY recipeChanged)
    Q_PROPERTY(bool isEdited READ isEdited NOTIFY recipeChanged)
    // Amounts by name, see `setAmount`, and `removeText`, `removeStrokeCount`, `upscale`,
    // `resizeWidth`, `resizeHeight`, `backgroundMode`, `backgroundSubject`, `backgroundColor`,
    // `backgroundColor2`, `backgroundPicture`, `keepStrokeCount`, `dropStrokeCount`
    Q_PROPERTY(QVariantMap recipe READ recipe NOTIFY recipeChanged)

    // 0 = off, 1 = remove, 2 = keep in the cutout, 3 = drop from the cutout
    Q_PROPERTY(int brushMode READ brushMode WRITE setBrushMode NOTIFY brushChanged)
    Q_PROPERTY(double brushSize READ brushSize WRITE setBrushSize NOTIFY brushChanged)
    Q_PROPERTY(QString brushHint READ brushHint NOTIFY brushChanged)

    // The open design, if the active sequence is one
    Q_PROPERTY(bool isDesign READ isDesign NOTIFY designChanged)
    Q_PROPERTY(QString designTemplateId READ designTemplateId NOTIFY designChanged)
    Q_PROPERTY(QString designPaletteId READ designPaletteId NOTIFY designChanged)
    Q_PROPERTY(double designGap READ designGap NOTIFY designChanged)
    Q_PROPERTY(double designCorner READ designCorner NOTIFY designChanged)
    Q_PROPERTY(QStringList designTexts READ designTexts NOTIFY designChanged)
    Q_PROPERTY(int designPhotoCount READ designPhotoCount NOTIFY designChanged)
    Q_PROPERTY(int openPhotoCount READ openPhotoCount NOTIFY designChanged)
    Q_PROPERTY(QVariantList designKinds READ designKinds CONSTANT)
    Q_PROPERTY(QVariantList palettes READ palettes CONSTANT)
    // `{id, name, url}`
    Q_PROPERTY(QVariantList projectPictures READ projectPictures NOTIFY picturesChanged)

    // `{id, problem}`
    Q_PROPERTY(QVariantList generatorModels READ generatorModels NOTIFY modelsChanged)
    Q_PROPERTY(QString generatorModelId READ generatorModelId WRITE setGeneratorModelId NOTIFY modelsChanged)
    Q_PROPERTY(bool canGenerate READ canGenerate NOTIFY modelsChanged)
    Q_PROPERTY(bool hasRemovalModel READ hasRemovalModel NOTIFY modelsChanged)
    Q_PROPERTY(bool hasEnlargeModel READ hasEnlargeModel NOTIFY modelsChanged)

    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(double progress READ progress NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    ImageStudioController(ProjectController& projectController,
                          MediaBinModel& mediaBinModel,
                          PlaybackController& playbackController,
                          TimelineController& timelineController,
                          BackgroundRemovalController& backgroundRemovalController,
                          QObject* parent = nullptr);
    ~ImageStudioController() override;

    [[nodiscard]] bool hasPicture() const noexcept { return target_.has_value(); }
    [[nodiscard]] QString pictureName() const;
    [[nodiscard]] QString sizeText() const;
    [[nodiscard]] bool isEdited() const { return target_.has_value() && !recipe_.changesNothing(); }
    [[nodiscard]] QVariantMap recipe() const;

    [[nodiscard]] int brushMode() const noexcept { return brushMode_; }
    void setBrushMode(int mode);
    [[nodiscard]] double brushSize() const noexcept { return brushSize_; }
    void setBrushSize(double size);
    [[nodiscard]] QString brushHint() const;

    [[nodiscard]] bool isDesign() const;
    [[nodiscard]] QString designTemplateId() const;
    [[nodiscard]] QString designPaletteId() const;
    [[nodiscard]] double designGap() const;
    [[nodiscard]] double designCorner() const;
    [[nodiscard]] QStringList designTexts() const;
    [[nodiscard]] int designPhotoCount() const;
    [[nodiscard]] int openPhotoCount() const;
    [[nodiscard]] QVariantList designKinds() const;
    [[nodiscard]] QVariantList palettes() const;
    [[nodiscard]] QVariantList projectPictures() const;

    [[nodiscard]] QVariantList generatorModels() const;
    [[nodiscard]] QString generatorModelId() const { return generatorModelId_; }
    void setGeneratorModelId(const QString& id);
    [[nodiscard]] bool canGenerate() const;
    [[nodiscard]] bool hasRemovalModel() const { return !imageModels_.removal.empty(); }
    [[nodiscard]] bool hasEnlargeModel() const { return !imageModels_.enlarge.empty(); }

    [[nodiscard]] bool busy() const noexcept { return jobs_ > 0 || applyTimer_.isActive(); }
    [[nodiscard]] double progress() const noexcept { return progress_; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    // ---- Photo ----
    // Opens a picture on a canvas of its own size
    Q_INVOKABLE void openPicture(const QUrl& file);
    // A slider is about to move: what follows is a new undo step
    Q_INVOKABLE void beginAdjust() { ++adjustSerial_; }
    // autoTone, denoise, detail, lowLight, smooth, evenTone, brighten, whitenTeeth, brightenEyes,
    // enlargeEyes, slimFace, slim, waist, legs, shoulders, backgroundBlur, backgroundFeather
    Q_INVOKABLE bool setAmount(const QString& name, double value);
    Q_INVOKABLE bool enhanceAutomatically();
    Q_INVOKABLE bool setRemoveText(bool on);
    Q_INVOKABLE bool setUpscale(int factor);
    // 0 for a side: follows the other one. Both 0: the size of the original
    Q_INVOKABLE bool setPictureSize(int width, int height);
    Q_INVOKABLE bool setBackgroundMode(int mode);
    Q_INVOKABLE bool setBackgroundSubject(int subject);
    Q_INVOKABLE bool setBackgroundColor(int which, const QString& color);
    Q_INVOKABLE bool setBackgroundPicture(const QUrl& file);
    Q_INVOKABLE bool clearStrokes(int mode);
    Q_INVOKABLE bool resetPicture();
    Q_INVOKABLE void savePicture(const QUrl& file);

    // ---- Brush in the viewport; positions are viewport pixels ----
    Q_INVOKABLE bool strokeBegin(double x, double y, double viewportW, double viewportH, double margin);
    Q_INVOKABLE void strokeMove(double x, double y, double viewportW, double viewportH, double margin);
    Q_INVOKABLE void strokeEnd();
    Q_INVOKABLE void strokeCancel();
    Q_INVOKABLE [[nodiscard]] double brushRadiusPx(double viewportW, double viewportH, double margin) const;
    // `{mode, radius, points: [x, y, x, y, ...]}` for the strokes of the active brush
    Q_INVOKABLE [[nodiscard]] QVariantList viewportStrokes(double viewportW, double viewportH, double margin) const;

    // ---- Designs ----
    // `{id, name, kind, width, height, photos, elements: [{type, shape, x, y, w, h, rotation, opacity, color}]}`
    Q_INVOKABLE [[nodiscard]] QVariantList designTemplates(int kind) const;
    Q_INVOKABLE bool createDesign(const QString& templateId);
    Q_INVOKABLE bool changeTemplate(const QString& templateId); // Keeps photos and texts
    Q_INVOKABLE bool setPalette(const QString& paletteId);
    Q_INVOKABLE bool setGap(double gap);
    Q_INVOKABLE bool setCorner(double corner);
    Q_INVOKABLE bool setDesignText(int index, const QString& text);
    // Into the selected photo's place, or the next open one
    Q_INVOKABLE void addPhotos(const QList<QUrl>& files);
    Q_INVOKABLE bool placePhoto(const QString& assetId);
    // Renders the current frame. `scale` multiplies the canvas size.
    Q_INVOKABLE bool exportDesign(const QUrl& file, bool transparent, double scale);

    // ---- Generation ----
    Q_INVOKABLE void refreshModels();
    Q_INVOKABLE void openModelsFolder(bool generators);
    // `shape`: 0 = square, 1 = landscape, 2 = portrait. A negative seed picks one.
    Q_INVOKABLE bool generate(const QString& prompt, const QString& avoid, int shape, int seed);

    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clearStatus() { setStatus({}, false); }

    using FinderFactory = std::function<std::pair<std::unique_ptr<ai::IFaceFinder>, std::unique_ptr<ai::ITextFinder>>()>;
    void setFindersForTesting(FinderFactory factory);
    // Edited pictures whose file is gone, when their original is there
    void restoreMissingPictures();
    void shutdown();

Q_SIGNALS:
    void recipeChanged();
    void brushChanged();
    void strokesChanged();
    void designChanged();
    void picturesChanged();
    void modelsChanged();
    void statusChanged();
    void pictureSaved(const QString& path);

private:
    struct Target {
        core::SequenceId sequenceId;
        core::ClipId clipId;
        core::AssetId shownId;  // What the clip shows now
        core::AssetId sourceId; // The original picture
        core::ImageSize shown;
        core::ImageSize source;

        [[nodiscard]] friend bool operator==(const Target&, const Target&) = default;
    };
    struct Workbench; // Lives on the worker
    struct EditJob;

    struct Quad { // The picture in the viewport
        core::Vec2 origin;
        core::Vec2 u;
        core::Vec2 v;
        bool valid = false;
    };

    void refresh();
    void setStatus(const QString& text, bool isError);
    void reportProgress(double value);
    bool changeRecipe(const QString& what, const std::function<void(core::ImageEdit&)>& change, bool mergeable = false);
    void apply();
    void finishEdit(const core::MediaAsset& picture, const QString& thumbnail, const QString& note);
    [[nodiscard]] EditJob makeJob(const core::MediaAsset& source, const core::ImageEdit& recipe) const;
    void runJob(std::function<void(std::stop_token)> work);
    void postToUi(std::function<void()> action);
    void endJob();

    [[nodiscard]] Quad pictureQuad(double viewportW, double viewportH, double margin) const;
    [[nodiscard]] std::optional<core::Vec2> toPicture(const Quad& quad, double x, double y) const;
    [[nodiscard]] QPointF toViewport(const Quad& quad, core::Vec2 p) const;
    [[nodiscard]] const core::Clip* targetClip() const;

    [[nodiscard]] const core::Sequence* design() const;
    bool relayout(const std::function<void(core::DesignRequest&)>& change, const std::string& mergeKey, const std::string& description);
    [[nodiscard]] std::unique_ptr<core::ICommand> photoCommand(const core::MediaAsset& photo) const;

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    PlaybackController& playbackController_;
    TimelineController& timelineController_;
    BackgroundRemovalController& backgroundRemovalController_;

    std::optional<Target> target_;
    core::ImageEdit recipe_;
    bool pending_ = false; // `recipe_` is ahead of the project
    QString pendingWhat_;
    std::string pendingMergeKey_;
    std::uint64_t adjustSerial_ = 0;

    int brushMode_ = 0;
    double brushSize_ = 0.03;
    std::optional<core::ImageStroke> stroke_;

    ai::ImageModels imageModels_;
    std::vector<ai::GeneratorModel> generators_;
    QString generatorModelId_;
    std::vector<core::AssetId> pictureIds_;

    int jobs_ = 0;
    double progress_ = 0.0;
    QString statusText_;
    bool statusIsError_ = false;
    std::uint64_t projectEpoch_ = 0;
    std::uint64_t editRequest_ = 0;
    bool shutDown_ = false;

    QTimer applyTimer_;
    QTimer idleTimer_;
    std::stop_source editStop_;
    std::stop_source jobStop_;
    FinderFactory makeFinders_;
    std::shared_ptr<Workbench> workbench_;
    ai::EphemeralModelManager modelManager_;
    QThreadPool worker_;
};

} // namespace cutpro::app
