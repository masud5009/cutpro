#include <cutpro/ai/analysis/face_tracker.h>

#include <cutpro/ai/imaging/retouch.h>
#include <cutpro/core/model/clip_placement.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace cutpro::ai {

namespace {

constexpr double kFaceSampleSec = 0.08;      // ~12.5 Hz detection rate (fast on iGPU / CPU)
constexpr double kDropoutGraceSec = 0.20;    // Brief cover/blink gap before fading out
constexpr double kFadeInSec = 0.16;          // Soft ramp-in when a face enters
constexpr double kFadeOutSec = 0.26;         // Soft ramp-out when a face leaves / turns away
constexpr double kMaxTrackGapResetSec = 0.75; // Re-entering after this starts fresh fade-in

[[nodiscard]] bool readableFrame(const media::VideoFrame& f) noexcept {
    return f.width >= 16U && f.height >= 16U && !f.planeY.empty() && !f.planeUV.empty();
}

[[nodiscard]] Plane shrunkLuma(const media::VideoFrame& f, int width, int height) {
    Plane out(width, height);
    const int srcW = static_cast<int>(f.width);
    const int srcH = static_cast<int>(f.height);
    const bool tenBit = (f.format == media::VideoPixelFormat::P010LE);
    constexpr int kTaps = 4;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            float sum = 0.0f;
            for (int j = 0; j < kTaps; ++j) {
                const int sy = std::min(srcH - 1, (y * kTaps + j) * srcH / (height * kTaps));
                const std::uint8_t* row = f.planeY.data() + static_cast<std::size_t>(sy) * f.strideY;
                for (int i = 0; i < kTaps; ++i) {
                    const int sx = std::min(srcW - 1, (x * kTaps + i) * srcW / (width * kTaps));
                    sum += tenBit
                               ? static_cast<float>(row[static_cast<std::size_t>(sx) * 2U + 1U])
                               : static_cast<float>(row[sx]);
                }
            }
            out.at(x, y) = sum / (255.0f * kTaps * kTaps);
        }
    }
    return out;
}

[[nodiscard]] Picture buildUprightPicture(const media::VideoFrame& frame, int rotationDegrees) {
    const float fw = static_cast<float>(frame.width);
    const float fh = static_cast<float>(frame.height);
    const float k = std::min(1.0f, 640.0f / std::max(fw, fh));
    const int sw = std::max(16, static_cast<int>(fw * k));
    const int sh = std::max(16, static_cast<int>(fh * k));

    const Plane y = shrunkLuma(frame, sw, sh);
    const int uvSrcW = static_cast<int>(frame.width / 2U);
    const int uvSrcH = static_cast<int>(frame.height / 2U);
    const bool tenBit = (frame.format == media::VideoPixelFormat::P010LE);

    const auto sampleChroma = [&](int channel, float ux, float uy) noexcept -> float {
        if (uvSrcW <= 0 || uvSrcH <= 0) return 0.0f;
        const int sx = std::clamp(static_cast<int>(ux * uvSrcW), 0, uvSrcW - 1);
        const int sy = std::clamp(static_cast<int>(uy * uvSrcH), 0, uvSrcH - 1);
        const std::uint8_t* row = frame.planeUV.data() + static_cast<std::size_t>(sy) * frame.strideUV;
        const std::size_t idx = static_cast<std::size_t>(sx * 2 + channel);
        const float raw = tenBit ? static_cast<float>(row[idx * 2U + 1U]) : static_cast<float>(row[idx]);
        return (raw - 128.0f) / 255.0f;
    };

    const core::Vec2 corner = core::storedToUpright(core::Vec2{0.0f, 0.0f}, rotationDegrees);
    const core::Vec2 across = core::storedToUpright(core::Vec2{1.0f, 0.0f}, rotationDegrees);
    const bool sideways = std::abs(across.x - corner.x) < 0.5f;

    Picture upright(static_cast<std::uint32_t>(sideways ? sh : sw),
                    static_cast<std::uint32_t>(sideways ? sw : sh));
    for (std::uint32_t py = 0; py < upright.height; ++py) {
        std::uint8_t* row = upright.row(py);
        for (std::uint32_t px = 0; px < upright.width; ++px) {
            const core::Vec2 from = core::uprightToStored(
                core::Vec2{(static_cast<float>(px) + 0.5f) / static_cast<float>(upright.width),
                           (static_cast<float>(py) + 0.5f) / static_cast<float>(upright.height)},
                rotationDegrees);
            const float luma = y.clamped(static_cast<int>(from.x * sw), static_cast<int>(from.y * sh));
            const float cb = sampleChroma(0, from.x, from.y);
            const float cr = sampleChroma(1, from.x, from.y);
            const float r = std::clamp(luma + 1.402f * cr, 0.0f, 1.0f);
            const float g = std::clamp(luma - 0.344136f * cb - 0.714136f * cr, 0.0f, 1.0f);
            const float b = std::clamp(luma + 1.772f * cb, 0.0f, 1.0f);
            row[px * 4U + 0U] = static_cast<std::uint8_t>(std::lround(r * 255.0f));
            row[px * 4U + 1U] = static_cast<std::uint8_t>(std::lround(g * 255.0f));
            row[px * 4U + 2U] = static_cast<std::uint8_t>(std::lround(b * 255.0f));
            row[px * 4U + 3U] = 255;
        }
    }
    return upright;
}

