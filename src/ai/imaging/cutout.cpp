#include <cutpro/ai/imaging/cutout.h>

#include <cutpro/ai/imaging/inpaint.h>

#include <array>
#include <cmath>
#include <numbers>

namespace cutpro::ai {

namespace {

using Color = std::array<float, 3>;

[[nodiscard]] float smoothstep(float a, float b, float v) noexcept {
    const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// A mixture of a few normal distributions over colours
class ColorModel {
public:
    // `tolerance` is the variance that even a perfectly flat area is given
    void fit(const std::vector<Color>& samples, const std::vector<float>& weights, double tolerance) {
        parts_.clear();
        if (samples.empty()) return;
        // Starting points far from each other; always the same ones for the same picture
        std::vector<Color> centers{mean(samples, weights)};
        while (centers.size() < kParts) {
            std::size_t far = 0;
            float best = -1.0f;
            for (std::size_t i = 0; i < samples.size(); ++i) {
                float near = 1e9f;
                for (const Color& c : centers) near = std::min(near, square(samples[i], c));
                if (near * weights[i] > best) {
                    best = near * weights[i];
                    far = i;
                }
            }
            if (best <= 1e-6f) break;
            centers.push_back(samples[far]);
        }
        std::vector<std::size_t> owner(samples.size());
        for (int round = 0; round < 8; ++round) {
            for (std::size_t i = 0; i < samples.size(); ++i) {
                float near = 1e9f;
                for (std::size_t c = 0; c < centers.size(); ++c) {
                    if (const float d = square(samples[i], centers[c]); d < near) {
                        near = d;
                        owner[i] = c;
                    }
                }
            }
            for (std::size_t c = 0; c < centers.size(); ++c) {
                Color sum{};
                float n = 0.0f;
                for (std::size_t i = 0; i < samples.size(); ++i) {
                    if (owner[i] != c) continue;
                    for (std::size_t k = 0; k < 3; ++k) sum[k] += weights[i] * samples[i][k];
                    n += weights[i];
                }
                if (n > 0.0f) {
                    for (std::size_t k = 0; k < 3; ++k) centers[c][k] = sum[k] / n;
                }
            }
        }
        float total = 0.0f;
        for (const float w : weights) total += w;
        for (std::size_t c = 0; c < centers.size(); ++c) {
            std::array<double, 6> cov{};
            double n = 0.0;
            for (std::size_t i = 0; i < samples.size(); ++i) {
                if (owner[i] != c) continue;
                const double a = samples[i][0] - centers[c][0];
                const double b = samples[i][1] - centers[c][1];
                const double d = samples[i][2] - centers[c][2];
                const double w = weights[i];
                cov[0] += w * a * a;
                cov[1] += w * a * b;
                cov[2] += w * a * d;
                cov[3] += w * b * b;
                cov[4] += w * b * d;
                cov[5] += w * d * d;
                n += w;
            }
            if (n < 1e-3 * total || n <= 0.0) continue;
            for (double& v : cov) v /= n;
            cov[0] += tolerance;
            cov[3] += tolerance;
            cov[5] += tolerance;
            const double det = cov[0] * (cov[3] * cov[5] - cov[4] * cov[4]) - cov[1] * (cov[1] * cov[5] - cov[4] * cov[2]) +
                               cov[2] * (cov[1] * cov[4] - cov[3] * cov[2]);
            Part p;
            p.center = centers[c];
            p.inverse = {static_cast<float>((cov[3] * cov[5] - cov[4] * cov[4]) / det), static_cast<float>((cov[2] * cov[4] - cov[1] * cov[5]) / det),
                         static_cast<float>((cov[1] * cov[4] - cov[2] * cov[3]) / det), static_cast<float>((cov[0] * cov[5] - cov[2] * cov[2]) / det),
                         static_cast<float>((cov[1] * cov[2] - cov[0] * cov[4]) / det), static_cast<float>((cov[0] * cov[3] - cov[1] * cov[1]) / det)};
            p.scale = static_cast<float>(n / total / std::sqrt(std::pow(2.0 * std::numbers::pi, 3.0) * det));
            parts_.push_back(p);
        }
    }

    [[nodiscard]] float density(const Color& v) const noexcept {
        float sum = 1e-6f;
        for (const Part& p : parts_) {
            const float a = v[0] - p.center[0];
            const float b = v[1] - p.center[1];
            const float c = v[2] - p.center[2];
            const float d = p.inverse[0] * a * a + p.inverse[3] * b * b + p.inverse[5] * c * c +
                            2.0f * (p.inverse[1] * a * b + p.inverse[2] * a * c + p.inverse[4] * b * c);
            sum += p.scale * std::exp(-0.5f * d);
        }
        return sum;
    }

private:
    static constexpr std::size_t kParts = 6;
    struct Part {
        Color center{};
        std::array<float, 6> inverse{};
        float scale = 0.0f;
    };

    [[nodiscard]] static float square(const Color& a, const Color& b) noexcept {
        return (a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]);
    }
    [[nodiscard]] static Color mean(const std::vector<Color>& samples, const std::vector<float>& weights) {
        Color sum{};
        float n = 1e-9f;
        for (std::size_t i = 0; i < samples.size(); ++i) {
            for (std::size_t k = 0; k < 3; ++k) sum[k] += weights[i] * samples[i][k];
            n += weights[i];
        }
        for (float& v : sum) v /= n;
        return sum;
    }

    std::vector<Part> parts_;
};

// Keeps the areas that make up the subject and closes the holes in it
void tidy(Plane& p, const Plane& important) {
    const int w = p.width;
    const int h = p.height;
    std::vector<int> label(p.v.size(), -1);
    std::vector<std::size_t> stack;
    const auto flood = [&](std::size_t start, int id, bool solid, bool& border) {
        double weight = 0.0;
        stack.assign(1, start);
        label[start] = id;
        while (!stack.empty()) {
            const std::size_t i = stack.back();
            stack.pop_back();
            const int x = static_cast<int>(i % static_cast<std::size_t>(w));
            const int y = static_cast<int>(i / static_cast<std::size_t>(w));
            border = border || x == 0 || y == 0 || x == w - 1 || y == h - 1;
            weight += solid ? static_cast<double>(p.v[i]) * (0.15 + static_cast<double>(important.v[i])) : 1.0;
            for (const auto& [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                const int nx = x + dx;
                const int ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                const std::size_t n = static_cast<std::size_t>(ny) * static_cast<std::size_t>(w) + static_cast<std::size_t>(nx);
                if (label[n] < 0 && (p.v[n] >= 0.5f) == solid) {
                    label[n] = id;
                    stack.push_back(n);
                }
            }
        }
        return weight;
    };
    std::vector<double> weights;
    std::vector<bool> solid;
    std::vector<bool> open;
    for (std::size_t i = 0; i < p.v.size(); ++i) {
        if (label[i] >= 0) continue;
        bool border = false;
        const bool s = p.v[i] >= 0.5f;
        weights.push_back(flood(i, static_cast<int>(weights.size()), s, border));
        solid.push_back(s);
        open.push_back(border);
    }
    double main = 0.0;
    for (std::size_t k = 0; k < weights.size(); ++k) {
        if (solid[k]) main = std::max(main, weights[k]);
    }
    for (std::size_t i = 0; i < p.v.size(); ++i) {
        const auto k = static_cast<std::size_t>(label[i]);
        if (solid[k] && weights[k] < 0.18 * main) {
            p.v[i] = 0.0f;
        } else if (!solid[k] && !open[k] && weights[k] < 0.004 * static_cast<double>(p.v.size())) {
            p.v[i] = 1.0f; // Larger holes, like the space under an arm, show the background
        }
    }
}

[[nodiscard]] std::array<Plane, 3> channels(const Picture& p, int w, int h) {
    std::array<Plane, 3> out;
    for (std::size_t c = 0; c < 3; ++c) {
        Plane full(static_cast<int>(p.width), static_cast<int>(p.height));
        for (std::size_t i = 0; i < full.v.size(); ++i) full.v[i] = static_cast<float>(p.rgba[i * 4 + c]) / 255.0f;
        out[c] = resizePlane(full, w, h);
    }
    return out;
}

} // namespace

core::Result<Plane> findSubject(const Picture& picture, const std::vector<PictureRect>& faces, const std::vector<core::ImageStroke>& keep,
                                const std::vector<core::ImageStroke>& drop, std::stop_token stop) {
    if (const auto ok = checkPicture(picture); !ok) return core::Err(ok.error().code, ok.error().message);
    const float shrink = std::min(1.0f, 640.0f / static_cast<float>(std::max(picture.width, picture.height)));
    const int w = std::max(8, static_cast<int>(std::lround(static_cast<float>(picture.width) * shrink)));
    const int h = std::max(8, static_cast<int>(std::lround(static_cast<float>(picture.height) * shrink)));
    std::array<Plane, 3> rgb = channels(picture, w, h);
    const std::size_t count = rgb[0].v.size();
    Plane luma(w, h);
    std::vector<Color> colors(count); // Brightness counts less than colour, because of shadows
    for (std::size_t i = 0; i < count; ++i) {
        const float r = rgb[0].v[i];
        const float g = rgb[1].v[i];
        const float b = rgb[2].v[i];
        luma.v[i] = 0.299f * r + 0.587f * g + 0.114f * b;
        colors[i] = {0.8f * luma.v[i], 1.3f * (r - luma.v[i]), 1.3f * (b - luma.v[i])};
    }
    const Plane keepMask = strokeMask(keep, w, h);
    const Plane dropMask = strokeMask(drop, w, h);

    // Where a subject usually is; around a face there is a body below it
    Plane prior(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(w) * 2.0f - 1.0f;
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(h) * 2.0f - 1.0f;
            float value = 0.0f;
            if (faces.empty()) {
                value = 1.0f - smoothstep(0.35f, 1.0f, std::sqrt(u * u + (v - 0.08f) * (v - 0.08f) * 0.8f));
            }
            for (const PictureRect& f : faces) {
                const float fw = static_cast<float>(f.width) * shrink;
                const float fh = static_cast<float>(f.height) * shrink;
                const float cx = (static_cast<float>(f.x) * shrink) + 0.5f * fw;
                const float cy = (static_cast<float>(f.y) * shrink) + 0.5f * fh;
                const float px = static_cast<float>(x);
                const float py = static_cast<float>(y);
                const float headD = std::hypot((px - cx) / (0.75f * fw), (py - cy + 0.08f * fh) / (0.95f * fh));
                const float below = smoothstep(cy + 0.5f * fh, cy + 1.2f * fh, py);
                const float bodyD = std::abs(px - cx) / (1.5f * fw);
                value = std::max({value, 1.0f - smoothstep(0.7f, 1.2f, headD), below * (1.0f - smoothstep(0.55f, 1.25f, bodyD))});
            }
            prior.at(x, y) = value;
        }
    }

