#include <cutpro/ai/analysis/smart_video_analyzer.h>

#include <cutpro/core/model/clip_placement.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>
#include <thread>

namespace cutpro::ai {

namespace {

constexpr double kSampleSeconds = 0.1;     // How often the camera path gets a point
constexpr double kFaceMemorySeconds = 1.5; // A face that turned away is probably still there

[[nodiscard]] bool readable(const media::VideoFrame& f) noexcept {
    return f.width >= 16U && f.height >= 16U && !f.planeY.empty() && !f.planeUV.empty();
}

// A smaller copy of one 8-bit or 10-bit channel as [0 .. 1]. Each new pixel is the mean of a few
// evenly spread old ones.
[[nodiscard]] Plane shrunk(const std::uint8_t* data, std::uint32_t stride, int srcW, int srcH, int channels, int channel,
                           bool tenBit, int width, int height) {
    Plane out(width, height);
    constexpr int kTaps = 4;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            float sum = 0.0f;
            for (int j = 0; j < kTaps; ++j) {
                const int sy = std::min(srcH - 1, (y * kTaps + j) * srcH / (height * kTaps));
                const std::uint8_t* row = data + static_cast<std::size_t>(sy) * stride;
                for (int i = 0; i < kTaps; ++i) {
                    const int sx = std::min(srcW - 1, (x * kTaps + i) * srcW / (width * kTaps));
                    const auto at = static_cast<std::size_t>(sx * channels + channel);
                    sum += tenBit ? static_cast<float>(row[at * 2U + 1U]) : static_cast<float>(row[at]);
                }
            }
            out.at(x, y) = sum / (255.0f * kTaps * kTaps);
        }
    }
    return out;
}

[[nodiscard]] Plane lumaOf(const media::VideoFrame& f, int width, int height) {
    return shrunk(f.planeY.data(), f.strideY, static_cast<int>(f.width), static_cast<int>(f.height), 1, 0,
                  f.format == media::VideoPixelFormat::P010LE, width, height);
}

[[nodiscard]] Plane chromaOf(const media::VideoFrame& f, int channel, int width, int height) {
    return shrunk(f.planeUV.data(), f.strideUV, static_cast<int>(f.width / 2U), static_cast<int>(f.height / 2U), 2, channel,
                  f.format == media::VideoPixelFormat::P010LE, width, height);
}

[[nodiscard]] float medianOf(std::vector<float>& v) {
    const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2U);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

// How far the whole picture moved since the last look, in pixels of the small copies
[[nodiscard]] std::pair<int, int> cameraShift(const Plane& now, const Plane& before) {
    constexpr int kReach = 6;
    std::pair<int, int> best{0, 0};
    float bestCost = 1e30f;
    for (int dy = -kReach; dy <= kReach; ++dy) {
        for (int dx = -kReach; dx <= kReach; ++dx) {
            float cost = 0.0f;
            for (int y = kReach; y < now.height - kReach; y += 2) {
                for (int x = kReach; x < now.width - kReach; x += 2) {
                    cost += std::min(0.25f, std::abs(now.at(x, y) - before.at(x + dx, y + dy)));
                }
            }
            cost *= 1.0f + 0.004f * static_cast<float>(std::abs(dx) + std::abs(dy)); // Rather none than some
            if (cost < bestCost) {
                bestCost = cost;
                best = {dx, dy};
            }
        }
    }
    return best;
}

void normalize(Plane& p) {
    const float peak = *std::max_element(p.v.begin(), p.v.end());
    if (peak > 1e-6f) {
        for (float& v : p.v) v /= peak;
    }
}

} // namespace

