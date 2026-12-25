#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/ai/analysis/face_tracker.h>
#include <cutpro/ai/analysis/smart_video_analyzer.h>
#include <cutpro/ai/imaging/finders.h>
#include <cutpro/ai/imaging/image_pipeline.h>
#include <cutpro/ai/removal/object_removal_cache.h>
#include <cutpro/ai/removal/video_object_remover.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/ai/tracking/motion_tracker.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/timeline/follow_ops.h>
#include <cutpro/media/proxy/media_source_resolver.h>

#include <QObject>
#include <QRectF>
#include <QString>
#include <QThreadPool>
#include <QVariantList>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::app {

// Text and stickers that follow an object, auto reframe and the face camera, and the removal of
// flicker and noise. One background worker does the measuring; its results become normal, undoable
// project edits.
class VideoToolsController : public QObject {
    Q_OBJECT

    // ---- The box or brush over the preview that marks an object ----
    // 0 = off, 1 = something to follow, 2 = something for the camera, 3 = unwanted object to remove
    Q_PROPERTY(int marking READ marking NOTIFY markingChanged)
    Q_PROPERTY(QRectF markBox READ markBox WRITE setMarkBox NOTIFY markingChanged) // On the canvas, [0 .. 1]
    // 0 = Box, 1 = Brush
    Q_PROPERTY(int objectMarkTool READ objectMarkTool WRITE setObjectMarkTool NOTIFY markingChanged)
    Q_PROPERTY(double objectBrushSize READ objectBrushSize WRITE setObjectBrushSize NOTIFY markingChanged)

    // ---- Following, for the selected text, sticker or overlay ----
    Q_PROPERTY(bool showFollow READ showFollow NOTIFY stateChanged)
    Q_PROPERTY(bool canFollow READ canFollow NOTIFY stateChanged)
    Q_PROPERTY(QString followHint READ followHint NOTIFY stateChanged)
    Q_PROPERTY(bool following READ following NOTIFY stateChanged)
    Q_PROPERTY(bool followSize READ followSize WRITE setFollowSize NOTIFY stateChanged)
    Q_PROPERTY(bool followRotation READ followRotation WRITE setFollowRotation NOTIFY stateChanged)
    Q_PROPERTY(bool followCentered READ followCentered WRITE setFollowCentered NOTIFY stateChanged)
    Q_PROPERTY(double followSmoothness READ followSmoothness WRITE setFollowSmoothness NOTIFY stateChanged)

    // ---- Auto reframe and face camera, for the selected video ----
    Q_PROPERTY(bool isVideo READ isVideo NOTIFY stateChanged)
    Q_PROPERTY(bool canEditVideo READ canEditVideo NOTIFY stateChanged)
    Q_PROPERTY(bool hasCamera READ hasCamera NOTIFY stateChanged)
    Q_PROPERTY(bool cameraOn READ cameraOn WRITE setCameraOn NOTIFY stateChanged)
    // 0 = automatic, 1 = face, 2 = marked object
    Q_PROPERTY(int cameraTarget READ cameraTarget WRITE setCameraTarget NOTIFY stateChanged)
    Q_PROPERTY(double cameraSmoothness READ cameraSmoothness WRITE setCameraSmoothness NOTIFY stateChanged)
    Q_PROPERTY(double cameraZoom READ cameraZoom WRITE setCameraZoom NOTIFY stateChanged)
    Q_PROPERTY(bool cameraKeepSize READ cameraKeepSize WRITE setCameraKeepSize NOTIFY stateChanged)
    Q_PROPERTY(bool canKeepSize READ canKeepSize NOTIFY stateChanged)
    Q_PROPERTY(int videoClipCount READ videoClipCount NOTIFY stateChanged)

    // ---- Flicker and noise, for the selected video ----
    Q_PROPERTY(bool deflicker READ deflicker WRITE setDeflicker NOTIFY stateChanged)
    Q_PROPERTY(double deflickerStrength READ deflickerStrength WRITE setDeflickerStrength NOTIFY stateChanged)
    Q_PROPERTY(double noiseReduction READ noiseReduction WRITE setNoiseReduction NOTIFY stateChanged)