    // Colours of the rim are taken for the background, except below, where people are cut off
    Plane belief(w, h);
    const int rim = std::max(2, std::min(w, h) / 14);
    std::vector<Color> samples;
    std::vector<float> weights;
    const std::size_t step = std::max<std::size_t>(1, count / 24000);
    const auto learn = [&](double tolerance, auto&& weight) {
        ColorModel model;
        samples.clear();
        weights.clear();
        for (std::size_t i = 0; i < count; i += step) {
            if (const float v = weight(i); v > 0.02f) {
                samples.push_back(colors[i]);
                weights.push_back(v);
            }
        }
        model.fit(samples, weights, tolerance);
        return model;
    };
    const auto isRim = [&](std::size_t i) {
        const int x = static_cast<int>(i % static_cast<std::size_t>(w));
        const int y = static_cast<int>(i / static_cast<std::size_t>(w));
        return (x < rim || x >= w - rim || y < rim) && prior.v[i] < 0.5f;
    };
    // The rim shows only a part of a background that changes slowly, hence the tolerance
    ColorModel back = learn(0.006, [&](std::size_t i) { return dropMask.v[i] > 0.5f ? 3.0f : keepMask.v[i] > 0.5f ? 0.0f : isRim(i) ? 1.0f : 0.0f; });
    {
        // What stands out from the rim's colours is the first guess for the subject
        std::vector<float> rimDensity;
        for (std::size_t i = 0; i < count; i += step) {
            if (isRim(i)) rimDensity.push_back(back.density(colors[i]));
        }
        float usual = 1e-3f;
        if (!rimDensity.empty()) {
            const auto tenth = rimDensity.begin() + static_cast<std::ptrdiff_t>(rimDensity.size() / 10);
            std::nth_element(rimDensity.begin(), tenth, rimDensity.end());
            usual = std::max(usual, *tenth);
        }
        for (std::size_t i = 0; i < count; ++i) {
            const float strange = usual / (usual + back.density(colors[i]));
            belief.v[i] = prior.v[i] * strange;
        }
    }