[[nodiscard]] float rectIoU(const core::RectF& a, const core::RectF& b) noexcept {
    const float ix0 = std::max(a.x, b.x);
    const float iy0 = std::max(a.y, b.y);
    const float ix1 = std::min(a.x + a.width, b.x + b.width);
    const float iy1 = std::min(a.y + a.height, b.y + b.height);
    if (ix1 <= ix0 || iy1 <= iy0) return 0.0f;
    const float inter = (ix1 - ix0) * (iy1 - iy0);
    const float u = a.width * a.height + b.width * b.height - inter;
    return u > 1e-6f ? inter / u : 0.0f;
}

[[nodiscard]] core::Vec2 rectCenter(const core::RectF& r) noexcept {
    return {r.x + r.width * 0.5f, r.y + r.height * 0.5f};
}

// Smooths a contiguous shot segment bidirectionally (forward + backward EMA -> zero phase lag!).
void smoothFaceSegment(std::vector<core::TrackedFaceSample>& samples,
                       std::size_t first,
                       std::size_t last) {
    if (last <= first + 1U) {
        return;
    }

    auto blendSample = [](const core::TrackedFaceSample& a,
                          const core::TrackedFaceSample& b,
                          float w) -> core::TrackedFaceSample {
        core::TrackedFaceSample out = a;
        const float iw = 1.0f - w;
        out.box.x = a.box.x * iw + b.box.x * w;
        out.box.y = a.box.y * iw + b.box.y * w;
        out.box.width = a.box.width * iw + b.box.width * w;
        out.box.height = a.box.height * iw + b.box.height * w;
        out.leftEye.x = a.leftEye.x * iw + b.leftEye.x * w;
        out.leftEye.y = a.leftEye.y * iw + b.leftEye.y * w;
        out.rightEye.x = a.rightEye.x * iw + b.rightEye.x * w;
        out.rightEye.y = a.rightEye.y * iw + b.rightEye.y * w;
        out.mouth.x = a.mouth.x * iw + b.mouth.x * w;
        out.mouth.y = a.mouth.y * iw + b.mouth.y * w;
        return out;
    };

    const std::size_t count = last - first;
    std::vector<core::TrackedFaceSample> fwd(count);
    std::vector<core::TrackedFaceSample> bwd(count);

    fwd[0] = samples[first];
    for (std::size_t i = 1; i < count; ++i) {
        const core::TrackedFaceSample& cur = samples[first + i];
        const double dt = std::max(0.0, (cur.sourcePts - fwd[i - 1].sourcePts).toSecondsDouble());
        // If there was a long gap, reset smoother rather than pulling across empty space
        if (dt > kDropoutGraceSec + 0.1) {
            fwd[i] = cur;
        } else {
            const float alpha = static_cast<float>(std::clamp(1.0 - std::exp(-dt / 0.24), 0.18, 0.70));
            fwd[i] = blendSample(fwd[i - 1], cur, alpha);
            fwd[i].sourcePts = cur.sourcePts;
            fwd[i].confidence = cur.confidence;
            fwd[i].cut = cur.cut;
        }
    }

    bwd[count - 1] = samples[last - 1];
    for (std::size_t i = count - 1; i > 0; --i) {
        const std::size_t idx = i - 1;
        const core::TrackedFaceSample& cur = samples[first + idx];
        const double dt = std::max(0.0, (bwd[i].sourcePts - cur.sourcePts).toSecondsDouble());
        if (dt > kDropoutGraceSec + 0.1) {
            bwd[idx] = cur;
        } else {
            const float alpha = static_cast<float>(std::clamp(1.0 - std::exp(-dt / 0.24), 0.18, 0.70));
            bwd[idx] = blendSample(bwd[i], cur, alpha);
            bwd[idx].sourcePts = cur.sourcePts;
            bwd[idx].confidence = cur.confidence;
            bwd[idx].cut = cur.cut;
        }
    }

    for (std::size_t i = 0; i < count; ++i) {
        const float origConf = samples[first + i].confidence;
        const bool origCut = samples[first + i].cut;
        samples[first + i] = blendSample(fwd[i], bwd[i], 0.5f);
        samples[first + i].confidence = origConf;
        samples[first + i].cut = origCut;
    }
}

