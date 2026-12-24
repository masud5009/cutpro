#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/ai/tracking/motion_tracker.h>
#include <cutpro/core/model/mask.h>
#include <cutpro/core/model/mask_ops.h>

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>

namespace cutpro::app {

// Coordinates Bezier/Shape Mask authoring, interactive Viewport Pen Tool & handle overlays
// (mapped via `ViewportGizmoMapper`), and off-UI-thread `PlanarPointMotionTracker` sessions.
class MaskController : public QObject {
    Q_OBJECT

    Q_PROPERTY(quint64 stateRevision READ stateRevision NOTIFY masksChanged)
    Q_PROPERTY(bool canMaskSelectedClip READ canMaskSelectedClip NOTIFY masksChanged)
    Q_PROPERTY(bool canTrackSelectedClip READ canTrackSelectedClip NOTIFY masksChanged)
    Q_PROPERTY(QVariantList masks READ masks NOTIFY masksChanged)
    Q_PROPERTY(int maskCount READ maskCount NOTIFY masksChanged)
    Q_PROPERTY(int selectedMaskIndex READ selectedMaskIndex WRITE selectMask NOTIFY masksChanged)
    Q_PROPERTY(bool hasSelectedMask READ hasSelectedMask NOTIFY masksChanged)

    // Selected Mask properties
    Q_PROPERTY(QString maskName READ maskName WRITE setMaskName NOTIFY masksChanged)
    Q_PROPERTY(bool maskEnabled READ maskEnabled WRITE setMaskEnabled NOTIFY masksChanged)
    Q_PROPERTY(bool maskInverted READ maskInverted WRITE setMaskInverted NOTIFY masksChanged)
    Q_PROPERTY(int maskShapeType READ maskShapeType NOTIFY masksChanged)
    Q_PROPERTY(int maskCombineMode READ maskCombineMode WRITE setMaskCombineMode NOTIFY masksChanged)
    Q_PROPERTY(double maskFeather READ maskFeather WRITE setMaskFeather NOTIFY masksChanged)
    Q_PROPERTY(double maskExpansion READ maskExpansion WRITE setMaskExpansion NOTIFY masksChanged)
    Q_PROPERTY(double maskOpacity READ maskOpacity WRITE setMaskOpacity NOTIFY masksChanged)
    Q_PROPERTY(bool maskClosed READ maskClosed WRITE setMaskClosed NOTIFY masksChanged)
    Q_PROPERTY(int selectedVertexIndex READ selectedVertexIndex WRITE setSelectedVertexIndex NOTIFY masksChanged)

    // Viewport Overlay Mode (`0=TransformGizmo`, `1=MaskEdit`, `2=PenBezierDraw`, `3=TrackerRoi`)
    Q_PROPERTY(int overlayMode READ overlayMode WRITE setOverlayMode NOTIFY overlayModeChanged)
    Q_PROPERTY(bool isPenToolActive READ isPenToolActive NOTIFY overlayModeChanged)

    // Motion Tracker properties
    Q_PROPERTY(int trackerTargetMode READ trackerTargetMode WRITE setTrackerTargetMode NOTIFY trackerStateChanged)
    Q_PROPERTY(QVariantList attachableClips READ attachableClips NOTIFY masksChanged)
    Q_PROPERTY(QString attachedClipId READ attachedClipId WRITE setAttachedClipId NOTIFY trackerStateChanged)
    Q_PROPERTY(int trackerMotionMode READ trackerMotionMode WRITE setTrackerMotionMode NOTIFY trackerStateChanged)
    Q_PROPERTY(bool isTracking READ isTracking NOTIFY trackerStateChanged)
    Q_PROPERTY(bool isPausedForPlayback READ isPausedForPlayback NOTIFY trackerStateChanged)
    Q_PROPERTY(double trackingProgress READ trackingProgress NOTIFY trackerStateChanged)
    Q_PROPERTY(double lastConfidence READ lastConfidence NOTIFY trackerStateChanged)
    Q_PROPERTY(QString trackerStatusText READ trackerStatusText NOTIFY trackerStateChanged)

public:
    enum OverlayMode {
        TransformGizmoMode = 0,
        MaskEditMode = 1,
        PenBezierDrawMode = 2,
        TrackerRoiMode = 3,
    };
    Q_ENUM(OverlayMode)

    MaskController(ProjectController& projectController,
                   MediaBinModel& mediaBinModel,
                   PlaybackController& playbackController,
                   TimelineController& timelineController,
                   QObject* parent = nullptr);
    ~MaskController() override;

    void shutdown();

    [[nodiscard]] quint64 stateRevision() const noexcept { return stateRevision_; }
    [[nodiscard]] bool canMaskSelectedClip() const;
    [[nodiscard]] bool canTrackSelectedClip() const;
    [[nodiscard]] QVariantList masks() const;
    [[nodiscard]] int maskCount() const;
    [[nodiscard]] int selectedMaskIndex() const;
    void selectMask(int index);
    [[nodiscard]] bool hasSelectedMask() const;