    // ---- Remove unwanted object, for the selected video ----
    Q_PROPERTY(bool hasObjectMarks READ hasObjectMarks NOTIFY stateChanged)
    Q_PROPERTY(int objectMarkCount READ objectMarkCount NOTIFY stateChanged)
    Q_PROPERTY(bool atObjectMarkKeyframe READ atObjectMarkKeyframe NOTIFY stateChanged)
    Q_PROPERTY(bool hasPrevObjectMark READ hasPrevObjectMark NOTIFY stateChanged)
    Q_PROPERTY(bool hasNextObjectMark READ hasNextObjectMark NOTIFY stateChanged)
    Q_PROPERTY(bool objectTracked READ objectTracked NOTIFY stateChanged)
    Q_PROPERTY(bool objectRemovalOn READ objectRemovalOn WRITE setObjectRemovalOn NOTIFY stateChanged)
    Q_PROPERTY(double objectEdgeBlend READ objectEdgeBlend WRITE setObjectEdgeBlend NOTIFY stateChanged)
    Q_PROPERTY(bool lamaAvailable READ lamaAvailable NOTIFY stateChanged)
    Q_PROPERTY(bool useLamaModel READ useLamaModel WRITE setUseLamaModel NOTIFY stateChanged)
    Q_PROPERTY(bool hasObjectCache READ hasObjectCache NOTIFY stateChanged)
    Q_PROPERTY(bool hasPreviewObjectCache READ hasPreviewObjectCache NOTIFY stateChanged)
    Q_PROPERTY(bool hasPartialObjectCache READ hasPartialObjectCache NOTIFY stateChanged)
    Q_PROPERTY(bool objectCacheMissing READ objectCacheMissing NOTIFY stateChanged)

    // ---- Face retouch, body retouch & makeup, for the selected video ----
    Q_PROPERTY(bool beautyEnabled READ beautyEnabled WRITE setBeautyEnabled NOTIFY stateChanged)
    Q_PROPERTY(bool beautyHasTracks READ beautyHasTracks NOTIFY stateChanged)
    Q_PROPERTY(bool beautyIsIdentity READ beautyIsIdentity NOTIFY stateChanged)
    Q_PROPERTY(QVariantList beautyFaceOptions READ beautyFaceOptions NOTIFY stateChanged)
    Q_PROPERTY(int beautyTargetFaceId READ beautyTargetFaceId WRITE setBeautyTargetFaceId NOTIFY stateChanged)
    Q_PROPERTY(bool beautyBodyAvailable READ beautyBodyAvailable NOTIFY stateChanged)
    Q_PROPERTY(QString beautyBodyUnavailableReason READ beautyBodyUnavailableReason NOTIFY stateChanged)

    Q_PROPERTY(double faceSmooth READ faceSmooth WRITE setFaceSmooth NOTIFY stateChanged)
    Q_PROPERTY(double faceEvenTone READ faceEvenTone WRITE setFaceEvenTone NOTIFY stateChanged)
    Q_PROPERTY(double faceBrighten READ faceBrighten WRITE setFaceBrighten NOTIFY stateChanged)
    Q_PROPERTY(double faceDarkCircles READ faceDarkCircles WRITE setFaceDarkCircles NOTIFY stateChanged)
    Q_PROPERTY(double faceBrightenEyes READ faceBrightenEyes WRITE setFaceBrightenEyes NOTIFY stateChanged)
    Q_PROPERTY(double faceWhitenTeeth READ faceWhitenTeeth WRITE setFaceWhitenTeeth NOTIFY stateChanged)
    Q_PROPERTY(double faceSlimFace READ faceSlimFace WRITE setFaceSlimFace NOTIFY stateChanged)
    Q_PROPERTY(double faceEnlargeEyes READ faceEnlargeEyes WRITE setFaceEnlargeEyes NOTIFY stateChanged)
    Q_PROPERTY(double faceNoseSize READ faceNoseSize WRITE setFaceNoseSize NOTIFY stateChanged)