core::Result<std::vector<core::RectF>> facesInFrame(IFaceFinder& finder, const media::VideoFrame& frame, int rotationDegrees) {
    if (!readable(frame)) {
        return core::Err(core::ErrorCode::InvalidArgument, "The frame is empty");
    }
    // Faces are only found upright, and 640 pixels are enough to see small ones
    const core::Vec2 size{static_cast<float>(frame.width), static_cast<float>(frame.height)};
    const float k = std::min(1.0f, 640.0f / std::max(size.x, size.y));
    const Plane stored = lumaOf(frame, std::max(16, static_cast<int>(size.x * k)), std::max(16, static_cast<int>(size.y * k)));
    const core::Vec2 corner = core::storedToUpright(core::Vec2{0.0f, 0.0f}, rotationDegrees);
    const core::Vec2 across = core::storedToUpright(core::Vec2{1.0f, 0.0f}, rotationDegrees);
    const bool sideways = std::abs(across.x - corner.x) < 0.5f;
    Picture upright(static_cast<std::uint32_t>(sideways ? stored.height : stored.width),
                    static_cast<std::uint32_t>(sideways ? stored.width : stored.height));
    for (std::uint32_t y = 0; y < upright.height; ++y) {
        std::uint8_t* row = upright.row(y);
        for (std::uint32_t x = 0; x < upright.width; ++x) {
            const core::Vec2 from = core::uprightToStored(
                core::Vec2{(static_cast<float>(x) + 0.5f) / static_cast<float>(upright.width),
                           (static_cast<float>(y) + 0.5f) / static_cast<float>(upright.height)},
                rotationDegrees);
            const float v = stored.clamped(static_cast<int>(from.x * static_cast<float>(stored.width)),
                                           static_cast<int>(from.y * static_cast<float>(stored.height)));
            const auto gray = static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
            row[x * 4U] = row[x * 4U + 1U] = row[x * 4U + 2U] = gray;
        }
    }
    auto found = finder.find(upright);
    if (!found) {
        return core::Err(found.error().code, found.error().message);
    }
    std::vector<core::RectF> out;
    for (const PictureRect& r : found.value()) {
        const auto w = static_cast<float>(upright.width);
        const auto h = static_cast<float>(upright.height);
        out.push_back(core::RectF{static_cast<float>(r.x) / w, static_cast<float>(r.y) / h,
                                  static_cast<float>(r.width) / w, static_cast<float>(r.height) / h});
    }
    std::stable_sort(out.begin(), out.end(), [](const core::RectF& a, const core::RectF& b) { return a.height > b.height; });
    return out;
}

// ---- CutWatcher ----

bool CutWatcher::startsScene(const media::VideoFrame& frame) {
    if (!readable(frame)) {
        return false;
    }
    const Plane small = lumaOf(frame, kWidth, kHeight);
    Thumb now{};
    std::copy(small.v.begin(), small.v.end(), now.begin());
    const std::optional<Thumb> before = std::exchange(previous_, now);
    if (!before.has_value()) {
        return true;
    }
    const auto count = static_cast<float>(now.size());
    const float meanA = std::accumulate(before->begin(), before->end(), 0.0f) / count;
    const float meanB = std::accumulate(now.begin(), now.end(), 0.0f) / count;
    float aa = 0.0f;
    float bb = 0.0f;
    float ab = 0.0f;
    for (std::size_t i = 0; i < now.size(); ++i) {
        const float a = (*before)[i] - meanA;
        const float b = now[i] - meanB;
        aa += a * a;
        bb += b * b;
        ab += a * b;
    }
    const float stdA = std::sqrt(aa / count);
    const float stdB = std::sqrt(bb / count);
    constexpr float kFlat = 0.012f; // Nearly one colour: its layout is only noise
    if (stdA < kFlat || stdB < kFlat) {
        return std::abs(meanA - meanB) > 0.25f || std::abs(stdA - stdB) > 0.05f;
    }
    return ab / std::sqrt(aa * bb) < 0.45f;
}

// ---- CameraPathBuilder ----

CameraPathBuilder::CameraPathBuilder(core::ReframeTarget target, int rotationDegrees, IFaceFinder* faces)
    : target_(target), rotation_(rotationDegrees), faces_(faces) {}

