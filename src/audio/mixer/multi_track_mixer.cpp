#include <cutpro/audio/mixer/multi_track_mixer.h>

#include <cutpro/audio/mixer/audio_clip_decoder.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <list>
#include <numbers>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <variant>

namespace cutpro::audio {

namespace {

[[nodiscard]] float dbToLinear(float db) noexcept {
    if (!std::isfinite(db) || db <= -100.0f) {
        return 0.0f;
    }
    return std::pow(10.0f, db / 20.0f);
}

// Equal-power pan law for clip panning (`pan` in [-1..+1]):
//   pan = -1 -> (1.0, 0.0)
//   pan =  0 -> (sqrt(2)/2, sqrt(2)/2)  [constant acoustic power L^2 + R^2 = 1]
//   pan = +1 -> (0.0, 1.0)
[[nodiscard]] std::pair<float, float> equalPowerClipPanGains(float pan) noexcept {
    const float clamped = std::clamp(std::isfinite(pan) ? pan : 0.0f, -1.0f, 1.0f);
    const float angle = (clamped + 1.0f) * (std::numbers::pi_v<float> * 0.25f);
    return {std::cos(angle), std::sin(angle)};
}

// Unity-center stereo balance for Track & Master channel strips so default `pan = 0` is 1.0x pass-through.
[[nodiscard]] std::pair<float, float> stereoBusBalanceGains(float pan) noexcept {
    const float clamped = std::clamp(std::isfinite(pan) ? pan : 0.0f, -1.0f, 1.0f);
    if (std::abs(clamped) < 1e-6f) {
        return {1.0f, 1.0f};
    }
    if (clamped < 0.0f) {
        return {1.0f, std::cos(-clamped * (std::numbers::pi_v<float> * 0.5f))};
    }
    return {std::cos(clamped * (std::numbers::pi_v<float> * 0.5f)), 1.0f};
}

// Linear below 0.95; smooth tanh soft saturation above 0.95 into [-1.0, +1.0]; sanitizes NaN/Inf.
[[nodiscard]] float sanitizeAndSoftLimit(float x) noexcept {
    if (!std::isfinite(x)) {
        return 0.0f;
    }
    constexpr float kKnee = 0.95f;
    constexpr float kHeadroom = 0.05f;
    const float ax = std::abs(x);
    if (ax <= kKnee) {
        return x;
    }
    const float limited = kKnee + kHeadroom * std::tanh((ax - kKnee) / kHeadroom);
    const float clamped = std::min(limited, 1.0f);
    return (x < 0.0f) ? -clamped : clamped;
}

[[nodiscard]] std::string pathToUtf8Key(const std::filesystem::path& p) {
    const std::u8string u8 = p.lexically_normal().u8string();
    std::string out;
    out.reserve(u8.size());
    for (const char8_t c : u8) {
        out.push_back(static_cast<char>(c));
    }
    return out;
}

} // namespace

struct MultiTrackMixer::Impl {
    struct CachedDecoderEntry {
        std::unique_ptr<AudioClipDecoder> decoder;
        std::list<std::string>::iterator lruIt;
    };

    std::size_t maxDecoders = 12;
    AudioMediaPathResolver resolver;
    std::list<std::string> lruKeys;
    std::unordered_map<std::string, CachedDecoderEntry> decoderCache;

    Impl(std::size_t cap, AudioMediaPathResolver r)
        : maxDecoders(std::max<std::size_t>(1, cap)), resolver(std::move(r)) {}

    AudioClipDecoder* getOrOpenDecoder(const std::string& scopeKey,
                                       const core::ClipId& clipId,
                                       const std::filesystem::path& path,
                                       std::uint32_t sampleRate) {
        const std::string key = scopeKey + "|" + clipId.value() + "|" + pathToUtf8Key(path) + "|" +
                                std::to_string(sampleRate);
        if (const auto it = decoderCache.find(key); it != decoderCache.end()) {
            lruKeys.splice(lruKeys.begin(), lruKeys, it->second.lruIt);
            return it->second.decoder.get();
        }

        auto opened = AudioClipDecoder::open(path, sampleRate);
        if (!opened) {
            return nullptr;
        }

        while (decoderCache.size() >= maxDecoders && !lruKeys.empty()) {
            const std::string victim = lruKeys.back();
            lruKeys.pop_back();
            decoderCache.erase(victim);
        }

        lruKeys.push_front(key);
        AudioClipDecoder* rawPtr = opened.value().get();
        decoderCache.emplace(
            key, CachedDecoderEntry{std::move(opened.value()), lruKeys.begin()});
        return rawPtr;
    }

