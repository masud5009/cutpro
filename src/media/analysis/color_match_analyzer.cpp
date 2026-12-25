#include <cutpro/media/analysis/color_match_analyzer.h>

#include <cutpro/core/math/cube_lut.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/media/decode/video_decoder.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <thread>
#include <utility>
#include <vector>

namespace cutpro::media {

namespace {

struct YuvMatrixCoeffs {
    float crToR;
    float cbToG;
    float crToG;
    float cbToB;
};

[[nodiscard]] YuvMatrixCoeffs matrixCoeffsFor(core::MatrixCoefficients m) noexcept {
    switch (m) {
        case core::MatrixCoefficients::BT601:
            return {1.402f, 0.344136286f, 0.714136286f, 1.772f};
        case core::MatrixCoefficients::BT2020NCL:
            return {1.4746f, 0.164553127f, 0.571353127f, 1.8814f};
        case core::MatrixCoefficients::BT709:
        case core::MatrixCoefficients::IdentityRGB:
        default:
            return {1.5748f, 0.187324273f, 0.468124273f, 1.8556f};
    }
}

// Yields worker CPU/IO bandwidth politely while timeline playback is active, waking immediately on stop.
bool throttleIfPlaying(const std::function<bool()>& isPlaybackActive, std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return false;
    }
    if (isPlaybackActive && isPlaybackActive()) {
        for (int i = 0; i < 3; ++i) {
            if (stopToken.stop_requested()) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    }
    return !stopToken.stop_requested();
}

[[nodiscard]] core::RationalTime clampLocalTime(const core::RationalTime& t,
                                                const core::RationalTime& duration) noexcept {
    const core::RationalTime zero{0, duration.rate()};
    if (duration <= zero) {
        return zero;
    }
    // Stay half a millisecond inside the end so `frame.pts <= targetPts < end` hits the last frame
    const core::RationalTime safeMax =
        (duration > core::RationalTime{1, core::Rational{1000, 1}})
            ? (duration - core::RationalTime{1, core::Rational{1000, 1}})
            : zero;
    if (t < zero) {
        return zero;
    }
    if (t > safeMax) {
        return safeMax;
    }
    return t;
}

} // namespace

core::ColorMatchFrame extractColorMatchFrame(const VideoFrame& frame,
                                             std::uint32_t maxWidth,
                                             std::uint32_t maxHeight,
                                             core::EvaluatedInputColor inputColor) {
    core::ColorMatchFrame out;
    const bool is10Bit = frame.format == VideoPixelFormat::P010LE;
    const std::size_t bytes = is10Bit ? 2U : 1U;
    const std::size_t chromaW = (static_cast<std::size_t>(frame.width) + 1U) / 2U;
    const std::size_t chromaH = (static_cast<std::size_t>(frame.height) + 1U) / 2U;
    if (frame.width == 0U || frame.height == 0U || maxWidth == 0U || maxHeight == 0U ||
        frame.strideY < frame.width * bytes || frame.strideUV < chromaW * 2U * bytes ||
        frame.planeY.size() <
            static_cast<std::size_t>(frame.strideY) * (frame.height - 1U) + frame.width * bytes ||
        frame.planeUV.size() <
            static_cast<std::size_t>(frame.strideUV) * (chromaH - 1U) + chromaW * 2U * bytes) {
        return out;
    }

    const double scale = std::min({1.0,
                                   static_cast<double>(maxWidth) / static_cast<double>(frame.width),
                                   static_cast<double>(maxHeight) / static_cast<double>(frame.height)});
    out.width = std::max<std::uint32_t>(
        2U, static_cast<std::uint32_t>(std::lround(static_cast<double>(frame.width) * scale)));
    out.height = std::max<std::uint32_t>(
        2U, static_cast<std::uint32_t>(std::lround(static_cast<double>(frame.height) * scale)));

    const std::size_t pixelCount = static_cast<std::size_t>(out.width) * out.height;
    out.rgb.resize(pixelCount);

    const bool hasAlpha =
        frame.planeA.size() >= static_cast<std::size_t>(frame.width) * frame.height;
    if (hasAlpha) {
        out.alpha.resize(pixelCount, 1.0f);
    }

    const auto readPlane = [bytes](const std::vector<std::uint8_t>& plane,
                                   std::size_t offset) noexcept -> float {
        if (bytes == 1U) {
            return static_cast<float>(plane[offset]) / 255.0f;
        }
        const auto word = static_cast<std::uint32_t>(plane[offset]) |
                          (static_cast<std::uint32_t>(plane[offset + 1U]) << 8U);
        return static_cast<float>(word) / 65472.0f;
    };

    const bool fullRange = frame.colorSpace.range == core::ColorRange::Full;
    const float maxCode = is10Bit ? 1023.0f : 255.0f;
    const float codeScale = is10Bit ? 4.0f : 1.0f;
    const float lumaBlack = fullRange ? 0.0f : 16.0f * codeScale / maxCode;
    const float lumaGain = fullRange ? 1.0f : maxCode / (219.0f * codeScale);
    const float chromaZero = 128.0f * codeScale / maxCode;
    const float chromaGain = fullRange ? 1.0f : maxCode / (224.0f * codeScale);
    const YuvMatrixCoeffs k = matrixCoeffsFor(frame.colorSpace.matrix);

    // Average 2x2 sub-taps per output pixel so downscaling sharp 4K/1080p edges never aliases
    constexpr std::uint32_t kTaps = 2U;
    constexpr float kInvTapCount = 1.0f / static_cast<float>(kTaps * kTaps);

    for (std::uint32_t dy = 0; dy < out.height; ++dy) {
        for (std::uint32_t dx = 0; dx < out.width; ++dx) {
            core::Vec3 sumRgb{0.0f, 0.0f, 0.0f};
            float sumA = 0.0f;

            for (std::uint32_t ty = 0; ty < kTaps; ++ty) {
                const std::size_t py = std::min<std::size_t>(
                    frame.height - 1U,
                    ((static_cast<std::size_t>(dy) * kTaps + ty) * 2U + 1U) * frame.height /
                        (2U * static_cast<std::size_t>(out.height) * kTaps));
                const std::size_t rowY = py * frame.strideY;
                const std::size_t rowUV = (py / 2U) * frame.strideUV;
                const std::size_t rowA = py * frame.width;

                for (std::uint32_t tx = 0; tx < kTaps; ++tx) {
                    const std::size_t px = std::min<std::size_t>(
                        frame.width - 1U,
                        ((static_cast<std::size_t>(dx) * kTaps + tx) * 2U + 1U) * frame.width /
                            (2U * static_cast<std::size_t>(out.width) * kTaps));
                    const std::size_t uv = rowUV + (px / 2U) * 2U * bytes;

                    const float rawYVal =
                        (readPlane(frame.planeY, rowY + px * bytes) - lumaBlack) * lumaGain;
                    const float y = inputColor.active() ? rawYVal : std::clamp(rawYVal, 0.0f, 1.0f);
                    const float cb = (readPlane(frame.planeUV, uv) - chromaZero) * chromaGain;
                    const float cr =
                        (readPlane(frame.planeUV, uv + bytes) - chromaZero) * chromaGain;

                    if (inputColor.active()) {
                        const core::Vec3 logRgb{
                            y + k.crToR * cr,
                            y - k.cbToG * cb - k.crToG * cr,
                            y + k.cbToB * cb,
                        };
                        const core::Vec3 conv = core::evaluateInputColorTransform(
                            logRgb, inputColor.profile, inputColor.exposureEv);
                        sumRgb.x += conv.x;
                        sumRgb.y += conv.y;
                        sumRgb.z += conv.z;
                    } else {
                        sumRgb.x += std::clamp(y + k.crToR * cr, 0.0f, 1.0f);
                        sumRgb.y += std::clamp(y - k.cbToG * cb - k.crToG * cr, 0.0f, 1.0f);
                        sumRgb.z += std::clamp(y + k.cbToB * cb, 0.0f, 1.0f);
                    }
                    if (hasAlpha) {
                        sumA += static_cast<float>(frame.planeA[rowA + px]) / 255.0f;
                    }
                }
            }

            const std::size_t dstIdx = static_cast<std::size_t>(dy) * out.width + dx;
            out.rgb[dstIdx] = core::Vec3{
                sumRgb.x * kInvTapCount,
                sumRgb.y * kInvTapCount,
                sumRgb.z * kInvTapCount,
            };
            if (hasAlpha) {
                out.alpha[dstIdx] = sumA * kInvTapCount;
            }
        }
    }

    return out;
}

core::Result<AnalyzedColorMatchSource> analyzeClipForColorMatch(
    const ColorMatchClipAnalysisRequest& request,
    std::stop_token stopToken) {
    if (request.filePath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Media file path is empty");
    }
    if (!throttleIfPlaying(request.isPlaybackActive, stopToken)) {
        return core::Err(core::ErrorCode::Cancelled, "Color match cancelled");
    }

    VideoDecoderOptions decOpts;
    decOpts.hwMode = HwAccelMode::Auto;
    decOpts.shrink = 4; // Decode directly at quarter resolution; never hold full-res frames in RAM

    auto decRes = VideoDecoder::open(request.filePath, decOpts);
    if (!decRes) {
        return core::Err(decRes.error().code, decRes.error().message);
    }
    VideoDecoder& decoder = *decRes.value();

    // Load optional `.cube` LUT once on the worker when evaluating a graded reference clip
    std::optional<core::CubeLut> loadedRefLut;
    if (request.applyClipExistingGrade && request.clip.colorGrade.enabled &&
        request.clip.colorGrade.lut.enabled && !request.clip.colorGrade.lut.lutPath.empty()) {
        if (auto lutRes = core::CubeLut::parseFromFile(request.clip.colorGrade.lut.lutPath)) {
            loadedRefLut = std::move(lutRes.value());
        }
    }
    const core::CubeLut* refLutPtr = loadedRefLut.has_value() ? &*loadedRefLut : nullptr;

    struct SamplePlanItem {
        core::RationalTime localTime;
        core::RationalTime sourcePts;
        bool isRepresentativePreview = false;
    };

    std::vector<SamplePlanItem> plan;
    const bool singleStillOrFreeze =
        (request.mediaKind == core::MediaKind::Image) || request.clip.timeRemap.isFreezeFrame();

    const core::RationalTime repLocal = clampLocalTime(
        request.focusLocalTime.value_or(request.previewLocalTime), request.clip.duration);

    if (singleStillOrFreeze) {
        plan.push_back(SamplePlanItem{repLocal, request.clip.mapToSourceTime(repLocal), true});
    } else if (request.focusLocalTime.has_value()) {
        // Multi-frame neighborhood around the chosen reference time (`-0.30s .. +0.30s`)
        constexpr std::array<std::int64_t, 5> kOffsetsMs{-300, -150, 0, 150, 300};
        for (const std::int64_t offMs : kOffsetsMs) {
            const core::RationalTime loc = clampLocalTime(
                repLocal + core::RationalTime{offMs, core::Rational{1000, 1}},
                request.clip.duration);
            plan.push_back(SamplePlanItem{loc, request.clip.mapToSourceTime(loc), offMs == 0});
        }
    } else {
        // Spread `kColorMatchClipSampleCount` frames evenly across `[0, clip.duration]`
        plan.reserve(kColorMatchClipSampleCount + 1U);
        for (std::size_t i = 0; i < kColorMatchClipSampleCount; ++i) {
            const core::RationalTime loc = clampLocalTime(
                core::RationalTime{
                    request.clip.duration.value() * static_cast<std::int64_t>(2U * i + 1U),
                    core::Rational{request.clip.duration.rate().num *
                                       static_cast<std::int64_t>(2U * kColorMatchClipSampleCount),
                                   request.clip.duration.rate().den}},
                request.clip.duration);
            plan.push_back(SamplePlanItem{loc, request.clip.mapToSourceTime(loc), false});
        }
        plan.push_back(SamplePlanItem{repLocal, request.clip.mapToSourceTime(repLocal), true});
    }

    // Sort in ascending `sourcePts` order so FFmpeg advances sequentially without backward seeks
    std::stable_sort(plan.begin(), plan.end(), [](const SamplePlanItem& a, const SamplePlanItem& b) {
        if (a.sourcePts != b.sourcePts) {
            return a.sourcePts < b.sourcePts;
        }
        return static_cast<int>(a.isRepresentativePreview) >
               static_cast<int>(b.isRepresentativePreview);
    });

    std::vector<core::ColorMatchFrame> analysisFrames;
    analysisFrames.reserve(plan.size());
    core::ColorMatchFrame previewFrame;
    const VideoFrame* lastDecodedPtr = nullptr;

    for (const SamplePlanItem& item : plan) {
        if (!throttleIfPlaying(request.isPlaybackActive, stopToken)) {
            return core::Err(core::ErrorCode::Cancelled, "Color match cancelled");
        }

        const auto frameRes = decoder.decodeFrameAt(item.sourcePts, stopToken);
        if (!frameRes || frameRes.value() == nullptr) {
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::Cancelled, "Color match cancelled");
            }
            continue;
        }

