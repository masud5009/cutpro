#pragma once

#include <cutpro/core/math/auto_color_correction.h>
#include <cutpro/core/math/log_color_space.h>
#include <cutpro/media/decode/video_frame.h>

namespace cutpro::media {

// Samples an evenly spaced grid of at most `256 x 144` points from an `NV12` / `P010` frame and
// converts it with the same matrix, range, and optional input log conversion math as `nv12_layer.frag`.
// Malformed frames give an empty histogram. CPU only; call it off the UI thread together with the decode.
[[nodiscard]] core::AutoColorHistogram buildAutoColorHistogram(
    const VideoFrame& frame,
    core::EvaluatedInputColor inputColor = {}) noexcept;

// Auto Tone / Auto Color for one decoded source frame (see `core::computeAutoColorCorrection`).
[[nodiscard]] core::AutoColorCorrection computeAutoColorCorrection(
    const VideoFrame& frame,
    core::EvaluatedInputColor inputColor = {}) noexcept;

} // namespace cutpro::media
