#include <cutpro/core/commands/vfx_and_scene_commands.h>

#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <algorithm>
#include <cmath>

namespace cutpro::core {

AutoSplitScenesCommand::AutoSplitScenesCommand(SequenceId sequenceId,
                                               ClipId clipId,
                                               std::vector<RationalTime> timelineCutPoints,
                                               bool splitLinkedClips,
                                               std::size_t* outAppliedCutCount)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      timelineCutPoints_(std::move(timelineCutPoints)),
      splitLinkedClips_(splitLinkedClips),
      outAppliedCutCount_(outAppliedCutCount) {}

Result<void> AutoSplitScenesCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    Sequence& seq = seqIt->second;

    if (!builtOnce_) {
        const auto locOpt = findClipInSequence(seq, clipId_);
        if (!locOpt.has_value()) {
            return Err(ErrorCode::NotFound, "Clip '" + clipId_.value() + "' not found for scene split");
        }
        if (seq.tracks[locOpt->trackIndex].locked) {
            return Err(ErrorCode::InvalidState, "Cannot split scenes on a locked track");
        }

        const Clip origClip = seq.tracks[locOpt->trackIndex].clips[locOpt->clipIndex];
        const Rational fps = seq.frameRate;
        const RationalTime minSegment{2, fps};
        const RationalTime minAllowed =
            (origClip.timelineStart + minSegment).rescaledTo(fps, RoundingMode::Ceil);
        const RationalTime maxAllowed =
            (origClip.timelineRange().end() - minSegment).rescaledTo(fps, RoundingMode::Floor);

        std::vector<RationalTime> validCuts;
        validCuts.reserve(timelineCutPoints_.size());
        for (const RationalTime& rawCut : timelineCutPoints_) {
            if (!rawCut.isValid()) {
                continue;
            }
            const RationalTime snapped = rawCut.rescaledTo(fps, RoundingMode::Nearest);
            if (snapped >= minAllowed && snapped <= maxAllowed) {
                validCuts.push_back(snapped);
            }
        }

        std::sort(validCuts.begin(), validCuts.end());
        std::vector<RationalTime> dedupCuts;
        for (const RationalTime& ct : validCuts) {
            if (dedupCuts.empty() || (ct - dedupCuts.back()) >= minSegment) {
                dedupCuts.push_back(ct);
            }
        }

        if (dedupCuts.empty()) {
            return Err(ErrorCode::InvalidState,
                       "No scene cut boundaries fell strictly inside the selected clip");
        }

        previousTracks_ = seq.tracks;
        Project tempProj = project;

        // Split from RIGHT to LEFT so `clipId_` remains the left piece for all remaining cuts!
        SplitClipOptions splitOpts;
        splitOpts.splitLinkedClips = splitLinkedClips_;
        std::size_t applied = 0;

        for (auto it = dedupCuts.rbegin(); it != dedupCuts.rend(); ++it) {
            const auto res = splitClip(tempProj, sequenceId_, clipId_, *it, splitOpts);
            if (res.hasValue()) {
                ++applied;
            }
        }

        if (applied == 0U) {
            return Err(ErrorCode::InvalidState, "Failed to apply scene split cuts");
        }

        appliedCutCount_ = applied;
        nextTracks_ = std::move(tempProj.sequences.at(sequenceId_).tracks);
        builtOnce_ = true;
    }

    seq.tracks = nextTracks_;
    if (outAppliedCutCount_ != nullptr) {
        *outAppliedCutCount_ = appliedCutCount_;
    }
    return Result<void>::ok();
}

Result<void> AutoSplitScenesCommand::undo(Project& project) {
    if (!builtOnce_) {
        return Err(ErrorCode::InvalidState,
                   "Cannot undo AutoSplitScenesCommand before execute()");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    seqIt->second.tracks = previousTracks_;
    return Result<void>::ok();
}

std::string AutoSplitScenesCommand::description() const {
    return "Auto Split Scenes";
}

SetClipStabilizationCommand::SetClipStabilizationCommand(SequenceId sequenceId,
                                                         ClipId clipId,
                                                         StabilizationSettings settings,
                                                         std::string mergeKey,
                                                         std::string desc)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      nextSettings_(std::move(settings)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(desc)) {}

Result<void> SetClipStabilizationCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    Sequence& seq = seqIt->second;
    const auto locOpt = findClipInSequence(seq, clipId_);
    if (!locOpt.has_value()) {
        return Err(ErrorCode::NotFound, "Clip '" + clipId_.value() + "' not found");
    }
    if (seq.tracks[locOpt->trackIndex].locked) {
        return Err(ErrorCode::InvalidState, "Cannot modify stabilization on locked track");
    }

    Clip& clip = seq.tracks[locOpt->trackIndex].clips[locOpt->clipIndex];
    if (!previousSettings_.has_value()) {
        previousSettings_ = clip.stabilization;
    }

    StabilizationSettings sanitized = nextSettings_;
    sanitized.smoothness = std::clamp(sanitized.smoothness, 0.0f, 1.0f);
    sanitized.maxAutoCrop = std::clamp(sanitized.maxAutoCrop, 0.0f, 0.35f);
    clip.stabilization = std::move(sanitized);
    return Result<void>::ok();
}

