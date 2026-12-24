#include <cutpro/ai/analysis/scene_detector.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace cutpro::ai {

namespace {

struct LumaSignature {
    std::array<float, 64> hist{};      // Normalized 64-bin luminance PDF (`sum == 1.0`)
    std::array<float, 16> blockMean{}; // 4x4 spatial grid mean luminance (`[0..255]`)
    float globalMean = 0.0f;
    float globalStdDev = 0.0f;
};

[[nodiscard]] LumaSignature computeFrameLumaSignature(const media::VideoFrame& vf) noexcept {
    LumaSignature sig{};
    if (vf.width < 4U || vf.height < 4U || vf.planeY.empty()) {
        return sig;
    }

    const bool isP010 = (vf.format == media::VideoPixelFormat::P010LE);
    const std::uint32_t stepX = std::max<std::uint32_t>(1U, vf.width / 160U);
    const std::uint32_t stepY = std::max<std::uint32_t>(1U, vf.height / 90U);

    std::array<std::uint64_t, 64> rawHist{};
    std::array<double, 16> blockSum{};
    std::array<std::uint64_t, 16> blockCount{};
    double totalSum = 0.0;
    double totalSqSum = 0.0;
    std::uint64_t totalSamples = 0;

    for (std::uint32_t y = 0; y < vf.height; y += stepY) {
        const std::uint32_t by = std::min<std::uint32_t>((y * 4U) / vf.height, 3U);
        const std::uint8_t* rowPtr = vf.planeY.data() + static_cast<std::size_t>(y) * vf.strideY;
        const auto* row16 = reinterpret_cast<const std::uint16_t*>(rowPtr);

        for (std::uint32_t x = 0; x < vf.width; x += stepX) {
            const std::uint8_t luma8 =
                isP010 ? static_cast<std::uint8_t>(row16[x] >> 8U) : rowPtr[x];
            const auto v = static_cast<double>(luma8);
            const std::size_t bin = static_cast<std::size_t>(luma8 >> 2U); // 0..63
            ++rawHist[bin];

            const std::uint32_t bx = std::min<std::uint32_t>((x * 4U) / vf.width, 3U);
            const std::size_t bIdx = static_cast<std::size_t>(by) * 4U + bx;
            blockSum[bIdx] += v;
            ++blockCount[bIdx];

            totalSum += v;
            totalSqSum += v * v;
            ++totalSamples;
        }
    }

    if (totalSamples == 0U) {
        return sig;
    }

    const float invTotal = 1.0f / static_cast<float>(totalSamples);
    for (std::size_t i = 0; i < 64U; ++i) {
        sig.hist[i] = static_cast<float>(rawHist[i]) * invTotal;
    }
    for (std::size_t k = 0; k < 16U; ++k) {
        sig.blockMean[k] = (blockCount[k] > 0U)
                               ? static_cast<float>(blockSum[k] / static_cast<double>(blockCount[k]))
                               : 0.0f;
    }

    const double mean = totalSum / static_cast<double>(totalSamples);
    const double var = std::max(0.0, (totalSqSum / static_cast<double>(totalSamples)) - mean * mean);
    sig.globalMean = static_cast<float>(mean);
    sig.globalStdDev = static_cast<float>(std::sqrt(var));
    return sig;
}

[[nodiscard]] float computeCutDifferenceScore(const LumaSignature& prev,
                                              const LumaSignature& cur) noexcept {
    // 1. Half-L1 histogram distance in `[0.0 .. 1.0]` (Total Variation distance)
    float l1Sum = 0.0f;
    for (std::size_t i = 0; i < 64U; ++i) {
        l1Sum += std::abs(cur.hist[i] - prev.hist[i]);
    }
    const float histTv = std::clamp(0.5f * l1Sum, 0.0f, 1.0f);

    // 2. 4x4 spatial block mean absolute difference normalized to `[0.0 .. 1.0]`
    //    (catches spatial layout cuts even when two shots share identical global brightness!)
    float blockAbsSum = 0.0f;
    for (std::size_t k = 0; k < 16U; ++k) {
        blockAbsSum += std::abs(cur.blockMean[k] - prev.blockMean[k]);
    }
    const float spatialDiff = std::clamp((blockAbsSum / 16.0f) / 165.0f, 0.0f, 1.0f);

    // 3. Global mean + variance jump
    const float statsJump = std::clamp(
        (std::abs(cur.globalMean - prev.globalMean) +
         std::abs(cur.globalStdDev - prev.globalStdDev)) /
            190.0f,
        0.0f,
        1.0f);

    return std::clamp(std::max({histTv * 0.92f, spatialDiff, 0.55f * histTv + 0.45f * statsJump}),
                      0.0f,
                      1.0f);
}

} // namespace

