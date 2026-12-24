#pragma once

#include <cutpro/ai/imaging/finders.h>
#include <cutpro/ai/imaging/picture.h>
#include <cutpro/core/model/image_edit.h>

#include <vector>

namespace cutpro::ai {

void enhancePicture(Picture& picture, const core::ImageEnhance& amounts, std::stop_token stop = {});

// Where the parts of a face are, in pixels. Worked out from the face box and the picture itself.
struct FaceParts {
    float left = 0.0f; // The face box
    float top = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float leftEyeX = 0.0f;
    float leftEyeY = 0.0f;
    float rightEyeX = 0.0f;
    float rightEyeY = 0.0f;
    float mouthX = 0.0f;
    float mouthY = 0.0f;
};
[[nodiscard]] FaceParts locateFaceParts(const Picture& picture, const PictureRect& face);

void retouchFace(Picture& picture, const FaceParts& face, const core::FaceRetouch& amounts, std::stop_token stop = {});

// `face` is the face of the figure to change. Longer or shorter legs change the height of the picture.
void retouchBody(Picture& picture, const FaceParts& face, const core::BodyRetouch& amounts, std::stop_token stop = {});

} // namespace cutpro::ai
