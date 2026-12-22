#include <cutpro/ai/captions/audio_extractor_16k.h>

#include <cutpro/audio/mixer/audio_clip_decoder.h>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cmath>
#include <memory>

namespace cutpro::ai {

namespace {

struct AvSwrDeleter {
    void operator()(SwrContext* ctx) const noexcept {
        if (ctx != nullptr) {
            swr_free(&ctx);
        }
    }
};

using SwrPtr = std::unique_ptr<SwrContext, AvSwrDeleter>;

[[nodiscard]] core::Result<SwrPtr> createStereoFloatToMono16kResampler(std::uint32_t srcSampleRate) {
    AVChannelLayout inLayout = AV_CHANNEL_LAYOUT_STEREO;
    AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_MONO;

    SwrContext* rawSwr = nullptr;
    const int allocRc = swr_alloc_set_opts2(&rawSwr,
                                            &outLayout,
                                            AV_SAMPLE_FMT_FLT,
                                            static_cast<int>(ExtractedMono16kAudio::kSampleRate),
                                            &inLayout,
                                            AV_SAMPLE_FMT_FLT,
                                            static_cast<int>(srcSampleRate),
                                            0,
                                            nullptr);
    av_channel_layout_uninit(&inLayout);
    av_channel_layout_uninit(&outLayout);

    if (allocRc < 0 || rawSwr == nullptr) {
        return core::Err(core::ErrorCode::InternalError,
                         "swr_alloc_set_opts2 failed for 16 kHz mono resampler");
    }

    SwrPtr swr(rawSwr);
    if (swr_init(swr.get()) < 0) {
        return core::Err(core::ErrorCode::InternalError,
                         "swr_init failed for 16 kHz mono resampler");
    }
    return swr;
}

void appendResampledChunk(SwrContext* swr,
                          const float* interleavedStereoIn,
                          int inFrames,
                          std::uint32_t srcRate,
                          std::vector<float>& monoOut) {
    const std::int64_t delay = swr_get_delay(swr, static_cast<std::int64_t>(srcRate));
    const int maxOutFrames = static_cast<int>(av_rescale_rnd(
        delay + inFrames,
        static_cast<std::int64_t>(ExtractedMono16kAudio::kSampleRate),
        static_cast<std::int64_t>(srcRate),
        AV_ROUND_UP)) + 32;

    if (maxOutFrames <= 0) {
        return;
    }

    const std::size_t prevSize = monoOut.size();
    monoOut.resize(prevSize + static_cast<std::size_t>(maxOutFrames));

    auto* dstPtr = reinterpret_cast<std::uint8_t*>(monoOut.data() + prevSize);
    const auto* srcPtr = reinterpret_cast<const std::uint8_t*>(interleavedStereoIn);
    const std::uint8_t** srcData =
        (interleavedStereoIn != nullptr) ? &srcPtr : nullptr;

    const int produced = swr_convert(swr, &dstPtr, maxOutFrames, srcData, inFrames);
    if (produced <= 0) {
        monoOut.resize(prevSize);
        return;
    }

    monoOut.resize(prevSize + static_cast<std::size_t>(produced));
    for (std::size_t i = prevSize; i < monoOut.size(); ++i) {
        const float v = monoOut[i];
        monoOut[i] = std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f;
    }
}

} // namespace

core::Result<ExtractedMono16kAudio> AudioExtractor16k::extractFromSequence(
    const core::SequenceSnapshot& snapshot,
    std::optional<core::TimeRange> range,
    audio::AudioMediaPathResolver pathResolver,
    std::stop_token stopToken,
    ProgressFn onProgress) {
    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Audio extraction cancelled");
    }

    const std::uint32_t seqRate = std::max<std::uint32_t>(8000U, snapshot.sampleRate());
    const core::Rational seqSampleRational{static_cast<std::int64_t>(seqRate), 1};

    const core::RationalTime startTime =
        range.has_value() ? range->start() : core::RationalTime{0, snapshot.frameRate()};
    const core::RationalTime durTime =
        range.has_value() ? range->duration() : snapshot.totalDuration();

