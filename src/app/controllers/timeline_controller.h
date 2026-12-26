#pragma once

#include "controllers/project_controller.h"
#include "viewmodels/media_bin_model.h"
#include "support/json_settings_file.h"
#include "viewmodels/timeline_track_model.h"

#include <cutpro/core/commands/clipboard_and_group_commands.h>
#include <cutpro/core/model/custom_transition_preset.h>
#include <cutpro/core/model/text_preset.h>
#include <cutpro/core/timeline/source_edit.h>
#include <cutpro/core/timeline/trim_tools.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>

#include <atomic>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace cutpro::app {

// Coordinates interactive timeline editing, clip & transition selection, zoom/viewport
// virtualization, `SnapIndex` snapping, Text/Sticker insertion, Transition placement,
// and Undo/Redo dispatch.
class TimelineController : public QObject {
    Q_OBJECT

    Q_PROPERTY(TimelineTrackModel* trackModel READ trackModel CONSTANT)
    Q_PROPERTY(QString selectedClipId READ selectedClipId WRITE selectClip NOTIFY selectionChanged)
    Q_PROPERTY(QStringList selectedClipIds READ selectedClipIds NOTIFY selectionChanged)
    Q_PROPERTY(int selectedClipCount READ selectedClipCount NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedTransitionId READ selectedTransitionId WRITE selectTransition NOTIFY selectionChanged)
    Q_PROPERTY(double pixelsPerSecond READ pixelsPerSecond WRITE setPixelsPerSecond NOTIFY zoomChanged)
    Q_PROPERTY(bool snappingEnabled READ snappingEnabled WRITE setSnappingEnabled NOTIFY snappingChanged)
    Q_PROPERTY(double activeSnapGuideSeconds READ activeSnapGuideSeconds NOTIFY snapGuideChanged)
    Q_PROPERTY(double totalDurationSeconds READ totalDurationSeconds NOTIFY timelineMetricsChanged)
    Q_PROPERTY(double sequenceFps READ sequenceFps NOTIFY timelineMetricsChanged)
    Q_PROPERTY(double timelinePanelHeight READ timelinePanelHeight WRITE setTimelinePanelHeight NOTIFY timelinePanelHeightChanged)
    Q_PROPERTY(QVariantList builtInStickers READ builtInStickers CONSTANT)
    Q_PROPERTY(QStringList stickerCategories READ stickerCategories CONSTANT)
    Q_PROPERTY(QStringList filterCategories READ filterCategories CONSTANT)
    Q_PROPERTY(QVariantList builtInTransitions READ builtInTransitions CONSTANT)
    Q_PROPERTY(QVariantList builtInFilterPresets READ builtInFilterPresets CONSTANT)
    Q_PROPERTY(bool canFreezeAtPlayhead READ canFreezeAtPlayhead NOTIFY freezeAvailabilityChanged)

    // Phase 4 Step 4.1: Premiere-style Trim Tools (`V`/`B`/`N`/`Y`/`U`) & J/L-Cut Linked Selection
    Q_PROPERTY(int activeToolMode READ activeToolMode WRITE setActiveToolMode NOTIFY toolModeChanged)
    Q_PROPERTY(QString activeToolName READ activeToolName NOTIFY toolModeChanged)
    Q_PROPERTY(bool linkedSelectionEnabled READ linkedSelectionEnabled WRITE setLinkedSelectionEnabled NOTIFY linkedSelectionChanged)
    Q_PROPERTY(bool isTrimGestureActive READ isTrimGestureActive NOTIFY trimGestureChanged)

    // Clipboard (`Ctrl+C`/`Ctrl+V`/`Ctrl+D`) & Multi-Clip Grouping (`Ctrl+G`/`Ctrl+Shift+G`)
    Q_PROPERTY(bool hasClipboard READ hasClipboard NOTIFY clipboardChanged)
    // The tracks that get the picture and the sound of a source. Empty when switched off.
    Q_PROPERTY(QString targetVideoTrackId READ targetVideoTrackId NOTIFY targetsChanged)
    Q_PROPERTY(QString targetAudioTrackId READ targetAudioTrackId NOTIFY targetsChanged)
    Q_PROPERTY(bool canGroupSelection READ canGroupSelection NOTIFY selectionChanged)
    Q_PROPERTY(bool canUngroupSelection READ canUngroupSelection NOTIFY selectionChanged)

public:
    TimelineController(ProjectController& projectController,
                       MediaBinModel& mediaBinModel,
                       std::function<core::RationalTime()> playheadTimeProvider,
                       QObject* parent = nullptr);
    ~TimelineController() override;
    void shutdown();