    [[nodiscard]] QString maskName() const;
    void setMaskName(const QString& name);
    [[nodiscard]] bool maskEnabled() const;
    void setMaskEnabled(bool enabled);
    [[nodiscard]] bool maskInverted() const;
    void setMaskInverted(bool inverted);
    [[nodiscard]] int maskShapeType() const;
    [[nodiscard]] int maskCombineMode() const;
    void setMaskCombineMode(int combineCode);
    [[nodiscard]] double maskFeather() const;
    void setMaskFeather(double pxAt1080p);
    [[nodiscard]] double maskExpansion() const;
    void setMaskExpansion(double pxAt1080p);
    [[nodiscard]] double maskOpacity() const;
    void setMaskOpacity(double opacity01);
    [[nodiscard]] bool maskClosed() const;
    void setMaskClosed(bool closed);
    [[nodiscard]] int selectedVertexIndex() const noexcept { return selectedVertexIndex_; }
    void setSelectedVertexIndex(int index);

    [[nodiscard]] int overlayMode() const noexcept { return overlayMode_; }
    void setOverlayMode(int mode);
    [[nodiscard]] bool isPenToolActive() const noexcept {
        return overlayMode_ == PenBezierDrawMode;
    }

    // Mask list management
    Q_INVOKABLE QString addRectMask();
    Q_INVOKABLE QString addEllipseMask();
    Q_INVOKABLE QString startPenBezierMask();
    Q_INVOKABLE QString addPolygonBezierMask();
    Q_INVOKABLE bool deleteMask(int index);
    Q_INVOKABLE bool deleteSelectedMask();
    Q_INVOKABLE bool duplicateMask(int index);
    Q_INVOKABLE bool duplicateSelectedMask();
    Q_INVOKABLE bool moveMaskOrder(int fromIndex, int toIndex);

    // Mask keyframe diamond (`◀ ◆ ▶`) controls (`0=Shape`, `1=Feather`, `2=Expansion`, `3=Opacity`)
    Q_INVOKABLE bool isMaskChannelAnimated(int channelCode) const;
    Q_INVOKABLE bool isMaskChannelAtKeyframe(int channelCode) const;
    Q_INVOKABLE bool hasPrevMaskKeyframe(int channelCode) const;
    Q_INVOKABLE bool hasNextMaskKeyframe(int channelCode) const;
    Q_INVOKABLE bool toggleMaskChannelKeyframe(int channelCode);
    Q_INVOKABLE bool seekPrevMaskKeyframe(int channelCode);
    Q_INVOKABLE bool seekNextMaskKeyframe(int channelCode);

    // Interactive Viewport Mask / Pen Tool / Tracker ROI mapping (`ViewportGizmoMapper`)
    Q_INVOKABLE void beginViewportDrag();
    Q_INVOKABLE void endViewportDrag();
    Q_INVOKABLE QVariantMap computeViewportOverlay(double viewportW,
                                                   double viewportH,
                                                   double marginPx = 12.0) const;

    // Pen tool: places a vertex at `(pressVx, pressVy)` and pulls smooth tangent to `(releaseVx, releaseVy)`;
    // clicking near vertex `0` when `>= 3` vertices closes the Bezier path!
    Q_INVOKABLE bool penAddOrCloseVertex(double pressVx,
                                         double pressVy,
                                         double releaseVx,
                                         double releaseVy,
                                         double viewportW,
                                         double viewportH,
                                         double marginPx = 12.0);
    Q_INVOKABLE bool finishPenPath(bool closePath = true);

    Q_INVOKABLE bool dragMaskShapeTranslate(double prevVx,
                                            double prevVy,
                                            double curVx,
                                            double curVy,
                                            double viewportW,
                                            double viewportH,
                                            double marginPx = 12.0);
    Q_INVOKABLE bool dragMaskRectCorner(int cornerIndex,
                                        double curVx,
                                        double curVy,
                                        double viewportW,
                                        double viewportH,
                                        double marginPx = 12.0);
    Q_INVOKABLE bool dragMaskBezierVertex(int vertexIndex,
                                          double curVx,
                                          double curVy,
                                          double viewportW,
                                          double viewportH,
                                          double marginPx = 12.0);
    Q_INVOKABLE bool dragMaskBezierHandle(int vertexIndex,
                                          bool isOutHandle,
                                          double curVx,
                                          double curVy,
                                          bool breakSmooth,
                                          double viewportW,
                                          double viewportH,
                                          double marginPx = 12.0);
    Q_INVOKABLE bool toggleMaskBezierVertexSmooth(int vertexIndex);

