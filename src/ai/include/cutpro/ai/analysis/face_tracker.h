#pragma once

#include <cutpro/ai/analysis/smart_video_analyzer.h>
#include <cutpro/ai/imaging/finders.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/time_range.h>
#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/media/decode/video_frame.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

namespace cutpro::ai {

struct FaceAnalysisResult {
    std::vector<core::TrackedFaceTrack> tracks;
    bool bodyAvailable = true;
    std::string bodyUnavailableReason;
};

// Finds and follows one or more faces across frames in upright normalized `[0..1]^2` coordinates:
// - Reuses `IFaceFinder` and `locateFaceParts` on small downscaled frames (`<= 640 px`).
// - Associates multiple faces by IoU + center proximity with persistent IDs (`Face 1`, `Face 2`...).
// - Resets tracking cleanly on scene cuts (`CutWatcher`).
// - Smooths box, eye, and mouth positions bidirectionally inside each shot to remove jitter.
// - Fades confidence smoothly in on entry, across brief dropouts, and out when a face turns away,
//   is covered, or leaves the picture so GPU retouch/makeup never jumps or pops.
// - Checks whether the torso/legs fit inside the frame below the face so body retouch can be
//   skipped cleanly with a clear explanation when only head/shoulders are visible.
class FaceTrackBuilder {
public:
    FaceTrackBuilder(int rotationDegrees, IFaceFinder* finder);

    void addFrame(const media::VideoFrame& frame);
    [[nodiscard]] core::Result<FaceAnalysisResult> finish();

private:
    struct ActiveTrack {
        int id = 0;
        core::TrackedFaceSample last;
        double lastSeenSec = -1e9;
        bool activeInShot = false;
        std::vector<core::TrackedFaceSample> samples;
    };

    int rotationDegrees_ = 0;
    IFaceFinder* finder_ = nullptr;
    CutWatcher cuts_;
    std::vector<ActiveTrack> tracks_;
    int nextTrackId_ = 0;
    double lastSampleSec_ = -1e9;
    std::size_t frameCount_ = 0;
};

// Off-UI-thread clip analyzer with `std::stop_token` cancellation and playback throttling.
class VideoFaceAnalyzer {
public:
    using Progress = std::function<void(const SmartVideoProgress&)>;

    void setPlaybackActive(bool active) noexcept {
        playing_.store(active, std::memory_order_release);
    }

    [[nodiscard]] core::Result<FaceAnalysisResult> analyzeClip(
        const std::filesystem::path& file,
        const core::TimeRange& sourceSpan,
        int rotationDegrees,
        IFaceFinder* finder,
        const Progress& progress = {},
        std::stop_token stop = {});

private:
    media::DecoderPool decoders_{1};
    std::atomic<bool> playing_{false};
};

} // namespace cutpro::ai
