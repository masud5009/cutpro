#include <cutpro/core/commands/template_commands.h>

#include <cutpro/core/model/design_catalog.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/timeline_ops.h>
#include <cutpro/core/timeline/transition_handle_validator.h>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <unordered_set>

namespace cutpro::core {

namespace {

struct SlotClipTarget {
    Sequence* seq = nullptr;
    Track* track = nullptr;
    Clip* clip = nullptr;
};

[[nodiscard]] SlotClipTarget findClipInProjectMut(Project& project, const ClipId& cid) noexcept {
    if (cid.empty()) {
        return {};
    }
    for (auto& [_, seq] : project.sequences) {
        for (Track& tr : seq.tracks) {
            for (Clip& c : tr.clips) {
                if (c.id == cid) {
                    return SlotClipTarget{&seq, &tr, &c};
                }
            }
        }
    }
    return {};
}

[[nodiscard]] std::string formatSeconds2dp(double sec) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2) << sec;
    return oss.str();
}

} // namespace

ReplacePlaceholderMediaCommand::ReplacePlaceholderMediaCommand(
    PlaceholderId slotId,
    AssetId existingAssetId,
    PlaceholderDurationPolicy durationPolicy)
    : slotId_(std::move(slotId)),
      targetAssetId_(std::move(existingAssetId)),
      durationPolicy_(durationPolicy) {}

ReplacePlaceholderMediaCommand::ReplacePlaceholderMediaCommand(
    PlaceholderId slotId,
    MediaAsset replacementAsset,
    PlaceholderDurationPolicy durationPolicy)
    : slotId_(std::move(slotId)),
      targetAssetId_(replacementAsset.id),
      inlineAsset_(std::move(replacementAsset)),
      durationPolicy_(durationPolicy) {}