    [[nodiscard]] TimelineTrackModel* trackModel() noexcept { return &trackModel_; }
    [[nodiscard]] const QString& selectedClipId() const noexcept { return selectedClipId_; }
    [[nodiscard]] const QStringList& selectedClipIds() const noexcept { return selectedClipIds_; }
    [[nodiscard]] int selectedClipCount() const noexcept {
        return static_cast<int>(selectedClipIds_.size());
    }
    [[nodiscard]] const QString& selectedTransitionId() const noexcept {
        return selectedTransitionId_;
    }

    [[nodiscard]] double pixelsPerSecond() const noexcept { return pixelsPerSecond_; }
    void setPixelsPerSecond(double pps);

    [[nodiscard]] bool snappingEnabled() const noexcept { return snappingEnabled_; }
    void setSnappingEnabled(bool enabled);

    [[nodiscard]] double activeSnapGuideSeconds() const noexcept { return activeSnapGuideSec_; }
    [[nodiscard]] double totalDurationSeconds() const;
    [[nodiscard]] double sequenceFps() const;
    [[nodiscard]] double timelinePanelHeight() const noexcept { return timelinePanelHeight_; }
    Q_INVOKABLE void setTimelinePanelHeight(double height);
    Q_INVOKABLE void resetTimelinePanelHeight();
    [[nodiscard]] QVariantList builtInStickers() const;
    Q_INVOKABLE QVariantList queryBuiltInStickers(const QString& categoryFilter, const QString& search = {}) const;
    [[nodiscard]] QStringList stickerCategories() const;
    [[nodiscard]] QStringList filterCategories() const;
    Q_INVOKABLE [[nodiscard]] QVariantList queryFilterPresets(const QString& category, const QString& search = {}) const;
    [[nodiscard]] QVariantList builtInTransitions() const;
    [[nodiscard]] QVariantList builtInFilterPresets() const;
    [[nodiscard]] bool canFreezeAtPlayhead() const;

    [[nodiscard]] int activeToolMode() const noexcept {
        return static_cast<int>(activeToolMode_);
    }
    Q_INVOKABLE void setActiveToolMode(int mode);
    [[nodiscard]] QString activeToolName() const;

    [[nodiscard]] bool linkedSelectionEnabled() const noexcept { return linkedSelectionEnabled_; }
    Q_INVOKABLE void setLinkedSelectionEnabled(bool enabled);

    [[nodiscard]] bool isTrimGestureActive() const noexcept { return activeGesture_.active; }
    [[nodiscard]] bool hasClipboard() const noexcept {
        return clipboardBundle_.has_value() && !clipboardBundle_->empty();
    }
    [[nodiscard]] bool canGroupSelection() const;
    [[nodiscard]] bool canUngroupSelection() const;

    void setTrimMonitorSink(
        std::function<void(const std::optional<core::TrimMonitorState>&)> sink);

    Q_INVOKABLE void selectClip(const QString& clipId);
    Q_INVOKABLE void toggleClipSelection(const QString& clipId);
    Q_INVOKABLE void selectClips(const QStringList& clipIds);
    Q_INVOKABLE void selectTransition(const QString& transitionId);
    Q_INVOKABLE void clearSelection();

    Q_INVOKABLE void zoomIn();
    Q_INVOKABLE void zoomOut();
    Q_INVOKABLE void updateViewportWindow(double scrollOffsetPx, double viewportWidthPx);

    // Snaps `rawSeconds` against timeline 0, playhead, and clip edges within `thresholdPx`.
    Q_INVOKABLE double previewSnapSeconds(double rawSeconds,
                                          const QString& excludeClipId,
                                          double thresholdPx = 10.0);
    Q_INVOKABLE void clearSnapGuide();