void insertFadeSamples(std::vector<core::TrackedFaceSample>& samples) {
    if (samples.empty()) return;

    // Partition into contiguous presence runs separated by cuts or gaps > `kMaxTrackGapResetSec`
    std::vector<core::TrackedFaceSample> out;
    out.reserve(samples.size() + 8);
    const core::Rational rate = samples.front().sourcePts.rate();

    std::size_t runStart = 0;
    while (runStart < samples.size()) {
        std::size_t runEnd = runStart + 1;
        while (runEnd < samples.size()) {
            const auto& prev = samples[runEnd - 1];
            const auto& cur = samples[runEnd];
            if (cur.cut || (cur.sourcePts - prev.sourcePts).toSecondsDouble() > kMaxTrackGapResetSec) {
                break;
            }
            ++runEnd;
        }

        const std::size_t runLen = runEnd - runStart;
        smoothFaceSegment(samples, runStart, runEnd);

        const double tEnter = samples[runStart].sourcePts.toSecondsDouble();
        const double tExit = samples[runEnd - 1].sourcePts.toSecondsDouble();

        // Optional leading fade-in anchor (0 confidence)
        if (!samples[runStart].cut && tEnter > 0.05) {
            core::TrackedFaceSample lead = samples[runStart];
            lead.sourcePts = core::RationalTime{
                static_cast<std::int64_t>(std::llround(std::max(0.0, tEnter - kFadeInSec) * rate.toDouble())),
                rate};
            lead.confidence = 0.0f;
            if (lead.sourcePts < samples[runStart].sourcePts) {
                out.push_back(lead);
            }
        }

        for (std::size_t i = 0; i < runLen; ++i) {
            core::TrackedFaceSample s = samples[runStart + i];
            const double t = s.sourcePts.toSecondsDouble();
            float env = 1.0f;
            if (runLen >= 3U) {
                const float fadeIn =
                    (tEnter > 0.05) ? static_cast<float>(std::clamp((t - (tEnter - kFadeInSec)) / kFadeInSec, 0.25, 1.0)) : 1.0f;
                const float fadeOut = static_cast<float>(std::clamp(((tExit + kFadeOutSec) - t) / kFadeOutSec, 0.25, 1.0));
                env = std::min(fadeIn, fadeOut);
            }
            s.confidence = std::clamp(s.confidence * env, 0.0f, 1.0f);
            out.push_back(s);
        }

        // Trailing soft fade-out anchor (0 confidence) so exiting faces never pop off abruptly
        core::TrackedFaceSample tail = samples[runEnd - 1];
        tail.sourcePts = core::RationalTime{
            static_cast<std::int64_t>(std::llround((tExit + kFadeOutSec) * rate.toDouble())),
            rate};
        tail.confidence = 0.0f;
        tail.cut = false;
        out.push_back(tail);

        runStart = runEnd;
    }

    samples = std::move(out);
}

} // namespace

