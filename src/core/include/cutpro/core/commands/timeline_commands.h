#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <cstddef>
#include <string>
#include <vector>

namespace cutpro::core {

struct TrackStateDelta {
    std::size_t trackIndex = 0;
    Track before;
    Track after;
};

class InsertClipCommand final : public ICommand {
public:
    InsertClipCommand(SequenceId sequenceId,
                      TrackId trackId,
                      Clip clip,
                      InsertClipOptions options = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    SequenceId sequenceId_;
    TrackId trackId_;
    Clip clip_;
    InsertClipOptions options_;
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

class OverwriteClipCommand final : public ICommand {
public:
    OverwriteClipCommand(SequenceId sequenceId, TrackId trackId, Clip clip);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    SequenceId sequenceId_;
    TrackId trackId_;
    Clip clip_;
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

class MoveClipCommand final : public ICommand {
public:
    MoveClipCommand(SequenceId sequenceId,
                    ClipId clipId,
                    TrackId targetTrackId,
                    RationalTime newTimelineStart,
                    MoveClipOptions options = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    TrackId targetTrackId_;
    RationalTime newTimelineStart_;
    MoveClipOptions options_;
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

class SplitClipCommand final : public ICommand {
public:
    SplitClipCommand(SequenceId sequenceId,
                     ClipId clipId,
                     RationalTime splitTimelineTime,
                     SplitClipOptions options = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] const std::vector<ClipId>& createdRightClipIds() const noexcept {
        return createdRightClipIds_;
    }

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    RationalTime splitTimelineTime_;
    SplitClipOptions options_;
    std::vector<ClipId> createdRightClipIds_;
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

class TrimClipCommand final : public ICommand {
public:
    TrimClipCommand(SequenceId sequenceId,
                    ClipId clipId,
                    TrimEdge edge,
                    RationalTime requestedDelta,
                    TrimClipOptions options = {},
                    std::string mergeKey = {},
                    RationalTime* outAppliedDelta = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

    [[nodiscard]] RationalTime appliedDelta() const noexcept { return appliedDelta_; }

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    TrimEdge edge_ = TrimEdge::Out;
    RationalTime requestedDelta_;
    TrimClipOptions options_;
    std::string mergeKey_;
    RationalTime* outAppliedDelta_ = nullptr;
    RationalTime appliedDelta_{0, Rational{1, 1}};
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

class DeleteClipCommand final : public ICommand {
public:
    DeleteClipCommand(SequenceId sequenceId, ClipId clipId, DeleteClipOptions options = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    DeleteClipOptions options_;
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

class SetTransitionCommand final : public ICommand {
public:
    SetTransitionCommand(SequenceId sequenceId,
                         TrackId trackId,
                         Transition transition,
                         std::string mergeKey = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    TrackId trackId_;
    Transition transition_;
    std::string mergeKey_;
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

class RemoveTransitionCommand final : public ICommand {
public:
    RemoveTransitionCommand(SequenceId sequenceId,
                            TrackId trackId,
                            TransitionId transitionId);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    SequenceId sequenceId_;
    TrackId trackId_;
    TransitionId transitionId_;
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

class SetClipSpeedCommand final : public ICommand {
public:
    SetClipSpeedCommand(SequenceId sequenceId,
                        ClipId clipId,
                        double newRate,
                        SetClipSpeedOptions options = {},
                        std::string mergeKey = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

    [[nodiscard]] RationalTime appliedDuration() const noexcept { return appliedDuration_; }

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    double newRate_ = 1.0;
    SetClipSpeedOptions options_;
    std::string mergeKey_;
    RationalTime appliedDuration_{0, Rational{30, 1}};
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

class SetTimeRemapRampCommand final : public ICommand {
public:
    SetTimeRemapRampCommand(SequenceId sequenceId,
                            ClipId clipId,
                            TimeRemap desiredRemap,
                            SetTimeRemapOptions options = {},
                            std::string mergeKey = {},
                            RationalTime* outAppliedDuration = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

    [[nodiscard]] RationalTime appliedDuration() const noexcept { return appliedDuration_; }

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    TimeRemap desiredRemap_;
    SetTimeRemapOptions options_;
    std::string mergeKey_;
    RationalTime* outAppliedDuration_ = nullptr;
    RationalTime appliedDuration_{0, Rational{30, 1}};
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

class SetClipReverseCommand final : public ICommand {
public:
    SetClipReverseCommand(SequenceId sequenceId,
                          ClipId clipId,
                          bool reverse,
                          SetClipReverseOptions options = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    bool reverse_ = false;
    SetClipReverseOptions options_;
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

class InsertFreezeFrameCommand final : public ICommand {
public:
    InsertFreezeFrameCommand(SequenceId sequenceId,
                             ClipId clipId,
                             RationalTime playheadTimelineTime,
                             RationalTime holdDuration = RationalTime{90, Rational{30, 1}},
                             InsertFreezeFrameOptions options = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] const ClipId& createdFreezeClipId() const noexcept {
        return createdFreezeClipId_;
    }
    [[nodiscard]] const RationalTime& frozenSourceTime() const noexcept {
        return frozenSourceTime_;
    }

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    RationalTime playheadTimelineTime_;
    RationalTime holdDuration_;
    InsertFreezeFrameOptions options_;
    ClipId createdFreezeClipId_;
    RationalTime frozenSourceTime_{0, Rational{30, 1}};
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

} // namespace cutpro::core
