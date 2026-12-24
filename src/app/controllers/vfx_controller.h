#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/ai/analysis/scene_detector.h>
#include <cutpro/ai/analysis/video_stabilizer.h>
#include <cutpro/core/math/vec.h>
#include <cutpro/media/proxy/media_source_resolver.h>

#include <QObject>
#include <QString>

#include <cstdint>
#include <memory>
#include <optional>

namespace cutpro::render {
class RhiContext;
class TexturePool;
class Compositor;
} // namespace cutpro::render

namespace cutpro::app {

// Coordinates interactive Viewport Chroma Key Eyedropper sampling, off-UI-thread
// `SceneDetector` auto-cut splitting (`AutoSplitScenesCommand`), and off-UI-thread
// `VideoStabilizer` 4-DOF camera shake tracking & live Gaussian trajectory smoothing
// (`SetClipStabilizationCommand`).
class VfxController : public QObject {
    Q_OBJECT

    // Interactive Viewport Chroma Key Eyedropper
    Q_PROPERTY(bool eyedropperActive READ eyedropperActive WRITE setEyedropperActive NOTIFY eyedropperChanged)
    Q_PROPERTY(QString eyedropperHoverHex READ eyedropperHoverHex NOTIFY eyedropperChanged)

    // Off-Thread Scene Detection & Auto-Split (`SceneDetector` + `AutoSplitScenesCommand`)
    Q_PROPERTY(bool canDetectScenes READ canDetectScenes NOTIFY vfxStateChanged)
    Q_PROPERTY(bool isDetectingScenes READ isDetectingScenes NOTIFY vfxStateChanged)
    Q_PROPERTY(double sceneDetectProgress READ sceneDetectProgress NOTIFY vfxStateChanged)
    Q_PROPERTY(double sceneThreshold READ sceneThreshold WRITE setSceneThreshold NOTIFY vfxStateChanged)
    Q_PROPERTY(int lastDetectedCutCount READ lastDetectedCutCount NOTIFY vfxStateChanged)

    // Off-Thread Video Stabilization (`VideoStabilizer` + `SetClipStabilizationCommand`)
    Q_PROPERTY(bool canStabilizeClip READ canStabilizeClip NOTIFY vfxStateChanged)
    Q_PROPERTY(bool isStabilizing READ isStabilizing NOTIFY vfxStateChanged)
    Q_PROPERTY(double stabilizeProgress READ stabilizeProgress NOTIFY vfxStateChanged)
    Q_PROPERTY(bool clipStabilized READ clipStabilized WRITE setClipStabilized NOTIFY vfxStateChanged)
    Q_PROPERTY(bool clipHasStabilizationData READ clipHasStabilizationData NOTIFY vfxStateChanged)
    Q_PROPERTY(double stabilizationSmoothness READ stabilizationSmoothness WRITE setStabilizationSmoothness NOTIFY vfxStateChanged)
    Q_PROPERTY(double stabilizationMaxCrop READ stabilizationMaxCrop WRITE setStabilizationMaxCrop NOTIFY vfxStateChanged)
    Q_PROPERTY(bool stabilizationEdgeMirror READ stabilizationEdgeMirror WRITE setStabilizationEdgeMirror NOTIFY vfxStateChanged)

    // Stackable Procedural GPU Video FX Catalog & Clip Stack (`cutpro.video_fx`)
    Q_PROPERTY(QVariantList videoFxCategories READ videoFxCategories CONSTANT)
    Q_PROPERTY(QString videoFxCategoryFilter READ videoFxCategoryFilter WRITE setVideoFxCategoryFilter NOTIFY videoFxCatalogFilterChanged)
    Q_PROPERTY(QString videoFxSearchQuery READ videoFxSearchQuery WRITE setVideoFxSearchQuery NOTIFY videoFxCatalogFilterChanged)
    Q_PROPERTY(QVariantList filteredVideoFx READ filteredVideoFx NOTIFY videoFxCatalogFilterChanged)
    Q_PROPERTY(bool hasSelectedVisualClip READ hasSelectedVisualClip NOTIFY vfxStateChanged)
    Q_PROPERTY(bool canApplyVideoFx READ canApplyVideoFx NOTIFY vfxStateChanged)
    Q_PROPERTY(QVariantList activeClipVideoFxStack READ activeClipVideoFxStack NOTIFY vfxStateChanged)
    Q_PROPERTY(int activeClipVideoFxCount READ activeClipVideoFxCount NOTIFY vfxStateChanged)

