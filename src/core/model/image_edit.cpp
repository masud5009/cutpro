#include <cutpro/core/model/image_edit.h>

#include <algorithm>
#include <cmath>

namespace cutpro::core {

namespace {

void clampTo(float& v, float low, float high) noexcept {
    v = std::isfinite(v) ? std::clamp(v, low, high) : std::clamp(0.0f, low, high);
}

void clampStrokes(std::vector<ImageStroke>& strokes) {
    std::erase_if(strokes, [](const ImageStroke& s) { return s.points.empty(); });
    if (strokes.size() > ImageEdit::kMaxStrokes) {
        strokes.resize(ImageEdit::kMaxStrokes);
    }
    for (ImageStroke& s : strokes) {
        clampTo(s.radius, ImageStroke::kMinRadius, ImageStroke::kMaxRadius);
        if (s.points.size() > ImageStroke::kMaxPoints) {
            s.points.resize(ImageStroke::kMaxPoints);
        }
        for (Vec2& p : s.points) {
            clampTo(p.x, -0.5f, 1.5f);
            clampTo(p.y, -0.5f, 1.5f);
        }
    }
}

void clampColor(ColorRGBA& c) noexcept {
    for (float* v : {&c.r, &c.g, &c.b, &c.a}) {
        clampTo(*v, 0.0f, 1.0f);
    }
}

} // namespace

void clampImageEdit(ImageEdit& edit) {
    clampStrokes(edit.removeStrokes);
    clampStrokes(edit.background.keepStrokes);
    clampStrokes(edit.background.dropStrokes);
    ImageEnhance& e = edit.enhance;
    FaceRetouch& f = edit.face;
    for (float* v : {&e.autoTone, &e.denoise, &e.detail, &e.lowLight, &f.smooth, &f.evenTone, &f.brighten,
                     &f.whitenTeeth, &f.brightenEyes, &f.enlargeEyes, &f.slimFace, &edit.background.blur,
                     &edit.background.feather}) {
        clampTo(*v, 0.0f, 1.0f);
    }
    for (float* v : {&edit.body.slim, &edit.body.waist, &edit.body.legs, &edit.body.shoulders}) {
        clampTo(*v, -1.0f, 1.0f);
    }
    clampColor(edit.background.color);
    clampColor(edit.background.color2);
    edit.upscale = std::clamp<std::uint32_t>(edit.upscale, 1, 4);
    edit.resizeWidth = std::min(edit.resizeWidth, ImageEdit::kMaxSide);
    edit.resizeHeight = std::min(edit.resizeHeight, ImageEdit::kMaxSide);
}

ImageSize editedImageSize(const ImageEdit& edit, std::uint32_t width, std::uint32_t height) noexcept {
    if (width == 0 || height == 0) {
        return {};
    }
    double w = width;
    double h = height;
    if (edit.resizeWidth > 0 && edit.resizeHeight > 0) {
        w = edit.resizeWidth;
        h = edit.resizeHeight;
    } else if (edit.resizeWidth > 0) {
        h = h * edit.resizeWidth / w;
        w = edit.resizeWidth;
    } else if (edit.resizeHeight > 0) {
        w = w * edit.resizeHeight / h;
        h = edit.resizeHeight;
    } else {
        w *= edit.upscale;
        h *= edit.upscale;
    }
    const double fit = std::min(1.0, ImageEdit::kMaxSide / std::max(w, h));
    const auto side = [fit](double v) {
        return static_cast<std::uint32_t>(std::max(1.0, std::round(v * fit)));
    };
    return ImageSize{side(w), side(h)};
}

} // namespace cutpro::core
