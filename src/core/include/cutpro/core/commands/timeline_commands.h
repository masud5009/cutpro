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
                    TrimClipOptions options = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] RationalTime appliedDelta() const noexcept { return appliedDelta_; }

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    TrimEdge edge_ = TrimEdge::Out;
    RationalTime requestedDelta_;
    TrimClipOptions options_;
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

} // namespace cutpro::core