    for (int round = 0; round < 5; ++round) {
        if (stop.stop_requested()) return core::Err(core::ErrorCode::Cancelled, "Cutout cancelled");
        const auto settled = [&](std::size_t i) { return keepMask.v[i] > 0.5f ? 1 : dropMask.v[i] > 0.5f ? -1 : 0; };
        const float surest = std::max(0.05f, *std::max_element(belief.v.begin(), belief.v.end()));
        const ColorModel front = learn(0.0008, [&](std::size_t i) {
            // Only what is certain; many doubtful pixels would outweigh a small subject
            return settled(i) != 0 ? (settled(i) > 0 ? 4.0f : 0.0f) : smoothstep(0.5f * surest, 0.95f * surest, belief.v[i]);
        });
        if (round > 0) {
            back = learn(0.0008, [&](std::size_t i) { return settled(i) != 0 ? (settled(i) < 0 ? 4.0f : 0.0f) : 1.0f - belief.v[i]; });
        }
        Plane score(w, h);
        parallelFor(h, [&](int y0, int y1) {
            for (std::size_t i = static_cast<std::size_t>(y0) * static_cast<std::size_t>(w); i < static_cast<std::size_t>(y1) * static_cast<std::size_t>(w); ++i) {
                const float byColor = std::clamp(std::log(front.density(colors[i]) / back.density(colors[i])), -5.0f, 5.0f);
                score.v[i] = byColor + 1.6f * (prior.v[i] - 0.6f);
            }
        });
        // Neighbours of the same colour agree with each other
        for (std::size_t i = 0; i < count; ++i) belief.v[i] = 1.0f / (1.0f + std::exp(-score.v[i]));
        for (int spread = 0; spread < 4; ++spread) {
            const Plane around = guidedFilter(luma, belief, std::max(2, std::max(w, h) / 90), 0.0006f);
            for (std::size_t i = 0; i < count; ++i) {
                const float value = 0.55f * score.v[i] + 6.0f * (around.v[i] - 0.5f);
                belief.v[i] = settled(i) > 0 ? 1.0f : settled(i) < 0 ? 0.0f : 1.0f / (1.0f + std::exp(-value));
            }
        }
    }
    Plane important = prior;
    for (std::size_t i = 0; i < count; ++i) important.v[i] += 50.0f * keepMask.v[i];
    tidy(belief, important);
    Plane matte = refineMatte(picture, belief);
    applyStrokes(matte, keep, drop);
    float most = 0.0f;
    for (const float v : matte.v) most = std::max(most, v);
    if (most < 0.5f) {
        return core::Err(core::ErrorCode::NotFound, "No subject stands out. Paint over it with the Keep brush.");
    }
    return matte;
}

Plane refineMatte(const Picture& picture, const Plane& coarse) {
    const int w = static_cast<int>(picture.width);
    const int h = static_cast<int>(picture.height);
    // The filter is worked out on a small copy, and its result is applied to the full picture
    const float shrink = std::min(1.0f, 1000.0f / static_cast<float>(std::max(w, h)));
    const int sw = std::max(4, static_cast<int>(std::lround(static_cast<float>(w) * shrink)));
    const int sh = std::max(4, static_cast<int>(std::lround(static_cast<float>(h) * shrink)));
    const Plane guide = resizePlane(lumaPlane(picture), sw, sh);
    const Plane matte = resizePlane(coarse, sw, sh);
    const int radius = std::max(2, std::max(sw, sh) / 160);
    constexpr float kEpsilon = 0.0004f;
    Plane meanI = guide;
    Plane meanP = matte;
    Plane a(sw, sh);
    Plane b(sw, sh);
    for (std::size_t i = 0; i < guide.v.size(); ++i) {
        a.v[i] = guide.v[i] * matte.v[i];
        b.v[i] = guide.v[i] * guide.v[i];
    }
    for (Plane* p : {&meanI, &meanP, &a, &b}) boxBlur(*p, radius);
    for (std::size_t i = 0; i < guide.v.size(); ++i) {
        a.v[i] = (a.v[i] - meanI.v[i] * meanP.v[i]) / (std::max(0.0f, b.v[i] - meanI.v[i] * meanI.v[i]) + kEpsilon);
        b.v[i] = meanP.v[i] - a.v[i] * meanI.v[i];
    }
    boxBlur(a, radius);
    boxBlur(b, radius);
    Plane out(w, h);
    parallelFor(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const float sy = (static_cast<float>(y) + 0.5f) * static_cast<float>(sh) / static_cast<float>(h) - 0.5f;
            const std::uint8_t* s = picture.row(static_cast<std::uint32_t>(y));
            for (int x = 0; x < w; ++x, s += 4) {
                const float sx = (static_cast<float>(x) + 0.5f) * static_cast<float>(sw) / static_cast<float>(w) - 0.5f;
                const float luma = (0.299f * s[0] + 0.587f * s[1] + 0.114f * s[2]) / 255.0f;
                out.at(x, y) = smoothstep(0.12f, 0.88f, a.sample(sx, sy) * luma + b.sample(sx, sy));
            }
        }
    });
    return out;
}

