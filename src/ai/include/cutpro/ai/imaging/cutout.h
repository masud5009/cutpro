#pragma once

#include <cutpro/ai/imaging/picture.h>
#include <cutpro/core/model/image_edit.h>

#include <vector>

namespace cutpro::ai {

// How much of every pixel belongs to the main subject, 0 to 1, in the size of the picture. The
// subject is told from its surroundings by colour, position and the faces that were found;
// strokes settle what is unclear. Works without a model.
[[nodiscard]] core::Result<Plane> findSubject(const Picture& picture,
                                              const std::vector<PictureRect>& faces,
                                              const std::vector<core::ImageStroke>& keep,
                                              const std::vector<core::ImageStroke>& drop,
                                              std::stop_token stop = {});

// Fits a coarse matte, for example from a model, to the edges in the picture.
[[nodiscard]] Plane refineMatte(const Picture& picture, const Plane& coarse);

// Applies the strokes to a finished matte.
void applyStrokes(Plane& matte, const std::vector<core::ImageStroke>& keep, const std::vector<core::ImageStroke>& drop);

// The oval of the head that belongs to a face, and the part of the picture around it.
[[nodiscard]] Plane faceOval(const PictureRect& face, int width, int height);
[[nodiscard]] PictureRect faceFrame(const PictureRect& face, int width, int height);

// Puts the subject on its new background. `backdrop` is used for `Picture` and covers the canvas.
[[nodiscard]] core::Result<Picture> replaceBackground(const Picture& picture, const Plane& matte, const core::ImageBackground& settings,
                                                      const Picture* backdrop = nullptr);

} // namespace cutpro::ai