    Q_PROPERTY(QVariantList makeupPresets READ makeupPresets CONSTANT)
    Q_PROPERTY(QString makeupPresetId READ makeupPresetId NOTIFY stateChanged)
    Q_PROPERTY(QString lipstickColor READ lipstickColor WRITE setLipstickColor NOTIFY stateChanged)
    Q_PROPERTY(double lipstickStrength READ lipstickStrength WRITE setLipstickStrength NOTIFY stateChanged)
    Q_PROPERTY(QString blushColor READ blushColor WRITE setBlushColor NOTIFY stateChanged)
    Q_PROPERTY(double blushStrength READ blushStrength WRITE setBlushStrength NOTIFY stateChanged)
    Q_PROPERTY(QString eyeShadowColor READ eyeShadowColor WRITE setEyeShadowColor NOTIFY stateChanged)
    Q_PROPERTY(double eyeShadowStrength READ eyeShadowStrength WRITE setEyeShadowStrength NOTIFY stateChanged)
    Q_PROPERTY(QString eyebrowColor READ eyebrowColor WRITE setEyebrowColor NOTIFY stateChanged)
    Q_PROPERTY(double eyebrowStrength READ eyebrowStrength WRITE setEyebrowStrength NOTIFY stateChanged)

    Q_PROPERTY(double bodySlim READ bodySlim WRITE setBodySlim NOTIFY stateChanged)
    Q_PROPERTY(double bodyWaist READ bodyWaist WRITE setBodyWaist NOTIFY stateChanged)
    Q_PROPERTY(double bodyLegs READ bodyLegs WRITE setBodyLegs NOTIFY stateChanged)
    Q_PROPERTY(double bodyShoulders READ bodyShoulders WRITE setBodyShoulders NOTIFY stateChanged)

    // ---- GPU Relighting (movable key light with optional keyframes & cutout matte) ----
    Q_PROPERTY(bool relightEnabled READ relightEnabled WRITE setRelightEnabled NOTIFY stateChanged)
    Q_PROPERTY(bool relightIsIdentity READ relightIsIdentity NOTIFY stateChanged)
    Q_PROPERTY(bool relightHasMatte READ relightHasMatte NOTIFY stateChanged)
    Q_PROPERTY(double relightStrength READ relightStrength WRITE setRelightStrength NOTIFY stateChanged)
    Q_PROPERTY(bool relightHasStrengthKeyframes READ relightHasStrengthKeyframes NOTIFY stateChanged)
    Q_PROPERTY(bool relightAtStrengthKeyframe READ relightAtStrengthKeyframe NOTIFY stateChanged)
    Q_PROPERTY(double relightPosX READ relightPosX WRITE setRelightPosX NOTIFY stateChanged)
    Q_PROPERTY(double relightPosY READ relightPosY WRITE setRelightPosY NOTIFY stateChanged)
    Q_PROPERTY(bool relightHasPositionKeyframes READ relightHasPositionKeyframes NOTIFY stateChanged)
    Q_PROPERTY(bool relightAtPositionKeyframe READ relightAtPositionKeyframe NOTIFY stateChanged)
    Q_PROPERTY(QString relightColor READ relightColor WRITE setRelightColor NOTIFY stateChanged)
    Q_PROPERTY(double relightSize READ relightSize WRITE setRelightSize NOTIFY stateChanged)
    Q_PROPERTY(double relightSoftness READ relightSoftness WRITE setRelightSoftness NOTIFY stateChanged)
    Q_PROPERTY(double relightAmbient READ relightAmbient WRITE setRelightAmbient NOTIFY stateChanged)
    Q_PROPERTY(double relightSubjectBoost READ relightSubjectBoost WRITE setRelightSubjectBoost NOTIFY stateChanged)