    Q_PROPERTY(bool isPausedForPlayback READ isPausedForPlayback NOTIFY vfxStateChanged)
    Q_PROPERTY(QString vfxStatusText READ vfxStatusText NOTIFY vfxStateChanged)

public:
    VfxController(ProjectController& projectController,
                  MediaBinModel& mediaBinModel,
                  PlaybackController& playbackController,
                  TimelineController& timelineController,
                  QObject* parent = nullptr);
    ~VfxController() override;

    void shutdown();

    // ---- Chroma Key Eyedropper ----
    [[nodiscard]] bool eyedropperActive() const noexcept { return eyedropperActive_; }
    void setEyedropperActive(bool active);
    [[nodiscard]] QString eyedropperHoverHex() const { return eyedropperHoverHex_; }

    Q_INVOKABLE QString sampleViewportHexAt(double vx,
                                            double vy,
                                            double viewportW,
                                            double viewportH,
                                            double marginPx = 12.0);
    Q_INVOKABLE QString sampleViewportHexAtNormalizedUv(double u01, double v01);

    Q_INVOKABLE bool pickChromaKeyFromViewport(double vx,
                                               double vy,
                                               double viewportW,
                                               double viewportH,
                                               double marginPx = 12.0);
    Q_INVOKABLE bool pickChromaKeyAtNormalizedUv(double u01, double v01);

    // ---- Scene Detection ----
    [[nodiscard]] bool canDetectScenes() const;
    [[nodiscard]] bool isDetectingScenes() const noexcept { return isDetectingScenes_; }
    [[nodiscard]] double sceneDetectProgress() const noexcept { return sceneDetectProgress_; }
    [[nodiscard]] double sceneThreshold() const noexcept { return sceneThreshold_; }
    void setSceneThreshold(double threshold);
    [[nodiscard]] int lastDetectedCutCount() const noexcept { return lastDetectedCutCount_; }

    Q_INVOKABLE bool detectAndSplitScenesOnSelectedClip();
    Q_INVOKABLE bool insertAndDetectScenesForAsset(const QString& assetId);
    Q_INVOKABLE void cancelSceneDetection();

    // ---- Video Stabilization ----
    [[nodiscard]] bool canStabilizeClip() const;
    [[nodiscard]] bool isStabilizing() const noexcept { return isStabilizing_; }
    [[nodiscard]] double stabilizeProgress() const noexcept { return stabilizeProgress_; }
    [[nodiscard]] bool clipStabilized() const;
    void setClipStabilized(bool enabled);
    [[nodiscard]] bool clipHasStabilizationData() const;
    [[nodiscard]] double stabilizationSmoothness() const;
    void setStabilizationSmoothness(double smoothness01);
    [[nodiscard]] double stabilizationMaxCrop() const;
    void setStabilizationMaxCrop(double maxCrop);
    [[nodiscard]] bool stabilizationEdgeMirror() const;
    void setStabilizationEdgeMirror(bool mirror);

    Q_INVOKABLE bool analyzeAndStabilizeSelectedClip();
    Q_INVOKABLE void cancelStabilization();
    Q_INVOKABLE bool clearStabilizationOnSelectedClip();
    Q_INVOKABLE void beginStabilizationDrag();
    Q_INVOKABLE void endStabilizationDrag();

    // ---- Procedural GPU Video FX Catalog & Stack (`cutpro.video_fx`) ----
    [[nodiscard]] QVariantList videoFxCategories() const;
    [[nodiscard]] QString videoFxCategoryFilter() const { return videoFxCategoryFilter_; }
    void setVideoFxCategoryFilter(const QString& category);
    [[nodiscard]] QString videoFxSearchQuery() const { return videoFxSearchQuery_; }
    void setVideoFxSearchQuery(const QString& query);
    [[nodiscard]] QVariantList filteredVideoFx() const;
    Q_INVOKABLE QVariantList queryVideoFx(const QString& category, const QString& query) const;