void applyStrokes(Plane& matte, const std::vector<core::ImageStroke>& keep, const std::vector<core::ImageStroke>& drop) {
    for (const auto& [strokes, value] : {std::pair{&keep, 1.0f}, {&drop, 0.0f}}) {
        if (strokes->empty()) continue;
        const Plane mask = strokeMask(*strokes, matte.width, matte.height);
        for (std::size_t i = 0; i < matte.v.size(); ++i) {
            if (mask.v[i] > 0.5f) matte.v[i] = value;
        }
    }
}

Plane faceOval(const PictureRect& face, int width, int height) {
    Plane out(width, height);
    const float cx = static_cast<float>(face.x) + 0.5f * static_cast<float>(face.width);
    const float cy = static_cast<float>(face.y) + 0.42f * static_cast<float>(face.height);
    const float rx = 0.66f * static_cast<float>(face.width);
    const float ry = 0.86f * static_cast<float>(face.height);
    const float soft = 1.5f / std::max(1.0f, std::min(rx, ry));
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const float d = std::hypot((static_cast<float>(x) - cx) / rx, (static_cast<float>(y) - cy) / ry);
            out.at(x, y) = 1.0f - smoothstep(1.0f - soft, 1.0f + soft, d);
        }
    }
    return out;
}

PictureRect faceFrame(const PictureRect& face, int width, int height) {
    const auto fw = static_cast<float>(face.width);
    const auto fh = static_cast<float>(face.height);
    const int x0 = std::max(0, static_cast<int>(static_cast<float>(face.x) - 0.20f * fw));
    const int y0 = std::max(0, static_cast<int>(static_cast<float>(face.y) - 0.48f * fh));
    const int x1 = std::min(width, static_cast<int>(std::ceil(static_cast<float>(face.x) + 1.20f * fw)));
    const int y1 = std::min(height, static_cast<int>(std::ceil(static_cast<float>(face.y) + 1.32f * fh)));
    return PictureRect{x0, y0, x1 - x0, y1 - y0};
}