FaceTrackBuilder::FaceTrackBuilder(int rotationDegrees, IFaceFinder* finder)
    : rotationDegrees_(rotationDegrees), finder_(finder) {}

void FaceTrackBuilder::addFrame(const media::VideoFrame& frame) {
    if (!readableFrame(frame) || finder_ == nullptr) {
        return;
    }
    const bool isCut = cuts_.startsScene(frame) && frameCount_ > 0;
    ++frameCount_;

    const double tSec = frame.pts.toSecondsDouble();
    if (!isCut && (tSec - lastSampleSec_) < (kFaceSampleSec - 1e-4)) {
        return;
    }
    lastSampleSec_ = tSec;

    if (isCut) {
        for (ActiveTrack& t : tracks_) {
            t.activeInShot = false;
        }
    }

    Picture upright = buildUprightPicture(frame, rotationDegrees_);
    const auto foundRes = finder_->find(upright);
    if (!foundRes || foundRes->empty()) {
        return;
    }

    const float uw = static_cast<float>(upright.width);
    const float uh = static_cast<float>(upright.height);

    struct Candidate {
        core::TrackedFaceSample sample;
        bool assigned = false;
    };
    std::vector<Candidate> candidates;
    candidates.reserve(std::min<std::size_t>(foundRes->size(), core::VideoBeautySettings::kMaxFaces));

    for (const PictureRect& fr : foundRes.value()) {
        if (fr.width < 12 || fr.height < 12) continue;
        const FaceParts parts = locateFaceParts(upright, fr);

        core::TrackedFaceSample s;
        s.sourcePts = frame.pts;
        s.box = core::RectF{
            std::clamp(static_cast<float>(fr.x) / uw, 0.0f, 1.0f),
            std::clamp(static_cast<float>(fr.y) / uh, 0.0f, 1.0f),
            std::clamp(static_cast<float>(fr.width) / uw, 0.01f, 1.0f),
            std::clamp(static_cast<float>(fr.height) / uh, 0.01f, 1.0f),
        };
        s.leftEye = {parts.leftEyeX / uw, parts.leftEyeY / uh};
        s.rightEye = {parts.rightEyeX / uw, parts.rightEyeY / uh};
        s.mouth = {parts.mouthX / uw, parts.mouthY / uh};

        // Soft confidence attenuation for edge-clipped or strongly profile/turned-away boxes
        const float aspect = (s.box.height > 1e-4f) ? (s.box.width / s.box.height) : 1.0f;
        const float aspectConf = std::clamp(1.0f - std::max(0.0f, std::abs(aspect - 0.85f) - 0.45f) * 1.4f, 0.25f, 1.0f);
        const float cx = s.box.x + s.box.width * 0.5f;
        const float cy = s.box.y + s.box.height * 0.5f;
        const float edgeMargin = std::min({cx, 1.0f - cx, cy, 1.0f - cy});
        const float edgeConf = std::clamp(edgeMargin / 0.07f, 0.2f, 1.0f);
        const float eyeSpanRatio =
            std::hypot(s.rightEye.x - s.leftEye.x, s.rightEye.y - s.leftEye.y) /
            std::max(1e-4f, s.box.width);
        const float frontalConf = std::clamp((eyeSpanRatio - 0.16f) / 0.18f, 0.2f, 1.0f);
        s.confidence = std::clamp(std::min({aspectConf, edgeConf, frontalConf}), 0.1f, 1.0f);
        s.cut = false;
        candidates.push_back(Candidate{s, false});
    }

    // Greedy association by IoU + center proximity
    std::vector<bool> trackMatched(tracks_.size(), false);
    struct PairScore {
        std::size_t trackIdx = 0;
        std::size_t candIdx = 0;
        float score = 0.0f;
    };
    std::vector<PairScore> pairs;
    for (std::size_t ti = 0; ti < tracks_.size(); ++ti) {
        const ActiveTrack& tr = tracks_[ti];
        const double gapSec = tSec - tr.lastSeenSec;
        if (isCut || gapSec > kMaxTrackGapResetSec) continue;
        const core::Vec2 tc = rectCenter(tr.last.box);
        for (std::size_t ci = 0; ci < candidates.size(); ++ci) {
            const core::RectF& cb = candidates[ci].sample.box;
            const float iou = rectIoU(tr.last.box, cb);
            const core::Vec2 cc = rectCenter(cb);
            const float dist = std::hypot(cc.x - tc.x, cc.y - tc.y);
            const float maxDist = std::max(0.18f, std::max(tr.last.box.width, cb.width) * 1.6f);
            if (iou < 0.05f && dist > maxDist) continue;
            const float prox = std::max(0.0f, 1.0f - dist / maxDist);
            pairs.push_back(PairScore{ti, ci, iou * 1.8f + prox});
        }
    }
    std::sort(pairs.begin(), pairs.end(), [](const PairScore& a, const PairScore& b) {
        return a.score > b.score;
    });

    for (const PairScore& p : pairs) {
        if (trackMatched[p.trackIdx] || candidates[p.candIdx].assigned) continue;
        trackMatched[p.trackIdx] = true;
        candidates[p.candIdx].assigned = true;

        ActiveTrack& tr = tracks_[p.trackIdx];
        core::TrackedFaceSample s = candidates[p.candIdx].sample;
        s.cut = !tr.activeInShot;
        tr.last = s;
        tr.lastSeenSec = tSec;
        tr.activeInShot = true;
        tr.samples.push_back(s);
    }

    for (Candidate& cand : candidates) {
        if (cand.assigned) continue;
        if (tracks_.size() >= core::VideoBeautySettings::kMaxFaces) break;
        ActiveTrack tr;
        tr.id = nextTrackId_++;
        cand.sample.cut = !tr.samples.empty() || isCut;
        tr.last = cand.sample;
        tr.lastSeenSec = tSec;
        tr.activeInShot = true;
        tr.samples.push_back(cand.sample);
        tracks_.push_back(std::move(tr));
    }
}