    void mixSequenceRecursive(const core::SequenceSnapshot& seq,
                              std::int64_t seqStartSample,
                              std::size_t frameCount,
                              std::uint32_t sampleRate,
                              float* outStereo,
                              int depth,
                              const std::string& scopePrefix) {
        std::memset(outStereo, 0, frameCount * 2U * sizeof(float));
        if (depth > 8 || frameCount == 0 || sampleRate == 0) {
            return;
        }

        const auto sr64 = static_cast<std::int64_t>(sampleRate);
        const core::TimeRange queryRange{
            core::RationalTime::fromSamples(seqStartSample, sr64),
            core::RationalTime::fromSamples(static_cast<std::int64_t>(frameCount), sr64),
        };

        // Identify linkGroupIds that have an explicit clip on an Audio track so embedded audio
        // on a linked Video track clip is not mixed twice.
        std::unordered_set<core::LinkGroupId> linkGroupsWithDedicatedAudioClip;
        bool anySoloTrack = false;
        for (const core::TrackSnapshot& track : seq.tracks()) {
            if (track.type() == core::TrackType::Caption) {
                continue;
            }
            if (track.solo()) {
                anySoloTrack = true;
            }
            if (track.type() == core::TrackType::Audio) {
                for (const core::Clip& c : track.clips()) {
                    if (c.linkGroupId.has_value()) {
                        linkGroupsWithDedicatedAudioClip.insert(*c.linkGroupId);
                    }
                }
            }
        }

        std::vector<float> clipRawBuf;
        std::vector<float> nestedScratch;

        for (const core::TrackSnapshot& track : seq.tracks()) {
            if (track.type() == core::TrackType::Caption) {
                continue;
            }
            if (anySoloTrack) {
                if (!track.solo() || track.muted()) {
                    continue;
                }
            } else if (track.muted()) {
                continue;
            }

            const auto activeClips = track.activeClipsInRange(queryRange);
            if (activeClips.empty()) {
                continue;
            }

            const core::RationalTime midSeqTime = core::RationalTime::fromSamples(
                seqStartSample + static_cast<std::int64_t>(frameCount / 2U), sr64);
            const float trackGain = dbToLinear(track.channelStrip().gainDb.evaluate(midSeqTime));
            const auto [trackBalL, trackBalR] =
                stereoBusBalanceGains(track.channelStrip().pan.evaluate(midSeqTime));
            if (trackGain <= 0.0f) {
                continue;
            }

            for (const core::Clip* clip : activeClips) {
                if (clip == nullptr || !clip->enabled || clip->audioSettings.muted) {
                    continue;
                }
                if (track.type() == core::TrackType::Video && clip->linkGroupId.has_value() &&
                    linkGroupsWithDedicatedAudioClip.contains(*clip->linkGroupId)) {
                    continue;
                }

                const std::int64_t clipStartSample =
                    clip->timelineStart.toSampleIndex(sr64, core::RoundingMode::Nearest);
                const std::int64_t clipDurSamples =
                    clip->duration.toSampleIndex(sr64, core::RoundingMode::Nearest);
                const std::int64_t clipEndSample = clipStartSample + clipDurSamples;
                if (clipDurSamples <= 0) {
                    continue;
                }

                const std::int64_t reqEndSample =
                    seqStartSample + static_cast<std::int64_t>(frameCount);
                const std::int64_t overlapStart = std::max(seqStartSample, clipStartSample);
                const std::int64_t overlapEnd = std::min(reqEndSample, clipEndSample);
                if (overlapEnd <= overlapStart) {
                    continue;
                }

                const auto overlapFrames = static_cast<std::size_t>(overlapEnd - overlapStart);
                const auto dstOffsetFrames = static_cast<std::size_t>(overlapStart - seqStartSample);
                const std::int64_t clipLocalStartSample = overlapStart - clipStartSample;

                const std::int64_t fadeInSamples = std::clamp<std::int64_t>(
                    clip->audioSettings.fadeInDuration.toSampleIndex(sr64, core::RoundingMode::Nearest),
                    0,
                    clipDurSamples);
                const std::int64_t fadeOutSamples = std::clamp<std::int64_t>(
                    clip->audioSettings.fadeOutDuration.toSampleIndex(sr64, core::RoundingMode::Nearest),
                    0,
                    clipDurSamples);
                const std::int64_t fadeOutStart = clipDurSamples - fadeOutSamples;

                // Determine constant speed factor (default 1.0x)
                double speedRate = 1.0;
                if (clip->timeRemap.mode == core::TimeRemapMode::Constant) {
                    speedRate = std::max(0.05, clip->timeRemap.rate);
                }
                const std::int64_t sourceInSample =
                    clip->sourceIn.toSampleIndex(sr64, core::RoundingMode::Nearest);

                // Fetch or synthesize clip's unattenuated stereo source samples into `nestedScratch`
                nestedScratch.assign(overlapFrames * 2U, 0.0f);
                bool hasAudioSamples = false;

                if (const auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip->source)) {
                    const core::MediaAsset* asset = seq.findAsset(mediaSrc->assetId);
                    if (asset != nullptr && asset->audio.has_value()) {
                        const std::filesystem::path mediaPath =
                            resolver ? resolver(*asset) : asset->filePath;
                        AudioClipDecoder* dec =
                            getOrOpenDecoder(scopePrefix, clip->id, mediaPath, sampleRate);
                        if (dec != nullptr) {
                            if (std::abs(speedRate - 1.0) < 1e-6 && !clip->timeRemap.reverse) {
                                const std::int64_t srcReadStart =
                                    sourceInSample + clipLocalStartSample;
                                hasAudioSamples = dec->readStereoFrames(
                                    srcReadStart, overlapFrames, nestedScratch.data());
                            } else {
                                // Constant speed resampling via linear fractional interpolation
                                const double firstSrcPos =
                                    static_cast<double>(sourceInSample) +
                                    static_cast<double>(clipLocalStartSample) * speedRate;
                                const double lastSrcPos =
                                    static_cast<double>(sourceInSample) +
                                    static_cast<double>(clipLocalStartSample +
                                                        static_cast<std::int64_t>(overlapFrames)) *
                                        speedRate;
                                const auto minSrcSample =
                                    static_cast<std::int64_t>(std::floor(std::min(firstSrcPos, lastSrcPos)));
                                const auto maxSrcSample =
                                    static_cast<std::int64_t>(std::ceil(std::max(firstSrcPos, lastSrcPos))) + 2;
                                const auto rawCount =
                                    static_cast<std::size_t>(std::max<std::int64_t>(2, maxSrcSample - minSrcSample));

                                clipRawBuf.resize(rawCount * 2U);
                                if (dec->readStereoFrames(minSrcSample, rawCount, clipRawBuf.data())) {
                                    hasAudioSamples = true;
                                    for (std::size_t i = 0; i < overlapFrames; ++i) {
                                        const double exactSrc =
                                            static_cast<double>(sourceInSample) +
                                            static_cast<double>(clipLocalStartSample +
                                                                static_cast<std::int64_t>(i)) *
                                                speedRate;
                                        const double rel = exactSrc - static_cast<double>(minSrcSample);
                                        const auto idx0 = static_cast<std::size_t>(
                                            std::clamp<std::int64_t>(static_cast<std::int64_t>(std::floor(rel)),
                                                                     0,
                                                                     static_cast<std::int64_t>(rawCount - 1)));
                                        const std::size_t idx1 = std::min(idx0 + 1U, rawCount - 1U);
                                        const auto frac = static_cast<float>(
                                            std::clamp(rel - static_cast<double>(idx0), 0.0, 1.0));
                                        nestedScratch[i * 2U + 0] =
                                            clipRawBuf[idx0 * 2U + 0] * (1.0f - frac) +
                                            clipRawBuf[idx1 * 2U + 0] * frac;
                                        nestedScratch[i * 2U + 1] =
                                            clipRawBuf[idx0 * 2U + 1] * (1.0f - frac) +
                                            clipRawBuf[idx1 * 2U + 1] * frac;
                                    }
                                }
                            }
                        }
                    }
                } else if (const auto* nestedSrc =
                               std::get_if<core::SequenceClipSource>(&clip->source)) {
                    if (const auto nestedSnap = seq.findNestedSequence(nestedSrc->sequenceId)) {
                        const std::int64_t nestedStart = sourceInSample + clipLocalStartSample;
                        mixSequenceRecursive(*nestedSnap,
                                             nestedStart,
                                             overlapFrames,
                                             sampleRate,
                                             nestedScratch.data(),
                                             depth + 1,
                                             scopePrefix + ">" + clip->id.value());
                        hasAudioSamples = true;
                    }
                }

                if (!hasAudioSamples) {
                    continue;
                }

                // Apply keyframed clip gain, equal-power pan, fade-in/out, and track bus in 64-sample sub-blocks
                constexpr std::size_t kSubBlock = 64;
                const bool animatedGain = clip->audioSettings.gainDb.isAnimated();
                const bool animatedPan = clip->audioSettings.pan.isAnimated();

                float staticClipGain = dbToLinear(clip->audioSettings.gainDb.staticValue());
                auto [staticPanL, staticPanR] =
                    equalPowerClipPanGains(clip->audioSettings.pan.staticValue());

                for (std::size_t pos = 0; pos < overlapFrames; pos += kSubBlock) {
                    const std::size_t count = std::min(kSubBlock, overlapFrames - pos);
                    float g0L = staticClipGain * staticPanL;
                    float g0R = staticClipGain * staticPanR;
                    float g1L = g0L;
                    float g1R = g0R;

                    if (animatedGain || animatedPan) {
                        const core::RationalTime t0 = core::RationalTime::fromSamples(
                            clipLocalStartSample + static_cast<std::int64_t>(pos), sr64);
                        const core::RationalTime t1 = core::RationalTime::fromSamples(
                            clipLocalStartSample + static_cast<std::int64_t>(pos + count), sr64);

                        const float cg0 = dbToLinear(clip->audioSettings.gainDb.evaluate(t0));
                        const float cg1 = dbToLinear(clip->audioSettings.gainDb.evaluate(t1));
                        const auto [p0L, p0R] =
                            equalPowerClipPanGains(clip->audioSettings.pan.evaluate(t0));
                        const auto [p1L, p1R] =
                            equalPowerClipPanGains(clip->audioSettings.pan.evaluate(t1));

                        g0L = cg0 * p0L;
                        g0R = cg0 * p0R;
                        g1L = cg1 * p1L;
                        g1R = cg1 * p1R;
                    }

                    const float invCount = 1.0f / static_cast<float>(count);
                    for (std::size_t s = 0; s < count; ++s) {
                        const float alpha = static_cast<float>(s) * invCount;
                        const float clipGainL = g0L + (g1L - g0L) * alpha;
                        const float clipGainR = g0R + (g1R - g0R) * alpha;

                        const std::int64_t localS =
                            clipLocalStartSample + static_cast<std::int64_t>(pos + s);
                        float fade = 1.0f;
                        if (fadeInSamples > 0 && localS < fadeInSamples) {
                            fade *= static_cast<float>(localS) / static_cast<float>(fadeInSamples);
                        }
                        if (fadeOutSamples > 0 && localS >= fadeOutStart) {
                            fade *= static_cast<float>(clipDurSamples - localS) /
                                    static_cast<float>(fadeOutSamples);
                        }
                        fade = std::clamp(fade, 0.0f, 1.0f);

                        const std::size_t srcIdx = (pos + s) * 2U;
                        const std::size_t dstIdx = (dstOffsetFrames + pos + s) * 2U;
                        outStereo[dstIdx + 0] +=
                            nestedScratch[srcIdx + 0] * clipGainL * fade * trackGain * trackBalL;
                        outStereo[dstIdx + 1] +=
                            nestedScratch[srcIdx + 1] * clipGainR * fade * trackGain * trackBalR;
                    }
                }
            }
        }