std::optional<CameraPathBuilder::Look> CameraPathBuilder::findFace(const media::VideoFrame& frame) {
    if (faces_ == nullptr) {
        return std::nullopt;
    }
    const auto found = facesInFrame(*faces_, frame, rotation_);
    if (!found || found->empty()) {
        return std::nullopt;
    }
    // The largest face, but the one from before keeps the camera unless another is much larger
    const auto centerOf = [](const core::RectF& r) { return core::Vec2{r.x + r.width * 0.5f, r.y + r.height * 0.5f}; };
    const core::RectF* best = nullptr;
    float bestScore = 0.0f;
    for (const core::RectF& r : found.value()) {
        float score = r.height;
        if (lastFace_.has_value()) {
            const core::Vec2 c = centerOf(r);
            const float away = std::hypot(c.x - lastFace_->center.x, c.y - lastFace_->center.y);
            score *= away < 0.15f ? 1.8f : 1.0f;
        }
        if (score > bestScore) {
            bestScore = score;
            best = &r;
        }
    }
    return Look{centerOf(*best), std::clamp(best->height, 0.0f, 1.0f), 1.0f};
}

CameraPathBuilder::Look CameraPathBuilder::findSubject(const media::VideoFrame& frame) {
    constexpr int kW = 64;
    constexpr int kH = 36;
    Plane luma = lumaOf(frame, kW, kH);
    const Plane cb = chromaOf(frame, 0, kW, kH);
    const Plane cr = chromaOf(frame, 1, kW, kH);

    // What differs from the picture as a whole ...
    const auto mean = [](const Plane& p) { return std::accumulate(p.v.begin(), p.v.end(), 0.0f) / static_cast<float>(p.v.size()); };
    const float my = mean(luma);
    const float mb = mean(cb);
    const float mr = mean(cr);
    Plane stands(kW, kH);
    for (std::size_t i = 0; i < stands.v.size(); ++i) {
        stands.v[i] = std::abs(luma.v[i] - my) * 0.6f + (std::abs(cb.v[i] - mb) + std::abs(cr.v[i] - mr)) * 2.0f;
    }
    gaussianBlur(stands, 1.5f);
    normalize(stands);

    // ... and what moves other than with the camera
    Plane moves(kW, kH);
    float movement = 0.0f;
    if (lastLuma_.width == kW) {
        const auto [dx, dy] = cameraShift(luma, lastLuma_);
        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                const int bx = x + dx;
                const int by = y + dy;
                if (bx < 0 || by < 0 || bx >= kW || by >= kH) continue;
                const float d = std::abs(luma.at(x, y) - lastLuma_.at(bx, by));
                moves.at(x, y) = d > 0.02f ? d : 0.0f;
            }
        }
        gaussianBlur(moves, 1.5f);
        movement = std::clamp(*std::max_element(moves.v.begin(), moves.v.end()) / 0.06f, 0.0f, 1.0f);
        normalize(moves);
    }

    Plane score(kW, kH);
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            const core::Vec2 at = core::storedToUpright(
                core::Vec2{(static_cast<float>(x) + 0.5f) / kW, (static_cast<float>(y) + 0.5f) / kH}, rotation_);
            const core::Vec2 home = lastSubject_.value_or(core::Vec2{0.5f, 0.5f});
            const float away = std::hypot(at.x - home.x, at.y - home.y);
            const float pull = lastSubject_.has_value() ? 0.45f : 0.25f; // Rather the same subject than a new one
            score.at(x, y) = (stands.at(x, y) * (1.0f - 0.6f * movement) + 1.6f * movement * moves.at(x, y)) *
                             (1.0f - pull + pull * std::exp(-away * away / 0.08f));
        }
    }
    gaussianBlur(score, 3.0f);
    const auto peak = std::max_element(score.v.begin(), score.v.end());
    const auto index = static_cast<int>(peak - score.v.begin());
    const int px = index % kW;
    const int py = index / kW;
    float w = 0.0f;
    float sx = 0.0f;
    float sy = 0.0f;
    for (int y = std::max(0, py - 6); y <= std::min(kH - 1, py + 6); ++y) {
        for (int x = std::max(0, px - 8); x <= std::min(kW - 1, px + 8); ++x) {
            const float s = std::max(0.0f, score.at(x, y) - 0.5f * *peak);
            w += s;
            sx += s * (static_cast<float>(x) + 0.5f);
            sy += s * (static_cast<float>(y) + 0.5f);
        }
    }
    Look look;
    if (w > 1e-6f) {
        look.center = core::storedToUpright(core::Vec2{sx / w / kW, sy / w / kH}, rotation_);
        const float average = std::accumulate(score.v.begin(), score.v.end(), 0.0f) / static_cast<float>(score.v.size());
        look.confidence = std::clamp((*peak - average) / std::max(1e-6f, *peak), 0.1f, 0.9f);
    } else {
        look.confidence = 0.05f; // Nothing to see: the middle is as good as anything
    }
    lastLuma_ = std::move(luma);
    lastSubject_ = look.center;
    return look;
}