core::Result<FaceAnalysisResult> FaceTrackBuilder::finish() {
    FaceAnalysisResult res;
    if (tracks_.empty()) {
        res.bodyAvailable = false;
        res.bodyUnavailableReason =
            "No face was found in this clip, so face and body retouch cannot run.";
        return res;
    }

    // Sort tracks by total visible presence (largest & longest first) and keep top `kMaxFaces`
    std::vector<ActiveTrack> kept;
    for (ActiveTrack& t : tracks_) {
        if (!t.samples.empty()) {
            kept.push_back(std::move(t));
        }
    }
    std::stable_sort(kept.begin(), kept.end(), [](const ActiveTrack& a, const ActiveTrack& b) {
        return a.samples.size() > b.samples.size();
    });

    // Re-number sequentially for clean UI labels ("Face 1", "Face 2", ...)
    double medianFaceBottom = 0.0;
    std::vector<float> hipPositions;
    for (std::size_t i = 0; i < kept.size(); ++i) {
        core::TrackedFaceTrack outTrack;
        outTrack.id = static_cast<int>(i);
        outTrack.label = "Face " + std::to_string(i + 1);
        outTrack.samples = std::move(kept[i].samples);
        for (const core::TrackedFaceSample& s : outTrack.samples) {
            const float head = 1.35f * s.box.height;
            const float crown = s.box.y - 0.28f * s.box.height;
            const float hips = crown + 4.1f * head;
            hipPositions.push_back(hips);
            medianFaceBottom = std::max(medianFaceBottom, static_cast<double>(s.box.y + s.box.height));
        }
        insertFadeSamples(outTrack.samples);
        res.tracks.push_back(std::move(outTrack));
    }

    // Determine whether waist & legs are reliably visible below the face in this shot
    if (!hipPositions.empty()) {
        const auto mid = hipPositions.begin() + static_cast<std::ptrdiff_t>(hipPositions.size() / 2U);
        std::nth_element(hipPositions.begin(), mid, hipPositions.end());
        const float medianHips = *mid;
        if (medianHips > 0.96f || medianFaceBottom > 0.62) {
            res.bodyAvailable = false;
            res.bodyUnavailableReason =
                "Only the head and shoulders fit in this shot, so waist and leg retouch are turned off.";
        } else {
            res.bodyAvailable = true;
        }
    }
    return res;
}

