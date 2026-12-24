#include <cutpro/core/commands/marker_commands.h>

#include <algorithm>
#include <utility>

namespace cutpro::core {

namespace {

void sortMarkers(Sequence& seq) {
    std::stable_sort(seq.markers.begin(), seq.markers.end(), [](const TimelineMarker& a, const TimelineMarker& b) {
        return a.time < b.time;
    });
}

[[nodiscard]] Result<RationalTime> onFrame(const Sequence& seq, const RationalTime& time) {
    if (!time.isValid() || time.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "A marker needs a time on the timeline");
    }
    return time.rescaledTo(seq.frameRate);
}

[[nodiscard]] Result<Sequence*> sequenceOf(Project& project, const SequenceId& id) {
    const auto it = project.sequences.find(id);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + id.value() + "' not found");
    }
    return &it->second;
}

} // namespace

TimelineMarker* findMarker(Sequence& seq, const MarkerId& id) noexcept {
    const auto it = std::find_if(
        seq.markers.begin(), seq.markers.end(), [&](const TimelineMarker& m) { return m.id == id; });
    return it != seq.markers.end() ? &*it : nullptr;
}

Result<MarkerId> addMarker(Sequence& seq, const RationalTime& time, MarkerColor color) {
    const auto at = onFrame(seq, time);
    if (!at) return Err(at.error().code, at.error().message);
    for (const TimelineMarker& m : seq.markers) {
        if (m.time == at.value()) {
            return m.id;
        }
    }
    if (seq.markers.size() >= TimelineMarker::kMaxPerSequence) {
        return Err(ErrorCode::OutOfRange,
                   "A timeline holds up to " + std::to_string(TimelineMarker::kMaxPerSequence) + " markers");
    }
    TimelineMarker marker;
    for (std::size_t n = 1; marker.id.empty(); ++n) {
        const MarkerId candidate{"marker_" + std::to_string(n)};
        if (findMarker(seq, candidate) == nullptr) {
            marker.id = candidate;
        }
    }
    marker.time = at.value();
    marker.color = color;
    const MarkerId id = marker.id;
    seq.markers.push_back(std::move(marker));
    sortMarkers(seq);
    return id;
}

Result<void> moveMarker(Sequence& seq, const MarkerId& id, const RationalTime& time) {
    const auto at = onFrame(seq, time);
    if (!at) return Err(at.error().code, at.error().message);
    if (findMarker(seq, id) == nullptr) {
        return Err(ErrorCode::NotFound, "Marker '" + id.value() + "' not found");
    }
    std::erase_if(seq.markers, [&](const TimelineMarker& m) { return m.id != id && m.time == at.value(); });
    findMarker(seq, id)->time = at.value();
    sortMarkers(seq);
    return Result<void>::ok();
}

Result<void> removeMarker(Sequence& seq, const MarkerId& id) {
    if (std::erase_if(seq.markers, [&](const TimelineMarker& m) { return m.id == id; }) == 0) {
        return Err(ErrorCode::NotFound, "Marker '" + id.value() + "' not found");
    }
    return Result<void>::ok();
}

const TimelineMarker* nextMarker(const Sequence& seq, const RationalTime& time) noexcept {
    const auto it = std::find_if(
        seq.markers.begin(), seq.markers.end(), [&](const TimelineMarker& m) { return m.time > time; });
    return it != seq.markers.end() ? &*it : nullptr;
}

const TimelineMarker* previousMarker(const Sequence& seq, const RationalTime& time) noexcept {
    const auto it = std::find_if(
        seq.markers.rbegin(), seq.markers.rend(), [&](const TimelineMarker& m) { return m.time < time; });
    return it != seq.markers.rend() ? &*it : nullptr;
}

EditMarkersCommand::EditMarkersCommand(SequenceId sequenceId,
                                       std::string description,
                                       Edit edit,
                                       std::string mergeKey)
    : sequenceId_(std::move(sequenceId)),
      description_(std::move(description)),
      edit_(std::move(edit)),
      mergeKey_(std::move(mergeKey)) {}

Result<void> EditMarkersCommand::execute(Project& project) {
    const auto seq = sequenceOf(project, sequenceId_);
    if (!seq) return Err(seq.error().code, seq.error().message);
    std::vector<TimelineMarker>& markers = (*seq)->markers;
    if (after_.has_value()) {
        markers = *after_;
        return Result<void>::ok();
    }
    before_ = markers;
    if (const auto done = edit_(**seq); !done) {
        markers = before_;
        return done;
    }
    after_ = markers;
    edit_ = nullptr;
    return Result<void>::ok();
}

Result<void> EditMarkersCommand::undo(Project& project) {
    const auto seq = sequenceOf(project, sequenceId_);
    if (!seq) return Err(seq.error().code, seq.error().message);
    if (!after_.has_value()) {
        return Err(ErrorCode::InvalidState, "Marker edit was not executed");
    }
    (*seq)->markers = before_;
    return Result<void>::ok();
}

bool EditMarkersCommand::tryMergeWith(const ICommand& incoming) {
    const auto* next = dynamic_cast<const EditMarkersCommand*>(&incoming);
    if (next == nullptr || mergeKey_.empty() || next->mergeKey_ != mergeKey_ ||
        next->sequenceId_ != sequenceId_) {
        return false;
    }
    after_ = next->after_;
    return true;
}

} // namespace cutpro::core
