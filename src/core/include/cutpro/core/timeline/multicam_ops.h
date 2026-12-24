#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

[[nodiscard]] const MulticamGroup* findMulticam(const Project& project, const MulticamId& id) noexcept;

struct CreateMulticamRequest {
    std::string name;
    std::vector<MulticamAngle> angles; // Cameras, and sound recorders if any
    std::size_t soundAngle = 0;        // Whose sound to use wherever it was recording
    RationalTime timelineStart{0, kRate30};
    std::vector<ClipId> replaces; // Removed first; the new clips then start where these started
};

struct CreateMulticamOutcome {
    MulticamId groupId;
    std::vector<ClipId> videoClips; // In time order
};

// Lines the angles up and puts them on the timeline, starting with the first camera. Where that
// one was not recording, the next camera that was takes over. The clip's sound is on linked audio
// clips.
[[nodiscard]] Result<CreateMulticamOutcome> createMulticam(Project& project,
                                                           const SequenceId& sequenceId,
                                                           CreateMulticamRequest request);

struct SwitchAngleOptions {
    bool cut = true;    // From `time` on, instead of the whole clip
    bool sound = false; // The sound of that camera too
};

// Shows another angle of a multi-camera clip. If that camera stopped before the clip ends, only the
// part it recorded changes. Returns the clip that now plays the angle.
[[nodiscard]] Result<ClipId> switchAngle(Project& project,
                                         const SequenceId& sequenceId,
                                         const ClipId& clipId,
                                         const RationalTime& time,
                                         std::uint32_t angle,
                                         const SwitchAngleOptions& options = {});

// Moves one angle against the others by whole frames, in the group and in its clips on this
// sequence. A positive number shows it later. Pieces stay where they are; one that has no picture
// left at its edge gets shorter there.
[[nodiscard]] Result<void> nudgeAngle(Project& project,
                                      const SequenceId& sequenceId,
                                      const MulticamId& groupId,
                                      std::uint32_t angle,
                                      std::int64_t frames);

struct MulticamPosition {
    const TrackSnapshot* track = nullptr;
    const Clip* clip = nullptr;
    RationalTime groupTime{0, kRate30}; // On the clock that the angles share
};

// The topmost multi-camera video clip at `time`, of any group when `groupId` is empty.
[[nodiscard]] std::optional<MulticamPosition> multicamAt(const SequenceSnapshot& snapshot,
                                                         const Project& project,
                                                         const RationalTime& time);
[[nodiscard]] std::optional<RationalTime> multicamTimeAt(const SequenceSnapshot& snapshot,
                                                         const MulticamGroup& group,
                                                         const RationalTime& time);

// Whether this camera was recording at that moment.
[[nodiscard]] bool angleCovers(const Project& project,
                               const MulticamGroup& group,
                               std::uint32_t angle,
                               const RationalTime& groupTime);

struct GridCell {
    float x = 0.0f; // Of the picture, all [0 .. 1]
    float y = 0.0f;
    float size = 1.0f; // Same fraction of the width and of the height
};
[[nodiscard]] GridCell multicamGridCell(std::size_t index, std::size_t count) noexcept;

// The indices of the angles that have a picture, in the order of the grid.
[[nodiscard]] std::vector<std::uint32_t> multicamCameras(const Project& project, const MulticamGroup& group);

// A project with one sequence that shows all cameras side by side on the shared clock.
[[nodiscard]] Project makeMulticamMonitor(const Project& project,
                                          const MulticamGroup& group,
                                          const Sequence& like);

} // namespace cutpro::core