    if (!durTime.isValid() || durTime.value() <= 0) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Sequence range has zero duration for Auto Captions");
    }

    const std::int64_t startSample =
        std::max<std::int64_t>(0, startTime.toSampleIndex(seqRate, core::RoundingMode::Nearest));
    const std::int64_t totalSrcFrames =
        std::max<std::int64_t>(1, durTime.toSampleIndex(seqRate, core::RoundingMode::Ceil));

    auto swrRes = createStereoFloatToMono16kResampler(seqRate);
    if (!swrRes) {
        return core::Err(swrRes.error().code, swrRes.error().message);
    }
    SwrPtr swr = std::move(swrRes.value());

    audio::MultiTrackMixer mixer(12, std::move(pathResolver));

    // Process in bounded 1-second chunks (~384 KB stereo buffer at 48 kHz)
    const std::size_t chunkFrames = static_cast<std::size_t>(seqRate);
    std::vector<float> stereoChunk(chunkFrames * 2U, 0.0f);

    ExtractedMono16kAudio out;
    const auto expected16k = static_cast<std::size_t>(
        (totalSrcFrames * ExtractedMono16kAudio::kSampleRate) / seqRate + 64);
    out.samples.reserve(expected16k);

    std::int64_t processedFrames = 0;
    while (processedFrames < totalSrcFrames) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Audio extraction cancelled");
        }

        const std::size_t n = static_cast<std::size_t>(
            std::min<std::int64_t>(static_cast<std::int64_t>(chunkFrames),
                                   totalSrcFrames - processedFrames));
        std::fill_n(stereoChunk.data(), n * 2U, 0.0f);
        mixer.mixRange(snapshot, startSample + processedFrames, n, seqRate, stereoChunk.data());

        appendResampledChunk(
            swr.get(), stereoChunk.data(), static_cast<int>(n), seqRate, out.samples);

        processedFrames += static_cast<std::int64_t>(n);
        if (onProgress) {
            onProgress(static_cast<double>(processedFrames) /
                       static_cast<double>(totalSrcFrames));
        }
    }

    // Flush resampler delay line
    appendResampledChunk(swr.get(), nullptr, 0, seqRate, out.samples);

    const core::Rational rate16k{static_cast<std::int64_t>(ExtractedMono16kAudio::kSampleRate), 1};
    out.timelineStartOffset = core::RationalTime{startSample, seqSampleRational}.rescaledTo(
        rate16k, core::RoundingMode::Nearest);
    out.duration = core::RationalTime{static_cast<std::int64_t>(out.samples.size()), rate16k};
    return out;
}

core::Result<ExtractedMono16kAudio> AudioExtractor16k::extractFromMediaFile(
    const std::filesystem::path& filePath,
    std::optional<core::TimeRange> sourceRange,
    core::RationalTime timelineStartOffset,
    std::stop_token stopToken,
    ProgressFn onProgress) {
    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Audio extraction cancelled");
    }

    constexpr std::uint32_t kDecodeRate = 48000;
    auto decRes = audio::AudioClipDecoder::open(filePath, kDecodeRate);
    if (!decRes) {
        return core::Err(decRes.error().code, decRes.error().message);
    }

    std::int64_t startSample = 0;
    std::int64_t totalSrcFrames = 0;
    if (sourceRange.has_value()) {
        startSample = std::max<std::int64_t>(
            0, sourceRange->start().toSampleIndex(kDecodeRate, core::RoundingMode::Nearest));
        totalSrcFrames = std::max<std::int64_t>(
            1, sourceRange->duration().toSampleIndex(kDecodeRate, core::RoundingMode::Ceil));
    } else {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "extractFromMediaFile requires an explicit sourceRange duration");
    }

    auto swrRes = createStereoFloatToMono16kResampler(kDecodeRate);
    if (!swrRes) {
        return core::Err(swrRes.error().code, swrRes.error().message);
    }
    SwrPtr swr = std::move(swrRes.value());

    constexpr std::size_t kChunkFrames = kDecodeRate; // 1.0s bounded buffer
    std::vector<float> stereoChunk(kChunkFrames * 2U, 0.0f);

    ExtractedMono16kAudio out;
    out.samples.reserve(static_cast<std::size_t>(
        (totalSrcFrames * ExtractedMono16kAudio::kSampleRate) / kDecodeRate + 64));

    std::int64_t processed = 0;
    while (processed < totalSrcFrames) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Audio extraction cancelled");
        }
        const std::size_t n = static_cast<std::size_t>(
            std::min<std::int64_t>(static_cast<std::int64_t>(kChunkFrames),
                                   totalSrcFrames - processed));
        if (!decRes.value()->readStereoFrames(startSample + processed, n, stereoChunk.data())) {
            return core::Err(core::ErrorCode::DecodeError,
                             "Failed while decoding audio frames for 16 kHz extraction");
        }

        appendResampledChunk(
            swr.get(), stereoChunk.data(), static_cast<int>(n), kDecodeRate, out.samples);
        processed += static_cast<std::int64_t>(n);
        if (onProgress) {
            onProgress(static_cast<double>(processed) / static_cast<double>(totalSrcFrames));
        }
    }

    appendResampledChunk(swr.get(), nullptr, 0, kDecodeRate, out.samples);

    const core::Rational rate16k{static_cast<std::int64_t>(ExtractedMono16kAudio::kSampleRate), 1};
    out.timelineStartOffset =
        timelineStartOffset.rescaledTo(rate16k, core::RoundingMode::Nearest);
    out.duration = core::RationalTime{static_cast<std::int64_t>(out.samples.size()), rate16k};
    return out;
}

} // namespace cutpro::ai