SceneDetector::SceneDetector(std::size_t decoderPoolCapacity)
    : decoderPool_(std::max<std::size_t>(1U, decoderPoolCapacity)) {}

SceneDetector::~SceneDetector() {
    cancelAsync();
    waitForIdle();
}

void SceneDetector::setPlaybackActive(bool active) noexcept {
    playbackActive_.store(active, std::memory_order_release);
}

core::Result<SceneDetectResult> SceneDetector::analyzeFrames(
    std::span<const std::shared_ptr<const media::VideoFrame>> frames,
    const SceneDetectOptions& options,
    std::stop_token stopToken) {
    SceneDetectResult result;
    const float threshold = std::clamp(options.threshold, 0.05f, 0.95f);
    const double minGapSec = std::max(0.05, options.minSceneDuration.toSecondsDouble());

    bool hasPrev = false;
    LumaSignature prevSig{};
    double lastCutPtsSec = -1e9;
    double firstFramePtsSec = 0.0;

    for (const auto& frame : frames) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::InvalidState, "Scene detection cancelled");
        }
        if (!frame || frame->width < 4U || frame->height < 4U || frame->planeY.empty()) {
            continue;
        }

        const double ptsSec = frame->pts.toSecondsDouble();
        if (options.sourceRange.has_value()) {
            if (frame->pts < options.sourceRange->start() ||
                frame->pts >= options.sourceRange->end()) {
                continue;
            }
        }

        const LumaSignature curSig = computeFrameLumaSignature(*frame);
        if (!hasPrev) {
            prevSig = curSig;
            firstFramePtsSec = ptsSec;
            lastCutPtsSec = firstFramePtsSec;
            hasPrev = true;
            ++result.analyzedFrameCount;
            continue;
        }

        const float score = computeCutDifferenceScore(prevSig, curSig);
        if (score >= threshold && (ptsSec - lastCutPtsSec) >= (minGapSec - 1e-4)) {
            result.cuts.push_back(DetectedSceneCut{frame->pts, score});
            lastCutPtsSec = ptsSec;
        }

        prevSig = curSig;
        ++result.analyzedFrameCount;
    }

    return result;
}