        // Apply sequence master bus gain & balance
        const core::RationalTime masterEvalTime = core::RationalTime::fromSamples(
            seqStartSample + static_cast<std::int64_t>(frameCount / 2U), sr64);
        const float masterGain = dbToLinear(seq.masterBus().gainDb.evaluate(masterEvalTime));
        const auto [masterBalL, masterBalR] =
            stereoBusBalanceGains(seq.masterBus().pan.evaluate(masterEvalTime));
        const float mL = masterGain * masterBalL;
        const float mR = masterGain * masterBalR;

        if (depth == 0) {
            for (std::size_t i = 0; i < frameCount; ++i) {
                outStereo[i * 2U + 0] = sanitizeAndSoftLimit(outStereo[i * 2U + 0] * mL);
                outStereo[i * 2U + 1] = sanitizeAndSoftLimit(outStereo[i * 2U + 1] * mR);
            }
        } else {
            for (std::size_t i = 0; i < frameCount; ++i) {
                outStereo[i * 2U + 0] *= mL;
                outStereo[i * 2U + 1] *= mR;
            }
        }
    }
};

MultiTrackMixer::MultiTrackMixer(std::size_t maxCachedDecoders, AudioMediaPathResolver pathResolver)
    : impl_(std::make_unique<Impl>(maxCachedDecoders, std::move(pathResolver))) {}

MultiTrackMixer::~MultiTrackMixer() = default;

void MultiTrackMixer::mixRange(const core::SequenceSnapshot& snapshot,
                               std::int64_t startSample,
                               std::size_t frameCount,
                               std::uint32_t sampleRate,
                               float* outInterleavedStereo) {
    if (outInterleavedStereo == nullptr || frameCount == 0) {
        return;
    }
    impl_->mixSequenceRecursive(
        snapshot, startSample, frameCount, sampleRate, outInterleavedStereo, 0, snapshot.id().value());
}

std::vector<float> MultiTrackMixer::renderRangeToFloat(const core::SequenceSnapshot& snapshot,
                                                       std::int64_t startSample,
                                                       std::size_t frameCount,
                                                       std::uint32_t sampleRate) {
    std::vector<float> out(frameCount * 2U, 0.0f);
    if (frameCount > 0) {
        mixRange(snapshot, startSample, frameCount, sampleRate, out.data());
    }
    return out;
}

void MultiTrackMixer::clearDecoderCache() {
    impl_->lruKeys.clear();
    impl_->decoderCache.clear();
}

} // namespace cutpro::audio