    // Tracker ROI box & off-thread motion tracking actions
    [[nodiscard]] core::RectF trackerRoiNorm() const noexcept { return trackerRoiNorm_; }
    Q_INVOKABLE void setTrackerRoiNorm(double x, double y, double width, double height);
    Q_INVOKABLE void snapTrackerRoiToSelectedMask();
    Q_INVOKABLE bool dragTrackerRoiTranslate(double prevVx,
                                             double prevVy,
                                             double curVx,
                                             double curVy,
                                             double viewportW,
                                             double viewportH,
                                             double marginPx = 12.0);
    Q_INVOKABLE bool dragTrackerRoiCorner(int cornerIndex,
                                          double curVx,
                                          double curVy,
                                          double viewportW,
                                          double viewportH,
                                          double marginPx = 12.0);

    [[nodiscard]] int trackerTargetMode() const noexcept { return trackerTargetMode_; }
    void setTrackerTargetMode(int mode);
    [[nodiscard]] QVariantList attachableClips() const;
    [[nodiscard]] QString attachedClipId() const { return attachedClipId_; }
    void setAttachedClipId(const QString& clipId);
    [[nodiscard]] int trackerMotionMode() const noexcept { return trackerMotionMode_; }
    void setTrackerMotionMode(int mode);

    [[nodiscard]] bool isTracking() const noexcept { return isTracking_; }
    [[nodiscard]] bool isPausedForPlayback() const noexcept { return isPausedForPlayback_; }
    [[nodiscard]] double trackingProgress() const noexcept { return trackingProgress_; }
    [[nodiscard]] double lastConfidence() const noexcept { return lastConfidence_; }
    [[nodiscard]] QString trackerStatusText() const { return trackerStatusText_; }

    Q_INVOKABLE bool startTrackForward();
    Q_INVOKABLE bool startTrackBackward();
    Q_INVOKABLE bool stepTrackForward();
    Q_INVOKABLE bool stepTrackBackward();
    Q_INVOKABLE void stopTracking();
    Q_INVOKABLE bool resetTrack();

Q_SIGNALS:
    void masksChanged();
    void overlayModeChanged();
    void trackerStateChanged();

private:
    struct SelectedContext {
        const core::Sequence* sequence = nullptr;
        const core::Track* track = nullptr;
        const core::Clip* clip = nullptr;
    };

    struct ClipQuadBasis {
        bool valid = false;
        bool locked = false;
        core::Vec2 tl{0.0f, 0.0f};
        core::Vec2 axisU{1.0f, 0.0f};
        core::Vec2 axisV{0.0f, 1.0f};
        float lenUSq = 1.0f;
        float lenVSq = 1.0f;

        [[nodiscard]] core::Vec2 uvToViewport(core::Vec2 uv) const noexcept {
            return core::Vec2{
                tl.x + uv.x * axisU.x + uv.y * axisV.x,
                tl.y + uv.x * axisU.y + uv.y * axisV.y,
            };
        }

        [[nodiscard]] core::Vec2 viewportToUv(double vx, double vy) const noexcept {
            const float dx = static_cast<float>(vx) - tl.x;
            const float dy = static_cast<float>(vy) - tl.y;
            return core::Vec2{
                (dx * axisU.x + dy * axisU.y) / lenUSq,
                (dx * axisV.x + dy * axisV.y) / lenVSq,
            };
        }
    };

    [[nodiscard]] SelectedContext findSelectedClip() const;
    [[nodiscard]] const core::Mask* findSelectedMaskPtr(const core::Clip& clip) const;
    [[nodiscard]] core::RationalTime currentClipLocalTime(const core::Clip& clip) const;
    [[nodiscard]] ClipQuadBasis computeClipQuadBasis(const SelectedContext& ctx,
                                                     double viewportW,
                                                     double viewportH,
                                                     double marginPx) const;
    bool commitMasksMutation(const std::string& mergeKey,
                             const std::string& description,
                             const std::function<bool(std::vector<core::Mask>&,
                                                      const core::Clip&,
                                                      const core::RationalTime&)>& mutator);
    bool launchTrackingSession(ai::TrackDirection direction, std::size_t maxFrames);

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    PlaybackController& playbackController_;
    TimelineController& timelineController_;

    media::MediaSourceResolver sourceResolver_;
    ai::MotionTrackWorker trackWorker_{2};

    QString lastClipId_;
    int selectedMaskIndex_ = 0;
    int selectedVertexIndex_ = -1;
    int overlayMode_ = TransformGizmoMode;
    std::uint64_t dragEpoch_ = 1;
    std::uint64_t nextMaskIdCounter_ = 1;
    quint64 stateRevision_ = 1;

    core::RectF trackerRoiNorm_{0.35f, 0.35f, 0.30f, 0.30f};
    int trackerTargetMode_ = 0; // 0 = Selected Mask, 1 = Attach Clip
    QString attachedClipId_;
    int trackerMotionMode_ = 2; // 0 = Pos, 1 = Pos+Scale, 2 = Pos+Scale+Rot
    bool isTracking_ = false;
    bool isPausedForPlayback_ = false;
    double trackingProgress_ = 0.0;
    double lastConfidence_ = 1.0;
    QString trackerStatusText_{QStringLiteral("Position ROI over a textured feature to track")};
};

} // namespace cutpro::app
