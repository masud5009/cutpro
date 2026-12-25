#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/media_asset.h>
#include <cutpro/core/model/project.h>

#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

// ---- Marks ------------------------------------------------------------------------------------

// How long a file plays in the source monitor. Pictures have no length, so they get 5 seconds.
[[nodiscard]] RationalTime sourceLength(const MediaAsset& asset);

// Frames per second in which the source is stepped through and marked
[[nodiscard]] Rational sourceRate(const MediaAsset& asset, const Rational& otherwise);

// The part between the marks of the file, or up to its ends where a mark is missing. Never empty.
[[nodiscard]] TimeRange markedRange(const MediaAsset& asset);

// Sets the marks of a file in the media panel. The out mark is where the part ends, so the first
// moment that is not used anymore. A mark that would leave nothing in between drops the other one.
class SetSourceMarksCommand final : public ICommand {
public:
    SetSourceMarksCommand(AssetId assetId, std::optional<RationalTime> in, std::optional<RationalTime> out);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override { return "Mark Source"; }

private:
    AssetId assetId_;
    std::optional<RationalTime> in_;
    std::optional<RationalTime> out_;
    std::optional<RationalTime> inBefore_;
    std::optional<RationalTime> outBefore_;
};

// ---- Placing a source on the timeline ---------------------------------------------------------

enum class SourceEditMode : std::uint8_t {
    Insert = 0,    // Moves everything after it to the right
    Overwrite = 1, // Takes the place of what is there
};

struct SourcePlacement {
    TrackId trackId;
    Clip clip;
};

// Puts the picture and the sound of one source on their tracks. All clips start together and are
// equally long. Insert moves the target tracks and every track with sync lock by the same time, and
// cuts the clips that lie across the start. Locked tracks stay as they are. If something does not
// fit, the project is left unchanged.
[[nodiscard]] Result<void> placeSource(Project& project,
                                       const SequenceId& sequenceId,
                                       SourceEditMode mode,
                                       const std::vector<SourcePlacement>& placements);

class PlaceSourceCommand final : public ICommand {
public:
    PlaceSourceCommand(SequenceId sequenceId, SourceEditMode mode, std::vector<SourcePlacement> placements);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    struct ChangedTrack {
        std::size_t index = 0;
        Track before;
        Track after;
    };

    SequenceId sequenceId_;
    SourceEditMode mode_;
    std::vector<SourcePlacement> placements_;
    std::vector<ChangedTrack> changed_;
    bool executedOnce_ = false;
};

// ---- Source monitor ---------------------------------------------------------------------------

// A project with nothing but this file in it, so that the source monitor can use the same drawing,
// decoding and mixing as the timeline. Its canvas is as large as the picture, up to 1920 pixels.
[[nodiscard]] Project makeSourceMonitor(const MediaAsset& asset, const Rational& otherwise);

// The sequence id in projects made by `makeSourceMonitor`
[[nodiscard]] const SequenceId& sourceMonitorSequenceId();

} // namespace cutpro::core
