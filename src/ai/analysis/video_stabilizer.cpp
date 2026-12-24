#include <cutpro/ai/analysis/video_stabilizer.h>

#include <cutpro/core/model/clip.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace cutpro::ai {

namespace {

constexpr core::RectF kCentralCameraRoi{0.18f, 0.18f, 0.64f, 0.64f};

[[nodiscard]] MotionTrackerConfig makeCameraStabilizerConfig() noexcept {
    MotionTrackerConfig cfg;
    cfg.mode = core::TrackerBindingMode::PositionScaleRotation;
    cfg.pyramidLevels = 3;
    cfg.coarseSearchRadiusPx = 16;
    cfg.minConfidenceThreshold = 0.42f;
    cfg.stopOnOcclusion = false;
    return cfg;
}

struct TrajectoryAccumulator {
    PlanarPointMotionTracker tracker;
    MotionTrackerConfig cfg = makeCameraStabilizerConfig();
    bool hasAnchor = false;
    float anchorCumDx = 0.0f;
    float anchorCumDy = 0.0f;
    float anchorCumScale = 1.0f;
    float anchorCumRotDeg = 0.0f;

    float lastCumDx = 0.0f;
    float lastCumDy = 0.0f;
    float lastCumScale = 1.0f;
    float lastCumRotDeg = 0.0f;

    [[nodiscard]] core::StabilizationSample stepFrame(const media::VideoFrame& vf) {
        const float fw = static_cast<float>(std::max<std::uint32_t>(1U, vf.width));
        const float fh = static_cast<float>(std::max<std::uint32_t>(1U, vf.height));

        if (!hasAnchor) {
            const auto initRes = tracker.initialize(vf, kCentralCameraRoi, cfg);
            hasAnchor = initRes.hasValue();
            return core::StabilizationSample{
                vf.pts,
                core::Vec2{0.0f, 0.0f},
                1.0f,
                0.0f,
                1.0f,
            };
        }

        const core::Vec2 refCenter = tracker.referenceCenterPx();
        const auto trRes = tracker.trackFrame(vf);

        float conf = 0.0f;
        bool needReanchor = false;

        if (trRes.hasValue() && !trRes->occluded && trRes->confidence >= cfg.minConfidenceThreshold) {
            conf = trRes->confidence;
            const float relDx = (trRes->centerX - refCenter.x) / fw;
            const float relDy = (trRes->centerY - refCenter.y) / fh;
            const float relScale = std::clamp(trRes->scale, 0.65f, 1.50f);
            const float relRot = std::clamp(trRes->rotationDegrees, -25.0f, 25.0f);

            lastCumDx = anchorCumDx + relDx;
            lastCumDy = anchorCumDy + relDy;
            lastCumScale = std::clamp(anchorCumScale * relScale, 0.35f, 2.80f);
            lastCumRotDeg = anchorCumRotDeg + relRot;

            if (std::abs(relDx) > 0.09f || std::abs(relDy) > 0.09f ||
                std::abs(relRot) > 6.0f || conf < 0.72f) {
                needReanchor = true;
            }
        } else {
            // Occlusion / flash-frame hold: keep cumulative pose continuous & re-anchor immediately
            needReanchor = true;
        }

        if (needReanchor) {
            anchorCumDx = lastCumDx;
            anchorCumDy = lastCumDy;
            anchorCumScale = lastCumScale;
            anchorCumRotDeg = lastCumRotDeg;
            const auto reInit = tracker.initialize(vf, kCentralCameraRoi, cfg);
            hasAnchor = reInit.hasValue();
        }

        return core::StabilizationSample{
            vf.pts,
            core::Vec2{lastCumDx, lastCumDy},
            lastCumScale,
            lastCumRotDeg,
            conf,
        };
    }
};

} // namespace

VideoStabilizer::VideoStabilizer(std::size_t decoderPoolCapacity)
    : decoderPool_(std::max<std::size_t>(1U, decoderPoolCapacity)) {}

VideoStabilizer::~VideoStabilizer() {
    cancelAsync();
    waitForIdle();
}

void VideoStabilizer::setPlaybackActive(bool active) noexcept {
    playbackActive_.store(active, std::memory_order_release);
}

core::Result<core::StabilizationSettings> VideoStabilizer::analyzeFrames(
    std::span<const std::shared_ptr<const media::VideoFrame>> frames,
    float smoothness,
    float maxAutoCrop,
    bool edgeMirrorPadding,
    std::stop_token stopToken) {
    if (frames.size() < 2U) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Video stabilization requires at least 2 video frames");
    }

    core::StabilizationSettings out;
    out.enabled = true;
    out.smoothness = std::clamp(smoothness, 0.0f, 1.0f);
    out.maxAutoCrop = std::clamp(maxAutoCrop, 0.0f, 0.35f);
    out.edgeMirrorPadding = edgeMirrorPadding;
    out.samples.reserve(frames.size());

    TrajectoryAccumulator accum;
    for (const auto& f : frames) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::InvalidState, "Video stabilization cancelled");
        }
        if (!f || f->width < 8U || f->height < 8U || f->planeY.empty()) {
            continue;
        }
        out.samples.push_back(accum.stepFrame(*f));
    }

    if (out.samples.size() < 2U) {
        return core::Err(core::ErrorCode::InvalidState,
                         "Insufficient valid video frames decoded for stabilization");
    }
    return out;
}