void CameraPathBuilder::addFrame(const media::VideoFrame& frame) {
    if (!readable(frame)) {
        return;
    }
    const bool cut = cuts_.startsScene(frame);
    const double now = frame.pts.toSecondsDouble();
    if (!cut && now - lastSampleSeconds_ < kSampleSeconds - 0.004) {
        return;
    }
    lastSampleSeconds_ = now;
    if (cut) {
        lastFace_.reset();
        lastSubject_.reset();
        lastLuma_ = Plane{};
    }

    core::ReframeSample sample;
    sample.sourcePts = frame.pts;
    sample.cut = cut && !samples_.empty();
    if (const auto face = findFace(frame)) {
        ++faceCount_;
        sample.center = face->center;
        sample.size = face->size;
        sample.confidence = face->confidence;
        lastFace_ = sample;
        lastSubject_ = sample.center;
    } else if (lastFace_.has_value() &&
               (target_ == core::ReframeTarget::Face || now - lastFace_->sourcePts.toSecondsDouble() < kFaceMemorySeconds)) {
        sample.center = lastFace_->center;
        sample.size = lastFace_->size;
        sample.confidence = 0.05f;
    } else {
        const Look look = findSubject(frame);
        sample.center = look.center;
        // While a face is wanted this only fills the gap until one shows up
        sample.confidence = target_ == core::ReframeTarget::Face ? 0.02f : look.confidence;
    }
    samples_.push_back(sample);
}

core::Result<core::ReframeSettings> CameraPathBuilder::finish() {
    if (samples_.empty()) {
        return core::Err(core::ErrorCode::InvalidState, "The video has no readable frames in this part");
    }
    if (target_ == core::ReframeTarget::Face && faceCount_ == 0) {
        return core::Err(core::ErrorCode::NotFound,
                         faces_ == nullptr ? "This computer has no face finder" : "No face was found in this clip");
    }
    // Until the first face of a scene the camera already waits where it will appear
    if (faceCount_ > 0) {
        for (std::size_t i = samples_.size(); i-- > 1;) {
            const core::ReframeSample& next = samples_[i];
            core::ReframeSample& s = samples_[i - 1];
            const bool gap = target_ == core::ReframeTarget::Face && s.size == 0.0f;
            if (gap && !next.cut && next.size > 0.0f) {
                s.center = next.center;
                s.size = next.size;
            }
        }
    }
    core::ReframeSettings out;
    out.enabled = true;
    out.target = target_;
    std::vector<float> sizes;
    for (const core::ReframeSample& s : samples_) {
        if (s.size > 0.0f && s.confidence > 0.5f) sizes.push_back(s.size);
    }
    out.referenceSize = sizes.empty() ? 0.0f : medianOf(sizes);
    out.samples = std::move(samples_);
    samples_.clear();
    return out;
}

// ---- FlickerCurveBuilder ----

