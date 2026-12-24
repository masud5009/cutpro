#include <cutpro/audio/mixer/multi_track_mixer.h>

#include <cutpro/audio/dsp/biquad_eq.h>
#include <cutpro/audio/dsp/clip_voice_chain.h>
#include <cutpro/audio/dsp/dynamics_processor.h>
#include <cutpro/audio/dsp/level_meter.h>
#include <cutpro/audio/dsp/spectral_denoiser.h>
#include <cutpro/audio/dsp/wsola_time_stretcher.h>
#include <cutpro/audio/mixer/audio_clip_decoder.h>

#include <algorithm>
#include <array>
#include <atomic>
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

[[nodiscard]] std::uint64_t hashTrackId64(std::string_view id) noexcept {
    if (id.empty()) {
        return 0ULL;
    }
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : id) {
        h ^= static_cast<std::uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return (h == 0ULL) ? 1ULL : h;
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

// 4-point Catmull-Rom cubic Hermite interpolation on interleaved stereo PCM (`rawStereo` of `rawFrames` length).
inline void sampleCatmullRomStereo(const float* rawStereo,
                                   std::size_t rawFrames,
                                   double relPos,
                                   float& outL,
                                   float& outR) noexcept {
    if (rawFrames == 0) {
        outL = 0.0f;
        outR = 0.0f;
        return;
    }
    const auto maxIdx = static_cast<std::int64_t>(rawFrames - 1U);
    const auto base = static_cast<std::int64_t>(std::floor(relPos));
    const auto f = static_cast<float>(std::clamp(relPos - static_cast<double>(base), 0.0, 1.0));

    const auto i0 = static_cast<std::size_t>(std::clamp<std::int64_t>(base - 1, 0, maxIdx));
    const auto i1 = static_cast<std::size_t>(std::clamp<std::int64_t>(base, 0, maxIdx));
    const auto i2 = static_cast<std::size_t>(std::clamp<std::int64_t>(base + 1, 0, maxIdx));
    const auto i3 = static_cast<std::size_t>(std::clamp<std::int64_t>(base + 2, 0, maxIdx));

    auto evalCubic = [f](float y0, float y1, float y2, float y3) noexcept -> float {
        const float c0 = y1;
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return c0 + f * (c1 + f * (c2 + f * c3));
    };

    outL = evalCubic(rawStereo[i0 * 2U + 0],
                     rawStereo[i1 * 2U + 0],
                     rawStereo[i2 * 2U + 0],
                     rawStereo[i3 * 2U + 0]);
    outR = evalCubic(rawStereo[i0 * 2U + 1],
                     rawStereo[i1 * 2U + 1],
                     rawStereo[i2 * 2U + 1],
                     rawStereo[i3 * 2U + 1]);
}

} // namespace

struct MultiTrackMixer::Impl {
    static constexpr std::size_t kMaxTrackDspSlots = 32;
    static constexpr std::size_t kDefaultScratchFrames = 16384;

    struct CachedDecoderEntry {
        std::unique_ptr<AudioClipDecoder> decoder;
        WsolaTimeStretcher stretcher;
        bool stretcherInitialized = false;
        core::TimeRemap stretcherRemap{};
        std::int64_t stretcherClipDurSamples = 0;
        std::int64_t stretcherSourceIn = 0;
        std::int64_t stretcherSourceSpan = 0;
        float extremeSpeedGain = 1.0f;
        std::int64_t lastGainOutputSample = -1;
        std::list<std::string>::iterator lruIt;
    };

    struct VoiceChainEntry {
        ClipVoiceChain chain;
        std::int64_t nextClipSample = -1;
        std::int64_t latency = -1;
        std::uint32_t sampleRate = 0;
        std::uint64_t lastUse = 0;
    };

    // Keeps the drop of a ducked track inside a nested sequence smooth from block to block
    struct NestedDuckerEntry {
        SidechainDucker ducker;
        std::uint64_t lastUse = 0;
    };

    struct BusDspSlot {
        std::atomic<std::uint64_t> trackHash{0};
        SpectralDenoiser denoiser;
        BiquadEQ eq;
        DynamicsCompressor compressor;
        BrickwallLimiter limiter;
        SidechainDucker ducker;
        LevelMeter meter;

        void resetDspState() noexcept {
            denoiser.reset();
            eq.reset();
            compressor.reset();
            limiter.reset();
            ducker.reset();
        }

        void resetAll() noexcept {
            resetDspState();
            meter.reset();
        }
    };

    std::size_t maxDecoders = 12;
    AudioMediaPathResolver resolver;
    std::list<std::string> lruKeys;
    std::unordered_map<std::string, CachedDecoderEntry> decoderCache;
    std::unordered_map<std::string, VoiceChainEntry> voiceChains;     // At most `maxDecoders`
    std::unordered_map<std::string, NestedDuckerEntry> nestedDuckers; // At most `maxDecoders`
    std::uint64_t useCounter = 0;

    // Pre-allocated DSP racks for up to 32 tracks + Master bus (zero per-block heap allocations!)
    std::array<BusDspSlot, kMaxTrackDspSlots> trackDspPool{};
    BusDspSlot masterDsp{};
    std::int64_t expectedNextTopSample = -1;
    std::uint32_t lastTopSampleRate = 0;
    std::string lastTopSeqId;

