#pragma once

#include "controllers/project_controller.h"
#include "viewmodels/media_bin_model.h"
#include "viewmodels/timeline_track_model.h"

#include <QObject>
#include <QString>

#include <atomic>
#include <functional>

namespace cutpro::app {

// Coordinates interactive timeline editing, selection, zoom/viewport virtualization,
// `SnapIndex` edge/playhead snapping, and Undo/Redo `ICommand` dispatch.
class TimelineController : public QObject {
    Q_OBJECT

    Q_PROPERTY(TimelineTrackModel* trackModel READ trackModel CONSTANT)
    Q_PROPERTY(QString selectedClipId READ selectedClipId WRITE selectClip NOTIFY selectionChanged)
    Q_PROPERTY(double pixelsPerSecond READ pixelsPerSecond WRITE setPixelsPerSecond NOTIFY zoomChanged)
    Q_PROPERTY(bool snappingEnabled READ snappingEnabled WRITE setSnappingEnabled NOTIFY snappingChanged)
    Q_PROPERTY(double activeSnapGuideSeconds READ activeSnapGuideSeconds NOTIFY snapGuideChanged)
    Q_PROPERTY(double totalDurationSeconds READ totalDurationSeconds NOTIFY timelineMetricsChanged)
    Q_PROPERTY(double sequenceFps READ sequenceFps NOTIFY timelineMetricsChanged)

public:
    TimelineController(ProjectController& projectController,
                       MediaBinModel& mediaBinModel,
                       std::function<core::RationalTime()> playheadTimeProvider,
                       QObject* parent = nullptr);

    [[nodiscard]] TimelineTrackModel* trackModel() noexcept { return &trackModel_; }
    [[nodiscard]] const QString& selectedClipId() const noexcept { return selectedClipId_; }

    [[nodiscard]] double pixelsPerSecond() const noexcept { return pixelsPerSecond_; }
    void setPixelsPerSecond(double pps);

    [[nodiscard]] bool snappingEnabled() const noexcept { return snappingEnabled_; }
    void setSnappingEnabled(bool enabled);

    [[nodiscard]] double activeSnapGuideSeconds() const noexcept { return activeSnapGuideSec_; }
    [[nodiscard]] double totalDurationSeconds() const;
    [[nodiscard]] double sequenceFps() const;

    Q_INVOKABLE void selectClip(const QString& clipId);
    Q_INVOKABLE void clearSelection();

    Q_INVOKABLE void zoomIn();
    Q_INVOKABLE void zoomOut();
    Q_INVOKABLE void updateViewportWindow(double scrollOffsetPx, double viewportWidthPx);

    // Snaps `rawSeconds` against timeline 0, playhead, and clip edges within `thresholdPx`.
    Q_INVOKABLE double previewSnapSeconds(double rawSeconds,
                                          const QString& excludeClipId,
                                          double thresholdPx = 10.0);
    Q_INVOKABLE void clearSnapGuide();

    // Timeline edit actions (all routed through `ProjectController::executeCommand` -> Undo/Redo!)
    Q_INVOKABLE bool addAssetToTimeline(const QString& assetId,
                                        const QString& preferredTrackId = QString(),
                                        double atSeconds = -1.0);
    Q_INVOKABLE bool moveClip(const QString& clipId,
                              const QString& targetTrackId,
                              double newStartSeconds);
    Q_INVOKABLE bool splitAtTime(double timelineSeconds);
    Q_INVOKABLE bool splitAtPlayhead();
    Q_INVOKABLE bool trimClip(const QString& clipId, bool trimInEdge, double deltaSeconds);
    Q_INVOKABLE bool deleteSelectedClip(bool ripple);

    // Track header toggles
    Q_INVOKABLE bool toggleTrackMute(const QString& trackId);
    Q_INVOKABLE bool toggleTrackSolo(const QString& trackId);
    Q_INVOKABLE bool toggleTrackLock(const QString& trackId);
    Q_INVOKABLE bool toggleTrackSyncLock(const QString& trackId);
    Q_INVOKABLE bool toggleTrackMagnetic(const QString& trackId);

Q_SIGNALS:
    void selectionChanged();
    void zoomChanged();
    void snappingChanged();
    void snapGuideChanged();
    void timelineMetricsChanged();

private:
    void revalidateSelection();
    [[nodiscard]] core::RationalTime secondsToSequenceFrames(double seconds) const;

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    TimelineTrackModel trackModel_;
    std::function<core::RationalTime()> playheadProvider_;

    QString selectedClipId_;
    double pixelsPerSecond_ = 85.0;
    double lastScrollPx_ = 0.0;
    double lastViewportWidthPx_ = 1200.0;
    bool snappingEnabled_ = true;
    double activeSnapGuideSec_ = -1.0;

    std::atomic<std::uint64_t> nextClipSeq_{1};
    std::atomic<std::uint64_t> nextLinkSeq_{1};
};

} // namespace cutpro::app