        const VideoFrame& vf = *frameRes.value();
        if (item.isRepresentativePreview || !previewFrame.valid()) {
            core::ColorMatchFrame pv = extractColorMatchFrame(
                vf, kColorMatchPreviewMaxWidth, kColorMatchPreviewMaxHeight, request.inputColor);
            if (request.applyClipExistingGrade) {
                pv = core::evaluateGradeOnColorMatchFrame(
                    pv, request.clip.colorGrade, refLutPtr, item.localTime);
            }
            if (pv.valid()) {
                previewFrame = std::move(pv);
            }
            // When `repLocal` was added solely for `previewFrame` on a multi-frame target clip,
            // do not double-count it if we already have `kColorMatchClipSampleCount` sample items.
            if (item.isRepresentativePreview && !singleStillOrFreeze &&
                !request.focusLocalTime.has_value()) {
                continue;
            }
        }

        if (&vf == lastDecodedPtr && !analysisFrames.empty()) {
            continue; // Deduplicate identical decoded frame on very short clips
        }
        lastDecodedPtr = &vf;

        core::ColorMatchFrame small = extractColorMatchFrame(
            vf, kColorMatchAnalysisMaxWidth, kColorMatchAnalysisMaxHeight, request.inputColor);
        if (request.applyClipExistingGrade) {
            small = core::evaluateGradeOnColorMatchFrame(
                small, request.clip.colorGrade, refLutPtr, item.localTime);
        }
        if (small.valid()) {
            analysisFrames.push_back(std::move(small));
        }
    }

    if (analysisFrames.empty()) {
        return core::Err(core::ErrorCode::ParseError, "Could not decode any frames from media");
    }

    AnalyzedColorMatchSource out;
    out.sampleSet = core::buildColorMatchSampleSet(analysisFrames);
    out.previewFrame = std::move(previewFrame);
    if (!out.sampleSet.usable) {
        return core::Err(core::ErrorCode::InvalidState,
                         "Clip is too dark, blank or transparent to analyze");
    }
    return out;
}

core::Result<AnalyzedColorMatchSource> analyzeStillPictureForColorMatch(
    const std::filesystem::path& filePath,
    const std::function<bool()>& isPlaybackActive,
    std::stop_token stopToken,
    core::EvaluatedInputColor inputColor) {
    ColorMatchClipAnalysisRequest req;
    req.filePath = filePath;
    req.mediaKind = core::MediaKind::Image;
    req.clip.duration = core::RationalTime{1, core::Rational{1, 1}};
    req.inputColor = inputColor;
    req.isPlaybackActive = isPlaybackActive;
    return analyzeClipForColorMatch(req, stopToken);
}

} // namespace cutpro::media