    // Pre-allocated mix scratch buffers for top-level non-recursive mixing
    std::vector<float> trackMixScratch;
    std::vector<float> topClipRawBuf;
    std::vector<float> topClipScratch;
    std::array<float, 512 * 2U> zeroMeterChunk{};

    Impl(std::size_t cap, AudioMediaPathResolver r)
        : maxDecoders(std::max<std::size_t>(1, cap)),
          resolver(std::move(r)),
          trackMixScratch(kDefaultScratchFrames * 2U, 0.0f),
          topClipRawBuf(kDefaultScratchFrames * 2U, 0.0f),
          topClipScratch(kDefaultScratchFrames * 2U, 0.0f) {}

    BusDspSlot* acquireTrackDspSlot(std::string_view trackId) noexcept {
        const std::uint64_t h = hashTrackId64(trackId);
        if (h == 0ULL) {
            return nullptr;
        }
        std::size_t emptyIdx = kMaxTrackDspSlots;
        for (std::size_t i = 0; i < kMaxTrackDspSlots; ++i) {
            const std::uint64_t cur = trackDspPool[i].trackHash.load(std::memory_order_acquire);
            if (cur == h) {
                return &trackDspPool[i];
            }
            if (cur == 0ULL && emptyIdx == kMaxTrackDspSlots) {
                emptyIdx = i;
            }
        }
        const std::size_t chosen =
            (emptyIdx < kMaxTrackDspSlots) ? emptyIdx : (h % kMaxTrackDspSlots);
        trackDspPool[chosen].resetAll();
        trackDspPool[chosen].trackHash.store(h, std::memory_order_release);
        return &trackDspPool[chosen];
    }

    const BusDspSlot* findTrackDspSlot(std::string_view trackId) const noexcept {
        const std::uint64_t h = hashTrackId64(trackId);
        if (h == 0ULL) {
            return nullptr;
        }
        for (const BusDspSlot& slot : trackDspPool) {
            if (slot.trackHash.load(std::memory_order_acquire) == h) {
                return &slot;
            }
        }
        return nullptr;
    }

    void feedSilenceToMeter(LevelMeter& meter,
                            std::size_t frameCount,
                            std::uint32_t sampleRate) noexcept {
        meter.configure(sampleRate);
        std::size_t rem = frameCount;
        while (rem > 0U) {
            const std::size_t step = std::min<std::size_t>(rem, 512U);
            meter.processBlock(zeroMeterChunk.data(), step, 0.0f);
            rem -= step;
        }
    }

