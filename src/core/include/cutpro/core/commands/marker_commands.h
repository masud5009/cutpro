#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/project.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

// Every function keeps the list sorted by time with at most one marker per frame.

// Returns the id of the new marker, or of the one that already is on that frame.
[[nodiscard]] Result<MarkerId> addMarker(Sequence& seq, const RationalTime& time, MarkerColor color);
// Moves a marker. One that is already on that frame gives way.
[[nodiscard]] Result<void> moveMarker(Sequence& seq, const MarkerId& id, const RationalTime& time);
[[nodiscard]] Result<void> removeMarker(Sequence& seq, const MarkerId& id);
[[nodiscard]] TimelineMarker* findMarker(Sequence& seq, const MarkerId& id) noexcept;

// The nearest marker strictly after (or before) `time`.
[[nodiscard]] const TimelineMarker* nextMarker(const Sequence& seq, const RationalTime& time) noexcept;
[[nodiscard]] const TimelineMarker* previousMarker(const Sequence& seq, const RationalTime& time) noexcept;

// Any change to the markers of a sequence as one undo step. Steps in a row with the same
// `mergeKey`, such as one drag, become one.
class EditMarkersCommand final : public ICommand {
public:
    using Edit = std::function<Result<void>(Sequence&)>;

    EditMarkersCommand(SequenceId sequenceId, std::string description, Edit edit, std::string mergeKey = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override { return description_; }
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    std::string description_;
    Edit edit_;
    std::string mergeKey_;
    std::vector<TimelineMarker> before_;
    std::optional<std::vector<TimelineMarker>> after_;
};

} // namespace cutpro::core