core::Result<Picture> replaceBackground(const Picture& picture, const Plane& matte, const core::ImageBackground& settings, const Picture* backdrop) {
    const int w = static_cast<int>(picture.width);
    const int h = static_cast<int>(picture.height);
    if (matte.width != w || matte.height != h) {
        return core::Err(core::ErrorCode::InvalidArgument, "The cutout does not have the size of the picture");
    }
    using Mode = core::ImageBackgroundMode;
    if (settings.mode == Mode::Keep) return picture;
    if (settings.mode == Mode::Picture && (backdrop == nullptr || backdrop->empty())) {
        return core::Err(core::ErrorCode::InvalidArgument, "Choose a picture for the background");
    }

    Plane alpha = matte;
    if (settings.feather > 0.0f) {
        // A soft edge that does not grow outwards
        Plane soft = matte;
        gaussianBlur(soft, settings.feather * 0.006f * static_cast<float>(std::max(w, h)));
        for (std::size_t i = 0; i < alpha.v.size(); ++i) alpha.v[i] = std::min(alpha.v[i], smoothstep(0.25f, 0.95f, soft.v[i]) * 0.999f + 0.001f * alpha.v[i]);
    }

    // The colours at the edge are mixed with the old background. They are replaced by colours from
    // further inside, which also fill what becomes invisible, so no rim shows when it is scaled.
    const float shrink = std::min(1.0f, 700.0f / static_cast<float>(std::max(w, h)));
    const int sw = std::max(4, static_cast<int>(std::lround(static_cast<float>(w) * shrink)));
    const int sh = std::max(4, static_cast<int>(std::lround(static_cast<float>(h) * shrink)));
    const std::array<Plane, 3> rgb = channels(picture, sw, sh);
    const Plane small = resizePlane(alpha, sw, sh);
    // `share` picks the pixels whose colour is spread over the rest
    const auto spread = [&](auto&& share, float sigma) {
        std::array<Plane, 3> out;
        Plane near(sw, sh);
        Plane far(sw, sh);
        for (std::size_t i = 0; i < near.v.size(); ++i) near.v[i] = far.v[i] = share(small.v[i]);
        gaussianBlur(near, sigma);
        gaussianBlur(far, 0.12f * static_cast<float>(std::max(sw, sh)));
        for (std::size_t c = 0; c < 3; ++c) {
            Plane a(sw, sh);
            for (std::size_t i = 0; i < a.v.size(); ++i) a.v[i] = rgb[c].v[i] * share(small.v[i]);
            Plane b = a;
            gaussianBlur(a, sigma);
            gaussianBlur(b, 0.12f * static_cast<float>(std::max(sw, sh)));
            for (std::size_t i = 0; i < a.v.size(); ++i) {
                const float fallback = far.v[i] > 1e-5f ? b.v[i] / far.v[i] : 0.5f;
                const float t = std::min(1.0f, near.v[i] * 40.0f);
                a.v[i] = near.v[i] > 1e-5f ? t * a.v[i] / near.v[i] + (1.0f - t) * fallback : fallback;
            }
            out[c] = std::move(a);
        }
        return out;
    };
    const std::array<Plane, 3> front = spread([](float a) { return a * a * a * a; }, std::max(1.5f, 0.006f * static_cast<float>(std::max(sw, sh))));
    std::array<Plane, 3> behind;
    if (settings.mode == Mode::Blur) {
        behind = spread([](float a) { return (1.0f - a) * (1.0f - a); }, (0.004f + 0.05f * settings.blur) * static_cast<float>(std::max(sw, sh)));
    }
    Picture cover;
    if (settings.mode == Mode::Picture) {
        const double scale = std::max(static_cast<double>(w) / backdrop->width, static_cast<double>(h) / backdrop->height);
        const int cw = std::clamp(static_cast<int>(std::lround(w / scale)), 1, static_cast<int>(backdrop->width));
        const int ch = std::clamp(static_cast<int>(std::lround(h / scale)), 1, static_cast<int>(backdrop->height));
        cover = resizePicture(cropPicture(*backdrop, PictureRect{(static_cast<int>(backdrop->width) - cw) / 2, (static_cast<int>(backdrop->height) - ch) / 2, cw, ch}),
                              picture.width, picture.height);
    }

    Picture out(picture.width, picture.height);
    parallelFor(h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const float sy = (static_cast<float>(y) + 0.5f) * static_cast<float>(sh) / static_cast<float>(h) - 0.5f;
            const std::uint8_t* s = picture.row(static_cast<std::uint32_t>(y));
            std::uint8_t* d = out.row(static_cast<std::uint32_t>(y));
            const float down = h > 1 ? static_cast<float>(y) / static_cast<float>(h - 1) : 0.0f;
            const auto mix = [down](float top, float bottom) { return top + (bottom - top) * down; };
            const core::ColorRGBA& c1 = settings.color;
            const core::ColorRGBA& c2 = settings.mode == Mode::Gradient ? settings.color2 : settings.color;
            const Color flat{mix(c1.r, c2.r) * 255.0f, mix(c1.g, c2.g) * 255.0f, mix(c1.b, c2.b) * 255.0f};
            for (int x = 0; x < w; ++x, s += 4, d += 4) {
                const float sx = (static_cast<float>(x) + 0.5f) * static_cast<float>(sw) / static_cast<float>(w) - 0.5f;
                const float a = alpha.at(x, y) * static_cast<float>(s[3]) / 255.0f;
                for (std::size_t c = 0; c < 3; ++c) {
                    float ink = s[c];
                    if (a < 0.995f) ink += (front[c].sample(sx, sy) * 255.0f - ink) * smoothstep(0.0f, 0.6f, 1.0f - a);
                    float under = flat[c];
                    if (settings.mode == Mode::Transparent) {
                        under = ink;
                    } else if (settings.mode == Mode::Blur) {
                        under = behind[c].sample(sx, sy) * 255.0f;
                    } else if (settings.mode == Mode::Picture) {
                        const std::uint8_t* p = cover.row(static_cast<std::uint32_t>(y)) + static_cast<std::size_t>(x) * 4U;
                        under = p[c];
                    }
                    d[c] = static_cast<std::uint8_t>(std::clamp(under + (ink - under) * a, 0.0f, 255.0f) + 0.5f);
                }
                d[3] = settings.mode == Mode::Transparent ? static_cast<std::uint8_t>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f) : std::uint8_t{255};
            }
        }
    });
    return out;
}

} // namespace cutpro::ai
