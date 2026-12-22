#include <cutpro/core/model/project.h>

#include <unordered_map>
#include <unordered_set>

namespace cutpro::core {

namespace {

bool isReachableDfs(const SequenceMap& sequences,
                    const SequenceId& currentId,
                    const SequenceId& targetId,
                    std::unordered_set<SequenceId>& visited) {
    if (currentId == targetId) {
        return true;
    }
    if (!visited.insert(currentId).second) {
        return false;
    }

    const auto seqIt = sequences.find(currentId);
    if (seqIt == sequences.end()) {
        return false;
    }

    for (const Track& track : seqIt->second.tracks) {
        for (const Clip& clip : track.clips) {
            if (const auto* seqSrc = std::get_if<SequenceClipSource>(&clip.source)) {
                if (isReachableDfs(sequences, seqSrc->sequenceId, targetId, visited)) {
                    return true;
                }
            }
        }
    }
    return false;
}

enum class VisitColor : std::uint8_t {
    White = 0,
    Gray = 1,
    Black = 2,
};

Result<void> validateNodeDfs(const SequenceMap& sequences,
                             const SequenceId& seqId,
                             std::unordered_map<SequenceId, VisitColor>& colors) {
    colors[seqId] = VisitColor::Gray;

    const auto seqIt = sequences.find(seqId);
    if (seqIt == sequences.end()) {
        return Err(ErrorCode::NotFound, "Referenced nested sequence '" + seqId.value() + "' does not exist");
    }

    for (const Track& track : seqIt->second.tracks) {
        for (const Clip& clip : track.clips) {
            const auto* seqSrc = std::get_if<SequenceClipSource>(&clip.source);
            if (seqSrc == nullptr) {
                continue;
            }
            if (!sequences.contains(seqSrc->sequenceId)) {
                return Err(ErrorCode::NotFound,
                           "Clip '" + clip.id.value() + "' references missing nested sequence '" +
                               seqSrc->sequenceId.value() + "'");
            }

            const VisitColor childColor = colors[seqSrc->sequenceId];
            if (childColor == VisitColor::Gray) {
                return Err(ErrorCode::CycleDetected,
                           "Nested sequence cycle detected involving '" + seqId.value() +
                               "' -> '" + seqSrc->sequenceId.value() + "'");
            }
            if (childColor == VisitColor::White) {
                const auto subRes = validateNodeDfs(sequences, seqSrc->sequenceId, colors);
                if (!subRes) {
                    return subRes;
                }
            }
        }
    }

    colors[seqId] = VisitColor::Black;
    return Result<void>::ok();
}

} // namespace

bool Project::wouldCreateCycle(const SequenceId& hostSequenceId,
                               const SequenceId& candidateNestedSequenceId) const {
    if (hostSequenceId == candidateNestedSequenceId) {
        return true;
    }
    std::unordered_set<SequenceId> visited;
    return isReachableDfs(sequences, candidateNestedSequenceId, hostSequenceId, visited);
}

Result<void> Project::validateSequenceGraph() const {
    if (activeSequenceId.has_value() && !sequences.contains(*activeSequenceId)) {
        return Err(ErrorCode::NotFound,
                   "Active sequence '" + activeSequenceId->value() + "' not found in project");
    }

    std::unordered_map<SequenceId, VisitColor> colors;
    colors.reserve(sequences.size());

    for (const auto& [seqId, _] : sequences) {
        if (colors[seqId] == VisitColor::White) {
            const auto res = validateNodeDfs(sequences, seqId, colors);
            if (!res) {
                return res;
            }
        }
    }
    return Result<void>::ok();
}

} // namespace cutpro::core