void FlickerCurveBuilder::addFrame(const media::VideoFrame& frame) {
    if (!readable(frame)) {
        return;
    }
    constexpr std::size_t kBands = core::FlickerCurve::kBands;
    const bool cut = cuts_.startsScene(frame);
    // 32 x 32 samples in each cell keep the noise of the camera out of the mean
    const Plane cells = resizePlane(lumaOf(frame, static_cast<int>(kColumns) * 8, static_cast<int>(kBands) * 8),
                                    static_cast<int>(kColumns), static_cast<int>(kBands));
    Cells now{};
    std::copy(cells.v.begin(), cells.v.end(), now.begin());

    core::FlickerCurve::Sample sample;
    sample.sourcePts = frame.pts;
    sample.cut = cut && !curve_.samples.empty();
    if (cut || !previous_.has_value()) {
        level_.fill(0.0);
    } else {
        // The change that most cells of a band agree on. Things that move change only some.
        const auto change = [&](std::size_t i) {
            const float a = (*previous_)[i];
            const float b = now[i];
            return a < 0.04f || b < 0.04f || a > 0.96f || b > 0.96f ? 1e9f : std::log(b) - std::log(a);
        };
        const auto agreed = [](std::vector<float>& v) -> std::pair<float, float> { // Change, trust
            if (v.size() < 4) return {0.0f, 0.0f};
            const float median = medianOf(v);
            for (float& d : v) d = std::abs(d - median);
            const float spread = medianOf(v) / 0.03f;
            return {median, 1.0f / (1.0f + spread * spread)};
        };
        std::vector<float> all;
        std::array<std::vector<float>, kBands> bands;
        for (std::size_t b = 0; b < kBands; ++b) {
            for (std::size_t c = 0; c < kColumns; ++c) {
                const float d = change(b * kColumns + c);
                if (d < 1e8f) {
                    all.push_back(d);
                    bands[b].push_back(d);
                }
            }
        }
        const auto [wholeChange, wholeTrust] = agreed(all);
        for (std::size_t b = 0; b < kBands; ++b) {
            const auto [bandChange, bandTrust] = agreed(bands[b]);
            level_[b] += bandChange * bandTrust + wholeChange * wholeTrust * (1.0f - bandTrust);
        }
    }
    for (std::size_t b = 0; b < kBands; ++b) {
        sample.level[b] = static_cast<std::int16_t>(
            std::clamp(level_[b] / static_cast<double>(core::FlickerCurve::kUnit), -32767.0, 32767.0));
    }
    curve_.samples.push_back(sample);
    previous_ = now;
}

core::Result<core::FlickerCurve> FlickerCurveBuilder::finish() {
    if (curve_.samples.size() < 3) {
        return core::Err(core::ErrorCode::InvalidState, "The clip is too short to find flicker");
    }
    return std::move(curve_);
}

// ---- cameraPathFromTrack ----

core::ReframeSettings cameraPathFromTrack(const core::Clip& clip,
                                          const core::VideoStreamInfo& video,
                                          std::span<const core::SimilarityDelta2D> samples,
                                          core::Vec2 pivotStored,
                                          core::Vec2 boxStored) {
    core::ReframeSettings out;
    out.enabled = true;
    out.target = core::ReframeTarget::Object;
    const core::Vec2 a = core::storedToUpright(core::Vec2{0.0f, 0.0f}, video.rotationDegrees);
    const core::Vec2 b = core::storedToUpright(boxStored, video.rotationDegrees);
    const float height = std::clamp(std::abs(b.y - a.y), 0.01f, 1.0f);
    std::vector<float> sizes;
    for (const core::SimilarityDelta2D& s : samples) {
        core::ReframeSample r;
        r.sourcePts = clip.mapToSourceTime(s.clipLocalTime);
        const core::Vec2 at = core::storedToUpright(
            core::Vec2{pivotStored.x + s.translationNorm.x, pivotStored.y + s.translationNorm.y}, video.rotationDegrees);
        r.center = core::Vec2{std::clamp(at.x, 0.0f, 1.0f), std::clamp(at.y, 0.0f, 1.0f)};
        r.size = std::clamp(height * s.scale, 0.005f, 1.0f);
        r.confidence = s.occluded ? 0.02f : std::clamp(s.confidence, 0.05f, 1.0f);
        if (!s.occluded) sizes.push_back(r.size);
        out.samples.push_back(r);
    }
    std::stable_sort(out.samples.begin(), out.samples.end(),
                     [](const core::ReframeSample& l, const core::ReframeSample& r) { return l.sourcePts < r.sourcePts; });
    out.samples.erase(std::unique(out.samples.begin(), out.samples.end(),
                                  [](const core::ReframeSample& l, const core::ReframeSample& r) { return l.sourcePts == r.sourcePts; }),
                      out.samples.end());
    out.referenceSize = sizes.empty() ? height : medianOf(sizes);
    return out;
}

