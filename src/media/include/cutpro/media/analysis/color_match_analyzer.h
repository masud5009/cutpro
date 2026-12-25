#pragma once

#include <cutpro/core/math/color_match.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/model/media_asset.h>
#include <cutpro/core/result.h>
#include <cutpro/media/decode/video_frame.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>

namespace cutpro::media {

inline constexpr std::uint32_t kColorMatchAnalysisMaxWidth = 160U;
inline constexpr std::uint32_t kColorMatchAnalysisMaxHeight = 90U;
inline constexpr std::uint32_t kColorMatchPreviewMaxWidth = 320U;
inline constexpr std::uint32_t kColorMatchPreviewMaxHeight = 180U;
inline constexpr std::size_t kColorMatchClipSampleCount = 5U;

// Downsamples an `NV12` / `P010LE` (+ optional `planeA`) `VideoFrame` into a compact straight-alpha
// `ColorMatchFrame` (`<= maxWidth x maxHeight`) using exact `ColorSpace` matrix, range, and
// optional `inputColor` log conversion math.
[[nodiscard]] core::ColorMatchFrame extractColorMatchFrame(
    const VideoFrame& frame,
    std::uint32_t maxWidth = kColorMatchAnalysisMaxWidth,
    std::uint32_t maxHeight = kColorMatchAnalysisMaxHeight,
    core::EvaluatedInputColor inputColor = {});

struct AnalyzedColorMatchSource {
    core::ColorMatchSampleSet sampleSet;
    // Representative downscaled frame (`<= 320 x 180`) for side-by-side preview UI.
    // For a graded reference clip, `previewFrame` is already evaluated with the reference grade;
    // for a target clip, `previewFrame` holds the ungraded source so candidate grades re-render live.
    core::ColorMatchFrame previewFrame;
};

struct ColorMatchClipAnalysisRequest {
    std::filesystem::path filePath;
    core::MediaKind mediaKind = core::MediaKind::Video;
    core::Clip clip;
    core::EvaluatedInputColor inputColor{};
    // When set (e.g. reference clip on timeline at a chosen time), samples a multi-frame window
    // centered on `*focusLocalTime` and captures `previewFrame` at `*focusLocalTime`.
    // When empty (target clip), samples `kColorMatchClipSampleCount` frames spread across `clip`
    // and captures `previewFrame` at `previewLocalTime`.
    std::optional<core::RationalTime> focusLocalTime;
    core::RationalTime previewLocalTime{0, core::Rational{1, 1}};
    // True when sampling a reference clip whose own active `ColorGrade` should be baked into the
    // measured target appearance; false when sampling a target clip's ungraded source media.
    bool applyClipExistingGrade = false;
    std::function<bool()> isPlaybackActive;
};

[[nodiscard]] core::Result<AnalyzedColorMatchSource> analyzeClipForColorMatch(
    const ColorMatchClipAnalysisRequest& request,
    std::stop_token stopToken = {});

[[nodiscard]] core::Result<AnalyzedColorMatchSource> analyzeStillPictureForColorMatch(
    const std::filesystem::path& filePath,
    const std::function<bool()>& isPlaybackActive = {},
    std::stop_token stopToken = {},
    core::EvaluatedInputColor inputColor = {});

} // namespace cutpro::media
