#include <cutpro/core/timeline/span_fingerprint.h>

#include <cutpro/core/serialization/project_serializer.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <set>
#include <variant>
#include <vector>

namespace cutpro::core {

namespace {

// Goes up when the program draws the same timeline differently than before
constexpr int kLook = 1;

[[nodiscard]] Clip visibleOnly(const Clip& clip) {
    Clip out = clip;
    out.name.clear();
    out.linkGroupId.reset();
    out.audioSettings = AudioClipSettings{};
    out.multicam.reset();
    return out;
}

class Collector {
public:
    // Without a span the whole sequence counts
    void add(const SequenceSnapshot& from, const std::optional<TimeRange>& range) {
        if (project.sequences.contains(from.id())) {
            return;
        }
        project.sequences.emplace(from.id(), Sequence{}); // Marks it as begun

        Sequence out;
        out.id = from.id();
        out.frameRate = from.frameRate();
        out.width = from.width();
        out.height = from.height();
        out.defaultScalingMode = from.defaultScalingMode();
        out.background = from.background();
        out.colorSpace = from.colorSpace();
        for (const TrackSnapshot& track : from.tracks()) {
            if (track.type() == TrackType::Audio || !track.visible()) {
                continue;
            }
            Track kept;
            kept.id = track.id();
            kept.type = track.type();
            kept.muted = track.muted();
            kept.blendMode = track.blendMode();
            kept.opacity = track.opacity();

            std::set<ClipId> wanted;
            for (const Clip& clip : track.clips()) {
                if (!range.has_value() || clip.timelineRange().overlaps(*range)) {
                    wanted.insert(clip.id);
                }
            }
            for (const Transition& transition : track.transitions()) {
                if (wanted.contains(transition.fromClipId) || wanted.contains(transition.toClipId)) {
                    kept.transitions.push_back(transition);
                }
            }
            for (const Transition& transition : kept.transitions) {
                wanted.insert(transition.fromClipId);
                wanted.insert(transition.toClipId);
            }
            for (const Clip& clip : track.clips()) {
                if (wanted.contains(clip.id)) {
                    kept.clips.push_back(visibleOnly(clip));
                    use(from, clip);
                }
            }
            kept.captionCues = track.captionCues();
            if (!kept.clips.empty() || !kept.captionCues.empty()) {
                out.tracks.push_back(std::move(kept));
            }
        }
        project.sequences[from.id()] = std::move(out);
    }

    Project project;
    std::string extra; // Of clips that count although they are elsewhere

private:
    void use(const SequenceSnapshot& from, const Clip& clip) {
        if (const auto* media = std::get_if<MediaClipSource>(&clip.source)) {
            addAsset(from, media->assetId);
        } else if (const auto* sticker = std::get_if<StickerClipSource>(&clip.source)) {
            addAsset(from, sticker->stickerAssetId);
        } else if (const auto* nested = std::get_if<SequenceClipSource>(&clip.source)) {
            if (const auto inner = from.findNestedSequence(nested->sequenceId)) {
                add(*inner, std::nullopt);
            }
        }
        if (clip.follow.has_value()) {
            if (const auto target = from.findClip(clip.follow->videoClipId)) {
                if (const auto text = serializeClipToJson(visibleOnly(*target->clip), -1)) {
                    extra += *text;
                }
            }
        }
    }

    void addAsset(const SequenceSnapshot& from, const AssetId& id) {
        const MediaAsset* asset = from.findAsset(id);
        if (asset == nullptr || project.assets.contains(id)) {
            return;
        }
        MediaAsset kept = *asset;
        kept.name.clear();
        kept.licenseNote.clear();
        kept.folderId = MediaFolderId{};
        kept.beats.reset();
        kept.markIn.reset();
        kept.markOut.reset();
        kept.proxy = ProxyInfo{};
        const auto [size, ticks] = captureMediaFileSignature(asset->filePath);
        extra += std::to_string(size) + "/" + std::to_string(ticks) + ";";
        project.assets.emplace(id, std::move(kept));
    }
};

[[nodiscard]] std::uint64_t mix(std::uint64_t hash, std::string_view text) noexcept {
    for (const char c : text) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
    }
    return hash;
}

} // namespace

std::string spanFingerprint(const SequenceSnapshot& sequence, const FrameSpan& span, bool fromProxies) {
    const Rational fps = sequence.frameRate();
    if (span.count <= 0 || fps.num <= 0) {
        return {};
    }
    Collector all;
    all.project.name.clear();
    all.add(sequence, TimeRange{RationalTime{span.first, fps}, RationalTime{span.count, fps}});
    all.project.activeSequenceId = sequence.id();
    all.project.templateManifest = sequence.templateManifest(); // Empty places are drawn too
    const auto text = serializeProjectToJson(all.project, -1);
    if (!text) {
        return {};
    }
    std::uint64_t hash = mix(14695981039346656037ULL, std::to_string(kLook) + "|" + std::to_string(span.first) + "|" +
                                                          std::to_string(span.count) + "|");
    hash = mix(mix(hash, *text), all.extra);
    if (fromProxies) {
        hash = mix(hash, "|small copies");
    }
    std::array<char, 17> out{};
    std::snprintf(out.data(), out.size(), "%016llx", static_cast<unsigned long long>(hash));
    return std::string(out.data(), 16);
}

} // namespace cutpro::core