// ---- SmartVideoAnalyzer ----

core::Result<void> SmartVideoAnalyzer::readFrames(const std::filesystem::path& file,
                                                  const core::TimeRange& sourceSpan,
                                                  const Progress& progress,
                                                  std::stop_token stop,
                                                  const std::function<void(const media::VideoFrame&)>& use) {
    if (file.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "The media file is missing");
    }
    const double begin = std::max(0.0, sourceSpan.start().toSecondsDouble());
    const double end = std::max(begin + 0.05, sourceSpan.end().toSecondsDouble());
    const auto at = [](double seconds) {
        return core::RationalTime{static_cast<std::int64_t>(std::llround(seconds * 1000000.0)), core::Rational{1000000, 1}};
    };
    media::VideoDecoderOptions options;
    options.hwMode = media::HwAccelMode::Auto;
    options.allowSoftwareFallback = true;

    double last = -1.0;
    double cursor = begin;
    while (cursor < end - 1e-4) {
        while (playing_.load(std::memory_order_acquire) && !stop.stop_requested()) {
            if (progress) progress(SmartVideoProgress{(cursor - begin) / (end - begin), true});
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
        }
        if (stop.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Cancelled");
        }
        const double chunkEnd = std::min(end + 0.02, cursor + 0.6);
        auto chunk = decoders_.decodeRange(file, at(cursor), at(chunkEnd), 48U, options, stop);
        if (!chunk) {
            if (last >= 0.0) break; // The file ends earlier than it says
            return core::Err(chunk.error().code, chunk.error().message);
        }
        double reached = chunkEnd;
        for (const auto& frame : chunk.value()) {
            if (frame == nullptr) continue;
            const double t = frame->pts.toSecondsDouble();
            if (t <= last + 1e-5 || t > end + 0.05) continue;
            if (stop.stop_requested()) {
                return core::Err(core::ErrorCode::Cancelled, "Cancelled");
            }
            use(*frame);
            last = t;
        }
        if (chunk->size() >= 48U) { // High frame rates: go on after the last frame that came
            reached = std::max(cursor + 0.01, last + 1e-4);
        }
        cursor = reached;
        if (progress) progress(SmartVideoProgress{std::clamp((cursor - begin) / (end - begin), 0.0, 1.0), false});
    }
    return core::Result<void>::ok();
}

core::Result<core::ReframeSettings> SmartVideoAnalyzer::findCameraPath(const std::filesystem::path& file,
                                                                       const core::TimeRange& sourceSpan,
                                                                       core::ReframeTarget target,
                                                                       int rotationDegrees,
                                                                       IFaceFinder* faces,
                                                                       const Progress& progress,
                                                                       std::stop_token stop) {
    CameraPathBuilder path(target, rotationDegrees, faces);
    const auto read = readFrames(file, sourceSpan, progress, stop, [&](const media::VideoFrame& f) { path.addFrame(f); });
    if (!read) return core::Err(read.error().code, read.error().message);
    return path.finish();
}

core::Result<core::FlickerCurve> SmartVideoAnalyzer::measureFlicker(const std::filesystem::path& file,
                                                                    const core::TimeRange& sourceSpan,
                                                                    const Progress& progress,
                                                                    std::stop_token stop) {
    FlickerCurveBuilder curve;
    const auto read = readFrames(file, sourceSpan, progress, stop, [&](const media::VideoFrame& f) { curve.addFrame(f); });
    if (!read) return core::Err(read.error().code, read.error().message);
    return curve.finish();
}

core::Result<std::shared_ptr<const media::VideoFrame>> SmartVideoAnalyzer::frameAt(const std::filesystem::path& file,
                                                                                   const core::RationalTime& sourcePts,
                                                                                   std::stop_token stop) {
    media::VideoDecoderOptions options;
    options.hwMode = media::HwAccelMode::Auto;
    options.allowSoftwareFallback = true;
    return decoders_.decodeFrame(file, sourcePts, options, stop);
}

} // namespace cutpro::ai