    // `job`: "" when idle, else "follow", "camera", "flicker", "face", "beauty", "remove-track", "remove-preview" or "remove"
    Q_PROPERTY(QString job READ job NOTIFY statusChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(double progress READ progress NOTIFY statusChanged)
    Q_PROPERTY(QString remainingTimeText READ remainingTimeText NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(QString statusFor READ statusFor NOTIFY statusChanged) // The job the text is about
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    VideoToolsController(ProjectController& projectController,
                         MediaBinModel& mediaBinModel,
                         PlaybackController& playbackController,
                         TimelineController& timelineController,
                         QObject* parent = nullptr);
    ~VideoToolsController() override;

    [[nodiscard]] int marking() const noexcept { return marking_; }
    [[nodiscard]] QRectF markBox() const { return markBox_; }
    void setMarkBox(const QRectF& box);
    [[nodiscard]] int objectMarkTool() const noexcept { return objectMarkTool_; }
    void setObjectMarkTool(int tool);
    [[nodiscard]] double objectBrushSize() const noexcept { return objectBrushSize_; }
    void setObjectBrushSize(double size);

    [[nodiscard]] bool showFollow() const;
    [[nodiscard]] bool canFollow() const;
    [[nodiscard]] QString followHint() const;
    [[nodiscard]] bool following() const;
    [[nodiscard]] bool followSize() const noexcept { return followOptions_.size; }
    void setFollowSize(bool on);
    [[nodiscard]] bool followRotation() const noexcept { return followOptions_.rotation; }
    void setFollowRotation(bool on);
    [[nodiscard]] bool followCentered() const noexcept { return followOptions_.centerOnObject; }
    void setFollowCentered(bool on);
    [[nodiscard]] double followSmoothness() const noexcept { return followOptions_.smoothness; }
    void setFollowSmoothness(double value);

    [[nodiscard]] bool isVideo() const { return selectedVideo().clip != nullptr; }
    [[nodiscard]] bool canEditVideo() const;
    [[nodiscard]] bool hasCamera() const;
    [[nodiscard]] bool cameraOn() const;
    void setCameraOn(bool on);
    [[nodiscard]] int cameraTarget() const noexcept { return cameraTarget_; }
    void setCameraTarget(int target);
    [[nodiscard]] double cameraSmoothness() const;
    void setCameraSmoothness(double value);
    [[nodiscard]] double cameraZoom() const;
    void setCameraZoom(double value);
    [[nodiscard]] bool cameraKeepSize() const;
    void setCameraKeepSize(bool on);
    [[nodiscard]] bool canKeepSize() const;
    [[nodiscard]] int videoClipCount() const;

    [[nodiscard]] bool deflicker() const;
    void setDeflicker(bool on); // Measures the clip first when that has not been done
    [[nodiscard]] double deflickerStrength() const;
    void setDeflickerStrength(double value);
    [[nodiscard]] double noiseReduction() const;
    void setNoiseReduction(double value);

    [[nodiscard]] std::shared_ptr<ai::ObjectRemovalCache> objectRemovalCache() const noexcept {
        return objectRemovalCache_;
    }
    [[nodiscard]] bool hasObjectMarks() const;
    [[nodiscard]] int objectMarkCount() const;
    [[nodiscard]] bool atObjectMarkKeyframe() const;
    [[nodiscard]] bool hasPrevObjectMark() const;
    [[nodiscard]] bool hasNextObjectMark() const;
    [[nodiscard]] bool objectTracked() const;
    [[nodiscard]] bool objectRemovalOn() const;
    void setObjectRemovalOn(bool on);
    [[nodiscard]] double objectEdgeBlend() const;
    void setObjectEdgeBlend(double value);
    [[nodiscard]] bool lamaAvailable() const noexcept { return lamaAvailable_; }
    [[nodiscard]] bool useLamaModel() const;
    void setUseLamaModel(bool on);
    [[nodiscard]] bool hasObjectCache() const;
    [[nodiscard]] bool hasPreviewObjectCache() const;
    [[nodiscard]] bool hasPartialObjectCache() const;
    [[nodiscard]] bool objectCacheMissing() const;

    // Face retouch, body retouch & makeup getters/setters
    [[nodiscard]] bool beautyEnabled() const;
    void setBeautyEnabled(bool on);
    [[nodiscard]] bool beautyHasTracks() const;
    [[nodiscard]] bool beautyIsIdentity() const;
    [[nodiscard]] QVariantList beautyFaceOptions() const;
    [[nodiscard]] int beautyTargetFaceId() const;
    void setBeautyTargetFaceId(int faceId);
    [[nodiscard]] bool beautyBodyAvailable() const;
    [[nodiscard]] QString beautyBodyUnavailableReason() const;

    [[nodiscard]] double faceSmooth() const;
    void setFaceSmooth(double value);
    [[nodiscard]] double faceEvenTone() const;
    void setFaceEvenTone(double value);
    [[nodiscard]] double faceBrighten() const;
    void setFaceBrighten(double value);
    [[nodiscard]] double faceDarkCircles() const;
    void setFaceDarkCircles(double value);
    [[nodiscard]] double faceBrightenEyes() const;
    void setFaceBrightenEyes(double value);
    [[nodiscard]] double faceWhitenTeeth() const;
    void setFaceWhitenTeeth(double value);
    [[nodiscard]] double faceSlimFace() const;
    void setFaceSlimFace(double value);
    [[nodiscard]] double faceEnlargeEyes() const;
    void setFaceEnlargeEyes(double value);
    [[nodiscard]] double faceNoseSize() const;
    void setFaceNoseSize(double value);

    [[nodiscard]] QVariantList makeupPresets() const;
    [[nodiscard]] QString makeupPresetId() const;
    [[nodiscard]] QString lipstickColor() const;
    void setLipstickColor(const QString& hex);
    [[nodiscard]] double lipstickStrength() const;
    void setLipstickStrength(double value);
    [[nodiscard]] QString blushColor() const;
    void setBlushColor(const QString& hex);
    [[nodiscard]] double blushStrength() const;
    void setBlushStrength(double value);
    [[nodiscard]] QString eyeShadowColor() const;
    void setEyeShadowColor(const QString& hex);
    [[nodiscard]] double eyeShadowStrength() const;
    void setEyeShadowStrength(double value);
    [[nodiscard]] QString eyebrowColor() const;
    void setEyebrowColor(const QString& hex);
    [[nodiscard]] double eyebrowStrength() const;
    void setEyebrowStrength(double value);

    [[nodiscard]] double bodySlim() const;
    void setBodySlim(double value);
    [[nodiscard]] double bodyWaist() const;
    void setBodyWaist(double value);
    [[nodiscard]] double bodyLegs() const;
    void setBodyLegs(double value);
    [[nodiscard]] double bodyShoulders() const;
    void setBodyShoulders(double value);

    // GPU Relighting getters/setters
    [[nodiscard]] bool relightEnabled() const;
    void setRelightEnabled(bool on);
    [[nodiscard]] bool relightIsIdentity() const;
    [[nodiscard]] bool relightHasMatte() const;
    [[nodiscard]] double relightStrength() const;
    void setRelightStrength(double value);
    [[nodiscard]] bool relightHasStrengthKeyframes() const;
    [[nodiscard]] bool relightAtStrengthKeyframe() const;
    [[nodiscard]] double relightPosX() const;
    void setRelightPosX(double value);
    [[nodiscard]] double relightPosY() const;
    void setRelightPosY(double value);
    [[nodiscard]] bool relightHasPositionKeyframes() const;
    [[nodiscard]] bool relightAtPositionKeyframe() const;
    [[nodiscard]] QString relightColor() const;
    void setRelightColor(const QString& hex);
    [[nodiscard]] double relightSize() const;
    void setRelightSize(double value);
    [[nodiscard]] double relightSoftness() const;
    void setRelightSoftness(double value);
    [[nodiscard]] double relightAmbient() const;
    void setRelightAmbient(double value);
    [[nodiscard]] double relightSubjectBoost() const;
    void setRelightSubjectBoost(double value);

    [[nodiscard]] QString job() const { return job_; }
    [[nodiscard]] bool busy() const { return !job_.isEmpty(); }
    [[nodiscard]] double progress() const noexcept { return progress_; }
    [[nodiscard]] QString remainingTimeText() const { return remainingTimeText_; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] QString statusFor() const { return statusFor_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    // Shows the box; `startMarked` then tracks what is in it
    Q_INVOKABLE bool markForFollow();
    Q_INVOKABLE bool markForCamera();
    Q_INVOKABLE void cancelMarking();
    Q_INVOKABLE bool startMarked();
    // Puts the box on a face in this frame, on the next one each time it is called
    Q_INVOKABLE bool findFace();

    Q_INVOKABLE bool stopFollowing();
    // Points the camera of the selected clip. An object is marked first.
    Q_INVOKABLE bool startCamera();
    // Every video clip of the sequence, as one undo step
    Q_INVOKABLE bool startCameraOnAll();
    Q_INVOKABLE bool removeCamera();

    // Remove unwanted object workflow (Box or Brush mark, frame correction, preview, resumable full run)
    Q_INVOKABLE bool startMarkingObject(int tool = -1);
    Q_INVOKABLE bool commitObjectBoxMark();
    Q_INVOKABLE bool setObjectBoxAtPlayhead(const QRectF& canvasBox);
    Q_INVOKABLE double objectBrushRadiusPx(double canvasW, double canvasH) const;
    Q_INVOKABLE bool objectStrokeBegin(double normCanvasX, double normCanvasY);
    Q_INVOKABLE void objectStrokeMove(double normCanvasX, double normCanvasY);
    Q_INVOKABLE bool objectStrokeEnd();
    Q_INVOKABLE void objectStrokeCancel();
    Q_INVOKABLE QVariantList canvasObjectStrokes(double canvasW, double canvasH) const;
    Q_INVOKABLE void seekPrevObjectMark();
    Q_INVOKABLE void seekNextObjectMark();
    Q_INVOKABLE bool removeObjectMarkAtPlayhead();
    Q_INVOKABLE bool followObjectMarks();
    Q_INVOKABLE bool previewObjectRemoval(double windowSeconds = 1.5);
    Q_INVOKABLE bool startObjectRemoval();
    Q_INVOKABLE bool clearObjectRemoval();

    // Face retouch, body retouch & makeup actions
    Q_INVOKABLE bool analyzeFacesForBeauty();
    Q_INVOKABLE bool applyMakeupPreset(const QString& presetId);
    Q_INVOKABLE bool resetBeauty();
    Q_INVOKABLE bool clearBeautyTracks();

    // GPU Relighting actions
    Q_INVOKABLE void setRelightPosition(double x, double y);
    Q_INVOKABLE bool toggleRelightStrengthKeyframe();
    Q_INVOKABLE bool toggleRelightPositionKeyframe();
    Q_INVOKABLE bool resetRelight();

    // A slider is about to move: what follows is a new undo step
    Q_INVOKABLE void beginAdjust() { ++adjustSerial_; }
    Q_INVOKABLE void cancel();

    using FaceFinderFactory = std::function<std::unique_ptr<ai::IFaceFinder>()>;
    void setFaceFinderForTesting(FaceFinderFactory factory) { makeFaceFinder_ = std::move(factory); }
    void setObjectPieceFramesForTesting(std::size_t pieceFrames) noexcept {
        objectPieceFrames_ = pieceFrames > 0 ? pieceFrames : 8U;
    }
    void waitForCacheChecksForTesting();
    void shutdown();

Q_SIGNALS:
    void stateChanged();
    void markingChanged();
    void objectStrokesChanged();
    void statusChanged();

private:
    struct At {
        const core::Sequence* sequence = nullptr;
        const core::Track* track = nullptr;
        const core::Clip* clip = nullptr;
        const core::MediaAsset* asset = nullptr; // Only for clips that show media
    };
    // What a job needs to know about a clip, copied for the worker
    struct Shot {
        core::SequenceId sequenceId;
        core::Clip clip;
        core::VideoStreamInfo video;
        core::Rational frameRate{30, 1};
        core::Vec2 canvas{1920.0f, 1080.0f};
        core::CanvasFitMode fitMode = core::CanvasFitMode::Fit;
        std::filesystem::path file;     // Perhaps a proxy
        std::filesystem::path original; // What the results belong to
    };
    // The last object that was followed, so that options can change without tracking again
    struct LastFollow {
        core::SequenceId sequenceId;
        core::Clip before;
        core::Clip after;
        core::ClipId videoClipId;
        std::vector<core::TrackedPoint> points;
        core::RationalTime referenceTime{0, core::kRate30};
        core::Vec2 canvas;
    };
    struct FoundFaces {
        core::ClipId clipId;
        core::RationalTime time{0, core::kRate30};
        std::vector<QRectF> boxes; // On the canvas
        std::size_t next = 0;
    };

    [[nodiscard]] At find(const core::SequenceId& sequenceId, const core::ClipId& clipId) const;
    [[nodiscard]] At selected() const;
    [[nodiscard]] At selectedVideo() const;
    [[nodiscard]] At videoUnder(const At& overlay) const; // The topmost video behind the clip, now
    [[nodiscard]] At markedVideo() const;
    [[nodiscard]] bool isVideoClip(const At& at) const;
    [[nodiscard]] std::optional<Shot> shotOf(const At& video) const;
    [[nodiscard]] std::optional<core::RationalTime> playheadIn(const core::Clip& clip) const;

    bool changeCamera(const char* what, const char* mergeKey, const std::function<void(core::ReframeSettings&)>& change);
    bool changeCleanup(const char* what, const char* mergeKey, const std::function<void(core::VideoCleanupSettings&)>& change);
    bool changeObjectRemoval(const char* what,
                             const char* mergeKey,
                             const std::function<void(core::ObjectRemovalSettings&)>& change);
    bool changeBeauty(const char* what,
                      const char* mergeKey,
                      const std::function<void(core::VideoBeautySettings&)>& change);
    bool changeRelight(const char* what,
                       const char* mergeKey,
                       const std::function<void(core::VideoRelightSettings&, const core::RationalTime&)>& change);
    void syncObjectMarkOverlay();
    void scheduleObjectCacheCheck();
    bool runObjectRemovalInternal(bool previewOnly, double previewWindowSec);
    void reportRemovalProgress(const ai::ObjectRemovalProgress& prog);
    bool applyFollow(LastFollow follow);
    void reapplyFollow();
    void setMarking(int mode);
    void refresh();

    bool startFollowJob();
    bool startObjectCameraJob();
    bool startCameraJob(std::vector<Shot> shots);
    void storeCameras(const std::vector<Shot>& shots, const std::vector<std::optional<core::ReframeSettings>>& found);
    bool startFlickerJob();

    // `work` runs on the worker and returns what the UI thread then has to do
    using Finish = std::function<void()>;
    bool runJob(const QString& name, const QString& text, std::function<Finish(std::stop_token)> work);
    void report(double progress, bool paused);
    void setStatus(const QString& what, const QString& text, bool isError);

    ProjectController& projectController_;
    PlaybackController& playbackController_;
    TimelineController& timelineController_;
    media::MediaSourceResolver sourceResolver_;

    int marking_ = 0;
    QRectF markBox_{0.38, 0.32, 0.24, 0.36};
    int objectMarkTool_ = 0; // 0 = Box, 1 = Brush
    double objectBrushSize_ = 0.035;
    std::optional<core::ImageStroke> liveObjectStroke_;
    bool syncingObjectMarkBox_ = false;
    std::size_t objectPieceFrames_ = 8;

    struct CachedObjectStatus {
        core::ClipId clipId;
        bool fullReady = false;
        bool partialReady = false;
        bool previewReady = false;
    } cachedObjectStatus_;
    std::uint64_t cacheCheckGeneration_ = 0;
    bool lamaAvailable_ = false;
    std::filesystem::path installedLamaPath_;
    QThreadPool cacheProbePool_;

    core::FollowOptions followOptions_;
    std::optional<LastFollow> lastFollow_;
    std::optional<FoundFaces> faces_;
    int cameraTarget_ = 0;
    core::ClipId shownClipId_;
    std::uint64_t adjustSerial_ = 0;

    QString job_;
    QString jobText_;
    double progress_ = 0.0;
    QString remainingTimeText_;
    QString statusText_;
    QString statusFor_;
    bool statusIsError_ = false;
    bool discardResult_ = false;
    bool shutDown_ = false;

    FaceFinderFactory makeFaceFinder_;
    ai::EphemeralModelManager modelManager_;
    std::shared_ptr<ai::ObjectRemovalCache> objectRemovalCache_;
    ai::VideoObjectRemover objectRemover_;
    ai::VideoFaceAnalyzer faceAnalyzer_;
    ai::SmartVideoAnalyzer analyzer_;
    ai::MotionTrackWorker tracker_{1};
    std::jthread worker_;
};

} // namespace cutpro::app