core::Result<core::StabilizationSettings> VideoStabilizer::analyzeFile(
    const StabilizeAnalyzeRequest& request,
    ProgressCallback onProgress,
    std::stop_token stopToken) {
    if (request.mediaPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Media path is empty for VideoStabilizer");
    }

    const core::Rational microRate{1000000, 1};
    const double startSec = std::max(0.0, request.sourceSpan.start().toSecondsDouble());
    const double endSec = std::max(startSec, request.sourceSpan.end().toSecondsDouble());
    const double spanSec = endSec - startSec;
    if (spanSec <= 0.04) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Source span is too short for video stabilization");
    }

    core::StabilizationSettings out;
    out.enabled = true;
    out.smoothness = std::clamp(request.smoothness, 0.0f, 1.0f);
    out.maxAutoCrop = std::clamp(request.maxAutoCrop, 0.0f, 0.35f);
    out.edgeMirrorPadding = request.edgeMirrorPadding;
    const auto [fSize, fTicks] = core::captureMediaFileSignature(request.mediaPath);
    out.sourceFileSizeSnapshot = fSize;
    out.sourceLastWriteTicksSnapshot = fTicks;

    media::VideoDecoderOptions decOpts;
    decOpts.hwMode = media::HwAccelMode::Auto;
    decOpts.allowSoftwareFallback = true;

    TrajectoryAccumulator accum;
    double lastProcessedPtsSec = -1.0;
    constexpr double kChunkWindowSec = 0.85;
    double cursorSec = startSec;

    while (cursorSec < endSec - 1e-4) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::InvalidState, "Video stabilization cancelled");
        }

        if (playbackActive_.load(std::memory_order_acquire)) {
            if (onProgress) {
                onProgress(StabilizeAnalyzeProgress{
                    std::clamp((cursorSec - startSec) / spanSec, 0.0, 0.99),
                    out.samples.size(),
                    1.0f,
                    true,
                });
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(35));
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState, "Video stabilization cancelled");
            }
        }

        const double winEndSec = std::min(endSec + 0.04, cursorSec + kChunkWindowSec);
        const core::RationalTime w0{
            static_cast<std::int64_t>(std::llround(cursorSec * 1000000.0)), microRate};
        const core::RationalTime w1{
            static_cast<std::int64_t>(std::llround(winEndSec * 1000000.0)), microRate};

        auto chunkRes = decoderPool_.decodeRange(request.mediaPath, w0, w1, 40U, decOpts, stopToken);
        if (!chunkRes.hasValue()) {
            return core::Err(chunkRes.error().code, chunkRes.error().message);
        }

        double maxFrameEndSec = cursorSec;
        float latestConf = 1.0f;
        for (const auto& frame : chunkRes.value()) {
            if (!frame || frame->planeY.empty()) {
                continue;
            }
            const double fSec = frame->pts.toSecondsDouble();
            const double fEndSec =
                fSec + std::max(0.008, frame->duration.toSecondsDouble());
            maxFrameEndSec = std::max(maxFrameEndSec, fEndSec);

            if (fSec <= lastProcessedPtsSec + 1e-5 || fSec < startSec - 0.05 ||
                fSec > endSec + 0.05) {
                continue;
            }
            lastProcessedPtsSec = fSec;

            const core::StabilizationSample sample = accum.stepFrame(*frame);
            latestConf = sample.confidence;
            out.samples.push_back(sample);
        }

        cursorSec = std::max(winEndSec, maxFrameEndSec);
        if (onProgress) {
            onProgress(StabilizeAnalyzeProgress{
                std::clamp((cursorSec - startSec) / spanSec, 0.0, 1.0),
                out.samples.size(),
                latestConf,
                false,
            });
        }
    }

    if (out.samples.size() < 2U) {
        return core::Err(core::ErrorCode::InvalidState,
                         "Insufficient video frames decoded for stabilization");
    }
    return out;
}

bool VideoStabilizer::startAsync(StabilizeAnalyzeRequest request,
                                 ProgressCallback onProgress,
                                 CompletionCallback onComplete) {
    if (running_.exchange(true, std::memory_order_acq_rel)) {
        return false;
    }
    waitForIdle();

    worker_ = std::jthread([this,
                            req = std::move(request),
                            progCb = std::move(onProgress),
                            doneCb = std::move(onComplete)](std::stop_token st) mutable {
        auto res = analyzeFile(req, progCb, st);
        running_.store(false, std::memory_order_release);
        if (doneCb) {
            doneCb(std::move(res));
        }
    });
    return true;
}

void VideoStabilizer::cancelAsync() {
    if (worker_.joinable()) {
        worker_.request_stop();
    }
}

void VideoStabilizer::waitForIdle() {
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false, std::memory_order_release);
}

} // namespace cutpro::ai
