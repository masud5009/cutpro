#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/subtitle_io.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

// Collects all enabled caption clips across `TrackType::Caption` tracks in `sequence` sorted by
// `timelineStart`, suitable for `.srt` / `.vtt` export or Caption Editor inspection.
[[nodiscard]] std::vector<TimedCaptionCue> extractCaptionCuesFromSequence(const Sequence& sequence);

// Undoable command creating or replacing a `TrackType::Caption` track (`cc1`) with timed
// `CaptionSegment` clips (including word-level timing runs and `CaptionStyle`).
class GenerateCaptionsCommand final : public ICommand {
public:
    GenerateCaptionsCommand(SequenceId sequenceId,
                            std::vector<TimedCaptionCue> cues,
                            CaptionStyle style = CaptionStyle::defaultAutoCaptionStyle(),
                            bool replaceExistingCaptions = true,
                            Vec2 defaultNormalizedPos = Vec2{0.0f, 0.34f});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] const TrackId& affectedTrackId() const noexcept { return affectedTrackId_; }
    [[nodiscard]] std::size_t insertedCueCount() const noexcept { return cues_.size(); }

private:
    SequenceId sequenceId_;
    std::vector<TimedCaptionCue> cues_;
    CaptionStyle style_;
    bool replaceExisting_;
    Vec2 defaultNormalizedPos_;

    TrackId affectedTrackId_{"cc1"};
    bool executedOnce_ = false;
    std::optional<Project> beforeProject_;
    std::optional<Project> afterProject_;
};

// Undoable inline edit of a single caption cue's text and/or timeline range (automatically keeping
// `CaptionSegment::words` valid when text or duration is edited).
class UpdateCaptionCueCommand final : public ICommand {
public:
    UpdateCaptionCueCommand(SequenceId sequenceId,
                            ClipId clipId,
                            std::optional<std::string> newText,
                            std::optional<RationalTime> newStartTime = std::nullopt,
                            std::optional<RationalTime> newDuration = std::nullopt,
                            std::string mergeKey = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& next) override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    std::optional<std::string> newText_;
    std::optional<RationalTime> newStartTime_;
    std::optional<RationalTime> newDuration_;
    std::string mergeKey_;

    std::optional<Project> beforeProject_;
    std::optional<Project> afterProject_;
};

// Undoable track-wide style update across all caption clips on `TrackType::Caption` tracks: either
// one complete style, or an edit that leaves everything else each cue has of its own.
class ApplyCaptionTrackStyleCommand final : public ICommand {
public:
    ApplyCaptionTrackStyleCommand(SequenceId sequenceId,
                                  CaptionStyle style,
                                  std::string mergeKey = {},
                                  std::optional<Vec2> position = std::nullopt);
    // `edit` runs once per cue, on first execution.
    ApplyCaptionTrackStyleCommand(SequenceId sequenceId,
                                  std::function<void(CaptionStyle&)> edit,
                                  std::string mergeKey = {},
                                  std::optional<Vec2> position = std::nullopt);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& next) override;

private:
    SequenceId sequenceId_;
    std::function<void(CaptionStyle&)> edit_;
    std::string mergeKey_;
    std::optional<Vec2> position_;

    std::optional<Project> beforeProject_;
    std::optional<Project> afterProject_;
};

} // namespace cutpro::core