core::Result<SceneDetectResult> SceneDetector::analyzeFile(
    const std::filesystem::path& mediaPath,
    const core::RationalTime& totalAssetDuration,
    const SceneDetectOptions& options,
    ProgressCallback onProgress,
    std::stop_token stopToken) {
    if (mediaPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Media path is empty for SceneDetector");
    }

    const core::Rational microRate{1000000, 1};
    const core::RationalTime rangeStart =
        options.sourceRange.has_value()
            ? options.sourceRange->start()
            : core::RationalTime{0, microRate};
    const core::RationalTime rangeEnd =
        options.sourceRange.has_value() ? options.sourceRange->end() : totalAssetDuration;

    const double startSec = std::max(0.0, rangeStart.toSecondsDouble());
    const double endSec = std::max(startSec, rangeEnd.toSecondsDouble());
    const double totalSpanSec = endSec - startSec;
    if (totalSpanSec <= 0.04) {
        return SceneDetectResult{};
    }

    SceneDetectResult out;
    const float threshold = std::clamp(options.threshold, 0.05f, 0.95f);
    const double minGapSec = std::max(0.05, options.minSceneDuration.toSecondsDouble());

    media::VideoDecoderOptions decOpts;
    decOpts.hwMode = media::HwAccelMode::Auto;
    decOpts.allowSoftwareFallback = true;

    bool hasPrev = false;
    LumaSignature prevSig{};
    double lastAnalyzedPtsSec = -1.0;
    double lastCutPtsSec = startSec;

    constexpr double kChunkWindowSec = 0.85;
    double cursorSec = startSec;

    while (cursorSec < endSec - 1e-4) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::InvalidState, "Scene detection cancelled");
        }

        // Playback-aware throttling (`AGENTS.md` Rule 2)
        if (playbackActive_.load(std::memory_order_acquire)) {
            if (onProgress) {
                onProgress(SceneDetectProgress{
                    std::clamp((cursorSec - startSec) / totalSpanSec, 0.0, 0.99),
                    out.analyzedFrameCount,
                    out.cuts.size(),
                    true,
                });
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(35));
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState, "Scene detection cancelled");
            }
        }

        const double winEndSec = std::min(endSec, cursorSec + kChunkWindowSec);
        const core::RationalTime w0{
            static_cast<std::int64_t>(std::llround(cursorSec * 1000000.0)), microRate};
        const core::RationalTime w1{
            static_cast<std::int64_t>(std::llround(winEndSec * 1000000.0)), microRate};

        auto chunkRes = decoderPool_.decodeRange(mediaPath, w0, w1, 40U, decOpts, stopToken);
        if (!chunkRes.hasValue()) {
            return core::Err(chunkRes.error().code, chunkRes.error().message);
        }

        double maxFrameEndSec = cursorSec;
        for (const auto& frame : chunkRes.value()) {
            if (!frame || frame->planeY.empty()) {
                continue;
            }
            const double fSec = frame->pts.toSecondsDouble();
            const double fEndSec =
                fSec + std::max(0.008, frame->duration.toSecondsDouble());
            maxFrameEndSec = std::max(maxFrameEndSec, fEndSec);

            if (fSec <= lastAnalyzedPtsSec + 1e-5 || fSec < startSec - 1e-4 ||
                fSec >= endSec - 1e-5) {
                continue;
            }
            lastAnalyzedPtsSec = fSec;

            const LumaSignature curSig = computeFrameLumaSignature(*frame);
            if (!hasPrev) {
                prevSig = curSig;
                lastCutPtsSec = fSec;
                hasPrev = true;
                ++out.analyzedFrameCount;
                continue;
            }

            const float score = computeCutDifferenceScore(prevSig, curSig);
            if (score >= threshold && (fSec - lastCutPtsSec) >= (minGapSec - 1e-4)) {
                out.cuts.push_back(DetectedSceneCut{frame->pts, score});
                lastCutPtsSec = fSec;
            }
            prevSig = curSig;
            ++out.analyzedFrameCount;
        }

        cursorSec = std::max(winEndSec, maxFrameEndSec);
        if (onProgress) {
            onProgress(SceneDetectProgress{
                std::clamp((cursorSec - startSec) / totalSpanSec, 0.0, 1.0),
                out.analyzedFrameCount,
                out.cuts.size(),
                false,
            });
        }
    }

    return out;
}

bool SceneDetector::startAsync(std::filesystem::path mediaPath,
                               core::RationalTime totalAssetDuration,
                               SceneDetectOptions options,
                               ProgressCallback onProgress,
                               CompletionCallback onComplete) {
    if (running_.exchange(true, std::memory_order_acq_rel)) {
        return false;
    }
    waitForIdle();

    worker_ = std::jthread([this,
                            path = std::move(mediaPath),
                            dur = totalAssetDuration,
                            opts = std::move(options),
                            progCb = std::move(onProgress),
                            doneCb = std::move(onComplete)](std::stop_token st) mutable {
        auto res = analyzeFile(path, dur, opts, progCb, st);
        running_.store(false, std::memory_order_release);
        if (doneCb) {
            doneCb(std::move(res));
        }
    });
    return true;
}

void SceneDetector::cancelAsync() {
    if (worker_.joinable()) {
        worker_.request_stop();
    }
}

void SceneDetector::waitForIdle() {
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false, std::memory_order_release);
}

} // namespace cutpro::ai