    CachedDecoderEntry* getOrOpenDecoderEntry(const std::string& scopeKey,
                                              const core::ClipId& clipId,
                                              const std::filesystem::path& path,
                                              std::uint32_t sampleRate) {
        const std::string key = scopeKey + "|" + clipId.value() + "|" + pathToUtf8Key(path) + "|" +
                                std::to_string(sampleRate);
        if (const auto it = decoderCache.find(key); it != decoderCache.end()) {
            lruKeys.splice(lruKeys.begin(), lruKeys, it->second.lruIt);
            return &(it->second);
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
        CachedDecoderEntry entry;
        entry.decoder = std::move(opened.value());
        entry.lruIt = lruKeys.begin();
        auto [insIt, _] = decoderCache.emplace(key, std::move(entry));
        return &(insIt->second);
    }

    // Finds or creates `map[key]`, dropping the entry used longest ago when the map is full.
    template <typename Entry>
    Entry& acquireBounded(std::unordered_map<std::string, Entry>& map, const std::string& key) {
        auto it = map.find(key);
        if (it == map.end()) {
            while (map.size() >= maxDecoders) {
                map.erase(std::min_element(map.begin(), map.end(), [](const auto& a, const auto& b) {
                    return a.second.lastUse < b.second.lastUse;
                }));
            }
            it = map.try_emplace(key).first;
        }
        it->second.lastUse = ++useCounter;
        return it->second;
    }

    VoiceChainEntry& getVoiceChain(const std::string& key) {
        return acquireBounded(voiceChains, key);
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

        // Reset stateful track & master DSP filters cleanly when seeking / jumping non-contiguously
        if (depth == 0) {
            if (seqStartSample != expectedNextTopSample || sampleRate != lastTopSampleRate ||
                seq.id().value() != lastTopSeqId) {
                for (BusDspSlot& slot : trackDspPool) {
                    slot.resetDspState();
                }
                masterDsp.resetDspState();
                lastTopSampleRate = sampleRate;
                lastTopSeqId = seq.id().value();
            }
            expectedNextTopSample = seqStartSample + static_cast<std::int64_t>(frameCount);
        }

        const auto sr64 = static_cast<std::int64_t>(sampleRate);
        const core::TimeRange queryRange{
            core::RationalTime::fromSamples(seqStartSample, sr64),
            core::RationalTime::fromSamples(static_cast<std::int64_t>(frameCount), sr64),
        };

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

        std::vector<float> localClipRawBuf;
        std::vector<float> localClipScratch;
        std::vector<float> localTrackMixBuf;

        std::vector<float>& clipRawBuf = (depth == 0) ? topClipRawBuf : localClipRawBuf;
        std::vector<float>& nestedScratch = (depth == 0) ? topClipScratch : localClipScratch;
        std::vector<float>& curTrackBuf = (depth == 0) ? trackMixScratch : localTrackMixBuf;
        if (curTrackBuf.size() < frameCount * 2U) {
            curTrackBuf.resize(frameCount * 2U, 0.0f);
        }

        // Ducked tracks go last, so the level of their key tracks is known by then
        struct DuckedTrack {
            const core::TrackSnapshot* track = nullptr;
            std::vector<float> keyPower;
        };
        std::vector<DuckedTrack> ducked;
        std::vector<const core::TrackSnapshot*> mixOrder;
        for (const core::TrackSnapshot& track : seq.tracks()) {
            if (track.type() == core::TrackType::Caption) {
                continue;
            }
            if (track.channelStrip().ducking.enabled) {
                ducked.push_back({&track, std::vector<float>(frameCount, 0.0f)});
            } else {
                mixOrder.push_back(&track);
            }
        }
        for (const DuckedTrack& d : ducked) {
            mixOrder.push_back(d.track);
        }

        for (const core::TrackSnapshot* trackPtr : mixOrder) {
            const core::TrackSnapshot& track = *trackPtr;
            BusDspSlot* trackSlot =
                (depth == 0) ? acquireTrackDspSlot(track.id().value()) : nullptr;

            const bool trackAudible =
                !track.channelStrip().muted &&
                (anySoloTrack ? (track.solo() && !track.muted()) : !track.muted());
            if (!trackAudible) {
                if (trackSlot != nullptr) {
                    feedSilenceToMeter(trackSlot->meter, frameCount, sampleRate);
                }
                continue;
            }

            const auto activeClips = track.activeClipsInRange(queryRange);
            const bool stripHasDsp = core::hasActiveChannelStripDsp(track.channelStrip());
            if (activeClips.empty() && !stripHasDsp) {
                if (trackSlot != nullptr) {
                    feedSilenceToMeter(trackSlot->meter, frameCount, sampleRate);
                }
                continue;
            }

            const core::RationalTime midSeqTime = core::RationalTime::fromSamples(
                seqStartSample + static_cast<std::int64_t>(frameCount / 2U), sr64);
            const float trackGain = dbToLinear(track.channelStrip().gainDb.evaluate(midSeqTime));
            const auto [trackBalL, trackBalR] =
                stereoBusBalanceGains(track.channelStrip().pan.evaluate(midSeqTime));
            if (trackGain <= 0.0f) {
                if (trackSlot != nullptr) {
                    feedSilenceToMeter(trackSlot->meter, frameCount, sampleRate);
                }
                continue;
            }

            std::memset(curTrackBuf.data(), 0, frameCount * 2U * sizeof(float));
            bool mixedAnyClipOnTrack = false;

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

                if (clip->timeRemap.isFreezeFrame()) {
                    continue;
                }

                const bool isSpeedRamp =
                    (clip->timeRemap.mode == core::TimeRemapMode::SpeedRampCurve);
                double speedRate = 1.0;
                if (!isSpeedRamp) {
                    speedRate = clip->timeRemap.rate;
                    if (!std::isfinite(speedRate) ||
                        speedRate < WsolaTimeStretcher::kMinSupportedSpeed ||
                        speedRate > WsolaTimeStretcher::kMaxAudibleSpeed) {
                        continue;
                    }
                } else {
                    speedRate = clip->timeRemap.averageNormalizedSpeed();
                }

                const bool isReversed = clip->timeRemap.reverse;
                const bool preservePitch = clip->timeRemap.preservePitch;
                const double srDouble = static_cast<double>(sampleRate);
                const double clipDurSec =
                    std::max(1e-6, static_cast<double>(clipDurSamples) / srDouble);
                const std::int64_t sourceInSample =
                    clip->sourceIn.toSampleIndex(sr64, core::RoundingMode::Nearest);
                const core::RationalTime effSourceSpanRt =
                    clip->timeRemap.effectiveSourceSpan(clip->duration);
                const std::int64_t clipSourceSpanSamples = std::max<std::int64_t>(
                    1,
                    effSourceSpanRt.toSampleIndex(sr64, core::RoundingMode::Nearest));
                const double clipSourceSpanSec =
                    static_cast<double>(clipSourceSpanSamples) / srDouble;

                auto mapOutputFrameToVirtualSource = [&](std::int64_t clipLocalFrame) -> double {
                    if (!isSpeedRamp) {
                        return static_cast<double>(clipLocalFrame) * speedRate;
                    }
                    const double localSec =
                        std::clamp(static_cast<double>(clipLocalFrame) / srDouble, 0.0, clipDurSec);
                    return clip->timeRemap.evaluateForwardSourceOffsetSeconds(
                               localSec, clipDurSec, clipSourceSpanSec) *
                           srDouble;
                };

                auto renderRemappedSource = [&](const StereoSourceReader& directionalReader,
                                                CachedDecoderEntry* optCacheEntry,
                                                std::int64_t spanStart,
                                                std::size_t spanFrames) {
                    constexpr std::size_t kRampSubBlock = 64U;
                    const float gainStepPerSample =
                        1.0f / std::max(16.0f, static_cast<float>(sampleRate) * 0.0015f);

                    if (!isSpeedRamp && std::abs(speedRate - 1.0) < 1e-5) {
                        directionalReader(spanStart, spanFrames, nestedScratch.data());
                        return;
                    }

                    if (!preservePitch) {
                        for (std::size_t bPos = 0; bPos < spanFrames; bPos += kRampSubBlock) {
                            const std::size_t bLen = std::min(kRampSubBlock, spanFrames - bPos);
                            const std::int64_t f0 =
                                spanStart + static_cast<std::int64_t>(bPos);
                            const std::int64_t f1 = f0 + static_cast<std::int64_t>(bLen);

                            const double p0 = mapOutputFrameToVirtualSource(f0);
                            const double p1 = mapOutputFrameToVirtualSource(f1);
                            const double v0 = isSpeedRamp
                                                  ? clip->timeRemap.evaluateInstantaneousSpeed(
                                                        core::RationalTime::fromSamples(f0, sr64),
                                                        clip->duration)
                                                  : speedRate;
                            const double v1 = isSpeedRamp
                                                  ? clip->timeRemap.evaluateInstantaneousSpeed(
                                                        core::RationalTime::fromSamples(f1, sr64),
                                                        clip->duration)
                                                  : speedRate;

                            const double bSpan = static_cast<double>(bLen);
                            const auto minVirt = static_cast<std::int64_t>(
                                                     std::floor(std::min(p0, p1))) -
                                                 2;
                            const auto maxVirt = static_cast<std::int64_t>(
                                                     std::ceil(std::max(p0, p1))) +
                                                 4;
                            const auto rawCount = static_cast<std::size_t>(
                                std::max<std::int64_t>(4, maxVirt - minVirt));

                            if (clipRawBuf.size() < rawCount * 2U) {
                                clipRawBuf.resize(rawCount * 2U);
                            }
                            directionalReader(minVirt, rawCount, clipRawBuf.data());

                            float curAudibleGain =
                                (optCacheEntry != nullptr &&
                                 optCacheEntry->lastGainOutputSample == f0)
                                    ? optCacheEntry->extremeSpeedGain
                                    : ((v0 <= WsolaTimeStretcher::kMaxAudibleSpeed) ? 1.0f : 0.0f);
                            const float targetGain =
                                (0.5 * (v0 + v1) <= WsolaTimeStretcher::kMaxAudibleSpeed) ? 1.0f
                                                                                          : 0.0f;

                            const double invLen = 1.0 / bSpan;
                            for (std::size_t i = 0; i < bLen; ++i) {
                                const double tau = static_cast<double>(i) * invLen;
                                const double tau2 = tau * tau;
                                const double tau3 = tau2 * tau;
                                const double h00 = 2.0 * tau3 - 3.0 * tau2 + 1.0;
                                const double h10 = tau3 - 2.0 * tau2 + tau;
                                const double h01 = -2.0 * tau3 + 3.0 * tau2;
                                const double h11 = tau3 - tau2;
                                const double exactVirt =
                                    h00 * p0 + h10 * (v0 * bSpan) + h01 * p1 + h11 * (v1 * bSpan);

                                float sL = 0.0f;
                                float sR = 0.0f;
                                sampleCatmullRomStereo(
                                    clipRawBuf.data(),
                                    rawCount,
                                    exactVirt - static_cast<double>(minVirt),
                                    sL,
                                    sR);

                                if (curAudibleGain < targetGain) {
                                    curAudibleGain =
                                        std::min(targetGain, curAudibleGain + gainStepPerSample);
                                } else if (curAudibleGain > targetGain) {
                                    curAudibleGain =
                                        std::max(targetGain, curAudibleGain - gainStepPerSample);
                                }

                                nestedScratch[(bPos + i) * 2U + 0] = sL * curAudibleGain;
                                nestedScratch[(bPos + i) * 2U + 1] = sR * curAudibleGain;
                            }

                            if (optCacheEntry != nullptr) {
                                optCacheEntry->extremeSpeedGain = curAudibleGain;
                                optCacheEntry->lastGainOutputSample = f1;
                            }
                        }
                        return;
                    }

                    WsolaTimeStretcher localStretcher;
                    WsolaTimeStretcher* stretcherPtr = &localStretcher;

                    if (optCacheEntry != nullptr) {
                        stretcherPtr = &optCacheEntry->stretcher;
                        const bool needsReset =
                            !optCacheEntry->stretcherInitialized ||
                            stretcherPtr->nextOutputFrame() != spanStart ||
                            stretcherPtr->sampleRate() != sampleRate ||
                            optCacheEntry->stretcherClipDurSamples != clipDurSamples ||
                            optCacheEntry->stretcherSourceIn != sourceInSample ||
                            optCacheEntry->stretcherSourceSpan != clipSourceSpanSamples ||
                            optCacheEntry->stretcherRemap != clip->timeRemap;

                        if (needsReset) {
                            if (isSpeedRamp) {
                                stretcherPtr->resetAnchored(sampleRate,
                                                            spanStart,
                                                            mapOutputFrameToVirtualSource,
                                                            directionalReader);
                            } else {
                                stretcherPtr->reset(sampleRate,
                                                    speedRate,
                                                    spanStart,
                                                    directionalReader);
                            }
                            optCacheEntry->stretcherInitialized = true;
                            optCacheEntry->stretcherRemap = clip->timeRemap;
                            optCacheEntry->stretcherClipDurSamples = clipDurSamples;
                            optCacheEntry->stretcherSourceIn = sourceInSample;
                            optCacheEntry->stretcherSourceSpan = clipSourceSpanSamples;
                        }
                    } else {
                        if (isSpeedRamp) {
                            stretcherPtr->resetAnchored(sampleRate,
                                                        spanStart,
                                                        mapOutputFrameToVirtualSource,
                                                        directionalReader);
                        } else {
                            stretcherPtr->reset(
                                sampleRate, speedRate, spanStart, directionalReader);
                        }
                    }

                    if (isSpeedRamp) {
                        stretcherPtr->pullFramesAnchored(spanFrames,
                                                         nestedScratch.data(),
                                                         mapOutputFrameToVirtualSource,
                                                         directionalReader);

                        float curAudibleGain =
                            (optCacheEntry != nullptr &&
                             optCacheEntry->lastGainOutputSample == spanStart)
                                ? optCacheEntry->extremeSpeedGain
                                : ((clip->timeRemap.evaluateInstantaneousSpeed(
                                        core::RationalTime::fromSamples(spanStart, sr64),
                                        clip->duration) <= WsolaTimeStretcher::kMaxAudibleSpeed)
                                       ? 1.0f
                                       : 0.0f);
                        for (std::size_t bPos = 0; bPos < spanFrames; bPos += kRampSubBlock) {
                            const std::size_t bLen = std::min(kRampSubBlock, spanFrames - bPos);
                            const std::int64_t midF =
                                spanStart +
                                static_cast<std::int64_t>(bPos + bLen / 2U);
                            const double instSpd = clip->timeRemap.evaluateInstantaneousSpeed(
                                core::RationalTime::fromSamples(midF, sr64), clip->duration);
                            const float targetGain =
                                (instSpd <= WsolaTimeStretcher::kMaxAudibleSpeed) ? 1.0f : 0.0f;
                            for (std::size_t i = 0; i < bLen; ++i) {
                                if (curAudibleGain < targetGain) {
                                    curAudibleGain =
                                        std::min(targetGain, curAudibleGain + gainStepPerSample);
                                } else if (curAudibleGain > targetGain) {
                                    curAudibleGain =
                                        std::max(targetGain, curAudibleGain - gainStepPerSample);
                                }
                                nestedScratch[(bPos + i) * 2U + 0] *= curAudibleGain;
                                nestedScratch[(bPos + i) * 2U + 1] *= curAudibleGain;
                            }
                        }
                        if (optCacheEntry != nullptr) {
                            optCacheEntry->extremeSpeedGain = curAudibleGain;
                            optCacheEntry->lastGainOutputSample =
                                spanStart + static_cast<std::int64_t>(spanFrames);
                        }
                    } else {
                        stretcherPtr->pullFrames(
                            spanFrames, nestedScratch.data(), directionalReader);
                    }
                };

                bool hasAudioSamples = false;

                // Fills `nestedScratch` with the clip's sound for this block. Voice processing lags
                // behind its input, so the source is read ahead by that much and stays in sync.
                auto renderClipSound = [&](auto&& renderSpan) {
                    auto renderInto = [&](std::int64_t start, std::size_t frames) {
                        if (nestedScratch.size() < frames * 2U) {
                            nestedScratch.resize(frames * 2U, 0.0f);
                        }
                        std::memset(nestedScratch.data(), 0, frames * 2U * sizeof(float));
                        renderSpan(start, frames);
                    };
                    if (!ClipVoiceChain::isNeeded(clip->audioSettings)) {
                        renderInto(clipLocalStartSample, overlapFrames);
                        return;
                    }
                    VoiceChainEntry& voice =
                        getVoiceChain(scopePrefix + "|" + clip->id.value());
                    voice.chain.configure(clip->audioSettings, sampleRate);
                    const auto latency = static_cast<std::int64_t>(voice.chain.latencyFrames());
                    if (voice.nextClipSample != clipLocalStartSample || voice.latency != latency ||
                        voice.sampleRate != sampleRate) {
                        // After a seek, run a little earlier sound through it so that its noise and
                        // level estimates have settled
                        voice.chain.reset();
                        const std::int64_t ready = clipLocalStartSample + latency;
                        for (std::int64_t at =
                                 std::max<std::int64_t>(0, clipLocalStartSample - sr64 / 5);
                             at < ready;) {
                            const auto step = std::min<std::int64_t>(4096, ready - at);
                            renderInto(at, static_cast<std::size_t>(step));
                            voice.chain.processBlock(nestedScratch.data(),
                                                     static_cast<std::size_t>(step));
                            at += step;
                        }
                        voice.latency = latency;
                        voice.sampleRate = sampleRate;
                    }
                    renderInto(clipLocalStartSample + latency, overlapFrames);
                    voice.chain.processBlock(nestedScratch.data(), overlapFrames);
                    voice.nextClipSample =
                        clipLocalStartSample + static_cast<std::int64_t>(overlapFrames);
                };

                if (const auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip->source)) {
                    const core::MediaAsset* asset = seq.findAsset(mediaSrc->assetId);
                    if (asset != nullptr && asset->audio.has_value()) {
                        const std::filesystem::path mediaPath =
                            resolver ? resolver(*asset) : asset->filePath;
                        CachedDecoderEntry* clipCacheEntry =
                            getOrOpenDecoderEntry(scopePrefix, clip->id, mediaPath, sampleRate);
                        if (clipCacheEntry != nullptr && clipCacheEntry->decoder != nullptr) {
                            AudioClipDecoder* dec = clipCacheEntry->decoder.get();

                            StereoSourceReader readDirectionalSource = [&](std::int64_t virtualStart,
                                                                           std::size_t count,
                                                                           float* dstStereo) {
                                std::memset(dstStereo, 0, count * 2U * sizeof(float));
                                const std::int64_t reqEnd =
                                    virtualStart + static_cast<std::int64_t>(count);
                                const std::int64_t validStart =
                                    std::max<std::int64_t>(0, virtualStart);
                                const std::int64_t validEnd =
                                    std::min<std::int64_t>(clipSourceSpanSamples, reqEnd);
                                if (validEnd <= validStart) {
                                    return;
                                }

                                const auto dstOff =
                                    static_cast<std::size_t>(validStart - virtualStart);
                                const auto validCount =
                                    static_cast<std::size_t>(validEnd - validStart);
                                float* subDst = dstStereo + dstOff * 2U;

                                if (!isReversed) {
                                    (void)dec->readStereoFrames(
                                        sourceInSample + validStart, validCount, subDst);
                                } else {
                                    const std::int64_t mediaReadStart =
                                        sourceInSample + (clipSourceSpanSamples - validEnd);
                                    if (dec->readStereoFrames(mediaReadStart, validCount, subDst)) {
                                        for (std::size_t lo = 0, hi = validCount - 1U; lo < hi;
                                             ++lo, --hi) {
                                            std::swap(subDst[lo * 2U + 0], subDst[hi * 2U + 0]);
                                            std::swap(subDst[lo * 2U + 1], subDst[hi * 2U + 1]);
                                        }
                                    }
                                }
                            };

                            renderClipSound([&](std::int64_t start, std::size_t frames) {
                                renderRemappedSource(
                                    readDirectionalSource, clipCacheEntry, start, frames);
                            });
                            hasAudioSamples = true;
                        }
                    }
                } else if (const auto* nestedSrc =
                               std::get_if<core::SequenceClipSource>(&clip->source)) {
                    if (const auto nestedSnap = seq.findNestedSequence(nestedSrc->sequenceId)) {
                        if (!isSpeedRamp && std::abs(speedRate - 1.0) < 1e-5 && !isReversed) {
                            renderClipSound([&](std::int64_t start, std::size_t frames) {
                                mixSequenceRecursive(*nestedSnap,
                                                     sourceInSample + start,
                                                     frames,
                                                     sampleRate,
                                                     nestedScratch.data(),
                                                     depth + 1,
                                                     scopePrefix + ">" + clip->id.value());
                            });
                            hasAudioSamples = true;
                        } else {
                            StereoSourceReader readNestedDirectional = [&](std::int64_t virtualStart,
                                                                           std::size_t count,
                                                                           float* dstStereo) {
                                std::memset(dstStereo, 0, count * 2U * sizeof(float));
                                const std::int64_t reqEnd =
                                    virtualStart + static_cast<std::int64_t>(count);
                                const std::int64_t validStart =
                                    std::max<std::int64_t>(0, virtualStart);
                                const std::int64_t validEnd =
                                    std::min<std::int64_t>(clipSourceSpanSamples, reqEnd);
                                if (validEnd <= validStart) {
                                    return;
                                }
                                const auto dstOff =
                                    static_cast<std::size_t>(validStart - virtualStart);
                                const auto validCount =
                                    static_cast<std::size_t>(validEnd - validStart);
                                float* subDst = dstStereo + dstOff * 2U;
                                if (!isReversed) {
                                    mixSequenceRecursive(*nestedSnap,
                                                         sourceInSample + validStart,
                                                         validCount,
                                                         sampleRate,
                                                         subDst,
                                                         depth + 1,
                                                         scopePrefix + ">" + clip->id.value());
                                } else {
                                    const std::int64_t nestedStart =
                                        sourceInSample + (clipSourceSpanSamples - validEnd);
                                    mixSequenceRecursive(*nestedSnap,
                                                         nestedStart,
                                                         validCount,
                                                         sampleRate,
                                                         subDst,
                                                         depth + 1,
                                                         scopePrefix + ">" + clip->id.value());
                                    for (std::size_t lo = 0, hi = validCount - 1U; lo < hi;
                                         ++lo, --hi) {
                                        std::swap(subDst[lo * 2U + 0], subDst[hi * 2U + 0]);
                                        std::swap(subDst[lo * 2U + 1], subDst[hi * 2U + 1]);
                                    }
                                }
                            };

                            renderClipSound([&](std::int64_t start, std::size_t frames) {
                                renderRemappedSource(readNestedDirectional, nullptr, start, frames);
                            });
                            hasAudioSamples = true;
                        }
                    }
                }

                if (!hasAudioSamples) {
                    continue;
                }

                // Accumulate clip (with keyframed clip gain, equal-power pan & fades) into `curTrackBuf`
                constexpr std::size_t kSubBlock = 64;
                const bool animatedGain = clip->audioSettings.gainDb.isAnimated();
                const bool animatedPan = clip->audioSettings.pan.isAnimated();

                const float loudnessGain = clip->audioSettings.loudness.enabled
                                               ? dbToLinear(clip->audioSettings.loudness.gainDb)
                                               : 1.0f;
                float staticClipGain =
                    loudnessGain * dbToLinear(clip->audioSettings.gainDb.staticValue());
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

                        const float cg0 = loudnessGain * dbToLinear(clip->audioSettings.gainDb.evaluate(t0));
                        const float cg1 = loudnessGain * dbToLinear(clip->audioSettings.gainDb.evaluate(t1));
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
                        if ((isReversed || isSpeedRamp || std::abs(speedRate - 1.0) > 1e-5) &&
                            clipDurSamples > 256) {
                            const auto microRamp =
                                std::max<std::int64_t>(16, sr64 * 15 / 10000);
                            if (fadeInSamples == 0 && localS < microRamp) {
                                fade *= static_cast<float>(localS) / static_cast<float>(microRamp);
                            }
                            if (fadeOutSamples == 0 && localS >= (clipDurSamples - microRamp)) {
                                fade *= static_cast<float>(clipDurSamples - localS) /
                                        static_cast<float>(microRamp);
                            }
                        }
                        fade = std::clamp(fade, 0.0f, 1.0f);

                        const std::size_t srcIdx = (pos + s) * 2U;
                        const std::size_t dstIdx = (dstOffsetFrames + pos + s) * 2U;
                        curTrackBuf[dstIdx + 0] += nestedScratch[srcIdx + 0] * clipGainL * fade;
                        curTrackBuf[dstIdx + 1] += nestedScratch[srcIdx + 1] * clipGainR * fade;
                    }
                }
                mixedAnyClipOnTrack = true;
            }

            if (!mixedAnyClipOnTrack && !stripHasDsp) {
                if (trackSlot != nullptr) {
                    feedSilenceToMeter(trackSlot->meter, frameCount, sampleRate);
                }
                continue;
            }

            // Per-Track Channel Strip DSP (`Denoise -> 5-Band EQ -> Compressor -> Limiter -> Fader/Balance -> Meter`)
            float trackGrDb = 0.0f;
            const core::AudioChannelStrip& tStrip = track.channelStrip();
            if (stripHasDsp) {
                if (trackSlot != nullptr) {
                    trackSlot->denoiser.processWithSettings(
                        curTrackBuf.data(), frameCount, tStrip.denoise, sampleRate);
                    trackSlot->eq.configure(tStrip.eqBands, tStrip.eqEnabled, sampleRate);
                    trackSlot->eq.processBlock(curTrackBuf.data(), frameCount);
                    trackSlot->compressor.configure(tStrip.compressor, sampleRate);
                    trackSlot->compressor.processBlock(curTrackBuf.data(), frameCount);
                    trackSlot->limiter.configure(tStrip.limiter, sampleRate);
                    trackSlot->limiter.processBlock(curTrackBuf.data(), frameCount);
                    trackGrDb = trackSlot->compressor.gainReductionDb() +
                                (tStrip.limiter.enabled ? trackSlot->limiter.gainReductionDb() : 0.0f);
                } else {
                    // Nested sequence track DSP (>0 depth)
                    SpectralDenoiser tmpDen;
                    BiquadEQ tmpEq;
                    DynamicsCompressor tmpComp;
                    BrickwallLimiter tmpLim;
                    tmpDen.processWithSettings(
                        curTrackBuf.data(), frameCount, tStrip.denoise, sampleRate);
                    tmpEq.configure(tStrip.eqBands, tStrip.eqEnabled, sampleRate);
                    tmpEq.processBlock(curTrackBuf.data(), frameCount);
                    tmpComp.configure(tStrip.compressor, sampleRate);
                    tmpComp.processBlock(curTrackBuf.data(), frameCount);
                    tmpLim.configure(tStrip.limiter, sampleRate);
                    tmpLim.processBlock(curTrackBuf.data(), frameCount);
                }
            }

            const core::DuckingSettings& ducking = tStrip.ducking;
            if (ducking.enabled) {
                const auto self = std::find_if(ducked.begin(), ducked.end(), [&](const DuckedTrack& d) {
                    return d.track == trackPtr;
                });
                SidechainDucker& ducker =
                    trackSlot != nullptr
                        ? trackSlot->ducker
                        : acquireBounded(nestedDuckers, scopePrefix + "|" + track.id().value()).ducker;
                ducker.processBlock(
                    curTrackBuf.data(), self->keyPower.data(), frameCount, ducking, sampleRate);
                trackGrDb += ducker.gainReductionDb();
            }

            const float tGainL = trackGain * trackBalL;
            const float tGainR = trackGain * trackBalR;
            for (std::size_t i = 0; i < frameCount; ++i) {
                curTrackBuf[i * 2U + 0] *= tGainL;
                curTrackBuf[i * 2U + 1] *= tGainR;
                outStereo[i * 2U + 0] += curTrackBuf[i * 2U + 0];
                outStereo[i * 2U + 1] += curTrackBuf[i * 2U + 1];
            }
            for (DuckedTrack& d : ducked) {
                const core::TrackId& key = d.track->channelStrip().ducking.keyTrackId;
                if (ducking.enabled || (!key.empty() && key != track.id())) {
                    continue;
                }
                for (std::size_t i = 0; i < frameCount; ++i) {
                    const float l = curTrackBuf[i * 2U];
                    const float r = curTrackBuf[i * 2U + 1U];
                    d.keyPower[i] += 0.5f * (l * l + r * r);
                }
            }

            if (trackSlot != nullptr) {
                trackSlot->meter.configure(sampleRate);
                trackSlot->meter.processBlock(curTrackBuf.data(), frameCount, trackGrDb);
            }
        }

        // Sequence Master Bus DSP (`Denoise -> 5-Band EQ -> Compressor -> Master Fader/Balance -> Brickwall Limiter -> Meter`)
        const core::AudioChannelStrip& mBus = seq.masterBus();
        if (mBus.muted) {
            std::memset(outStereo, 0, frameCount * 2U * sizeof(float));
            if (depth == 0) {
                feedSilenceToMeter(masterDsp.meter, frameCount, sampleRate);
            }
            return;
        }

        const core::RationalTime masterEvalTime = core::RationalTime::fromSamples(
            seqStartSample + static_cast<std::int64_t>(frameCount / 2U), sr64);
        const float masterGain = dbToLinear(mBus.gainDb.evaluate(masterEvalTime));
        const auto [masterBalL, masterBalR] =
            stereoBusBalanceGains(mBus.pan.evaluate(masterEvalTime));
        const float mL = masterGain * masterBalL;
        const float mR = masterGain * masterBalR;

        if (depth == 0) {
            float masterGrDb = 0.0f;
            if (mBus.denoise.isEnabled()) {
                masterDsp.denoiser.processWithSettings(
                    outStereo, frameCount, mBus.denoise, sampleRate);
            }
            masterDsp.eq.configure(mBus.eqBands, mBus.eqEnabled, sampleRate);
            if (masterDsp.eq.hasActiveStages()) {
                masterDsp.eq.processBlock(outStereo, frameCount);
            }
            masterDsp.compressor.configure(mBus.compressor, sampleRate);
            if (mBus.compressor.enabled) {
                masterDsp.compressor.processBlock(outStereo, frameCount);
                masterGrDb += masterDsp.compressor.gainReductionDb();
            }

            for (std::size_t i = 0; i < frameCount; ++i) {
                outStereo[i * 2U + 0] *= mL;
                outStereo[i * 2U + 1] *= mR;
            }

            masterDsp.limiter.configure(mBus.limiter, sampleRate);
            if (mBus.limiter.enabled) {
                masterDsp.limiter.processBlock(outStereo, frameCount);
                masterGrDb += masterDsp.limiter.gainReductionDb();
                for (std::size_t i = 0; i < frameCount * 2U; ++i) {
                    if (!std::isfinite(outStereo[i])) outStereo[i] = 0.0f;
                    outStereo[i] = std::clamp(outStereo[i], -1.0f, 1.0f);
                }
            } else {
                for (std::size_t i = 0; i < frameCount; ++i) {
                    outStereo[i * 2U + 0] = sanitizeAndSoftLimit(outStereo[i * 2U + 0]);
                    outStereo[i * 2U + 1] = sanitizeAndSoftLimit(outStereo[i * 2U + 1]);
                }
            }

            masterDsp.meter.configure(sampleRate);
            masterDsp.meter.processBlock(outStereo, frameCount, masterGrDb);
        } else {
            if (core::hasActiveChannelStripDsp(mBus)) {
                SpectralDenoiser subDen;
                BiquadEQ subEq;
                DynamicsCompressor subComp;
                BrickwallLimiter subLim;
                subDen.processWithSettings(outStereo, frameCount, mBus.denoise, sampleRate);
                subEq.configure(mBus.eqBands, mBus.eqEnabled, sampleRate);
                subEq.processBlock(outStereo, frameCount);
                subComp.configure(mBus.compressor, sampleRate);
                subComp.processBlock(outStereo, frameCount);
                for (std::size_t i = 0; i < frameCount; ++i) {
                    outStereo[i * 2U + 0] *= mL;
                    outStereo[i * 2U + 1] *= mR;
                }
                subLim.configure(mBus.limiter, sampleRate);
                subLim.processBlock(outStereo, frameCount);
            } else {
                for (std::size_t i = 0; i < frameCount; ++i) {
                    outStereo[i * 2U + 0] *= mL;
                    outStereo[i * 2U + 1] *= mR;
                }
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

BusMeterSnapshot MultiTrackMixer::readMasterMeter() const noexcept {
    return impl_->masterDsp.meter.readSnapshot();
}

BusMeterSnapshot MultiTrackMixer::readTrackMeter(std::string_view trackId) const noexcept {
    if (const auto* slot = impl_->findTrackDspSlot(trackId)) {
        return slot->meter.readSnapshot();
    }
    return BusMeterSnapshot{};
}

void MultiTrackMixer::resetAllMeters() noexcept {
    for (auto& slot : impl_->trackDspPool) {
        slot.meter.reset();
    }
    impl_->masterDsp.meter.reset();
}

void MultiTrackMixer::resetClipAndHoldIndicators() noexcept {
    for (auto& slot : impl_->trackDspPool) {
        slot.meter.resetClipAndHold();
    }
    impl_->masterDsp.meter.resetClipAndHold();
}

void MultiTrackMixer::clearDecoderCache() {
    impl_->lruKeys.clear();
    impl_->decoderCache.clear();
    impl_->voiceChains.clear();
    impl_->nestedDuckers.clear();
}

} // namespace cutpro::audio
