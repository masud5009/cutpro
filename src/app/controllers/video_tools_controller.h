#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/ai/analysis/smart_video_analyzer.h>
#include <cutpro/ai/imaging/finders.h>
#include <cutpro/ai/tracking/motion_tracker.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/timeline/follow_ops.h>
#include <cutpro/media/proxy/media_source_resolver.h>

#include <QObject>
#include <QRectF>
#include <QString>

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

    // ---- The box over the preview that marks an object ----
    // 0 = off, 1 = something to follow, 2 = something for the camera
    Q_PROPERTY(int marking READ marking NOTIFY markingChanged)
    Q_PROPERTY(QRectF markBox READ markBox WRITE setMarkBox NOTIFY markingChanged) // On the canvas, [0 .. 1]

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

    // `job`: "" when idle, else "follow", "camera", "flicker" or "face"
    Q_PROPERTY(QString job READ job NOTIFY statusChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(double progress READ progress NOTIFY statusChanged)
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

    [[nodiscard]] QString job() const { return job_; }
    [[nodiscard]] bool busy() const { return !job_.isEmpty(); }
    [[nodiscard]] double progress() const noexcept { return progress_; }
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

    // A slider is about to move: what follows is a new undo step
    Q_INVOKABLE void beginAdjust() { ++adjustSerial_; }
    Q_INVOKABLE void cancel();

    using FaceFinderFactory = std::function<std::unique_ptr<ai::IFaceFinder>()>;
    void setFaceFinderForTesting(FaceFinderFactory factory) { makeFaceFinder_ = std::move(factory); }
    void shutdown();

Q_SIGNALS:
    void stateChanged();
    void markingChanged();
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
    core::FollowOptions followOptions_;
    std::optional<LastFollow> lastFollow_;
    std::optional<FoundFaces> faces_;
    int cameraTarget_ = 0;
    core::ClipId shownClipId_;
    std::uint64_t adjustSerial_ = 0;

    QString job_;
    QString jobText_;
    double progress_ = 0.0;
    QString statusText_;
    QString statusFor_;
    bool statusIsError_ = false;
    bool discardResult_ = false;
    bool shutDown_ = false;

    FaceFinderFactory makeFaceFinder_;
    ai::SmartVideoAnalyzer analyzer_;
    ai::MotionTrackWorker tracker_{1};
    std::jthread worker_;
};

} // namespace cutpro::app
