#include <cutpro/core/commands/color_grade_commands.h>

#include <cutpro/core/model/project.h>

#include <utility>

namespace cutpro::core {

namespace {

struct LocatedClip {
    Track* track = nullptr;
    Clip* clip = nullptr;
};

[[nodiscard]] LocatedClip locateClipInSequence(Project& project,
                                               const SequenceId& sequenceId,
                                               const ClipId& clipId) noexcept {
    const auto seqIt = project.sequences.find(sequenceId);
    if (seqIt == project.sequences.end()) {
        return {};
    }
    for (Track& tr : seqIt->second.tracks) {
        for (Clip& c : tr.clips) {
            if (c.id == clipId) {
                return LocatedClip{&tr, &c};
            }
        }
    }
    return {};
}

} // namespace

SetColorGradeCommand::SetColorGradeCommand(SequenceId sequenceId,
                                           ClipId clipId,
                                           ColorGrade newGrade,
                                           std::string mergeKey,
                                           std::string customDescription)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      newGrade_(std::move(newGrade)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(customDescription)) {}

Result<void> SetColorGradeCommand::execute(Project& project) {
    const LocatedClip loc = locateClipInSequence(project, sequenceId_, clipId_);
    if (loc.clip == nullptr || loc.track == nullptr) {
        return Err(ErrorCode::NotFound, "Target clip for SetColorGradeCommand not found");
    }
    if (loc.track->locked) {
        return Err(ErrorCode::InvalidState,
                   "Cannot modify ColorGrade on locked track '" + loc.track->name + "'");
    }

    if (!capturedPrevious_) {
        previousGrade_ = loc.clip->colorGrade;
        capturedPrevious_ = true;
    }
    loc.clip->colorGrade = newGrade_;
    return Result<void>::ok();
}

Result<void> SetColorGradeCommand::undo(Project& project) {
    if (!capturedPrevious_) {
        return Err(ErrorCode::InvalidState, "SetColorGradeCommand was never executed");
    }
    const LocatedClip loc = locateClipInSequence(project, sequenceId_, clipId_);
    if (loc.clip == nullptr || loc.track == nullptr) {
        return Err(ErrorCode::NotFound, "Target clip for SetColorGradeCommand undo not found");
    }
    if (loc.track->locked) {
        return Err(ErrorCode::InvalidState,
                   "Cannot undo ColorGrade on locked track '" + loc.track->name + "'");
    }

    loc.clip->colorGrade = previousGrade_;
    return Result<void>::ok();
}

std::string SetColorGradeCommand::description() const {
    return description_;
}

bool SetColorGradeCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const SetColorGradeCommand*>(&incoming);
    if (other == nullptr) {
        return false;
    }
    if (other->mergeKey_ != mergeKey_ || other->sequenceId_ != sequenceId_ ||
        other->clipId_ != clipId_) {
        return false;
    }
    newGrade_ = other->newGrade_;
    return true;
}

// ---- SetAssetsInputColorCommand ----

SetAssetsInputColorCommand::SetAssetsInputColorCommand(std::vector<AssetId> assetIds,
                                                       InputColorProfile newProfile,
                                                       std::string customDescription)
    : assetIds_(std::move(assetIds)),
      newProfile_(newProfile),
      description_(std::move(customDescription)) {
    if (description_.empty()) {
        description_ = (assetIds_.size() > 1U)
                           ? ("Set Input Color (" + std::to_string(assetIds_.size()) + " files)")
                           : std::string("Set Input Color");
    }
}

Result<void> SetAssetsInputColorCommand::execute(Project& project) {
    if (assetIds_.empty()) {
        return Err(ErrorCode::InvalidArgument, "No media files selected for SetAssetsInputColorCommand");
    }
    for (const AssetId& id : assetIds_) {
        if (!project.assets.contains(id)) {
            return Err(ErrorCode::NotFound, "Media file '" + id.value() + "' not found in project");
        }
    }

    if (!capturedPrevious_) {
        previous_.clear();
        previous_.reserve(assetIds_.size());
        for (const AssetId& id : assetIds_) {
            previous_.emplace_back(id, project.assets.at(id).inputColorProfile);
        }
        capturedPrevious_ = true;
    }

    for (const AssetId& id : assetIds_) {
        project.assets.at(id).inputColorProfile = newProfile_;
    }
    return Result<void>::ok();
}