Result<void> SetClipStabilizationCommand::undo(Project& project) {
    if (!previousSettings_.has_value()) {
        return Err(ErrorCode::InvalidState,
                   "Cannot undo SetClipStabilizationCommand before execute()");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    Sequence& seq = seqIt->second;
    const auto locOpt = findClipInSequence(seq, clipId_);
    if (!locOpt.has_value()) {
        return Err(ErrorCode::NotFound, "Clip '" + clipId_.value() + "' not found");
    }
    seq.tracks[locOpt->trackIndex].clips[locOpt->clipIndex].stabilization = *previousSettings_;
    return Result<void>::ok();
}

std::string SetClipStabilizationCommand::description() const {
    return description_;
}

bool SetClipStabilizationCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const SetClipStabilizationCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ || other->clipId_ != clipId_ ||
        other->mergeKey_ != mergeKey_) {
        return false;
    }
    nextSettings_ = other->nextSettings_;
    return true;
}

SetClipSmartVideoCommand::SetClipSmartVideoCommand(SequenceId sequenceId,
                                                   ClipId clipId,
                                                   Settings settings,
                                                   std::string mergeKey,
                                                   std::string description)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      next_(std::move(settings)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(description)) {
    if (auto* camera = std::get_if<ReframeSettings>(&next_)) {
        camera->smoothness = std::clamp(camera->smoothness, 0.0f, 1.0f);
        camera->zoom = std::clamp(camera->zoom, 1.0f, ReframeSettings::kMaxZoom);
    } else if (auto* cleanup = std::get_if<VideoCleanupSettings>(&next_)) {
        cleanup->noiseReduction = std::clamp(cleanup->noiseReduction, 0.0f, 1.0f);
        cleanup->deflickerStrength = std::clamp(cleanup->deflickerStrength, 0.0f, 1.0f);
    } else if (auto* removal = std::get_if<ObjectRemovalSettings>(&next_)) {
        sanitizeObjectRemovalSettings(*removal);
    } else if (auto* beauty = std::get_if<VideoBeautySettings>(&next_)) {
        sanitizeVideoBeautySettings(*beauty);
    } else if (auto* relight = std::get_if<VideoRelightSettings>(&next_)) {
        sanitizeVideoRelightSettings(*relight);
    }
}

Result<void> SetClipSmartVideoCommand::apply(Project& project, const Settings& settings) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    const auto at = findClipInSequence(seqIt->second, clipId_);
    if (!at.has_value()) {
        return Err(ErrorCode::NotFound, "Clip '" + clipId_.value() + "' not found");
    }
    Track& track = seqIt->second.tracks[at->trackIndex];
    if (track.locked) {
        return Err(ErrorCode::InvalidState, "Track '" + track.name + "' is locked");
    }
    Clip& clip = track.clips[at->clipIndex];
    if (const auto* camera = std::get_if<ReframeSettings>(&settings)) {
        if (!previous_.has_value()) previous_ = clip.reframe;
        clip.reframe = *camera;
    } else if (const auto* cleanup = std::get_if<VideoCleanupSettings>(&settings)) {
        if (!previous_.has_value()) previous_ = clip.cleanup;
        clip.cleanup = *cleanup;
    } else if (const auto* removal = std::get_if<ObjectRemovalSettings>(&settings)) {
        if (!previous_.has_value()) previous_ = clip.objectRemoval;
        clip.objectRemoval = *removal;
    } else if (const auto* beauty = std::get_if<VideoBeautySettings>(&settings)) {
        if (!previous_.has_value()) previous_ = clip.beauty;
        clip.beauty = *beauty;
    } else if (const auto* relight = std::get_if<VideoRelightSettings>(&settings)) {
        if (!previous_.has_value()) previous_ = clip.relight;
        clip.relight = *relight;
    }
    return Result<void>::ok();
}

Result<void> SetClipSmartVideoCommand::execute(Project& project) {
    return apply(project, next_);
}

Result<void> SetClipSmartVideoCommand::undo(Project& project) {
    if (!previous_.has_value()) {
        return Err(ErrorCode::InvalidState, "Edit was not executed");
    }
    return apply(project, *previous_);
}

bool SetClipSmartVideoCommand::tryMergeWith(const ICommand& incoming) {
    const auto* other = dynamic_cast<const SetClipSmartVideoCommand*>(&incoming);
    if (mergeKey_.empty() || other == nullptr || other->mergeKey_ != mergeKey_ || other->clipId_ != clipId_ ||
        other->sequenceId_ != sequenceId_ || other->next_.index() != next_.index()) {
        return false;
    }
    next_ = other->next_;
    return true;
}

} // namespace cutpro::core
