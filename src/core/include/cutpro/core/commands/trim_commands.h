#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/timeline/trim_tools.h>

#include <string>
#include <vector>

namespace cutpro::core {

// Undoable Ripple Trim command supporting `mergeKey` drag coalescing (`1 drag == 1 Ctrl+Z step`).
class RippleTrimCommand final : public ICommand {
public:
    RippleTrimCommand(SequenceId sequenceId,
                      ClipId clipId,
                      TrimEdge edge,
                      RationalTime requestedDelta,
                      RippleTrimOptions options = {},
                      std::string mergeKey = {},
                      TrimToolResult* outResult = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

    [[nodiscard]] const RationalTime& appliedDelta() const noexcept { return appliedDelta_; }
    [[nodiscard]] const TrimBounds& bounds() const noexcept { return bounds_; }

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    TrimEdge edge_ = TrimEdge::Out;
    RationalTime requestedDelta_;
    RippleTrimOptions options_;
    std::string mergeKey_;
    TrimToolResult* outResult_ = nullptr;
    RationalTime appliedDelta_{0, kRate30};
    TrimBounds bounds_{};
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

// Undoable Roll Trim command (`leftClip Out` | `rightClip In`, total duration invariant).
class RollTrimCommand final : public ICommand {
public:
    RollTrimCommand(SequenceId sequenceId,
                    ClipId leftClipId,
                    ClipId rightClipId,
                    RationalTime requestedDelta,
                    RollTrimOptions options = {},
                    std::string mergeKey = {},
                    TrimToolResult* outResult = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

    [[nodiscard]] const RationalTime& appliedDelta() const noexcept { return appliedDelta_; }
    [[nodiscard]] const TrimBounds& bounds() const noexcept { return bounds_; }

private:
    SequenceId sequenceId_;
    ClipId leftClipId_;
    ClipId rightClipId_;
    RationalTime requestedDelta_;
    RollTrimOptions options_;
    std::string mergeKey_;
    TrimToolResult* outResult_ = nullptr;
    RationalTime appliedDelta_{0, kRate30};
    TrimBounds bounds_{};
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

// Undoable Slip Edit command (shifts `sourceIn` window inside fixed `timelineRange`).
class SlipClipCommand final : public ICommand {
public:
    SlipClipCommand(SequenceId sequenceId,
                    ClipId clipId,
                    RationalTime requestedDelta,
                    SlipClipOptions options = {},
                    std::string mergeKey = {},
                    TrimToolResult* outResult = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

    [[nodiscard]] const RationalTime& appliedDelta() const noexcept { return appliedDelta_; }
    [[nodiscard]] const TrimBounds& bounds() const noexcept { return bounds_; }

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    RationalTime requestedDelta_;
    SlipClipOptions options_;
    std::string mergeKey_;
    TrimToolResult* outResult_ = nullptr;
    RationalTime appliedDelta_{0, kRate30};
    TrimBounds bounds_{};
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

// Undoable Slide Edit command (moves `clipId` while compensating adjacent neighbors' Out/In).
class SlideClipCommand final : public ICommand {
public:
    SlideClipCommand(SequenceId sequenceId,
                     ClipId clipId,
                     RationalTime requestedDelta,
                     SlideClipOptions options = {},
                     std::string mergeKey = {},
                     TrimToolResult* outResult = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

    [[nodiscard]] const RationalTime& appliedDelta() const noexcept { return appliedDelta_; }
    [[nodiscard]] const TrimBounds& bounds() const noexcept { return bounds_; }

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    RationalTime requestedDelta_;
    SlideClipOptions options_;
    std::string mergeKey_;
    TrimToolResult* outResult_ = nullptr;
    RationalTime appliedDelta_{0, kRate30};
    TrimBounds bounds_{};
    bool executedOnce_ = false;
    std::vector<TrackStateDelta> deltas_;
};

} // namespace cutpro::core