Result<void> SetAssetsInputColorCommand::undo(Project& project) {
    if (!capturedPrevious_) {
        return Err(ErrorCode::InvalidState, "SetAssetsInputColorCommand was never executed");
    }
    for (const auto& [id, prevProfile] : previous_) {
        const auto it = project.assets.find(id);
        if (it == project.assets.end()) {
            return Err(ErrorCode::NotFound, "Media file '" + id.value() + "' missing during undo");
        }
        it->second.inputColorProfile = prevProfile;
    }
    return Result<void>::ok();
}

std::string SetAssetsInputColorCommand::description() const {
    return description_;
}

// ---- SetClipsInputColorCommand ----

namespace {

void applyInputColorPatch(ClipInputColorSettings& dst, const ClipInputColorPatch& p) noexcept {
    if (p.enabled.has_value()) {
        dst.enabled = *p.enabled;
    }
    if (p.setProfileOverride) {
        dst.profileOverride = p.profileOverride;
    }
    if (p.exposureEv.has_value()) {
        dst.exposureEv = std::clamp(*p.exposureEv, -6.0f, 6.0f);
    }
}

} // namespace

SetClipsInputColorCommand::SetClipsInputColorCommand(SequenceId sequenceId,
                                                     std::vector<ClipId> clipIds,
                                                     ClipInputColorPatch patch,
                                                     std::string mergeKey,
                                                     std::string customDescription)
    : sequenceId_(std::move(sequenceId)),
      clipIds_(std::move(clipIds)),
      patch_(std::move(patch)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(customDescription)) {}

Result<void> SetClipsInputColorCommand::execute(Project& project) {
    if (clipIds_.empty()) {
        return Err(ErrorCode::InvalidArgument, "No clips selected for SetClipsInputColorCommand");
    }
    for (const ClipId& cid : clipIds_) {
        const LocatedClip loc = locateClipInSequence(project, sequenceId_, cid);
        if (loc.clip == nullptr || loc.track == nullptr) {
            return Err(ErrorCode::NotFound, "Target clip for SetClipsInputColorCommand not found");
        }
        if (loc.track->locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot modify Input Color on locked track '" + loc.track->name + "'");
        }
    }

    if (!capturedPrevious_) {
        previous_.clear();
        previous_.reserve(clipIds_.size());
        for (const ClipId& cid : clipIds_) {
            const LocatedClip loc = locateClipInSequence(project, sequenceId_, cid);
            previous_.emplace_back(cid, loc.clip->inputColor);
        }
        capturedPrevious_ = true;
    }

    for (std::size_t i = 0; i < clipIds_.size(); ++i) {
        const LocatedClip loc = locateClipInSequence(project, sequenceId_, clipIds_[i]);
        ClipInputColorSettings next = previous_[i].second;
        applyInputColorPatch(next, patch_);
        loc.clip->inputColor = next;
    }
    return Result<void>::ok();
}

Result<void> SetClipsInputColorCommand::undo(Project& project) {
    if (!capturedPrevious_) {
        return Err(ErrorCode::InvalidState, "SetClipsInputColorCommand was never executed");
    }
    for (const auto& [cid, prev] : previous_) {
        const LocatedClip loc = locateClipInSequence(project, sequenceId_, cid);
        if (loc.clip == nullptr || loc.track == nullptr) {
            return Err(ErrorCode::NotFound, "Target clip for SetClipsInputColorCommand undo not found");
        }
        if (loc.track->locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot undo Input Color on locked track '" + loc.track->name + "'");
        }
    }
    for (const auto& [cid, prev] : previous_) {
        const LocatedClip loc = locateClipInSequence(project, sequenceId_, cid);
        loc.clip->inputColor = prev;
    }
    return Result<void>::ok();
}

std::string SetClipsInputColorCommand::description() const {
    return description_;
}

bool SetClipsInputColorCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const SetClipsInputColorCommand*>(&incoming);
    if (other == nullptr || other->mergeKey_ != mergeKey_ || other->sequenceId_ != sequenceId_ ||
        other->clipIds_ != clipIds_) {
        return false;
    }
    if (other->patch_.enabled.has_value()) {
        patch_.enabled = other->patch_.enabled;
    }
    if (other->patch_.setProfileOverride) {
        patch_.setProfileOverride = true;
        patch_.profileOverride = other->patch_.profileOverride;
    }
    if (other->patch_.exposureEv.has_value()) {
        patch_.exposureEv = other->patch_.exposureEv;
    }
    return true;
}

} // namespace cutpro::core