    [[nodiscard]] QString targetVideoTrackId() const;
    [[nodiscard]] QString targetAudioTrackId() const;
    // Makes this track the target of its kind, or switches the target off when it was this one
    Q_INVOKABLE void toggleTrackTarget(const QString& trackId);

    // Puts the marked part of a file on the target tracks, as one step. Returns where it ends. When it
    // does not fit, the status message of the project tells why.
    [[nodiscard]] std::optional<core::RationalTime> placeSourceAt(const core::AssetId& assetId,
                                                                 core::SourceEditMode mode,
                                                                 const core::RationalTime& at);

    // Timeline edit actions (all routed through `ProjectController::executeCommand` -> Undo/Redo!)
    Q_INVOKABLE bool addAssetToTimeline(const QString& assetId,
                                        const QString& preferredTrackId = QString(),
                                        double atSeconds = -1.0);
    Q_INVOKABLE bool addTextClip(const QString& initialText = QStringLiteral("Title Text"),
                                 double atSeconds = -1.0,
                                 double durationSeconds = 3.0);
    Q_INVOKABLE bool addStickerClip(const QString& stickerIdOrPath,
                                    double atSeconds = -1.0,
                                    double durationSeconds = 3.0);
    Q_INVOKABLE bool addStickerFromUrl(const QUrl& fileUrl,
                                       double atSeconds = -1.0,
                                       double durationSeconds = 3.0);

    // Phase 4 Step 4.5: Adjustment Layers & Nested Sequences
    Q_INVOKABLE QString insertAdjustmentLayer(double atSeconds = -1.0,
                                              double durationSeconds = 5.0);
    Q_INVOKABLE QString nestSelectedClips(const QString& name = QString());
    Q_INVOKABLE QString nestClips(const QStringList& clipIds, const QString& name = QString());
    Q_INVOKABLE bool openNestedClipSequence(const QString& clipId);

    // Clipboard Duplicate / Copy / Paste & Clip Grouping / Ungrouping
    Q_INVOKABLE bool copySelectedClips();
    Q_INVOKABLE bool pasteClipsAtPlayhead();
    Q_INVOKABLE bool pasteClipsAtSeconds(double timelineSeconds);
    Q_INVOKABLE bool duplicateSelectedClips();
    Q_INVOKABLE bool groupSelectedClips();
    Q_INVOKABLE bool ungroupSelectedClips();

    // Transition placement & removal
    Q_INVOKABLE bool applyTransitionToSelection(const QString& transitionId,
                                                double durationSeconds = -1.0);
    Q_INVOKABLE bool applyTransitionOnTrack(const QString& trackId,
                                            const QString& fromClipId,
                                            const QString& toClipId,
                                            const QString& transitionId,
                                            double durationSeconds = -1.0);
    // Applies type, parameters, duration and alignment of a `.cptran` preset as one undo step.
    bool addTextPresetClip(const core::TextPreset& preset, double atSeconds);
    bool applyTransitionPresetToSelection(const core::CustomTransitionPreset& preset);
    [[nodiscard]] const core::Transition* selectedTransition() const;
    Q_INVOKABLE bool removeSelectedTransition();

    // Speed, Reverse & 1-Click Freeze Frame actions
    Q_INVOKABLE bool setClipSpeed(const QString& clipId, double rate, bool coalesce = false);
    Q_INVOKABLE bool setClipReverse(const QString& clipId, bool reversed);
    Q_INVOKABLE bool insertFreezeFrameAtPlayhead(double holdSeconds = 3.0);

    Q_INVOKABLE bool moveClip(const QString& clipId,
                              const QString& targetTrackId,
                              double newStartSeconds,
                              bool altModifier = false);
    Q_INVOKABLE bool splitAtTime(double timelineSeconds);
    Q_INVOKABLE bool splitAtPlayhead();
    Q_INVOKABLE bool trimClip(const QString& clipId,
                              bool trimInEdge,
                              double deltaSeconds,
                              bool altModifier = false);
    Q_INVOKABLE bool rippleTrimClip(const QString& clipId,
                                    bool trimInEdge,
                                    double deltaSeconds,
                                    bool altModifier = false);
    Q_INVOKABLE bool rollTrimCut(const QString& leftClipId,
                                 const QString& rightClipId,
                                 double deltaSeconds,
                                 bool altModifier = false);
    Q_INVOKABLE bool slipClip(const QString& clipId,
                              double deltaSeconds,
                              bool altModifier = false);
    Q_INVOKABLE bool slideClip(const QString& clipId,
                               double deltaSeconds,
                               bool altModifier = false);

