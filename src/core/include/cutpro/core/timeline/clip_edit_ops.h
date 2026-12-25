#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

// Clears what was measured on the clip's old media and means nothing for new media: the cut-out
// matte, the stabilization and camera paths, the flicker and the loudness. Returns the names of
// what was dropped.
std::vector<std::string> clearMediaMeasurements(Clip& clip);

struct ReplaceClipOptions {
    // Where the new media starts playing. Moved later when a linked sound starts earlier than that.
    RationalTime sourceStart{0, kRate30};
    // Media that is too short plays slower (down to 0.1x) instead of making the clip shorter.
    bool stretchShortMedia = false;
};

struct ReplaceClipOutcome {
    bool shortened = false;
    bool stretched = false;
    bool soundRemoved = false;        // The new media is silent, so the linked sound clip went away
    std::vector<std::string> dropped; // See `clearMediaMeasurements`
};

// Plays another media in place of the clip's own, in the same place with the same edits. The linked
// sound of the same media follows. The new media must be part of the project.
[[nodiscard]] Result<ReplaceClipOutcome> replaceClipMedia(Project& project,
                                                          const SequenceId& sequenceId,
                                                          const ClipId& clipId,
                                                          const AssetId& newAssetId,
                                                          const ReplaceClipOptions& options = {});

// Groups of clip settings that can be copied to other clips. Values are bits.
enum class ClipAttribute : std::uint32_t {
    Transform = 1U << 0U, // Position, size, rotation, crop, flip and 3D
    Blend = 1U << 1U,     // Opacity and blend mode
    Color = 1U << 2U,
    Effects = 1U << 3U, // Effects, filters and chroma key
    Masks = 1U << 4U,
    Animation = 1U << 5U,
    Speed = 1U << 6U,
    Audio = 1U << 7U, // Volume, pan, fades and voice settings
    TextStyle = 1U << 8U,
    Beauty = 1U << 9U, // Face retouch, body retouch and makeup
};
using ClipAttributeSet = std::uint32_t;

[[nodiscard]] constexpr ClipAttributeSet bit(ClipAttribute a) noexcept {
    return static_cast<ClipAttributeSet>(a);
}

// The settings of one clip, kept apart from the project so they survive edits of that clip.
struct ClipAttributes {
    Clip clip;
    std::optional<AudioClipSettings> audio; // Of the clip that plays the sound, maybe a linked one
    ClipAttributeSet available = 0;         // What this kind of clip has
    ClipAttributeSet changed = 0;           // The part of it that differs from a new clip
};

[[nodiscard]] Result<ClipAttributes> copyClipAttributes(const Project& project,
                                                        const SequenceId& sequenceId,
                                                        const ClipId& clipId);

// Overwrites the chosen settings of every clip in `targets` that has them, and leaves the others
// alone. Sound settings go to the clip that plays the target's sound. Returns the clips changed.
[[nodiscard]] Result<std::size_t> pasteClipAttributes(Project& project,
                                                      const SequenceId& sequenceId,
                                                      const std::vector<ClipId>& targets,
                                                      const ClipAttributes& attributes,
                                                      ClipAttributeSet chosen);

} // namespace cutpro::core