Result<void> ReplacePlaceholderMediaCommand::execute(Project& project) {
    if (executedOnce_ && afterProject_.has_value()) {
        project = *afterProject_;
        return Result<void>::ok();
    }

    if (slotId_.empty() || targetAssetId_.empty()) {
        return Err(ErrorCode::InvalidArgument, "Placeholder slotId and assetId must be non-empty");
    }

    PlaceholderSlot* targetSlot = nullptr;
    for (PlaceholderSlot& s : project.templateManifest.placeholders) {
        if (s.id == slotId_) {
            targetSlot = &s;
            break;
        }
    }
    if (targetSlot == nullptr) {
        return Err(ErrorCode::NotFound,
                   "PlaceholderSlot '" + slotId_.value() + "' not found in TemplateManifest");
    }

    Project candidateProj = project;

    // Re-locate `targetSlot` inside `candidateProj`
    PlaceholderSlot* mutSlot = nullptr;
    for (PlaceholderSlot& s : candidateProj.templateManifest.placeholders) {
        if (s.id == slotId_) {
            mutSlot = &s;
            break;
        }
    }

    // Ensure replacement asset exists in `candidateProj.assets`
    if (inlineAsset_.has_value()) {
        candidateProj.assets[targetAssetId_] = *inlineAsset_;
    }
    const auto assetIt = candidateProj.assets.find(targetAssetId_);
    if (assetIt == candidateProj.assets.end()) {
        return Err(ErrorCode::NotFound,
                   "Replacement MediaAsset '" + targetAssetId_.value() + "' not found in Project");
    }
    const MediaAsset& newAsset = assetIt->second;

    // Collect primary bound clip + linked companion clips
    SlotClipTarget primary = findClipInProjectMut(candidateProj, mutSlot->boundClipId);
    if (primary.clip == nullptr || primary.track == nullptr || primary.seq == nullptr) {
        return Err(ErrorCode::NotFound,
                   "Bound placeholder clip '" + mutSlot->boundClipId.value() + "' not found");
    }

    std::vector<ClipId> allTargetClipIds{mutSlot->boundClipId};
    std::unordered_set<ClipId> seenIds{mutSlot->boundClipId};
    for (const ClipId& lcid : mutSlot->linkedClipIds) {
        if (seenIds.insert(lcid).second) {
            allTargetClipIds.push_back(lcid);
        }
    }
    if (primary.clip->linkGroupId.has_value()) {
        const auto members = findClipsInLinkGroup(*primary.seq, *primary.clip->linkGroupId);
        for (const ClipLocation& m : members) {
            if (seenIds.insert(m.clipId).second) {
                allTargetClipIds.push_back(m.clipId);
            }
        }
    }

    std::vector<SlotClipTarget> resolvedTargets;
    resolvedTargets.reserve(allTargetClipIds.size());
    for (const ClipId& cid : allTargetClipIds) {
        SlotClipTarget t = findClipInProjectMut(candidateProj, cid);
        if (t.clip == nullptr || t.track == nullptr) {
            continue;
        }
        if (t.track->locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot replace placeholder on locked track '" + t.track->id.value() + "'");
        }
        resolvedTargets.push_back(t);
    }

    // Validate primary track media compatibility (e.g. don't place audio-only file onto Video slot)
    const bool newHasVideo =
        newAsset.video.has_value() || newAsset.kind == MediaKind::Video ||
        newAsset.kind == MediaKind::VideoAudio || newAsset.kind == MediaKind::Image;
    const bool newHasAudio =
        newAsset.audio.has_value() || newAsset.kind == MediaKind::Audio ||
        newAsset.kind == MediaKind::VideoAudio;

    if (primary.track->type == TrackType::Video && !newHasVideo) {
        return Err(ErrorCode::InvalidArgument,
                   "Video placeholder slot '" + mutSlot->label +
                       "' requires a video or image asset");
    }
    if (primary.track->type == TrackType::Audio && !newHasAudio) {
        return Err(ErrorCode::InvalidArgument,
                   "Audio placeholder slot '" + mutSlot->label + "' requires an audio asset");
    }

    // Determine duration-mismatch handling (`TrimToSlot` vs `FitSpeedToSlot`)
    const Rational seqFps = primary.seq->frameRate;
    const RationalTime slotDuration = primary.clip->duration;
    const double slotDurSec = std::max(1e-6, slotDuration.toSecondsDouble());
    const bool slotIsFreeze = primary.clip->timeRemap.isFreezeFrame();
    const double existingRate =
        slotIsFreeze ? 1.0
                     : std::clamp(primary.clip->timeRemap.rate,
                                  TimeRemap::kMinConstantRate,
                                  TimeRemap::kMaxConstantRate);

    insufficientDurationWarning_ = false;
    warningMessage_.clear();
    appliedSpeedRate_ = existingRate;

    const bool assetHasFiniteDuration =
        (newAsset.kind != MediaKind::Image && newAsset.duration.isValid() &&
         newAsset.duration.value() > 0);

    if (durationPolicy_ == PlaceholderDurationPolicy::FitSpeedToSlot && assetHasFiniteDuration &&
        !slotIsFreeze) {
        const double rawFitRate = newAsset.duration.toSecondsDouble() / slotDurSec;
        appliedSpeedRate_ = std::clamp(
            rawFitRate, TimeRemap::kMinConstantRate, TimeRemap::kMaxConstantRate);
    } else if (durationPolicy_ == PlaceholderDurationPolicy::TrimToSlot && assetHasFiniteDuration &&
               !slotIsFreeze) {
        const double requiredSourceSec = slotDurSec * existingRate;
        const double availSourceSec = newAsset.duration.toSecondsDouble();
        if (availSourceSec + 1e-3 < requiredSourceSec) {
            insufficientDurationWarning_ = true;
            warningMessage_ = "Media '" + newAsset.name + "' (" +
                              formatSeconds2dp(availSourceSec) +
                              "s) is shorter than slot span (" +
                              formatSeconds2dp(requiredSourceSec) + "s)";
        }
    }

    // Apply asset replacement while preserving 100% of slot timing, Transform2D, Crop, opacity,
    // blendMode, filters/effects, ColorGrade, Masks, keyframes, and AudioClipSettings!
    std::unordered_set<Track*> touchedTracks;
    for (SlotClipTarget& target : resolvedTargets) {
        touchedTracks.insert(target.track);
        Clip& c = *target.clip;

        if (target.track->type == TrackType::Audio && !newHasAudio) {
            // Silent video / image dropped into a linked A/V slot: mute the companion audio clip
            // cleanly rather than failing track compatibility!
            c.audioSettings.muted = true;
            continue;
        }

        c.source = MediaClipSource{targetAssetId_};
        c.multicam.reset();
        if (!newAsset.name.empty()) {
            c.name = newAsset.name;
        }

        if (c.timeRemap.isFreezeFrame()) {
            const RationalTime zeroPts{0, seqFps};
            c.sourceIn = zeroPts;
            c.timeRemap.frozenSourceTime = zeroPts;
        } else {
            c.sourceIn = RationalTime{0, seqFps};
            if (durationPolicy_ == PlaceholderDurationPolicy::FitSpeedToSlot &&
                assetHasFiniteDuration) {
                c.timeRemap.mode = TimeRemapMode::Constant;
                c.timeRemap.rate = appliedSpeedRate_;
                c.timeRemap.constantSourceSpan = newAsset.duration;
            } else if (c.timeRemap.constantSourceSpan.has_value()) {
                const Rational rateRat =
                    Rational::fromDouble(appliedSpeedRate_, 1000000).valueOr(Rational{1, 1});
                c.timeRemap.constantSourceSpan =
                    c.duration.scaledBy(rateRat, RoundingMode::Nearest).valueOr(c.duration);
            }
        }
    }

    if (mutSlot->frame.has_value() && newHasVideo && newAsset.video.has_value() && newAsset.video->width > 0 &&
        newAsset.video->height > 0) {
        const bool turned = std::abs(newAsset.video->rotationDegrees % 180) == 90;
        const std::uint32_t w = turned ? newAsset.video->height : newAsset.video->width;
        const std::uint32_t h = turned ? newAsset.video->width : newAsset.video->height;
        fitPhotoToCell(*primary.clip, w, h, primary.seq->width, primary.seq->height, *mutSlot->frame, DesignShape::Rectangle, 0.0f);
        // A longer video starts a little later, so that transitions have moving pictures on both sides
        if (assetHasFiniteDuration && !slotIsFreeze && durationPolicy_ == PlaceholderDurationPolicy::TrimToSlot) {
            const double spare = newAsset.duration.toSecondsDouble() - slotDurSec * existingRate;
            const double before = std::clamp(spare * 0.5, 0.0, 0.5);
            primary.clip->sourceIn = RationalTime{std::llround(before * seqFps.toDouble()), seqFps};
        }
    }

    mutSlot->filled = true;

    // Re-validate transitions on all touched tracks (`TransitionHandleValidator` + `sanitizeTrackTransitions`)
    for (Track* trk : touchedTracks) {
        sanitizeTrackTransitions(*trk);
        for (const Transition& tr : trk->transitions) {
            const auto trVal =
                TransitionHandleValidator::validate(*trk, candidateProj.assets, tr, seqFps);
            if (trVal.usedInsufficientHandlesFallback && warningMessage_.empty()) {
                warningMessage_ = trVal.reason;
            }
        }
    }

    beforeProject_ = project;
    afterProject_ = candidateProj;
    project = std::move(candidateProj);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> ReplacePlaceholderMediaCommand::undo(Project& project) {
    if (!beforeProject_.has_value()) {
        return Err(ErrorCode::InvalidState, "ReplacePlaceholderMediaCommand was not executed");
    }
    project = *beforeProject_;
    return Result<void>::ok();
}

std::string ReplacePlaceholderMediaCommand::description() const {
    return "Replace Template Slot: " + slotId_.value();
}

} // namespace cutpro::core