core::Result<FaceAnalysisResult> VideoFaceAnalyzer::analyzeClip(
    const std::filesystem::path& file,
    const core::TimeRange& sourceSpan,
    int rotationDegrees,
    IFaceFinder* finder,
    const Progress& progress,
    std::stop_token stop) {
    if (file.empty() || finder == nullptr) {
        return core::Err(core::ErrorCode::InvalidArgument, "No media file or face detector available");
    }

    const core::Rational rate{1000000, 1};
    const core::RationalTime start =
        std::max(core::RationalTime{0, rate}, sourceSpan.start().rescaledTo(rate));
    const core::RationalTime end =
        std::max(start + core::RationalTime{33333, rate}, sourceSpan.end().rescaledTo(rate));
    const double totalSec = std::max(1e-3, (end - start).toSecondsDouble());

    FaceTrackBuilder builder(rotationDegrees, finder);
    media::VideoDecoderOptions opts;
    opts.hwMode = media::HwAccelMode::Auto;
    opts.allowSoftwareFallback = true;

    auto decRes = media::VideoDecoder::open(file, opts);
    if (!decRes) {
        return core::Err(decRes.error().code, decRes.error().message);
    }
    std::unique_ptr<media::VideoDecoder> dec = std::move(decRes.value());

    core::RationalTime cursor = start;
    double lastPtsSec = -1.0;
    while (cursor < end) {
        while (playing_.load(std::memory_order_acquire) && !stop.stop_requested()) {
            if (progress) {
                progress(SmartVideoProgress{
                    std::clamp((cursor - start).toSecondsDouble() / totalSec, 0.0, 1.0), true});
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        if (stop.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Face analysis cancelled");
        }

        const core::RationalTime batchEnd =
            std::min(end, cursor + core::RationalTime{250000, rate});
        auto batch = dec->decodeRange(cursor, batchEnd, 64, stop);
        if (!batch || batch->empty()) {
            break;
        }
        bool advanced = false;
        for (const auto& vf : batch.value()) {
            if (!vf) continue;
            const double s = vf->pts.toSecondsDouble();
            if (s <= lastPtsSec + 1e-5) continue;
            lastPtsSec = s;
            cursor = vf->pts + vf->duration;
            advanced = true;
            if (vf->pts >= end) break;
            builder.addFrame(*vf);
        }
        if (!advanced) break;
        if (progress) {
            progress(SmartVideoProgress{
                std::clamp((cursor - start).toSecondsDouble() / totalSec, 0.0, 1.0), false});
        }
    }

    return builder.finish();
}

} // namespace cutpro::ai