    // Interactive coalesced Trim Gesture session driving the Dual-Up (`OUT | IN`) Trim Monitor
    Q_INVOKABLE bool beginTrimGesture(const QString& clipId,
                                      bool isInEdge,
                                      int toolOverride = -1,
                                      bool altModifier = false);
    Q_INVOKABLE bool updateTrimGesture(double totalDeltaSeconds);
    Q_INVOKABLE void endTrimGesture();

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
    void timelinePanelHeightChanged();
    void freezeAvailabilityChanged();
    void toolModeChanged();
    void linkedSelectionChanged();
    void trimGestureChanged();
    void clipboardChanged();
    void targetsChanged();

private:
    // Track and cut (or single clip edge, with one id empty) a new transition would go to
    struct TransitionTarget {
        QString trackId;
        QString fromClipId;
        QString toClipId;
    };

    [[nodiscard]] std::optional<TransitionTarget> resolveTransitionTarget() const;
    bool commitTransitionOnTarget(const TransitionTarget& target, core::Transition tr);
    void revalidateSelection();
    [[nodiscard]] core::RationalTime secondsToSequenceFrames(double seconds) const;
    bool placeOverlayClipAbovePrimary(core::Clip clip, const std::string& commandTitle);

    // What the user chose for each sequence. Without a choice the first unlocked track is the target.
    struct Targets {
        std::optional<core::TrackId> video; // Empty id = off
        std::optional<core::TrackId> audio;
    };
    [[nodiscard]] core::TrackId targetTrack(core::TrackType type) const;
    // Makes new ids go on after those of an opened project
    void continueIds();

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    std::map<core::SequenceId, Targets> targets_;
    TimelineTrackModel trackModel_;
    std::function<core::RationalTime()> playheadProvider_;

    QString selectedClipId_;
    QStringList selectedClipIds_;
    QString selectedTransitionId_;
    double pixelsPerSecond_ = 85.0;
    double lastScrollPx_ = 0.0;
    double lastViewportWidthPx_ = 1200.0;
    double timelinePanelHeight_ = 0.0; // 0 = use dynamic default height
    JsonSettingsFile layoutFile_;
    bool snappingEnabled_ = true;
    double activeSnapGuideSec_ = -1.0;

    struct ActiveGestureState {
        bool active = false;
        core::TrimToolMode mode = core::TrimToolMode::Select;
        core::TrimEdge edge = core::TrimEdge::Out;
        core::ClipId primaryClipId;
        core::ClipId secondaryClipId;
        bool ignoreLink = false;
        core::RationalTime initialAnchorTime{0, core::kRate30};
        core::RationalTime appliedCumulativeDelta{0, core::kRate30};
        core::TrimBounds latestBounds{};
        std::string mergeKey;
        // Clips that this edit moves are no snap targets, else the edit would stick to itself
        std::unordered_map<core::ClipId, core::TimeRange> initialRanges;
        std::unordered_set<core::ClipId> neighborsAtEdit;
    };

    [[nodiscard]] bool shouldIgnoreLink(bool altModifier) const noexcept {
        return linkedSelectionEnabled_ ? altModifier : !altModifier;
    }
    void publishTrimMonitorFromGesture();

    core::TrimToolMode activeToolMode_ = core::TrimToolMode::Select;
    bool linkedSelectionEnabled_ = true;
    ActiveGestureState activeGesture_{};
    std::function<void(const std::optional<core::TrimMonitorState>&)> trimMonitorSink_;
    std::optional<core::ClipboardClipBundle> clipboardBundle_;

    std::atomic<std::uint64_t> nextClipSeq_{1};
    std::atomic<std::uint64_t> nextLinkSeq_{1};
    std::atomic<std::uint64_t> nextTrackSeq_{3};
    std::atomic<std::uint64_t> nextTransitionSeq_{1};
    std::atomic<std::uint64_t> nextTrimGestureSeq_{1};
    std::atomic<std::uint64_t> nextNestSeq_{1};
};

} // namespace cutpro::app