    [[nodiscard]] bool hasSelectedVisualClip() const;
    [[nodiscard]] bool canApplyVideoFx() const;
    [[nodiscard]] QVariantList activeClipVideoFxStack() const;
    [[nodiscard]] int activeClipVideoFxCount() const;

    Q_INVOKABLE QString addVideoFx(const QString& fxId);
    Q_INVOKABLE bool removeVideoFx(const QString& instanceId);
    Q_INVOKABLE bool setVideoFxEnabled(const QString& instanceId, bool enabled);
    Q_INVOKABLE bool setVideoFxIntensity(const QString& instanceId, double intensity01);
    Q_INVOKABLE bool setVideoFxSpeed(const QString& instanceId, double speed);
    Q_INVOKABLE bool setVideoFxParamA(const QString& instanceId, double paramA01);
    Q_INVOKABLE bool setVideoFxParamB(const QString& instanceId, double paramB01);
    Q_INVOKABLE bool resetVideoFx(const QString& instanceId);
    Q_INVOKABLE bool moveVideoFx(const QString& instanceId, int targetIndex);
    Q_INVOKABLE bool moveVideoFxUp(const QString& instanceId);
    Q_INVOKABLE bool moveVideoFxDown(const QString& instanceId);
    Q_INVOKABLE void beginVideoFxDrag();
    Q_INVOKABLE void endVideoFxDrag();

    [[nodiscard]] bool isPausedForPlayback() const noexcept { return isPausedForPlayback_; }
    [[nodiscard]] QString vfxStatusText() const { return vfxStatusText_; }

Q_SIGNALS:
    void eyedropperChanged();
    void vfxStateChanged();
    void videoFxCatalogFilterChanged();

private:
    struct SelectedMediaClipContext {
        const core::Sequence* sequence = nullptr;
        const core::Track* track = nullptr;
        const core::Clip* clip = nullptr;
        const core::MediaAsset* asset = nullptr;
    };

    [[nodiscard]] SelectedMediaClipContext findSelectedMediaClip() const;
    [[nodiscard]] SelectedMediaClipContext findSelectedVisualClip() const;
    [[nodiscard]] SelectedMediaClipContext findPlayheadVisualClipFallback() const;
    bool commitVideoFxFieldMutation(
        const QString& instanceId,
        const std::string& fieldTag,
        const std::string& desc,
        bool coalescedDrag,
        const std::function<void(core::VideoFxInstanceSettings&, const core::VideoFxSpec*)>&
            mutator);
    [[nodiscard]] std::optional<core::ColorRGBA> samplePreKeyCanvasColorUv(double u01,
                                                                           double v01);
    bool ensureEyedropperRhi();
    bool commitStabilizationMutation(
        const std::string& mergeKey,
        const std::string& desc,
        const std::function<void(core::StabilizationSettings&)>& mutator);

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    PlaybackController& playbackController_;
    TimelineController& timelineController_;

    media::MediaSourceResolver sourceResolver_;
    media::DecoderPool eyedropperDecoderPool_{2};
    media::FrameCache eyedropperFrameCache_{16ULL * 1024ULL * 1024ULL};
    ai::SceneDetector sceneDetector_{2};
    ai::VideoStabilizer videoStabilizer_{2};

    std::unique_ptr<render::RhiContext> eyedropperRhi_;
    std::unique_ptr<render::TexturePool> eyedropperTexPool_;
    std::unique_ptr<render::Compositor> eyedropperCompositor_;

    bool eyedropperActive_ = false;
    QString eyedropperHoverHex_{QStringLiteral("#00D91A")};

    bool isDetectingScenes_ = false;
    double sceneDetectProgress_ = 0.0;
    double sceneThreshold_ = 0.30;
    int lastDetectedCutCount_ = 0;

    bool isStabilizing_ = false;
    double stabilizeProgress_ = 0.0;
    std::uint64_t stabDragEpoch_ = 1;

    QString videoFxCategoryFilter_{QStringLiteral("All")};
    QString videoFxSearchQuery_;
    std::uint64_t videoFxDragEpoch_ = 1;

    bool isPausedForPlayback_ = false;
    QString vfxStatusText_;
    bool shutDown_ = false;
};

} // namespace cutpro::app
