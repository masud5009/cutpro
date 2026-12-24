#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/clip_animation.h>
#include <cutpro/core/model/project.h>

#include <cstddef>
#include <optional>
#include <string>

namespace cutpro::core {

// Undoable command updating universal `Clip::animation` (`In` / `Out` / `Combo` + `intensity`),
// with `mergeKey` drag coalescing for live Duration & Intensity sliders.
class SetClipAnimationCommand final : public ICommand {
public:
    SetClipAnimationCommand(SequenceId sequenceId,
                            ClipId clipId,
                            ClipAnimationSettings settings,
                            std::string mergeKey = {},
                            std::string desc = "Set Clip Animation");

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    ClipAnimationSettings nextSettings_;
    std::optional<ClipAnimationSettings> previousSettings_;
    std::optional<ClipSource> previousSource_;
    std::string mergeKey_;
    std::string description_;
};

// Undoable command moving a spatial Motion Path waypoint `(posX, posY)` atomically on BOTH
// `PositionX` and `PositionY` keyframe curves (`mergeKey` drag coalescing so a full Viewport
// waypoint drag collapses into 1 `Ctrl+Z` step!).
class MoveMotionPathWaypointCommand final : public ICommand {
public:
    MoveMotionPathWaypointCommand(SequenceId sequenceId,
                                  ClipId clipId,
                                  std::size_t waypointIndex,
                                  Vec2 newPosition,
                                  std::string mergeKey = {},
                                  std::string desc = "Move Motion Path Waypoint");

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    std::size_t waypointIndex_ = 0;
    Vec2 nextPosition_{0.0f, 0.0f};
    std::optional<Transform2D> previousTransform_;
    std::string mergeKey_;
    std::string description_;
};

} // namespace cutpro::core
