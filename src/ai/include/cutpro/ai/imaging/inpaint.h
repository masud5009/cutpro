#pragma once

#include <cutpro/ai/imaging/picture.h>
#include <cutpro/core/model/image_edit.h>

#include <vector>

namespace cutpro::ai {

// 1 inside the strokes or boxes, 0 elsewhere.
[[nodiscard]] Plane strokeMask(const std::vector<core::ImageStroke>& strokes, int width, int height);
void addRectToMask(Plane& mask, const PictureRect& rect);

// Fills everything where `mask` is above 0.5 with content that continues the rest of the picture:
// matching patches from the surroundings are searched on several scales and blended. The same
// input always gives the same result, and nothing outside the mask changes.
[[nodiscard]] core::Result<void> removeArea(Picture& picture, const Plane& mask, std::stop_token stop = {},
                                            const PictureProgress& onProgress = {});

} // namespace cutpro::ai
