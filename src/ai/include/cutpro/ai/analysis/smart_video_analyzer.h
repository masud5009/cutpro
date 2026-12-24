#pragma once

#include <cutpro/ai/imaging/finders.h>
#include <cutpro/ai/tracking/motion_tracker.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/time_range.h>
#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/media/decode/video_frame.h>

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace cutpro::ai {

// Tells whether a frame starts a new scene. Looks at the layout of the picture and not at its
// brightness, so flicker and flashes are not taken for cuts.
class CutWatcher {
public:
    [[nodiscard]] bool startsScene(const media::VideoFrame& frame);

private:
    static constexpr int kWidth = 32;
    static constexpr int kHeight = 18;
    using Thumb = std::array<float, kWidth * kHeight>;
    std::optional<Thumb> previous_;
};

// Finds what the camera should look at, frame by frame.
class CameraPathBuilder {
public:
    // `faces` may be null; then only movement and contrast count. `rotationDegrees` is the turn
    // that makes the stored picture upright.
    CameraPathBuilder(core::ReframeTarget target, int rotationDegrees, IFaceFinder* faces);

    // Every frame of the clip in order. Only some of them are looked at closely.
    void addFrame(const media::VideoFrame& frame);

    // Fails when a face was wanted and none was found.
    [[nodiscard]] core::Result<core::ReframeSettings> finish();

private:
    struct Look {
        core::Vec2 center{0.5f, 0.5f};
        float size = 0.0f;
        float confidence = 0.0f;
    };
    [[nodiscard]] std::optional<Look> findFace(const media::VideoFrame& frame);
    [[nodiscard]] Look findSubject(const media::VideoFrame& frame);

    core::ReframeTarget target_;
    int rotation_ = 0;
    IFaceFinder* faces_ = nullptr;
    CutWatcher cuts_;
    std::vector<core::ReframeSample> samples_;
    std::optional<core::ReframeSample> lastFace_; // Of this scene
    std::optional<core::Vec2> lastSubject_;       // Of this scene
    Plane lastLuma_;
    double lastSampleSeconds_ = -1e9;
    std::size_t faceCount_ = 0;
};

// Follows the brightness of the picture through the frames.
class FlickerCurveBuilder {
public:
    void addFrame(const media::VideoFrame& frame);
    [[nodiscard]] core::Result<core::FlickerCurve> finish();

private:
    static constexpr std::size_t kColumns = 16;
    using Cells = std::array<float, core::FlickerCurve::kBands * kColumns>;
    CutWatcher cuts_;
    std::optional<Cells> previous_;
    std::array<double, core::FlickerCurve::kBands> level_{};
    core::FlickerCurve curve_;
};

// A camera path from an object that was tracked through `clip`. `box` is its size in the stored
// picture.
[[nodiscard]] core::ReframeSettings cameraPathFromTrack(const core::Clip& clip,
                                                        const core::VideoStreamInfo& video,
                                                        std::span<const core::SimilarityDelta2D> samples,
                                                        core::Vec2 pivotStored,
                                                        core::Vec2 boxStored);

struct SmartVideoProgress {
    double progress01 = 0.0;
    bool pausedForPlayback = false;
};

// Reads a video file and measures it. Runs on the caller's thread, which must not be the UI
// thread, and waits while the timeline is playing.
class SmartVideoAnalyzer {
public:
    using Progress = std::function<void(const SmartVideoProgress&)>;

    void setPlaybackActive(bool active) noexcept { playing_.store(active, std::memory_order_release); }

    [[nodiscard]] core::Result<core::ReframeSettings> findCameraPath(const std::filesystem::path& file,
                                                                     const core::TimeRange& sourceSpan,
                                                                     core::ReframeTarget target,
                                                                     int rotationDegrees,
                                                                     IFaceFinder* faces,
                                                                     const Progress& progress,
                                                                     std::stop_token stop);

    [[nodiscard]] core::Result<core::FlickerCurve> measureFlicker(const std::filesystem::path& file,
                                                                  const core::TimeRange& sourceSpan,
                                                                  const Progress& progress,
                                                                  std::stop_token stop);

    // One frame, for finding the faces in it
    [[nodiscard]] core::Result<std::shared_ptr<const media::VideoFrame>> frameAt(const std::filesystem::path& file,
                                                                                 const core::RationalTime& sourcePts,
                                                                                 std::stop_token stop);

private:
    [[nodiscard]] core::Result<void> readFrames(const std::filesystem::path& file,
                                                const core::TimeRange& sourceSpan,
                                                const Progress& progress,
                                                std::stop_token stop,
                                                const std::function<void(const media::VideoFrame&)>& use);

    media::DecoderPool decoders_{1};
    std::atomic<bool> playing_{false};
};

// Upright faces in a frame as fractions of the upright picture, largest first.
[[nodiscard]] core::Result<std::vector<core::RectF>> facesInFrame(IFaceFinder& finder,
                                                                  const media::VideoFrame& frame,
                                                                  int rotationDegrees);

} // namespace cutpro::ai
