#include <cutpro/ai/imaging/retouch.h>

#include <array>
#include <cmath>
#include <numeric>

namespace cutpro::ai {

namespace {

[[nodiscard]] std::uint8_t toByte(float v01) noexcept {
    return static_cast<std::uint8_t>(std::clamp(v01, 0.0f, 1.0f) * 255.0f + 0.5f);
}

[[nodiscard]] float smoothstep(float a, float b, float v) noexcept {
    const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Brightness and colour difference planes of a part of a picture, values around [0 .. 1] and [-0.5 .. 0.5]
struct Ycc {
    Plane y;
    Plane cb;
    Plane cr;

    Ycc(const Picture& p, const PictureRect& r) : y(r.width, r.height), cb(r.width, r.height), cr(r.width, r.height) {
        for (int j = 0; j < r.height; ++j) {
            const std::uint8_t* s = p.row(static_cast<std::uint32_t>(r.y + j)) + static_cast<std::size_t>(r.x) * 4U;
            for (int i = 0; i < r.width; ++i, s += 4) {
                const float red = static_cast<float>(s[0]) / 255.0f;
                const float blue = static_cast<float>(s[2]) / 255.0f;
                const float luma = 0.299f * red + 0.587f * static_cast<float>(s[1]) / 255.0f + 0.114f * blue;
                y.at(i, j) = luma;
                cb.at(i, j) = (blue - luma) / 1.772f;
                cr.at(i, j) = (red - luma) / 1.402f;
            }
        }
    }

    // Writes the rows [from, to) of this part back
    void store(Picture& p, const PictureRect& r, int from, int to) const {
        for (int j = from; j < to; ++j) {
            std::uint8_t* d = p.row(static_cast<std::uint32_t>(r.y + j)) + static_cast<std::size_t>(r.x) * 4U;
            for (int i = 0; i < r.width; ++i, d += 4) {
                const float luma = y.at(i, j);
                d[0] = toByte(luma + 1.402f * cr.at(i, j));
                d[1] = toByte(luma - 0.344136f * cb.at(i, j) - 0.714136f * cr.at(i, j));
                d[2] = toByte(luma + 1.772f * cb.at(i, j));
            }
        }
    }
};

// Brightness curve and colour balance that spread a dull picture over the whole range
struct ToneFit {
    float black = 0.0f;
    float white = 1.0f;
    float gamma = 1.0f;
    float shiftCb = 0.0f;
    float shiftCr = 0.0f;
};

[[nodiscard]] ToneFit fitTone(const Picture& p) {
    std::array<std::size_t, 256> counts{};
    double cb = 0.0;
    double cr = 0.0;
    double neutral = 0.0;
    std::size_t n = 0;
    const std::size_t step = std::max<std::size_t>(1, p.rgba.size() / 4 / 400000);
    for (std::size_t i = 0; i < p.rgba.size() / 4; i += step) {
        const std::uint8_t* s = p.rgba.data() + i * 4;
        if (s[3] < 128) continue;
        const double luma = 0.299 * s[0] + 0.587 * s[1] + 0.114 * s[2];
        ++counts[static_cast<std::size_t>(luma)];
        ++n;
        // Only nearly grey pixels tell the colour of the light
        const double b = (s[2] - luma) / 1.772;
        const double r = (s[0] - luma) / 1.402;
        const double w = std::exp(-(b * b + r * r) / (2.0 * 18.0 * 18.0));
        cb += w * b;
        cr += w * r;
        neutral += w;
    }
    ToneFit fit;
    if (n == 0) return fit;
    const auto percentile = [&](double share) {
        const auto wanted = static_cast<std::size_t>(share * static_cast<double>(n));
        std::size_t seen = 0;
        for (std::size_t v = 0; v < 256; ++v) {
            seen += counts[v];
            if (seen > wanted) return static_cast<float>(v) / 255.0f;
        }
        return 1.0f;
    };
    fit.black = std::min(0.25f, percentile(0.004));
    fit.white = std::max({0.55f, fit.black + 0.2f, percentile(0.996)});
    const float middle = std::clamp((percentile(0.5) - fit.black) / (fit.white - fit.black), 0.05f, 0.95f);
    fit.gamma = std::clamp(std::log(0.47f) / std::log(middle), 0.75f, 1.3f);
    if (neutral > 0.02 * static_cast<double>(n)) {
        fit.shiftCb = static_cast<float>(-cb / neutral / 255.0);
        fit.shiftCr = static_cast<float>(-cr / neutral / 255.0);
    }
    return fit;
}

// Soft-edged ellipse: 1 in the middle, 0 at `outer` times the radii
[[nodiscard]] float ellipse(float x, float y, float cx, float cy, float rx, float ry, float outer = 1.35f) noexcept {
    const float d = std::sqrt((x - cx) * (x - cx) / (rx * rx) + (y - cy) * (y - cy) / (ry * ry));
    return 1.0f - smoothstep(2.0f - outer, outer, d);
}

[[nodiscard]] PictureRect inside(const Picture& p, float x0, float y0, float x1, float y1) {
    PictureRect r;
    r.x = std::clamp(static_cast<int>(std::floor(x0)), 0, static_cast<int>(p.width));
    r.y = std::clamp(static_cast<int>(std::floor(y0)), 0, static_cast<int>(p.height));
    r.width = std::clamp(static_cast<int>(std::ceil(x1)), r.x, static_cast<int>(p.width)) - r.x;
    r.height = std::clamp(static_cast<int>(std::ceil(y1)), r.y, static_cast<int>(p.height)) - r.y;
    return r;
}

// Moves pixels: `from(x, y)` gives the place in the old picture that lands at (x, y)
template <typename From>
void warp(Picture& p, const PictureRect& area, From from) {
    if (area.width <= 0 || area.height <= 0) return;
    const Picture old = p;
    const auto maxX = static_cast<float>(p.width - 1);
    const auto maxY = static_cast<float>(p.height - 1);
    parallelFor(area.height, [&](int y0, int y1) {
        for (int j = y0; j < y1; ++j) {
            const int y = area.y + j;
            std::uint8_t* d = p.row(static_cast<std::uint32_t>(y)) + static_cast<std::size_t>(area.x) * 4U;
            for (int i = 0; i < area.width; ++i, d += 4) {
                const auto fx = static_cast<float>(area.x + i);
                const auto fy = static_cast<float>(y);
                auto [sx, sy] = from(fx, fy);
                if (std::abs(sx - fx) < 1e-3f && std::abs(sy - fy) < 1e-3f) continue;
                sx = std::clamp(sx, 0.0f, maxX);
                sy = std::clamp(sy, 0.0f, maxY);
                // Catmull-Rom keeps the moved part as sharp as the rest
                const int bx = static_cast<int>(sx);
                const int by = static_cast<int>(sy);
                const auto weights = [](float t) {
                    return std::array<float, 4>{t * (-0.5f + t * (1.0f - 0.5f * t)), 1.0f + t * t * (-2.5f + 1.5f * t),
                                                t * (0.5f + t * (2.0f - 1.5f * t)), t * t * (-0.5f + 0.5f * t)};
                };
                const auto wx = weights(sx - static_cast<float>(bx));
                const auto wy = weights(sy - static_cast<float>(by));
                std::array<float, 4> sum{};
                for (int v = 0; v < 4; ++v) {
                    const std::uint8_t* row = old.row(static_cast<std::uint32_t>(std::clamp(by - 1 + v, 0, static_cast<int>(old.height) - 1)));
                    for (int u = 0; u < 4; ++u) {
                        const std::uint8_t* s = row + static_cast<std::size_t>(std::clamp(bx - 1 + u, 0, static_cast<int>(old.width) - 1)) * 4U;
                        const float w = wx[static_cast<std::size_t>(u)] * wy[static_cast<std::size_t>(v)];
                        for (std::size_t c = 0; c < 4; ++c) sum[c] += w * static_cast<float>(s[c]);
                    }
                }
                for (std::size_t c = 0; c < 4; ++c) d[c] = toByte(sum[c] / 255.0f);
            }
        }
    });
}

} // namespace

void enhancePicture(Picture& picture, const core::ImageEnhance& amounts, std::stop_token stop) {
    if (picture.empty() || amounts == core::ImageEnhance{}) {
        return;
    }
    const int w = static_cast<int>(picture.width);
    const int h = static_cast<int>(picture.height);

    // How bright each area is, on a small copy
    Plane light;
    if (amounts.lowLight > 0.0f) {
        const float shrink = std::min(1.0f, 512.0f / static_cast<float>(std::max(w, h)));
        const int lw = std::max(1, static_cast<int>(static_cast<float>(w) * shrink));
        const int lh = std::max(1, static_cast<int>(static_cast<float>(h) * shrink));
        const Plane luma = resizePlane(lumaPlane(picture), lw, lh);
        light = guidedFilter(luma, luma, std::max(4, std::max(lw, lh) / 24), 0.004f);
    }
    const ToneFit tone = amounts.autoTone > 0.0f ? fitTone(picture) : ToneFit{};

    // Bands with a border keep the memory small whatever the size of the picture is
    constexpr int kBand = 256;
    const float unit = std::clamp(static_cast<float>(std::max(w, h)) / 1600.0f, 1.0f, 3.0f);
    const int fine = static_cast<int>(std::lround(2.0f * unit));
    const int wide = static_cast<int>(std::lround(10.0f * unit));
    const int border = 2 * wide + 2 * fine + 4;
    const Picture source = picture;
    parallelFor((h + kBand - 1) / kBand, [&](int first, int last) {
        for (int band = first; band < last && !stop.stop_requested(); ++band) {
            const int top = band * kBand;
            const int bottom = std::min(h, top + kBand);
            const PictureRect r{0, std::max(0, top - border), w, std::min(h, bottom + border) - std::max(0, top - border)};
            Ycc p(source, r);
            if (amounts.denoise > 0.0f) {
                const float a = amounts.denoise;
                const Plane guide = p.y;
                const Plane clean = guidedFilter(guide, p.y, fine, 0.0004f + 0.0055f * a * a);
                const float eps = 0.0004f + 0.004f * a;
                const Plane cb = guidedFilter(clean, p.cb, 2 * fine, eps);
                const Plane cr = guidedFilter(clean, p.cr, 2 * fine, eps);
                const float mix = std::min(1.0f, 0.35f + a);
                for (std::size_t i = 0; i < p.y.v.size(); ++i) {
                    p.y.v[i] += (clean.v[i] - p.y.v[i]) * mix;
                    p.cb.v[i] += (cb.v[i] - p.cb.v[i]) * mix;
                    p.cr.v[i] += (cr.v[i] - p.cr.v[i]) * mix;
                }
            }
            if (amounts.lowLight > 0.0f) {
                const float power = 0.6f * amounts.lowLight;
                for (int y = 0; y < r.height; ++y) {
                    const float ly = (static_cast<float>(r.y + y) + 0.5f) * static_cast<float>(light.height) / static_cast<float>(h) - 0.5f;
                    for (int x = 0; x < w; ++x) {
                        const float lx = (static_cast<float>(x) + 0.5f) * static_cast<float>(light.width) / static_cast<float>(w) - 0.5f;
                        const float around = std::clamp(light.sample(lx, ly), 0.02f, 1.0f);
                        const float gain = std::min(4.5f, std::pow(around, -power));
                        const float luma = p.y.at(x, y);
                        // Bright pixels in a dark area roll off instead of clipping
                        const float lifted = 1.0f - std::pow(1.0f - std::clamp(luma, 0.0f, 1.0f), gain);
                        const float color = luma > 0.004f ? std::min(lifted / luma, 3.0f) : 1.0f;
                        p.y.at(x, y) = lifted;
                        p.cb.at(x, y) *= 0.35f + 0.65f * color;
                        p.cr.at(x, y) *= 0.35f + 0.65f * color;
                    }
                }
            }
            if (amounts.autoTone > 0.0f) {
                const float a = amounts.autoTone;
                for (std::size_t i = 0; i < p.y.v.size(); ++i) {
                    const float old = p.y.v[i];
                    const float t = std::pow(std::clamp((old - tone.black) / (tone.white - tone.black), 0.0f, 1.0f), tone.gamma);
                    const float next = t + 0.06f * std::sin((t - 0.5f) * 6.2831853f) * 0.5f;
                    p.y.v[i] = old + (next - old) * a;
                    const float cb = p.cb.v[i] + tone.shiftCb * a;
                    const float cr = p.cr.v[i] + tone.shiftCr * a;
                    // Pale colours gain, strong ones and skin hardly change
                    const float strength = std::sqrt(cb * cb + cr * cr);
                    const float vivid = 1.0f + 0.25f * a * std::exp(-strength * strength / 0.02f);
                    p.cb.v[i] = cb * vivid;
                    p.cr.v[i] = cr * vivid;
                }
            }
            if (amounts.detail > 0.0f) {
                const float a = amounts.detail;
                const Plane flat = guidedFilter(p.y, p.y, wide, 0.02f);
                Plane near = p.y;
                boxBlur(near, std::max(1, fine / 2));
                for (std::size_t i = 0; i < p.y.v.size(); ++i) {
                    const float luma = p.y.v[i];
                    const float texture = luma - flat.v[i];
                    float edge = luma - near.v[i];
                    edge = std::copysign(std::max(0.0f, std::abs(edge) - 0.004f), edge); // Leaves grain alone
                    p.y.v[i] = luma + a * (0.7f * texture + std::clamp(1.1f * edge, -0.09f, 0.09f));
                }
            }
            p.store(picture, r, top - r.y, bottom - r.y);
        }
    });
}

FaceParts locateFaceParts(const Picture& picture, const PictureRect& face) {
    FaceParts f;
    f.left = static_cast<float>(face.x);
    f.top = static_cast<float>(face.y);
    f.width = static_cast<float>(std::max(1, face.width));
    f.height = static_cast<float>(std::max(1, face.height));

    // Centre of what stands out in a window, or the usual place when nothing does
    const auto findIn = [&](float cx, float cy, float rx, float ry, auto&& score, float& outX, float& outY) {
        outX = f.left + cx * f.width;
        outY = f.top + cy * f.height;
        const PictureRect r = inside(picture, outX - rx * f.width, outY - ry * f.height, outX + rx * f.width, outY + ry * f.height);
        if (r.width < 3 || r.height < 3) return;
        std::vector<float> values;
        values.reserve(static_cast<std::size_t>(r.width) * static_cast<std::size_t>(r.height));
        for (int y = r.y; y < r.y + r.height; ++y) {
            const std::uint8_t* s = picture.row(static_cast<std::uint32_t>(y)) + static_cast<std::size_t>(r.x) * 4U;
            for (int x = 0; x < r.width; ++x, s += 4) values.push_back(score(s));
        }
        std::vector<float> sorted = values;
        const auto cut = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() * 85 / 100);
        std::nth_element(sorted.begin(), cut, sorted.end());
        const float limit = *cut;
        const float middle = std::accumulate(values.begin(), values.end(), 0.0f) / static_cast<float>(values.size());
        if (limit - middle < 0.04f) return;
        double sx = 0.0;
        double sy = 0.0;
        double n = 0.0;
        for (int y = 0; y < r.height; ++y) {
            for (int x = 0; x < r.width; ++x) {
                const float v = values[static_cast<std::size_t>(y) * static_cast<std::size_t>(r.width) + static_cast<std::size_t>(x)] - limit;
                if (v < 0.0f) continue;
                const double weight = static_cast<double>(v) + 1e-4;
                sx += weight * x;
                sy += weight * y;
                n += weight;
            }
        }
        outX = static_cast<float>(r.x + sx / n);
        outY = static_cast<float>(r.y + sy / n);
    };
    const auto dark = [](const std::uint8_t* s) { return 1.0f - (0.299f * s[0] + 0.587f * s[1] + 0.114f * s[2]) / 255.0f; };
    const auto red = [](const std::uint8_t* s) { return (static_cast<float>(s[0]) - 0.6f * static_cast<float>(s[1]) - 0.4f * static_cast<float>(s[2])) / 255.0f; };
    findIn(0.30f, 0.38f, 0.14f, 0.09f, dark, f.leftEyeX, f.leftEyeY);
    findIn(0.70f, 0.38f, 0.14f, 0.09f, dark, f.rightEyeX, f.rightEyeY);
    findIn(0.50f, 0.78f, 0.22f, 0.11f, red, f.mouthX, f.mouthY);
    return f;
}

void retouchFace(Picture& picture, const FaceParts& face, const core::FaceRetouch& amounts, std::stop_token stop) {
    if (picture.empty() || amounts == core::FaceRetouch{}) {
        return;
    }
    const float cx = face.left + face.width * 0.5f;
    const float cy = face.top + face.height * 0.5f;
    const bool skin = amounts.smooth > 0.0f || amounts.evenTone > 0.0f || amounts.brighten > 0.0f;
    const bool features = amounts.whitenTeeth > 0.0f || amounts.brightenEyes > 0.0f;
    if (skin || features) {
        const PictureRect r = inside(picture, cx - 0.85f * face.width, cy - 1.0f * face.height, cx + 0.85f * face.width, cy + 0.95f * face.height);
        if (r.width < 4 || r.height < 4) return;
        Ycc p(picture, r);
        const float ox = static_cast<float>(r.x);
        const float oy = static_cast<float>(r.y);

        // Skin colour from the cheeks, the nose and the forehead
        std::vector<std::array<float, 3>> samples;
        for (const auto& [sx, sy] : {std::pair{0.25f, 0.62f}, {0.75f, 0.62f}, {0.5f, 0.55f}, {0.5f, 0.12f}}) {
            for (int dy = -4; dy <= 4; ++dy) {
                for (int dx = -4; dx <= 4; ++dx) {
                    const int x = static_cast<int>(face.left + (sx + static_cast<float>(dx) * 0.015f) * face.width - ox);
                    const int y = static_cast<int>(face.top + (sy + static_cast<float>(dy) * 0.015f) * face.height - oy);
                    if (x >= 0 && y >= 0 && x < r.width && y < r.height) samples.push_back({p.y.at(x, y), p.cb.at(x, y), p.cr.at(x, y)});
                }
            }
        }
        if (samples.empty()) return;
        std::array<float, 3> tone{};
        for (std::size_t c = 0; c < 3; ++c) {
            std::nth_element(samples.begin(), samples.begin() + static_cast<std::ptrdiff_t>(samples.size() / 2), samples.end(),
                             [c](const auto& a, const auto& b) { return a[c] < b[c]; });
            tone[c] = samples[samples.size() / 2][c];
        }

        Plane mask(r.width, r.height);
        for (int y = 0; y < r.height; ++y) {
            for (int x = 0; x < r.width; ++x) {
                const float px = static_cast<float>(x) + ox;
                const float py = static_cast<float>(y) + oy;
                const float area = ellipse(px, py, cx, cy, 0.62f * face.width, 0.78f * face.height, 1.2f);
                if (area <= 0.0f) continue;
                const float dcb = p.cb.at(x, y) - tone[1];
                const float dcr = p.cr.at(x, y) - tone[2];
                const float dy = p.y.at(x, y) - tone[0];
                float like = std::exp(-(dcb * dcb + dcr * dcr) / (2.0f * 0.05f * 0.05f) - dy * dy / (2.0f * 0.28f * 0.28f));
                like = smoothstep(0.15f, 0.6f, like);
                const float keep = std::max({ellipse(px, py, face.leftEyeX, face.leftEyeY, 0.15f * face.width, 0.085f * face.height),
                                             ellipse(px, py, face.rightEyeX, face.rightEyeY, 0.15f * face.width, 0.085f * face.height),
                                             ellipse(px, py, face.mouthX, face.mouthY, 0.21f * face.width, 0.09f * face.height)});
                mask.at(x, y) = area * like * (1.0f - keep);
            }
        }
        gaussianBlur(mask, 0.012f * face.width);
        if (stop.stop_requested()) return;

        if (amounts.evenTone > 0.0f) {
            // Spots and redness differ from the skin around them, not from the skin as a whole
            const auto level = [&](Plane& plane, float radius, bool onlyDarker) {
                Plane sum = plane;
                Plane weight = mask;
                for (std::size_t i = 0; i < sum.v.size(); ++i) sum.v[i] *= mask.v[i];
                gaussianBlur(sum, radius);
                gaussianBlur(weight, radius);
                for (std::size_t i = 0; i < sum.v.size(); ++i) {
                    if (weight.v[i] < 0.02f) continue;
                    const float difference = sum.v[i] / weight.v[i] - plane.v[i];
                    if (onlyDarker) {
                        const float spot = smoothstep(0.02f, 0.07f, difference) * (1.0f - smoothstep(0.22f, 0.35f, difference));
                        plane.v[i] += difference * spot * 0.8f * amounts.evenTone * mask.v[i];
                    } else {
                        plane.v[i] += difference * 0.75f * amounts.evenTone * mask.v[i];
                    }
                }
            };
            level(p.cb, 0.07f * face.width, false);
            level(p.cr, 0.07f * face.width, false);
            level(p.y, 0.05f * face.width, true);
        }
        if (amounts.smooth > 0.0f) {
            const int radius = std::max(2, static_cast<int>(0.035f * face.width));
            const Plane flat = guidedFilter(p.y, p.y, radius, 0.0035f + 0.004f * amounts.smooth);
            Plane blurred = p.y;
            gaussianBlur(blurred, std::max(0.6f, 0.006f * face.width));
            for (std::size_t i = 0; i < p.y.v.size(); ++i) {
                // The pores stay, so the skin does not look like plastic
                const float pores = (p.y.v[i] - blurred.v[i]) * 0.35f;
                p.y.v[i] += (flat.v[i] + pores - p.y.v[i]) * amounts.smooth * mask.v[i];
            }
        }
        if (amounts.brighten > 0.0f) {
            for (std::size_t i = 0; i < p.y.v.size(); ++i) {
                const float luma = std::clamp(p.y.v[i], 0.0f, 1.0f);
                p.y.v[i] += (std::pow(luma, 0.72f) - luma) * amounts.brighten * mask.v[i];
            }
        }
        if (features) {
            for (int y = 0; y < r.height; ++y) {
                for (int x = 0; x < r.width; ++x) {
                    const float px = static_cast<float>(x) + ox;
                    const float py = static_cast<float>(y) + oy;
                    float& luma = p.y.at(x, y);
                    float& cb = p.cb.at(x, y);
                    float& cr = p.cr.at(x, y);
                    if (amounts.whitenTeeth > 0.0f) {
                        // Teeth are bright and less red than the lips and the skin
                        const float at = ellipse(px, py, face.mouthX, face.mouthY, 0.17f * face.width, 0.075f * face.height) *
                                         smoothstep(0.85f, 1.05f, luma / std::max(0.1f, tone[0])) * (1.0f - smoothstep(0.55f, 0.95f, cr / std::max(0.02f, tone[2])));
                        const float a = at * amounts.whitenTeeth;
                        cb += (0.0f - cb) * 0.75f * a;
                        cr += (0.0f - cr) * 0.6f * a;
                        luma += (1.0f - luma) * 0.3f * a;
                    }
                    if (amounts.brightenEyes > 0.0f) {
                        const float at = std::max(ellipse(px, py, face.leftEyeX, face.leftEyeY, 0.11f * face.width, 0.05f * face.height),
                                                  ellipse(px, py, face.rightEyeX, face.rightEyeY, 0.11f * face.width, 0.05f * face.height));
                        const float a = at * amounts.brightenEyes;
                        // The white of the eye becomes lighter, the pupil stays dark
                        const float t = std::clamp(luma, 0.0f, 1.0f);
                        luma += (t * t * (3.0f - 2.0f * t) - t) * 0.5f * a + (1.0f - t) * 0.22f * a * smoothstep(0.2f, 0.6f, t);
                        cb *= 1.0f + 0.2f * a * (1.0f - t);
                        cr *= 1.0f - 0.3f * a * t;
                    }
                }
            }
        }
        // Pixels that were not touched keep their exact values
        const Picture before = cropPicture(picture, r);
        p.store(picture, r, 0, r.height);
        for (int y = 0; y < r.height; ++y) {
            std::uint8_t* d = picture.row(static_cast<std::uint32_t>(r.y + y)) + static_cast<std::size_t>(r.x) * 4U;
            const std::uint8_t* s = before.row(static_cast<std::uint32_t>(y));
            for (int x = 0; x < r.width; ++x, d += 4, s += 4) {
                const bool same = std::abs(d[0] - s[0]) <= 1 && std::abs(d[1] - s[1]) <= 1 && std::abs(d[2] - s[2]) <= 1;
                if (same) std::copy(s, s + 3, d);
            }
        }
    }
    if (stop.stop_requested()) return;

    if (amounts.enlargeEyes > 0.0f || amounts.slimFace > 0.0f) {
        const float radius = 0.19f * face.width;
        const float grow = 0.32f * amounts.enlargeEyes;
        const float slim = 0.13f * amounts.slimFace;
        warp(picture, inside(picture, cx - 1.1f * face.width, face.top - 0.1f * face.height, cx + 1.1f * face.width, face.top + 1.35f * face.height),
             [&](float x, float y) {
                 float sx = x;
                 float sy = y;
                 if (slim > 0.0f) {
                     // Cheeks and jaw move inwards; the forehead, the nose and the surroundings stay
                     const float u = (x - cx) / (0.5f * face.width);
                     const float v = (y - face.top) / face.height;
                     const float down = smoothstep(0.30f, 0.75f, v) * (1.0f - smoothstep(1.0f, 1.3f, v));
                     const float across = smoothstep(0.0f, 0.8f, std::abs(u)) * (1.0f - smoothstep(1.0f, 2.1f, std::abs(u)));
                     sx += std::copysign(slim * down * across * 0.5f * face.width, u);
                 }
                 for (const auto& [ex, ey] : {std::pair{face.leftEyeX, face.leftEyeY}, {face.rightEyeX, face.rightEyeY}}) {
                     const float dx = x - ex;
                     const float dy = y - ey;
                     const float d = std::sqrt(dx * dx + dy * dy) / radius;
                     if (d < 1.0f) {
                         const float pull = grow * (1.0f - d) * (1.0f - d) * (1.0f + 2.0f * d);
                         sx -= dx * pull;
                         sy -= dy * pull;
                     }
                 }
                 return std::pair{sx, sy};
             });
    }
}

void retouchBody(Picture& picture, const FaceParts& face, const core::BodyRetouch& amounts, std::stop_token stop) {
    if (picture.empty() || amounts == core::BodyRetouch{} || stop.stop_requested()) {
        return;
    }
    // Usual proportions of a standing person, measured in heads
    const float head = 1.35f * face.height;
    const float crown = face.top - 0.28f * face.height;
    const float cx = face.left + 0.5f * face.width;
    const float neck = crown + 1.2f * head;
    const float shoulders = crown + 1.75f * head;
    const float waist = crown + 3.1f * head;
    const float hips = crown + 4.1f * head;

    if (amounts.slim != 0.0f || amounts.waist != 0.0f || amounts.shoulders != 0.0f) {
        const float edge = 1.0f * head; // Where the side of the body is, roughly
        const float reach = 2.6f * edge;
        warp(picture, inside(picture, cx - reach, neck, cx + reach, static_cast<float>(picture.height)), [&](float x, float y) {
            const auto bump = [y](float at, float width) { return std::exp(-(y - at) * (y - at) / (2.0f * width * width)); };
            const float below = smoothstep(neck, shoulders, y);
            const float shift = 0.16f * amounts.slim * below + 0.20f * amounts.waist * bump(waist, 0.6f * head) -
                                0.16f * amounts.shoulders * bump(shoulders, 0.45f * head) * below;
            const float u = std::abs(x - cx) / edge;
            const float across = smoothstep(0.0f, 0.9f, u) * (1.0f - smoothstep(1.0f, reach / edge, u));
            return std::pair{x + (x < cx ? -shift : shift) * across * edge, y};
        });
    }
    if (amounts.legs != 0.0f && hips < static_cast<float>(picture.height) - 8.0f && !stop.stop_requested()) {
        const auto from = static_cast<std::uint32_t>(std::max(0.0f, hips));
        const std::uint32_t rest = picture.height - from;
        const auto longer = static_cast<std::uint32_t>(std::lround(static_cast<float>(rest) * (1.0f + 0.25f * amounts.legs)));
        if (longer != rest && static_cast<std::uint64_t>(picture.width) * (from + longer) <= Picture::kMaxPixels) {
            const int w = static_cast<int>(picture.width);
            Picture out(picture.width, from + longer);
            std::copy(picture.rgba.begin(), picture.rgba.begin() + static_cast<std::ptrdiff_t>(from) * w * 4, out.rgba.begin());
            // The change starts slowly at the hips, so no line shows where it begins
            parallelFor(static_cast<int>(longer), [&](int y0, int y1) {
                const float gain = static_cast<float>(rest) / static_cast<float>(longer) - 1.0f;
                for (int y = y0; y < y1; ++y) {
                    const float t = static_cast<float>(y) / static_cast<float>(longer);
                    const float ease = t < 0.2f ? t * t * 2.5f / 0.9f : (t - 0.1f) / 0.9f;
                    const float sy = std::clamp(static_cast<float>(from) + static_cast<float>(y) + gain * ease * static_cast<float>(longer),
                                                0.0f, static_cast<float>(picture.height - 1));
                    const auto a = static_cast<std::uint32_t>(sy);
                    const float f = sy - static_cast<float>(a);
                    const std::uint8_t* s0 = picture.row(a);
                    const std::uint8_t* s1 = picture.row(std::min(a + 1, picture.height - 1));
                    std::uint8_t* d = out.row(from + static_cast<std::uint32_t>(y));
                    for (int i = 0; i < w * 4; ++i) {
                        d[i] = static_cast<std::uint8_t>(static_cast<float>(s0[i]) * (1.0f - f) + static_cast<float>(s1[i]) * f + 0.5f);
                    }
                }
            });
            picture = std::move(out);
        }
    }
}

} // namespace cutpro::ai
