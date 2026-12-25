#include <cutpro/ai/removal/video_object_remover.h>

#include <cutpro/ai/analysis/smart_video_analyzer.h>
#include <cutpro/ai/imaging/image_pipeline.h>
#include <cutpro/ai/imaging/inpaint.h>
#include <cutpro/ai/tracking/motion_tracker.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/media/decode/video_decoder.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <set>
#include <thread>
#include <utility>
#include <vector>

namespace cutpro::ai {

namespace {

// 2D similarity / affine transform `x' = a*x - b*y + tx`, `y' = b*x + a*y + ty` in pixel space.
struct Sim2D {
    float a = 1.0f;  // `scale * cos(theta)`
    float b = 0.0f;  // `scale * sin(theta)`
    float tx = 0.0f;
    float ty = 0.0f;

    [[nodiscard]] core::Vec2 apply(float x, float y) const noexcept {
        return core::Vec2{a * x - b * y + tx, b * x + a * y + ty};
    }

    // `after(this(p))`
    [[nodiscard]] Sim2D then(const Sim2D& after) const noexcept {
        return Sim2D{
            after.a * a - after.b * b,
            after.a * b + after.b * a,
            after.a * tx - after.b * ty + after.tx,
            after.b * tx + after.a * ty + after.ty,
        };
    }

    [[nodiscard]] Sim2D inverse() const noexcept {
        const float det = std::max(1e-8f, a * a + b * b);
        const float invA = a / det;
        const float invB = -b / det;
        return Sim2D{
            invA,
            invB,
            -(invA * tx - invB * ty),
            -(invB * tx + invA * ty),
        };
    }

    [[nodiscard]] Sim2D scaledGrid(float sx, float sy) const noexcept {
        // When sx == sy (uniform aspect scaling), exact similarity scaling:
        const float sAvg = 0.5f * (sx + sy);
        return Sim2D{a, b * (sy / std::max(1e-6f, sx)), tx * sAvg, ty * sy};
    }
};

struct SmallYuvFrame {
    core::RationalTime pts{0, core::Rational{30, 1}};
    core::RationalTime duration{1, core::Rational{30, 1}};
    Plane y;
    Plane u;
    Plane v;
    bool cut = false;
};

[[nodiscard]] Plane downsamplePlaneFromFrame(const media::VideoFrame& vf,
                                             bool isUv,
                                             int uvChannel,
                                             int dstW,
                                             int dstH) {
    Plane out(dstW, dstH, isUv ? 0.5f : 0.0f);
    const int srcW = static_cast<int>(isUv ? vf.width / 2U : vf.width);
    const int srcH = static_cast<int>(isUv ? vf.height / 2U : vf.height);
    if (srcW <= 0 || srcH <= 0) return out;

    const std::uint8_t* base = isUv ? vf.planeUV.data() : vf.planeY.data();
    const std::uint32_t stride = isUv ? vf.strideUV : vf.strideY;
    const int chans = isUv ? 2 : 1;
    const bool tenBit = (vf.format == media::VideoPixelFormat::P010LE);
    constexpr int kTaps = 3;
    const float norm = 1.0f / static_cast<float>(kTaps * kTaps * (tenBit ? 65535.0f : 255.0f));

    for (int dy = 0; dy < dstH; ++dy) {
        for (int dx = 0; dx < dstW; ++dx) {
            float sum = 0.0f;
            for (int ty = 0; ty < kTaps; ++ty) {
                const int sy = std::min(srcH - 1, (dy * kTaps + ty) * srcH / (dstH * kTaps));
                const std::uint8_t* row = base + static_cast<std::size_t>(sy) * stride;
                const auto* row16 = reinterpret_cast<const std::uint16_t*>(row);
                for (int tx = 0; tx < kTaps; ++tx) {
                    const int sx = std::min(srcW - 1, (dx * kTaps + tx) * srcW / (dstW * kTaps));
                    const std::size_t idx = static_cast<std::size_t>(sx * chans + uvChannel);
                    sum += tenBit ? static_cast<float>(row16[idx]) : static_cast<float>(row[idx]);
                }
            }
            out.at(dx, dy) = sum * norm;
        }
    }
    return out;
}

[[nodiscard]] Plane extractFullOrScaledPlane(const media::VideoFrame& vf,
                                             bool isUv,
                                             int uvChannel,
                                             int targetW,
                                             int targetH) {
    const int fullW = static_cast<int>(isUv ? vf.width / 2U : vf.width);
    const int fullH = static_cast<int>(isUv ? vf.height / 2U : vf.height);
    if (fullW == targetW && fullH == targetH) {
        Plane out(targetW, targetH);
        const std::uint8_t* base = isUv ? vf.planeUV.data() : vf.planeY.data();
        const std::uint32_t stride = isUv ? vf.strideUV : vf.strideY;
        const int chans = isUv ? 2 : 1;
        const bool tenBit = (vf.format == media::VideoPixelFormat::P010LE);
        const float inv = tenBit ? (1.0f / 65535.0f) : (1.0f / 255.0f);
        for (int y = 0; y < targetH; ++y) {
            const std::uint8_t* row = base + static_cast<std::size_t>(y) * stride;
            const auto* row16 = reinterpret_cast<const std::uint16_t*>(row);
            for (int x = 0; x < targetW; ++x) {
                const std::size_t idx = static_cast<std::size_t>(x * chans + uvChannel);
                out.at(x, y) = (tenBit ? static_cast<float>(row16[idx])
                                       : static_cast<float>(row[idx])) * inv;
            }
        }
        return out;
    }
    return downsamplePlaneFromFrame(vf, isUv, uvChannel, targetW, targetH);
}

// Rasterizes an `EvaluatedObjectMark` (`box` + `strokes`) onto a `width x height` `[0, 1]` mask.
[[nodiscard]] Plane rasterizeEvaluatedMark(const core::EvaluatedObjectMark& mark,
                                           int width,
                                           int height) {
    if (!mark.valid || width <= 0 || height <= 0) {
        return Plane(std::max(1, width), std::max(1, height), 0.0f);
    }
    Plane mask = mark.strokes.empty() ? Plane(width, height, 0.0f)
                                      : strokeMask(mark.strokes, width, height);
    if (mark.box.has_value() && mark.box->width > 0.0f && mark.box->height > 0.0f) {
        const int x0 = std::max(0, static_cast<int>(std::floor(mark.box->x * width)));
        const int y0 = std::max(0, static_cast<int>(std::floor(mark.box->y * height)));
        const int x1 = std::min(width, static_cast<int>(std::ceil((mark.box->x + mark.box->width) * width)));
        const int y1 = std::min(height, static_cast<int>(std::ceil((mark.box->y + mark.box->height) * height)));
        if (x1 > x0 && y1 > y0) {
            addRectToMask(mask, PictureRect{x0, y0, x1 - x0, y1 - y0});
        }
    }
    return mask;
}

// Separable square binary/max dilation by `radius` pixels (`O(W * H)` independent of `radius`!).
[[nodiscard]] Plane dilateMask(const Plane& src, int radius) {
    if (radius <= 0 || src.width <= 0 || src.height <= 0) {
        return src;
    }
    Plane horiz(src.width, src.height, 0.0f);
    for (int y = 0; y < src.height; ++y) {
        int run = 0;
        for (int x = 0; x < std::min(src.width, radius); ++x) {
            if (src.at(x, y) > 0.5f) ++run;
        }
        for (int x = 0; x < src.width; ++x) {
            if (x + radius < src.width && src.at(x + radius, y) > 0.5f) ++run;
            if (x - radius - 1 >= 0 && src.at(x - radius - 1, y) > 0.5f) --run;
            horiz.at(x, y) = (run > 0) ? 1.0f : 0.0f;
        }
    }
    Plane out(src.width, src.height, 0.0f);
    for (int x = 0; x < src.width; ++x) {
        int run = 0;
        for (int y = 0; y < std::min(src.height, radius); ++y) {
            if (horiz.at(x, y) > 0.5f) ++run;
        }
        for (int y = 0; y < src.height; ++y) {
            if (y + radius < src.height && horiz.at(x, y + radius) > 0.5f) ++run;
            if (y - radius - 1 >= 0 && horiz.at(x, y - radius - 1) > 0.5f) --run;
            out.at(x, y) = (run > 0) ? 1.0f : 0.0f;
        }
    }
    return out;
}

[[nodiscard]] float medianInPlace(std::vector<float>& vals) {
    if (vals.empty()) return 0.0f;
    const auto mid = vals.begin() + static_cast<std::ptrdiff_t>(vals.size() / 2U);
    std::nth_element(vals.begin(), mid, vals.end());
    return *mid;
}

// ---- Background Camera Motion Estimator (Strictly Excludes Masked Object!) --------------------

[[nodiscard]] Sim2D estimateCameraStep(const SmallYuvFrame& prev,
                                       const Plane& prevExcl,
                                       const SmallYuvFrame& curr,
                                       const Plane& currExcl) {
    const int w = prev.y.width;
    const int h = prev.y.height;
    if (w < 32 || h < 32) return Sim2D{};

    const Plane prevHalf = resizePlane(prev.y, w / 2, h / 2);
    const Plane currHalf = resizePlane(curr.y, w / 2, h / 2);

    struct Match {
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
        float score = 0.0f;
    };

    auto patchSad7x7 = [](const Plane& a, int ax, int ay, const Plane& b, int bx, int by) noexcept {
        float sad = 0.0f;
        for (int dy = -3; dy <= 3; ++dy) {
            for (int dx = -3; dx <= 3; ++dx) {
                sad += std::abs(a.clamped(ax + dx, ay + dy) - b.clamped(bx + dx, by + dy));
            }
        }
        return sad / 49.0f;
    };

    std::vector<Match> matches;
    matches.reserve(64);

    constexpr int kCols = 9;
    constexpr int kRows = 7;
    for (int gy = 0; gy < kRows; ++gy) {
        const int y0 = 10 + (h - 20) * gy / (kRows - 1);
        for (int gx = 0; gx < kCols; ++gx) {
            const int x0 = 10 + (w - 20) * gx / (kCols - 1);
            if (prevExcl.at(x0, y0) > 0.5f) continue;

            // Require local gradient contrast so flat sky doesn't produce random matches
            float grad = 0.0f;
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    grad += std::abs(prev.y.clamped(x0 + dx + 1, y0 + dy) -
                                     prev.y.clamped(x0 + dx - 1, y0 + dy)) +
                            std::abs(prev.y.clamped(x0 + dx, y0 + dy + 1) -
                                     prev.y.clamped(x0 + dx, y0 + dy - 1));
                }
            }
            if (grad < 0.18f) continue;

            // Coarse search on half-scale (`±14` half-px = `±28` small-px = ~18% of frame!)
            const int hx0 = x0 / 2;
            const int hy0 = y0 / 2;
            int bestHx = hx0;
            int bestHy = hy0;
            float bestHalfSad = 1e9f;
            for (int dy = -14; dy <= 14; ++dy) {
                const int cy = hy0 + dy;
                if (cy < 4 || cy >= currHalf.height - 4) continue;
                for (int dx = -14; dx <= 14; ++dx) {
                    const int cx = hx0 + dx;
                    if (cx < 4 || cx >= currHalf.width - 4) continue;
                    if (currExcl.clamped(cx * 2, cy * 2) > 0.5f) continue;
                    float sad = 0.0f;
                    for (int py = -2; py <= 2; ++py) {
                        for (int px = -2; px <= 2; ++px) {
                            sad += std::abs(prevHalf.at(hx0 + px, hy0 + py) -
                                            currHalf.at(cx + px, cy + py));
                        }
                    }
                    sad *= (1.0f + 0.002f * static_cast<float>(std::abs(dx) + std::abs(dy)));
                    if (sad < bestHalfSad) {
                        bestHalfSad = sad;
                        bestHx = cx;
                        bestHy = cy;
                    }
                }
            }

            // Fine search on full `small` resolution (`±3 px`) + parabolic sub-pixel peak
            int bestX = bestHx * 2;
            int bestY = bestHy * 2;
            float bestSad = 1e9f;
            for (int dy = -3; dy <= 3; ++dy) {
                const int cy = bestHy * 2 + dy;
                if (cy < 5 || cy >= h - 5) continue;
                for (int dx = -3; dx <= 3; ++dx) {
                    const int cx = bestHx * 2 + dx;
                    if (cx < 5 || cx >= w - 5) continue;
                    if (currExcl.at(cx, cy) > 0.5f) continue;
                    const float s = patchSad7x7(prev.y, x0, y0, curr.y, cx, cy);
                    if (s < bestSad) {
                        bestSad = s;
                        bestX = cx;
                        bestY = cy;
                    }
                }
            }
            if (bestSad > 0.08f) continue;

            float subX = static_cast<float>(bestX);
            float subY = static_cast<float>(bestY);
            const float sL = patchSad7x7(prev.y, x0, y0, curr.y, bestX - 1, bestY);
            const float sR = patchSad7x7(prev.y, x0, y0, curr.y, bestX + 1, bestY);
            const float denX = 2.0f * (sL - 2.0f * bestSad + sR);
            if (denX > 1e-5f) subX += std::clamp((sL - sR) / denX, -0.5f, 0.5f);

            const float sU = patchSad7x7(prev.y, x0, y0, curr.y, bestX, bestY - 1);
            const float sD = patchSad7x7(prev.y, x0, y0, curr.y, bestX, bestY + 1);
            const float denY = 2.0f * (sU - 2.0f * bestSad + sD);
            if (denY > 1e-5f) subY += std::clamp((sU - sD) / denY, -0.5f, 0.5f);

            matches.push_back(Match{
                static_cast<float>(x0),
                static_cast<float>(y0),
                subX,
                subY,
                1.0f / (0.005f + bestSad),
            });
        }
    }

    if (matches.empty()) {
        return Sim2D{};
    }

    // Robust median translation seed (rejects any stray moving background elements)
    std::vector<float> dxs;
    std::vector<float> dys;
    dxs.reserve(matches.size());
    dys.reserve(matches.size());
    for (const Match& m : matches) {
        dxs.push_back(m.x1 - m.x0);
        dys.push_back(m.y1 - m.y0);
    }
    const float medDx = medianInPlace(dxs);
    const float medDy = medianInPlace(dys);

    std::vector<const Match*> inliers;
    for (const Match& m : matches) {
        if (std::hypot((m.x1 - m.x0) - medDx, (m.y1 - m.y0) - medDy) <= 3.5f) {
            inliers.push_back(&m);
        }
    }
    if (inliers.empty()) {
        return Sim2D{1.0f, 0.0f, medDx, medDy};
    }

    // Weighted translation & optional 4-DOF Procrustes similarity check
    double sw = 0.0;
    double mx0 = 0.0, my0 = 0.0, mx1 = 0.0, my1 = 0.0;
    for (const Match* m : inliers) {
        sw += m->score;
        mx0 += m->score * m->x0;
        my0 += m->score * m->y0;
        mx1 += m->score * m->x1;
        my1 += m->score * m->y1;
    }
    mx0 /= sw;
    my0 /= sw;
    mx1 /= sw;
    my1 /= sw;

    Sim2D transFit{1.0f, 0.0f, static_cast<float>(mx1 - mx0), static_cast<float>(my1 - my0)};

    if (inliers.size() >= 6U) {
        double numA = 0.0;
        double numB = 0.0;
        double den = 0.0;
        for (const Match* m : inliers) {
            const double ux = m->x0 - mx0;
            const double uy = m->y0 - my0;
            const double vx = m->x1 - mx1;
            const double vy = m->y1 - my1;
            numA += m->score * (ux * vx + uy * vy);
            numB += m->score * (ux * vy - uy * vx);
            den += m->score * (ux * ux + uy * uy);
        }
        if (den > 200.0) {
            const auto a = static_cast<float>(numA / den);
            const auto b = static_cast<float>(numB / den);
            const float scale = std::hypot(a, b);
            const float rotDeg = std::abs(std::atan2(b, a)) * (180.0f / std::numbers::pi_v<float>);
            if (scale >= 0.85f && scale <= 1.18f && rotDeg <= 8.0f) {
                Sim2D simFit{
                    a,
                    b,
                    static_cast<float>(mx1 - (a * mx0 - b * my0)),
                    static_cast<float>(my1 - (b * mx0 + a * my0)),
                };
                // Only adopt non-unit scale/rot if it meaningfully lowers residual vs pure translation
                double errTrans = 0.0;
                double errSim = 0.0;
                for (const Match* m : inliers) {
                    const core::Vec2 pt = transFit.apply(m->x0, m->y0);
                    const core::Vec2 ps = simFit.apply(m->x0, m->y0);
                    errTrans += std::hypot(pt.x - m->x1, pt.y - m->y1);
                    errSim += std::hypot(ps.x - m->x1, ps.y - m->y1);
                }
                if (errSim < errTrans * 0.82) {
                    transFit = simFit;
                }
            }
        }
    }

    // Direct 3-iteration Lucas-Kanade sub-pixel translation polish on unmasked background
    for (int iter = 0; iter < 3; ++iter) {
        double a00 = 0.0, a01 = 0.0, a11 = 0.0, b0 = 0.0, b1 = 0.0;
        for (int y = 4; y < h - 4; y += 2) {
            for (int x = 4; x < w - 4; x += 2) {
                if (prevExcl.at(x, y) > 0.5f) continue;
                const core::Vec2 wp = transFit.apply(static_cast<float>(x), static_cast<float>(y));
                if (wp.x < 2.0f || wp.y < 2.0f || wp.x >= w - 3.0f || wp.y >= h - 3.0f) continue;
                if (currExcl.clamped(static_cast<int>(wp.x), static_cast<int>(wp.y)) > 0.5f) continue;

                const float err = prev.y.at(x, y) - curr.y.sample(wp.x, wp.y);
                if (std::abs(err) > 0.12f) continue; // Huber outlier gate
                const float gx = 0.5f * (curr.y.sample(wp.x + 1.0f, wp.y) -
                                         curr.y.sample(wp.x - 1.0f, wp.y));
                const float gy = 0.5f * (curr.y.sample(wp.x, wp.y + 1.0f) -
                                         curr.y.sample(wp.x, wp.y - 1.0f));
                a00 += static_cast<double>(gx) * gx;
                a01 += static_cast<double>(gx) * gy;
                a11 += static_cast<double>(gy) * gy;
                b0 += static_cast<double>(gx) * err;
                b1 += static_cast<double>(gy) * err;
            }
        }
        const double det = a00 * a11 - a01 * a01;
        if (det < 1e-6) break;
        const auto dx = static_cast<float>((a11 * b0 - a01 * b1) / det);
        const auto dy = static_cast<float>((a00 * b1 - a01 * b0) / det);
        transFit.tx += std::clamp(dx, -1.0f, 1.0f);
        transFit.ty += std::clamp(dy, -1.0f, 1.0f);
        if (std::hypot(dx, dy) < 1e-3f) break;
    }

    return transFit;
}

// ---- Color Space YUV <-> RGB Helpers (Only Used for Never-Visible PatchMatch / LaMa Hole) -----

struct YuvColorParams {
    float blackY = 16.0f / 255.0f;
    float scaleY = 255.0f / 219.0f;
    float scaleUV = 255.0f / 224.0f;
    float kr = 0.2126f;
    float kb = 0.0722f;
};

[[nodiscard]] YuvColorParams makeYuvColorParams(const core::ColorSpace& cs) noexcept {
    YuvColorParams p;
    if (cs.range == core::ColorRange::Full) {
        p.blackY = 0.0f;
        p.scaleY = 1.0f;
        p.scaleUV = 1.0f;
    }
    if (cs.matrix == core::MatrixCoefficients::BT601) {
        p.kr = 0.299f;
        p.kb = 0.114f;
    } else if (cs.matrix == core::MatrixCoefficients::BT2020NCL) {
        p.kr = 0.2627f;
        p.kb = 0.0593f;
    }
    return p;
}

[[nodiscard]] std::array<float, 3> yuvToRgb01(float y, float u, float v, const YuvColorParams& p) noexcept {
    const float yn = (y - p.blackY) * p.scaleY;
    const float cb = (u - (128.0f / 255.0f)) * p.scaleUV;
    const float cr = (v - (128.0f / 255.0f)) * p.scaleUV;
    const float kg = 1.0f - p.kr - p.kb;
    const float r = yn + 2.0f * (1.0f - p.kr) * cr;
    const float b = yn + 2.0f * (1.0f - p.kb) * cb;
    const float g = yn - (2.0f * p.kr * (1.0f - p.kr) / kg) * cr -
                    (2.0f * p.kb * (1.0f - p.kb) / kg) * cb;
    return {std::clamp(r, 0.0f, 1.0f), std::clamp(g, 0.0f, 1.0f), std::clamp(b, 0.0f, 1.0f)};
}

[[nodiscard]] std::array<float, 3> rgb01ToYuv(float r, float g, float b, const YuvColorParams& p) noexcept {
    const float kg = 1.0f - p.kr - p.kb;
    const float yn = p.kr * r + kg * g + p.kb * b;
    const float cb = 0.5f * (b - yn) / (1.0f - p.kb);
    const float cr = 0.5f * (r - yn) / (1.0f - p.kr);
    const float y = p.blackY + yn / p.scaleY;
    const float u = (128.0f / 255.0f) + cb / p.scaleUV;
    const float v = (128.0f / 255.0f) + cr / p.scaleUV;
    return {std::clamp(y, 0.0f, 1.0f), std::clamp(u, 0.0f, 1.0f), std::clamp(v, 0.0f, 1.0f)};
}

// Radiometric adjustment `Y' = blackY + (Y - blackY) * gainY + biasY`, `U' = U + biasU`, `V' = V + biasV`
struct RadiometricMatch {
    float gainY = 1.0f;
    float biasY = 0.0f;
    float biasU = 0.0f;
    float biasV = 0.0f;

    void apply(float blackY, float& ioY, float& ioU, float& ioV) const noexcept {
        ioY = std::clamp(blackY + (ioY - blackY) * gainY + biasY, 0.0f, 1.0f);
        ioU = std::clamp(ioU + biasU, 0.0f, 1.0f);
        ioV = std::clamp(ioV + biasV, 0.0f, 1.0f);
    }
};

// ---- Multi-Cue (YUV Appearance + Motion Residual + Planar Similarity) Object Tracker ----------

struct AppearanceSample {
    float dx = 0.0f; // Offset in `smallW x smallH` pixels from mark center
    float dy = 0.0f;
    float y = 0.0f;
    float u = 0.5f;
    float v = 0.5f;
    float weight = 1.0f;
};

[[nodiscard]] std::vector<AppearanceSample> buildObjectAppearanceTemplate(
    const SmallYuvFrame& refFrame,
    const Plane& refMask,
    core::Vec2 centerPx,
    float boxW,
    float boxH) {
    std::vector<AppearanceSample> samples;
    const int gridN = 17;
    const float halfW = std::max(2.5f, 0.5f * boxW);
    const float halfH = std::max(2.5f, 0.5f * boxH);

    for (int gy = 0; gy < gridN; ++gy) {
        const float dy = -halfH + (2.0f * halfH) * static_cast<float>(gy) / (gridN - 1);
        for (int gx = 0; gx < gridN; ++gx) {
            const float dx = -halfW + (2.0f * halfW) * static_cast<float>(gx) / (gridN - 1);
            const float sx = centerPx.x + dx;
            const float sy = centerPx.y + dy;
            const int ix = std::clamp(static_cast<int>(std::lround(sx)), 0, refFrame.y.width - 1);
            const int iy = std::clamp(static_cast<int>(std::lround(sy)), 0, refFrame.y.height - 1);
            if (refMask.at(ix, iy) < 0.5f) continue;

            AppearanceSample s;
            s.dx = dx;
            s.dy = dy;
            s.y = refFrame.y.sample(sx, sy);
            s.u = refFrame.u.sample(sx, sy);
            s.v = refFrame.v.sample(sx, sy);
            samples.push_back(s);
        }
    }
    return samples;
}

[[nodiscard]] float scoreAppearanceAt(const SmallYuvFrame& frame,
                                      const Plane* motionDiffBonus,
                                      const std::vector<AppearanceSample>& tpl,
                                      float cx,
                                      float cy,
                                      float scale,
                                      float rotDeg) noexcept {
    if (tpl.empty()) return 1e9f;
    if (cx < -4.0f || cy < -4.0f ||
        cx > static_cast<float>(frame.y.width) + 4.0f ||
        cy > static_cast<float>(frame.y.height) + 4.0f) {
        return 1e9f;
    }

    const float rad = rotDeg * (std::numbers::pi_v<float> / 180.0f);
    const float cosR = std::cos(rad) * scale;
    const float sinR = std::sin(rad) * scale;

    float errSum = 0.0f;
    float motionSum = 0.0f;
    int validPts = 0;

    for (const AppearanceSample& s : tpl) {
        const float wx = cx + (cosR * s.dx - sinR * s.dy);
        const float wy = cy + (sinR * s.dx + cosR * s.dy);
        if (wx < 0.0f || wy < 0.0f ||
            wx >= static_cast<float>(frame.y.width - 1) ||
            wy >= static_cast<float>(frame.y.height - 1)) {
            errSum += 0.25f;
            ++validPts;
            continue;
        }
        const float dy = std::abs(frame.y.sample(wx, wy) - s.y);
        const float du = std::abs(frame.u.sample(wx, wy) - s.u);
        const float dv = std::abs(frame.v.sample(wx, wy) - s.v);
        // Huber-capped 3-channel YUV error
        const float pixErr = std::min(0.35f, dy + 1.4f * (du + dv));
        errSum += pixErr;
        if (motionDiffBonus != nullptr) {
            motionSum += motionDiffBonus->sample(wx, wy);
        }
        ++validPts;
    }

    if (validPts == 0) return 1e9f;
    const float meanErr = errSum / static_cast<float>(validPts);
    const float meanMotion = (motionDiffBonus != nullptr)
                                 ? (motionSum / static_cast<float>(validPts))
                                 : 0.0f;
    // Subtract a gentle bonus for covering pixels that moved differently from the background!
    return meanErr - 0.18f * std::min(0.15f, meanMotion);
}

[[nodiscard]] core::Result<std::vector<std::shared_ptr<const media::VideoFrame>>> decodeForwardBatch(
    media::VideoDecoder& decoder,
    const core::RationalTime& cursor,
    const core::RationalTime& hardEnd,
    std::stop_token stopToken) {
    const core::Rational microRate{1000000, 1};
    double windowSec = 0.25;
    constexpr std::size_t kMaxBatch = 64;
    for (int attempt = 0; attempt < 5; ++attempt) {
        const core::RationalTime winDur{
            std::max<std::int64_t>(1, static_cast<std::int64_t>(std::llround(windowSec * 1000000.0))),
            microRate};
        const core::RationalTime candidateEnd = cursor + winDur;
        const core::RationalTime batchEnd = (candidateEnd < hardEnd) ? candidateEnd : hardEnd;
        auto batch = decoder.decodeRange(cursor, batchEnd, kMaxBatch, stopToken);
        if (!batch) {
            return batch;
        }
        if (batch->size() < kMaxBatch || batchEnd <= cursor + core::RationalTime{10000, microRate}) {
            return batch;
        }
        windowSec *= 0.5;
    }
    return decoder.decodeRange(cursor, hardEnd, kMaxBatch, stopToken);
}

} // namespace

VideoObjectRemover::VideoObjectRemover(EphemeralModelManager& modelManager,
                                       std::shared_ptr<ObjectRemovalCache> cache)
    : modelManager_(modelManager), cache_(std::move(cache)) {}

core::Result<std::vector<core::ObjectTrackSample>> VideoObjectRemover::trackMarks(
    const std::filesystem::path& sourceMediaPath,
    const core::TimeRange& sourceRange,
    const core::ObjectRemovalSettings& settings,
    ProgressCallback onProgress,
    std::stop_token stopToken) {
    if (sourceMediaPath.empty() || !settings.hasMarks()) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Mark an object on a frame before tracking");
    }

    media::VideoDecoderOptions decOpts;
    decOpts.hwMode = media::HwAccelMode::Auto;
    decOpts.allowSoftwareFallback = true;
    auto decRes = media::VideoDecoder::open(sourceMediaPath, decOpts);
    if (!decRes) {
        return core::Err(decRes.error().code, decRes.error().message);
    }
    std::unique_ptr<media::VideoDecoder> decoder = std::move(decRes.value());

    const core::RationalTime startPts = sourceRange.start();
    const core::RationalTime endPts = sourceRange.end();
    const double spanSec = std::max(1e-3, sourceRange.duration().toSecondsDouble());

    std::vector<SmallYuvFrame> smallFrames;
    CutWatcher cutWatcher;
    core::RationalTime cursor = startPts;
    double lastPtsSec = -1.0;

    while (cursor < endPts) {
        while (playbackActive_.load(std::memory_order_acquire) && !stopToken.stop_requested()) {
            if (onProgress) {
                const double p = std::clamp((cursor - startPts).toSecondsDouble() / spanSec * 0.5, 0.0, 0.5);
                onProgress(ObjectRemovalProgress{p, 0, 0, -1.0, true});
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Tracking cancelled");
        }

        auto batch = decodeForwardBatch(*decoder, cursor, endPts, stopToken);
        if (!batch) {
            if (!smallFrames.empty()) break;
            return core::Err(batch.error().code, batch.error().message);
        }
        if (batch->empty()) break;

        bool advanced = false;
        for (const auto& vf : batch.value()) {
            if (!vf || vf->width < 8U || vf->height < 8U || vf->planeY.empty()) continue;
            const double tSec = vf->pts.toSecondsDouble();
            if (tSec <= lastPtsSec + 1e-5) continue;
            lastPtsSec = tSec;
            cursor = vf->pts + vf->duration;
            advanced = true;
            if (vf->pts >= endPts) break;

            const double scale = std::min(1.0, 320.0 / std::max(vf->width, vf->height));
            const int sw = std::max(16, static_cast<int>(std::lround(vf->width * scale)) & ~1);
            const int sh = std::max(16, static_cast<int>(std::lround(vf->height * scale)) & ~1);

            SmallYuvFrame sf;
            sf.pts = vf->pts;
            sf.duration = vf->duration;
            sf.cut = cutWatcher.startsScene(*vf) && !smallFrames.empty();
            sf.y = downsamplePlaneFromFrame(*vf, false, 0, sw, sh);
            sf.u = downsamplePlaneFromFrame(*vf, true, 0, sw, sh);
            sf.v = downsamplePlaneFromFrame(*vf, true, 1, sw, sh);
            smallFrames.push_back(std::move(sf));
        }
        if (!advanced) break;

        if (onProgress) {
            const double p = std::clamp((cursor - startPts).toSecondsDouble() / spanSec * 0.65, 0.0, 0.65);
            onProgress(ObjectRemovalProgress{p, smallFrames.size(), 0, -1.0, false});
        }
    }

    if (smallFrames.empty()) {
        return core::Err(core::ErrorCode::DecodeError, "No readable video frames in clip range");
    }

    const int sw = smallFrames[0].y.width;
    const int sh = smallFrames[0].y.height;

    std::vector<core::ObjectTrackSample> outTrack(smallFrames.size());
    for (std::size_t i = 0; i < smallFrames.size(); ++i) {
        outTrack[i].sourcePts = smallFrames[i].pts;
        outTrack[i].cut = smallFrames[i].cut;
    }

    // Partition into contiguous single-camera scenes `[s0, s1)`
    std::size_t s0 = 0;
    while (s0 < smallFrames.size()) {
        std::size_t s1 = s0 + 1;
        while (s1 < smallFrames.size() && !smallFrames[s1].cut) ++s1;

        // Locate user mark keyframes inside `[s0, s1)` (or nearest overall if 1-shot clip)
        struct AnchorKey {
            std::size_t frameIdx = 0;
            core::ObjectMarkKeyframe mark;
            core::RectF bounds;
            core::Vec2 centerNorm;
        };
        std::vector<AnchorKey> anchors;
        for (const core::ObjectMarkKeyframe& mk : settings.marks) {
            if (mk.empty()) continue;
            const auto bOpt = core::computeObjectMarkBounds(mk);
            if (!bOpt.has_value()) continue;

            std::size_t bestIdx = s0;
            double bestDist = 1e30;
            for (std::size_t i = s0; i < s1; ++i) {
                const double d = std::abs((smallFrames[i].pts - mk.sourcePts).toSecondsDouble());
                if (d < bestDist) {
                    bestDist = d;
                    bestIdx = i;
                }
            }
            // Accept if mark falls inside or near this scene
            const double sceneFirst = smallFrames[s0].pts.toSecondsDouble() - 0.1;
            const double sceneLast =
                (smallFrames[s1 - 1].pts + smallFrames[s1 - 1].duration).toSecondsDouble() + 0.1;
            const double mSec = mk.sourcePts.toSecondsDouble();
            if ((s0 == 0 && s1 == smallFrames.size()) || (mSec >= sceneFirst && mSec <= sceneLast)) {
                anchors.push_back(AnchorKey{
                    bestIdx,
                    mk,
                    *bOpt,
                    core::Vec2{bOpt->x + bOpt->width * 0.5f, bOpt->y + bOpt->height * 0.5f},
                });
            }
        }

        if (!anchors.empty()) {
            // Propagate from an anchor across `[segBegin, segEnd]` in `step` (`+1` or `-1`)
            auto propagateSegment = [&](const AnchorKey& anchor, int targetIdx, int step) {
                core::EvaluatedObjectMark eval0;
                eval0.valid = true;
                eval0.box = anchor.mark.box;
                eval0.strokes = anchor.mark.strokes;
                eval0.bounds = anchor.bounds;
                eval0.center = anchor.centerNorm;

                const Plane refMask = rasterizeEvaluatedMark(eval0, sw, sh);
                float curCx = anchor.centerNorm.x * sw - 0.5f;
                float curCy = anchor.centerNorm.y * sh - 0.5f;
                const float boxW = std::max(4.0f, anchor.bounds.width * sw);
                const float boxH = std::max(4.0f, anchor.bounds.height * sh);
                const auto appTpl = buildObjectAppearanceTemplate(
                    smallFrames[anchor.frameIdx], refMask, {curCx, curCy}, boxW, boxH);

                // Optional PlanarPointMotionTracker for textured scale/rotation tracking
                PlanarPointMotionTracker lumaTracker;
                std::vector<std::uint8_t> lumaU8(static_cast<std::size_t>(sw) * sh);
                auto fillLumaU8 = [&](std::size_t fIdx) {
                    for (int k = 0; k < sw * sh; ++k) {
                        lumaU8[static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(
                            std::clamp(smallFrames[fIdx].y.v[static_cast<std::size_t>(k)] * 255.0f + 0.5f,
                                       0.0f,
                                       255.0f));
                    }
                };
                fillLumaU8(anchor.frameIdx);
                MotionTrackerConfig mtCfg;
                mtCfg.mode = core::TrackerBindingMode::PositionScaleRotation;
                const core::RectF paddedRoi{
                    std::clamp(anchor.bounds.x - 0.08f * anchor.bounds.width, 0.0f, 0.96f),
                    std::clamp(anchor.bounds.y - 0.08f * anchor.bounds.height, 0.0f, 0.96f),
                    std::clamp(anchor.bounds.width * 1.16f, 0.04f, 1.0f),
                    std::clamp(anchor.bounds.height * 1.16f, 0.04f, 1.0f),
                };
                const bool hasLumaTracker =
                    lumaTracker.initializeLuma8(lumaU8.data(), sw, sh, sw, paddedRoi, mtCfg).hasValue();
                const core::Vec2 lumaRefCenter = lumaTracker.referenceCenterPx();

                float velX = 0.0f;
                float velY = 0.0f;
                float curScale = 1.0f;
                float curRot = 0.0f;

                outTrack[anchor.frameIdx].center = anchor.centerNorm;
                outTrack[anchor.frameIdx].scale = 1.0f;
                outTrack[anchor.frameIdx].rotationDegrees = 0.0f;
                outTrack[anchor.frameIdx].confidence = 1.0f;

                for (int idx = static_cast<int>(anchor.frameIdx) + step;
                     (step > 0 ? idx <= targetIdx : idx >= targetIdx);
                     idx += step) {
                    if (stopToken.stop_requested()) return;
                    const auto prevIdx = static_cast<std::size_t>(idx - step);
                    const auto curIdx = static_cast<std::size_t>(idx);

                    // Compute background-compensated motion difference map `|I_cur - W(I_prev)|`
                    Plane prevMaskApprox(sw, sh, 0.0f);
                    addRectToMask(prevMaskApprox,
                                  PictureRect{static_cast<int>(curCx - boxW * 0.7f),
                                              static_cast<int>(curCy - boxH * 0.7f),
                                              static_cast<int>(boxW * 1.4f),
                                              static_cast<int>(boxH * 1.4f)});
                    const Sim2D camStep = estimateCameraStep(
                        smallFrames[prevIdx], prevMaskApprox, smallFrames[curIdx], prevMaskApprox);
                    const Sim2D invCam = camStep.inverse();

                    Plane motionDiff(sw, sh, 0.0f);
                    for (int y = 0; y < sh; ++y) {
                        for (int x = 0; x < sw; ++x) {
                            const core::Vec2 p0 = invCam.apply(static_cast<float>(x), static_cast<float>(y));
                            if (p0.x < 1.0f || p0.y < 1.0f || p0.x >= sw - 2.0f || p0.y >= sh - 2.0f) {
                                continue;
                            }
                            const float d =
                                std::abs(smallFrames[curIdx].y.at(x, y) - smallFrames[prevIdx].y.sample(p0.x, p0.y)) +
                                1.4f * std::abs(smallFrames[curIdx].u.at(x, y) - smallFrames[prevIdx].u.sample(p0.x, p0.y)) +
                                1.4f * std::abs(smallFrames[curIdx].v.at(x, y) - smallFrames[prevIdx].v.sample(p0.x, p0.y));
                            motionDiff.at(x, y) = (d > 0.025f) ? d : 0.0f;
                        }
                    }

                    const float predX = curCx + velX;
                    const float predY = curCy + velY;
                    float bestX = predX;
                    float bestY = predY;
                    float bestScale = curScale;
                    float bestRot = curRot;
                    float bestCost = 1e9f;

                    // Candidate 1: PlanarPointMotionTracker (if textured interior)
                    if (hasLumaTracker) {
                        fillLumaU8(curIdx);
                        if (const auto lr = lumaTracker.trackLuma8(lumaU8.data(), sw, sh, sw);
                            lr.hasValue() && !lr->occluded && lr->confidence >= 0.68f) {
                            const float candX = (anchor.centerNorm.x * sw - 0.5f) + (lr->centerX - lumaRefCenter.x);
                            const float candY = (anchor.centerNorm.y * sh - 0.5f) + (lr->centerY - lumaRefCenter.y);
                            const float c = scoreAppearanceAt(
                                smallFrames[curIdx], &motionDiff, appTpl, candX, candY, lr->scale, lr->rotationDegrees);
                            bestCost = c;
                            bestX = candX;
                            bestY = candY;
                            bestScale = std::clamp(lr->scale, 0.4f, 2.5f);
                            bestRot = std::clamp(lr->rotationDegrees, -45.0f, 45.0f);
                        }
                    }

                    // Candidate 2: Coarse-to-fine 3-channel (Y, U, V) + motion-residual search
                    const int searchRad = std::max(18, static_cast<int>(std::max(sw, sh) / 6));
                    for (int dy = -searchRad; dy <= searchRad; dy += 2) {
                        for (int dx = -searchRad; dx <= searchRad; dx += 2) {
                            const float cx = std::round(predX) + static_cast<float>(dx);
                            const float cy = std::round(predY) + static_cast<float>(dy);
                            const float jumpPenalty =
                                0.0004f * std::hypot(cx - predX, cy - predY);
                            const float c = scoreAppearanceAt(
                                                smallFrames[curIdx], &motionDiff, appTpl, cx, cy, bestScale, bestRot) +
                                            jumpPenalty;
                            if (c < bestCost) {
                                bestCost = c;
                                bestX = cx;
                                bestY = cy;
                            }
                        }
                    }

                    // Fine 1-pixel + 0.25-pixel sub-pixel search around `(bestX, bestY)`
                    for (const float stepPx : {1.0f, 0.25f}) {
                        const float centerX = bestX;
                        const float centerY = bestY;
                        for (int dy = -2; dy <= 2; ++dy) {
                            for (int dx = -2; dx <= 2; ++dx) {
                                const float cx = centerX + static_cast<float>(dx) * stepPx;
                                const float cy = centerY + static_cast<float>(dy) * stepPx;
                                const float jumpPenalty =
                                    0.0004f * std::hypot(cx - predX, cy - predY);
                                const float c =
                                    scoreAppearanceAt(smallFrames[curIdx], &motionDiff, appTpl, cx, cy, bestScale, bestRot) +
                                    jumpPenalty;
                                if (c < bestCost) {
                                    bestCost = c;
                                    bestX = cx;
                                    bestY = cy;
                                }
                            }
                        }
                    }

                    velX = 0.65f * (bestX - curCx) + 0.35f * velX;
                    velY = 0.65f * (bestY - curCy) + 0.35f * velY;
                    curCx = bestX;
                    curCy = bestY;
                    curScale = bestScale;
                    curRot = bestRot;

                    outTrack[curIdx].center = core::Vec2{
                        (curCx + 0.5f) / static_cast<float>(sw),
                        (curCy + 0.5f) / static_cast<float>(sh),
                    };
                    outTrack[curIdx].scale = curScale;
                    outTrack[curIdx].rotationDegrees = curRot;
                    outTrack[curIdx].confidence = std::clamp(1.0f - bestCost * 3.0f, 0.05f, 1.0f);
                }
            };

            // Track backward from first anchor to `s0`, forward from last anchor to `s1 - 1`,
            // and forward across any intermediate spans `[anchors[k], anchors[k + 1])`!
            if (anchors.front().frameIdx > s0) {
                propagateSegment(anchors.front(), static_cast<int>(s0), -1);
            }
            for (std::size_t k = 0; k + 1 < anchors.size(); ++k) {
                if (anchors[k + 1].frameIdx > anchors[k].frameIdx) {
                    propagateSegment(anchors[k], static_cast<int>(anchors[k + 1].frameIdx) - 1, +1);
                }
                outTrack[anchors[k + 1].frameIdx].center = anchors[k + 1].centerNorm;
            }
            if (anchors.back().frameIdx + 1 < s1) {
                propagateSegment(anchors.back(), static_cast<int>(s1 - 1), +1);
            }
        }

        s0 = s1;
    }

    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Tracking cancelled");
    }
    if (onProgress) {
        onProgress(ObjectRemovalProgress{1.0, outTrack.size(), outTrack.size(), 0.0, false});
    }
    return outTrack;
}

core::Result<ObjectRemovalJobResult> VideoObjectRemover::run(
    const ObjectRemovalJobRequest& request,
    ProgressCallback onProgress,
    std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Object removal cancelled");
    }
    if (!cache_) {
        return core::Err(core::ErrorCode::InvalidState, "ObjectRemovalCache is null");
    }
    if (request.sourceMediaPath.empty() || request.sourceRange.duration().value() <= 0 ||
        !request.settings.hasMarks()) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Mark an object on the video before removing it");
    }

    const auto [srcSize, srcTicks] = core::captureMediaFileSignature(request.sourceMediaPath);
    if (srcSize == 0) {
        return core::Err(core::ErrorCode::NotFound, "Source video file not found on disk");
    }

    media::VideoDecoderOptions decOpts;
    decOpts.hwMode = media::HwAccelMode::Auto;
    decOpts.allowSoftwareFallback = true;
    auto probeDecRes = media::VideoDecoder::open(request.sourceMediaPath, decOpts);
    if (!probeDecRes) {
        return core::Err(probeDecRes.error().code, probeDecRes.error().message);
    }
    std::unique_ptr<media::VideoDecoder> decoder = std::move(probeDecRes.value());

    // Decode first frame in range to determine exact working resolution & ColorSpace
    auto firstFrameRes = decoder->decodeFrameAt(request.sourceRange.start());
    if (!firstFrameRes || !firstFrameRes.value()) {
        return core::Err(core::ErrorCode::DecodeError, "Could not decode source frame for object removal");
    }
    const media::VideoFrame& protoFrame = *firstFrameRes.value();
    const std::uint32_t nativeW = protoFrame.width;
    const std::uint32_t nativeH = protoFrame.height;
    const media::VideoPixelFormat outFormat =
        (request.maxWorkingHeight == 0) ? protoFrame.format : media::VideoPixelFormat::NV12;
    const YuvColorParams yuvParams = makeYuvColorParams(protoFrame.colorSpace);

    std::uint32_t workW = nativeW;
    std::uint32_t workH = nativeH;
    if (request.maxWorkingHeight > 0 && nativeH > request.maxWorkingHeight) {
        const double k = static_cast<double>(request.maxWorkingHeight) / static_cast<double>(nativeH);
        workW = std::max<std::uint32_t>(16U, static_cast<std::uint32_t>(std::lround(nativeW * k)) & ~1U);
        workH = std::max<std::uint32_t>(16U, static_cast<std::uint32_t>(std::lround(nativeH * k)) & ~1U);
    } else {
        workW &= ~1U;
        workH &= ~1U;
    }

    // Look slightly earlier & later in the source file (`±1.2s`) so background revealed just outside
    // a trimmed clip's cut points can also donate clean pixels!
    const core::Rational microRate{1000000, 1};
    const double reqStartSec = std::max(0.0, request.sourceRange.start().toSecondsDouble());
    const double reqEndSec = std::max(reqStartSec + 0.02, request.sourceRange.end().toSecondsDouble());
    const core::RationalTime scanStart{
        static_cast<std::int64_t>(std::llround(std::max(0.0, reqStartSec - 1.2) * 1000000.0)),
        microRate};
    const core::RationalTime scanEnd{
        static_cast<std::int64_t>(std::llround((reqEndSec + 1.2) * 1000000.0)),
        microRate};
    const core::TimeRange scanRange{scanStart, scanEnd - scanStart};

    core::ObjectRemovalSettings resolvedSettings = request.settings;
    core::sanitizeObjectRemovalSettings(resolvedSettings);

    // Auto-track marks if `track` was not computed yet (only when >1 frame in clip)
    if (resolvedSettings.track.empty()) {
        auto trRes = trackMarks(
            request.sourceMediaPath,
            scanRange,
            resolvedSettings,
            [&](const ObjectRemovalProgress& p) {
                if (onProgress) {
                    onProgress(ObjectRemovalProgress{p.progress01 * 0.15, 0, 0, -1.0, p.pausedForPlayback});
                }
            },
            stopToken);
        if (!trRes) {
            return core::Err(trRes.error().code, trRes.error().message);
        }
        resolvedSettings.track = std::move(trRes.value());
    }

    const std::string cacheKey = ObjectRemovalCache::computeCacheKey(
        request.sourceMediaPath,
        srcSize,
        srcTicks,
        resolvedSettings,
        request.maxWorkingHeight,
        request.lamaModelPath);
    const std::filesystem::path cporPath = cache_->cacheFilePathForKey(cacheKey);

    // Check existing `.cpor` frames for fast-path or resume-after-cancel!
    const std::vector<core::RationalTime> alreadyCachedPts = cache_->listCachedFramePts(
        cacheKey, workW, workH, srcSize, srcTicks);
    auto isPtsAlreadyCached = [&](const core::RationalTime& pts) noexcept {
        const double s = pts.toSecondsDouble();
        for (const core::RationalTime& cp : alreadyCachedPts) {
            if (std::abs(cp.toSecondsDouble() - s) <= 0.0005) return true;
        }
        return false;
    };

    // Pass 1: Stream low-res (`<= 320px`) frames across `scanRange` to compute camera motion & donor map
    // (Never holds full-res frames in memory!)
    std::vector<SmallYuvFrame> smallFrames;
    {
        CutWatcher cutWatcher;
        core::RationalTime cursor = scanStart;
        double lastSec = -1.0;
        const double scanSpanSec = std::max(1e-3, scanRange.duration().toSecondsDouble());

        while (cursor < scanEnd && smallFrames.size() < 2400U) {
            while (playbackActive_.load(std::memory_order_acquire) && !stopToken.stop_requested()) {
                if (onProgress) {
                    onProgress(ObjectRemovalProgress{0.16, 0, 0, -1.0, true});
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::Cancelled, "Object removal cancelled");
            }

            auto batch = decodeForwardBatch(*decoder, cursor, scanEnd, stopToken);
            if (!batch || batch->empty()) break;

            bool advanced = false;
            for (const auto& vf : batch.value()) {
                if (!vf || vf->width < 8U || vf->height < 8U || vf->planeY.empty()) continue;
                const double tSec = vf->pts.toSecondsDouble();
                if (tSec <= lastSec + 1e-5) continue;
                lastSec = tSec;
                cursor = vf->pts + vf->duration;
                advanced = true;
                if (tSec > reqEndSec + 1.25) break;

                const double sc = std::min(1.0, 320.0 / std::max(vf->width, vf->height));
                const int sw = std::max(16, static_cast<int>(std::lround(vf->width * sc)) & ~1);
                const int sh = std::max(16, static_cast<int>(std::lround(vf->height * sc)) & ~1);

                SmallYuvFrame sf;
                sf.pts = vf->pts;
                sf.duration = vf->duration;
                sf.cut = cutWatcher.startsScene(*vf) && !smallFrames.empty();
                sf.y = downsamplePlaneFromFrame(*vf, false, 0, sw, sh);
                sf.u = downsamplePlaneFromFrame(*vf, true, 0, sw, sh);
                sf.v = downsamplePlaneFromFrame(*vf, true, 1, sw, sh);
                smallFrames.push_back(std::move(sf));
            }
            if (!advanced) break;

            if (onProgress) {
                const double p =
                    0.15 + 0.10 * std::clamp((cursor - scanStart).toSecondsDouble() / scanSpanSec, 0.0, 1.0);
                onProgress(ObjectRemovalProgress{p, 0, 0, -1.0, false});
            }
        }
    }

    if (smallFrames.empty()) {
        return core::Err(core::ErrorCode::DecodeError, "No video frames found for object removal");
    }

    std::vector<std::size_t> targetIndices;
    std::vector<std::size_t> pendingTargetIndices;
    std::size_t resumedCount = 0;

    for (std::size_t i = 0; i < smallFrames.size(); ++i) {
        const double fStart = smallFrames[i].pts.toSecondsDouble();
        const double fEnd = (smallFrames[i].pts + smallFrames[i].duration).toSecondsDouble();
        if (fEnd > reqStartSec + 1e-4 && fStart < reqEndSec - 1e-4) {
            targetIndices.push_back(i);
            if (isPtsAlreadyCached(smallFrames[i].pts)) {
                ++resumedCount;
            } else {
                pendingTargetIndices.push_back(i);
            }
        }
    }
    if (targetIndices.empty()) {
        // Single-frame / tight trim fallback: include nearest frame
        targetIndices.push_back(0);
        if (isPtsAlreadyCached(smallFrames[0].pts)) ++resumedCount;
        else pendingTargetIndices.push_back(0);
    }

    ObjectRemovalJobResult finalResult;
    finalResult.cacheKey = cacheKey;
    finalResult.cporPath = cporPath;
    finalResult.resolvedTrack = resolvedSettings.track;
    finalResult.sourceFileSize = srcSize;
    finalResult.sourceLastWriteTicks = srcTicks;
    finalResult.refWidth = workW;
    finalResult.refHeight = workH;
    finalResult.totalFrames = targetIndices.size();
    finalResult.resumedFromCacheFrames = resumedCount;

    if (pendingTargetIndices.empty()) {
        if (onProgress) {
            onProgress(ObjectRemovalProgress{1.0, targetIndices.size(), targetIndices.size(), 0.0, false});
        }
        return finalResult;
    }

    const int sw = smallFrames[0].y.width;
    const int sh = smallFrames[0].y.height;
    const float scaleSmallToWorkX = static_cast<float>(workW) / static_cast<float>(sw);
    const float scaleSmallToWorkY = static_cast<float>(workH) / static_cast<float>(sh);

    // Precompute low-res exclusion masks & cumulative camera poses `camToShotStart[i]` per scene
    std::vector<Plane> smallExclMasks(smallFrames.size());
    const int smallExclDilate = std::max(4, static_cast<int>(std::lround(std::max(sw, sh) * 0.035)));
    for (std::size_t i = 0; i < smallFrames.size(); ++i) {
        const auto eval = core::evaluateObjectMark(resolvedSettings, smallFrames[i].pts);
        smallExclMasks[i] = dilateMask(rasterizeEvaluatedMark(eval, sw, sh), smallExclDilate);
    }

    // `camPoseWork[i]` maps frame `i` pixel coords `(workW, workH)` -> shot-start pixel coords!
    std::vector<Sim2D> camPoseWork(smallFrames.size());
    std::vector<std::size_t> shotStartOf(smallFrames.size(), 0);
    std::vector<std::size_t> shotEndOf(smallFrames.size(), smallFrames.size());

    {
        std::size_t s0 = 0;
        while (s0 < smallFrames.size()) {
            std::size_t s1 = s0 + 1;
            while (s1 < smallFrames.size() && !smallFrames[s1].cut) ++s1;
            camPoseWork[s0] = Sim2D{};
            shotStartOf[s0] = s0;
            shotEndOf[s0] = s1;
            for (std::size_t i = s0 + 1; i < s1; ++i) {
                shotStartOf[i] = s0;
                shotEndOf[i] = s1;
                const Sim2D stepSmall = estimateCameraStep(
                    smallFrames[i - 1], smallExclMasks[i - 1], smallFrames[i], smallExclMasks[i]);
                // `stepSmall` maps `i - 1 -> i`, so `i -> i - 1` is `stepSmall.inverse()`
                const Sim2D iToPrevWork =
                    stepSmall.inverse().scaledGrid(scaleSmallToWorkX, scaleSmallToWorkY);
                camPoseWork[i] = iToPrevWork.then(camPoseWork[i - 1]);
            }
            s0 = s1;
        }
    }

    // Helper decoding a single frame at `pts` into `(workW, workH)` (throttling during playback)
    struct DecodedWorkPlanes {
        media::VideoPixelFormat format = media::VideoPixelFormat::NV12;
        core::RationalTime pts;
        core::RationalTime duration;
        Plane y;
        Plane u; // Half-res `workW/2 x workH/2`
        Plane v; // Half-res `workW/2 x workH/2`
    };

    const auto runStartClock = std::chrono::steady_clock::now();
    std::size_t completedTargetFrames = resumedCount;
    std::size_t newlyDoneFrames = 0;
    const std::size_t totalPendingAtStart = pendingTargetIndices.size();

    auto emitProgress = [&](bool paused) {
        if (!onProgress) return;
        const double fracPending =
            static_cast<double>(newlyDoneFrames) / static_cast<double>(std::max<std::size_t>(1U, totalPendingAtStart));
        const double overall01 =
            0.25 + 0.75 * (static_cast<double>(completedTargetFrames) /
                           static_cast<double>(std::max<std::size_t>(1U, targetIndices.size())));
        double remSec = -1.0;
        if (newlyDoneFrames > 0 && fracPending > 0.02) {
            const double elapsed =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - runStartClock).count();
            remSec = std::max(0.0, elapsed * (1.0 - fracPending) / fracPending);
        }
        onProgress(ObjectRemovalProgress{
            std::clamp(overall01, 0.0, 1.0),
            completedTargetFrames,
            targetIndices.size(),
            remSec,
            paused,
        });
    };

    auto decodeWorkFramesAtIndices =
        [&](const std::vector<std::size_t>& sortedIndices) -> core::Result<std::vector<DecodedWorkPlanes>> {
        std::vector<DecodedWorkPlanes> out;
        out.reserve(sortedIndices.size());
        if (sortedIndices.empty()) return out;

        // Decode contiguous runs via `decodeRange` so GOP sequential frames decode without re-seeking!
        std::size_t pos = 0;
        while (pos < sortedIndices.size()) {
            while (playbackActive_.load(std::memory_order_acquire) && !stopToken.stop_requested()) {
                emitProgress(true);
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::Cancelled, "Object removal cancelled");
            }

            std::size_t runEnd = pos + 1;
            while (runEnd < sortedIndices.size() &&
                   sortedIndices[runEnd] <= sortedIndices[runEnd - 1] + 4U &&
                   (runEnd - pos) < 12U) {
                ++runEnd;
            }

            const core::RationalTime r0 = smallFrames[sortedIndices[pos]].pts;
            const core::RationalTime r1 =
                smallFrames[sortedIndices[runEnd - 1]].pts +
                smallFrames[sortedIndices[runEnd - 1]].duration +
                core::RationalTime{5, core::Rational{1000, 1}};
            const std::size_t maxCount =
                (sortedIndices[runEnd - 1] - sortedIndices[pos]) + 6U;

            auto batch = decoder->decodeRange(r0, r1, maxCount, stopToken);
            if (!batch) {
                return core::Err(batch.error().code, batch.error().message);
            }

            for (std::size_t k = pos; k < runEnd; ++k) {
                const double wantedSec = smallFrames[sortedIndices[k]].pts.toSecondsDouble();
                const media::VideoFrame* bestVf = nullptr;
                double bestDiff = 1e30;
                for (const auto& vf : batch.value()) {
                    if (!vf || vf->planeY.empty()) continue;
                    const double d = std::abs(vf->pts.toSecondsDouble() - wantedSec);
                    if (d < bestDiff) {
                        bestDiff = d;
                        bestVf = vf.get();
                    }
                }
                std::shared_ptr<const media::VideoFrame> singleFallback;
                if (bestVf == nullptr || bestDiff > 0.04) {
                    auto single = decoder->decodeFrameAt(smallFrames[sortedIndices[k]].pts);
                    if (single && single.value()) {
                        singleFallback = std::move(single.value());
                        bestVf = singleFallback.get();
                    }
                }
                if (bestVf == nullptr) {
                    return core::Err(core::ErrorCode::DecodeError,
                                     "Could not decode frame during object removal");
                }

                DecodedWorkPlanes wp;
                wp.format = outFormat;
                wp.pts = smallFrames[sortedIndices[k]].pts;
                wp.duration = smallFrames[sortedIndices[k]].duration;
                wp.y = extractFullOrScaledPlane(*bestVf, false, 0, static_cast<int>(workW), static_cast<int>(workH));
                wp.u = extractFullOrScaledPlane(
                    *bestVf, true, 0, static_cast<int>(workW / 2U), static_cast<int>(workH / 2U));
                wp.v = extractFullOrScaledPlane(
                    *bestVf, true, 1, static_cast<int>(workW / 2U), static_cast<int>(workH / 2U));
                out.push_back(std::move(wp));
            }
            pos = runEnd;
        }
        return out;
    };

    // Pass 2: Process unfinished target frames in bounded pieces (`pieceSize` <= 16 frames),
    // building a camera-stabilized Clean Plate per sub-shot (`<= 48` frames) from earlier & later donors!
    const std::size_t pieceSize = std::clamp<std::size_t>(request.pieceFrameCount, 4U, 32U);
    const float blendAmt = std::clamp(resolvedSettings.edgeBlend, 0.0f, 1.0f);
    const int expandWorkPx = std::max(
        2, static_cast<int>(std::lround((2.0 + 7.0 * blendAmt) * (static_cast<double>(workH) / 540.0))));
    const float featherSigmaWork = std::max(
        1.2f, static_cast<float>((1.5 + 8.5 * blendAmt) * (static_cast<double>(workH) / 540.0)));
    const int donorExtraExclWorkPx = std::max(
        6, expandWorkPx + static_cast<int>(std::lround(6.0 * (static_cast<double>(workH) / 540.0))));

    std::size_t pendingCursor = 0;
    while (pendingCursor < pendingTargetIndices.size()) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Object removal cancelled");
        }

        // Group up to `48` pending target frames belonging to the SAME camera shot `[shotStart, shotEnd)`
        const std::size_t firstFrameIdx = pendingTargetIndices[pendingCursor];
        const std::size_t shotStart = shotStartOf[firstFrameIdx];
        const std::size_t shotEnd = shotEndOf[firstFrameIdx];

        std::size_t subShotEndCursor = pendingCursor + 1;
        while (subShotEndCursor < pendingTargetIndices.size() &&
               shotStartOf[pendingTargetIndices[subShotEndCursor]] == shotStart &&
               (pendingTargetIndices[subShotEndCursor] - firstFrameIdx) < 48U) {
            ++subShotEndCursor;
        }

        const std::size_t refIdx =
            pendingTargetIndices[(pendingCursor + subShotEndCursor - 1U) / 2U];
        const Sim2D invRefCam = camPoseWork[refIdx].inverse();

        // Map `i <-> refIdx`: `iToRef(i) = camPoseWork[i].then(invRefCam)`
        auto frameToRef = [&](std::size_t idx) noexcept -> Sim2D {
            return camPoseWork[idx].then(invRefCam);
        };

        // Compute Clean Plate bounding rectangle in `refIdx` coordinates
        float plateMinX = static_cast<float>(workW);
        float plateMinY = static_cast<float>(workH);
        float plateMaxX = 0.0f;
        float plateMaxY = 0.0f;
        bool anyValidMarkInSubShot = false;

        for (std::size_t c = pendingCursor; c < subShotEndCursor; ++c) {
            const std::size_t fIdx = pendingTargetIndices[c];
            const auto eval = core::evaluateObjectMark(resolvedSettings, smallFrames[fIdx].pts);
            if (!eval.valid) continue;
            anyValidMarkInSubShot = true;

            const Sim2D toRef = frameToRef(fIdx);
            const float padPx = static_cast<float>(expandWorkPx) + 3.0f * featherSigmaWork + 4.0f;
            const float x0 = eval.bounds.x * workW - padPx;
            const float y0 = eval.bounds.y * workH - padPx;
            const float x1 = (eval.bounds.x + eval.bounds.width) * workW + padPx;
            const float y1 = (eval.bounds.y + eval.bounds.height) * workH + padPx;
            for (const auto [cx, cy] :
                 {std::pair{x0, y0}, std::pair{x1, y0}, std::pair{x1, y1}, std::pair{x0, y1}}) {
                const core::Vec2 rp = toRef.apply(cx, cy);
                plateMinX = std::min(plateMinX, rp.x);
                plateMinY = std::min(plateMinY, rp.y);
                plateMaxX = std::max(plateMaxX, rp.x);
                plateMaxY = std::max(plateMaxY, rp.y);
            }
        }

        struct CleanPlate {
            bool valid = false;
            int rx = 0; // Top-left in `refIdx` work coordinates
            int ry = 0;
            int rw = 0; // Dimensions of `plateY`, `plateU`, `plateV` (after `plateScale`)
            int rh = 0;
            float plateScale = 1.0f; // `1.0` unless an enormous 4K full-screen region is capped at `1600px`
            Plane y;
            Plane u;
            Plane v;
        } cleanPlate;

        if (anyValidMarkInSubShot && plateMaxX > plateMinX && plateMaxY > plateMinY) {
            const float holeSpan = std::max(plateMaxX - plateMinX, plateMaxY - plateMinY);
            const int collar = std::clamp(static_cast<int>(std::lround(holeSpan * 0.65f)), 48, 220);
            const int rx0 = std::max(0, static_cast<int>(std::floor(plateMinX)) - collar);
            const int ry0 = std::max(0, static_cast<int>(std::floor(plateMinY)) - collar);
            const int rx1 = std::min(static_cast<int>(workW), static_cast<int>(std::ceil(plateMaxX)) + collar);
            const int ry1 = std::min(static_cast<int>(workH), static_cast<int>(std::ceil(plateMaxY)) + collar);

            const int spanW = std::max(8, rx1 - rx0);
            const int spanH = std::max(8, ry1 - ry0);
            // Cap clean-plate internal grid to `<= 1600` side so RAM stays strictly `< 25 MB` even if
            // someone marks an entire 4K screen! (For normal `< 1600px` objects on 4K, `plateScale == 1.0`!)
            const float pScale =
                std::min(1.0f, 1600.0f / static_cast<float>(std::max(spanW, spanH)));
            const int pw = std::max(8, static_cast<int>(std::lround(spanW * pScale)));
            const int ph = std::max(8, static_cast<int>(std::lround(spanH * pScale)));

            cleanPlate.valid = true;
            cleanPlate.rx = rx0;
            cleanPlate.ry = ry0;
            cleanPlate.rw = pw;
            cleanPlate.rh = ph;
            cleanPlate.plateScale = pScale;
            cleanPlate.y = Plane(pw, ph, 0.0f);
            cleanPlate.u = Plane(pw, ph, 0.5f);
            cleanPlate.v = Plane(pw, ph, 0.5f);

            // Determine which pixels in `cleanPlate` are EVER needed by any target frame in `[pendingCursor, subShotEndCursor)`
            Plane neededMask(pw, ph, 0.0f);
            for (std::size_t c = pendingCursor; c < subShotEndCursor; ++c) {
                const std::size_t fIdx = pendingTargetIndices[c];
                const auto eval = core::evaluateObjectMark(resolvedSettings, smallFrames[fIdx].pts);
                if (!eval.valid) continue;
                const Sim2D refToF = frameToRef(fIdx).inverse();
                const Plane fMaskSmall = dilateMask(rasterizeEvaluatedMark(eval, sw, sh), smallExclDilate);

                for (int py = 0; py < ph; ++py) {
                    const float refY = static_cast<float>(ry0) + (static_cast<float>(py) + 0.5f) / pScale - 0.5f;
                    for (int px = 0; px < pw; ++px) {
                        if (neededMask.at(px, py) > 0.5f) continue;
                        const float refX = static_cast<float>(rx0) + (static_cast<float>(px) + 0.5f) / pScale - 0.5f;
                        const core::Vec2 fp = refToF.apply(refX, refY);
                        const int sx = static_cast<int>(std::lround((fp.x + 0.5f) / scaleSmallToWorkX - 0.5f));
                        const int sy = static_cast<int>(std::lround((fp.y + 0.5f) / scaleSmallToWorkY - 0.5f));
                        if (sx >= 0 && sy >= 0 && sx < sw && sy < sh && fMaskSmall.at(sx, sy) > 0.5f) {
                            neededMask.at(px, py) = 1.0f;
                        }
                    }
                }
            }

            // Greedily choose up to `18` donor frames from `[shotStart, shotEnd)` (including `refIdx`)
            // that uncover the most pixels of `neededMask` (both earlier AND later frames!)
            std::vector<std::size_t> chosenDonors{refIdx};
            std::vector<std::uint8_t> coveredSmall(static_cast<std::size_t>(pw) * ph, 0);

            auto markCoverageFromDonor = [&](std::size_t dIdx, bool commit) -> std::size_t {
                const Sim2D refToD = frameToRef(dIdx).inverse();
                std::size_t newlyCovered = 0;
                const int step = std::max(1, std::min(pw, ph) / 48);
                for (int py = 0; py < ph; py += step) {
                    const float refY = static_cast<float>(ry0) + (static_cast<float>(py) + 0.5f) / pScale - 0.5f;
                    for (int px = 0; px < pw; px += step) {
                        const std::size_t flat = static_cast<std::size_t>(py) * pw + px;
                        if (neededMask.v[flat] < 0.5f || coveredSmall[flat] != 0) continue;
                        const float refX = static_cast<float>(rx0) + (static_cast<float>(px) + 0.5f) / pScale - 0.5f;
                        const core::Vec2 dp = refToD.apply(refX, refY);
                        if (dp.x < 1.0f || dp.y < 1.0f || dp.x >= workW - 1.0f || dp.y >= workH - 1.0f) continue;
                        const int sx = std::clamp(
                            static_cast<int>(std::lround((dp.x + 0.5f) / scaleSmallToWorkX - 0.5f)), 0, sw - 1);
                        const int sy = std::clamp(
                            static_cast<int>(std::lround((dp.y + 0.5f) / scaleSmallToWorkY - 0.5f)), 0, sh - 1);
                        if (smallExclMasks[dIdx].at(sx, sy) < 0.5f) {
                            ++newlyCovered;
                            if (commit) coveredSmall[flat] = 1;
                        }
                    }
                }
                return newlyCovered;
            };

            (void)markCoverageFromDonor(refIdx, true);

            while (chosenDonors.size() < 16U) {
                std::size_t bestD = refIdx;
                double bestScore = 0.0;
                for (std::size_t d = shotStart; d < shotEnd; ++d) {
                    if (std::find(chosenDonors.begin(), chosenDonors.end(), d) != chosenDonors.end()) {
                        continue;
                    }
                    const std::size_t gain = markCoverageFromDonor(d, false);
                    if (gain == 0U) continue;
                    const double distPenalty =
                        1.0 + 0.008 * static_cast<double>(d > refIdx ? d - refIdx : refIdx - d);
                    const double sc = static_cast<double>(gain) / distPenalty;
                    if (sc > bestScore) {
                        bestScore = sc;
                        bestD = d;
                    }
                }
                if (bestScore <= 0.0) break;
                chosenDonors.push_back(bestD);
                (void)markCoverageFromDonor(bestD, true);
            }

            // Also include a few evenly spaced temporal neighbors across `[shotStart, shotEnd)` so median
            // aggregation has >= 5 observations for clean noise/outlier suppression!
            const int offsets[] = {-36, -18, -8, -4, 4, 8, 18, 36};
            for (const int off : offsets) {
                if (chosenDonors.size() >= 18U) break;
                const std::ptrdiff_t cand = static_cast<std::ptrdiff_t>(refIdx) + off;
                if (cand >= static_cast<std::ptrdiff_t>(shotStart) &&
                    cand < static_cast<std::ptrdiff_t>(shotEnd)) {
                    const auto cIdx = static_cast<std::size_t>(cand);
                    if (std::find(chosenDonors.begin(), chosenDonors.end(), cIdx) == chosenDonors.end()) {
                        chosenDonors.push_back(cIdx);
                    }
                }
            }
            std::sort(chosenDonors.begin(), chosenDonors.end());

            // Compact per-pixel top-K donor sample accumulator (`<= 7` samples * 8 bytes = 56 bytes/px max!)
            constexpr std::size_t kMaxSamplesPerPx = 7;
            struct DonorObs {
                std::uint16_t y = 0;
                std::uint16_t u = 32768;
                std::uint16_t v = 32768;
                std::uint16_t w = 0;
            };
            std::vector<std::array<DonorObs, kMaxSamplesPerPx>> accum(static_cast<std::size_t>(pw) * ph);
            std::vector<std::uint8_t> accumCount(static_cast<std::size_t>(pw) * ph, 0);

            // First decode `refIdx` alone to establish the Clean Plate brightness reference!
            auto refDecodedRes = decodeWorkFramesAtIndices({refIdx});
            if (!refDecodedRes || refDecodedRes->empty()) {
                return core::Err(refDecodedRes.error().code, refDecodedRes.error().message);
            }
            const DecodedWorkPlanes refWork = std::move(refDecodedRes->front());

            // Build `refIdx`'s own unmasked reference collar inside `cleanPlate`
            Plane refCollarValid(pw, ph, 0.0f);
            {
                const auto evalRef = core::evaluateObjectMark(resolvedSettings, refWork.pts);
                const Plane refExcl = dilateMask(
                    rasterizeEvaluatedMark(evalRef, static_cast<int>(workW), static_cast<int>(workH)),
                    expandWorkPx + 1);
                Plane refSoftWeight = refExcl;
                for (float& v : refSoftWeight.v) v = 1.0f - v;
                boxBlur(refSoftWeight, 6);

                for (int py = 0; py < ph; ++py) {
                    const float wy = static_cast<float>(ry0) + (static_cast<float>(py) + 0.5f) / pScale - 0.5f;
                    for (int px = 0; px < pw; ++px) {
                        const float wx = static_cast<float>(rx0) + (static_cast<float>(px) + 0.5f) / pScale - 0.5f;
                        const int ix = std::clamp(static_cast<int>(std::lround(wx)), 0, static_cast<int>(workW) - 1);
                        const int iy = std::clamp(static_cast<int>(std::lround(wy)), 0, static_cast<int>(workH) - 1);
                        if (refExcl.at(ix, iy) > 0.5f) continue;

                        const float yVal = refWork.y.sample(wx, wy);
                        const float uVal = refWork.u.sample((wx + 0.5f) * 0.5f - 0.5f, (wy + 0.5f) * 0.5f - 0.5f);
                        const float vVal = refWork.v.sample((wx + 0.5f) * 0.5f - 0.5f, (wy + 0.5f) * 0.5f - 0.5f);
                        cleanPlate.y.at(px, py) = yVal;
                        cleanPlate.u.at(px, py) = uVal;
                        cleanPlate.v.at(px, py) = vVal;
                        refCollarValid.at(px, py) = 1.0f;

                        const float wgt = std::clamp(refSoftWeight.at(ix, iy), 0.15f, 1.0f);
                        const std::size_t flat = static_cast<std::size_t>(py) * pw + px;
                        accum[flat][0] = DonorObs{
                            static_cast<std::uint16_t>(std::clamp(yVal * 65535.0f + 0.5f, 0.0f, 65535.0f)),
                            static_cast<std::uint16_t>(std::clamp(uVal * 65535.0f + 0.5f, 0.0f, 65535.0f)),
                            static_cast<std::uint16_t>(std::clamp(vVal * 65535.0f + 0.5f, 0.0f, 65535.0f)),
                            static_cast<std::uint16_t>(std::clamp(wgt * 65535.0f + 0.5f, 1.0f, 65535.0f)),
                        };
                        accumCount[flat] = 1;
                    }
                }
            }

            // Stream remaining donors in small batches of 4 so we never hold >4 decoded frames in RAM!
            for (std::size_t dPos = 0; dPos < chosenDonors.size(); dPos += 4U) {
                std::vector<std::size_t> batchIds;
                for (std::size_t k = dPos; k < std::min(chosenDonors.size(), dPos + 4U); ++k) {
                    if (chosenDonors[k] != refIdx) batchIds.push_back(chosenDonors[k]);
                }
                if (batchIds.empty()) continue;

                auto donorBatchRes = decodeWorkFramesAtIndices(batchIds);
                if (!donorBatchRes) {
                    return core::Err(donorBatchRes.error().code, donorBatchRes.error().message);
                }

                for (std::size_t bi = 0; bi < batchIds.size(); ++bi) {
                    const std::size_t dIdx = batchIds[bi];
                    const DecodedWorkPlanes& dWork = (*donorBatchRes)[bi];
                    const auto evalD = core::evaluateObjectMark(resolvedSettings, dWork.pts);
                    const Plane dExcl = dilateMask(
                        rasterizeEvaluatedMark(evalD, static_cast<int>(workW), static_cast<int>(workH)),
                        donorExtraExclWorkPx);
                    Plane dDistWeight = dExcl;
                    for (float& v : dDistWeight.v) v = 1.0f - v;
                    boxBlur(dDistWeight, 6);

                    // Fine sub-pixel translation polish of `refToD` directly on `cleanPlate`'s unmasked collar!
                    Sim2D refToD = frameToRef(dIdx).inverse();
                    for (int iter = 0; iter < 2; ++iter) {
                        double a00 = 0.0, a01 = 0.0, a11 = 0.0, b0 = 0.0, b1 = 0.0;
                        const int step = std::max(2, std::min(pw, ph) / 64);
                        for (int py = 4; py < ph - 4; py += step) {
                            const float refY =
                                static_cast<float>(ry0) + (static_cast<float>(py) + 0.5f) / pScale - 0.5f;
                            for (int px = 4; px < pw - 4; px += step) {
                                if (refCollarValid.at(px, py) < 0.5f) continue;
                                const float refX =
                                    static_cast<float>(rx0) + (static_cast<float>(px) + 0.5f) / pScale - 0.5f;
                                const core::Vec2 dp = refToD.apply(refX, refY);
                                if (dp.x < 3.0f || dp.y < 3.0f ||
                                    dp.x >= workW - 4.0f || dp.y >= workH - 4.0f) {
                                    continue;
                                }
                                if (dExcl.at(static_cast<int>(dp.x), static_cast<int>(dp.y)) > 0.5f) {
                                    continue;
                                }
                                const float err = cleanPlate.y.at(px, py) - dWork.y.sample(dp.x, dp.y);
                                if (std::abs(err) > 0.12f) continue;
                                const float gx = 0.5f * (dWork.y.sample(dp.x + 1.0f, dp.y) -
                                                         dWork.y.sample(dp.x - 1.0f, dp.y));
                                const float gy = 0.5f * (dWork.y.sample(dp.x, dp.y + 1.0f) -
                                                         dWork.y.sample(dp.x, dp.y - 1.0f));
                                a00 += static_cast<double>(gx) * gx;
                                a01 += static_cast<double>(gx) * gy;
                                a11 += static_cast<double>(gy) * gy;
                                b0 += static_cast<double>(gx) * err;
                                b1 += static_cast<double>(gy) * err;
                            }
                        }
                        const double det = a00 * a11 - a01 * a01;
                        if (det < 1e-6) break;
                        refToD.tx += std::clamp(static_cast<float>((a11 * b0 - a01 * b1) / det), -1.5f, 1.5f);
                        refToD.ty += std::clamp(static_cast<float>((a00 * b1 - a01 * b0) / det), -1.5f, 1.5f);
                    }

                    // Measure radiometric brightness/chroma match between warped donor `d` and `refCollarValid`
                    RadiometricMatch radMatch;
                    {
                        std::vector<float> ratiosY;
                        std::vector<float> diffsY;
                        std::vector<float> diffsU;
                        std::vector<float> diffsV;
                        const int step = std::max(2, std::min(pw, ph) / 48);
                        for (int py = 0; py < ph; py += step) {
                            const float refY =
                                static_cast<float>(ry0) + (static_cast<float>(py) + 0.5f) / pScale - 0.5f;
                            for (int px = 0; px < pw; ++px) {
                                if ((px % step) != 0 || refCollarValid.at(px, py) < 0.5f) continue;
                                const float refX =
                                    static_cast<float>(rx0) + (static_cast<float>(px) + 0.5f) / pScale - 0.5f;
                                const core::Vec2 dp = refToD.apply(refX, refY);
                                if (dp.x < 1.0f || dp.y < 1.0f ||
                                    dp.x >= workW - 2.0f || dp.y >= workH - 2.0f) {
                                    continue;
                                }
                                if (dExcl.at(static_cast<int>(dp.x), static_cast<int>(dp.y)) > 0.5f) {
                                    continue;
                                }
                                const float rL = cleanPlate.y.at(px, py) - yuvParams.blackY;
                                const float dL = dWork.y.sample(dp.x, dp.y) - yuvParams.blackY;
                                if (rL > 0.04f && dL > 0.04f) {
                                    ratiosY.push_back(rL / dL);
                                }
                                diffsY.push_back(rL - dL);
                                diffsU.push_back(cleanPlate.u.at(px, py) -
                                                 dWork.u.sample((dp.x + 0.5f) * 0.5f - 0.5f,
                                                                (dp.y + 0.5f) * 0.5f - 0.5f));
                                diffsV.push_back(cleanPlate.v.at(px, py) -
                                                 dWork.v.sample((dp.x + 0.5f) * 0.5f - 0.5f,
                                                                (dp.y + 0.5f) * 0.5f - 0.5f));
                            }
                        }
                        if (ratiosY.size() >= 12U) {
                            radMatch.gainY = std::clamp(medianInPlace(ratiosY), 0.65f, 1.55f);
                        } else if (diffsY.size() >= 12U) {
                            radMatch.biasY = std::clamp(medianInPlace(diffsY), -0.20f, 0.20f);
                        }
                        if (diffsU.size() >= 12U) {
                            radMatch.biasU = std::clamp(medianInPlace(diffsU), -0.12f, 0.12f);
                            radMatch.biasV = std::clamp(medianInPlace(diffsV), -0.12f, 0.12f);
                        }
                    }

                    const float temporalWeight =
                        1.0f / (1.0f + static_cast<float>(dIdx > refIdx ? dIdx - refIdx : refIdx - dIdx) / 28.0f);

                    for (int py = 0; py < ph; ++py) {
                        const float refY =
                            static_cast<float>(ry0) + (static_cast<float>(py) + 0.5f) / pScale - 0.5f;
                        for (int px = 0; px < pw; ++px) {
                            const float refX =
                                static_cast<float>(rx0) + (static_cast<float>(px) + 0.5f) / pScale - 0.5f;
                            const core::Vec2 dp = refToD.apply(refX, refY);
                            if (dp.x < 0.5f || dp.y < 0.5f ||
                                dp.x >= workW - 1.5f || dp.y >= workH - 1.5f) {
                                continue;
                            }
                            const int ix = static_cast<int>(std::lround(dp.x));
                            const int iy = static_cast<int>(std::lround(dp.y));
                            if (dExcl.at(ix, iy) > 0.5f) continue;

                            const float edgeSafeW = std::clamp(dDistWeight.at(ix, iy), 0.05f, 1.0f);
                            const float totalW = std::clamp(edgeSafeW * temporalWeight, 0.01f, 0.99f);

                            float yv = dWork.y.sample(dp.x, dp.y);
                            float uv = dWork.u.sample((dp.x + 0.5f) * 0.5f - 0.5f,
                                                      (dp.y + 0.5f) * 0.5f - 0.5f);
                            float vv = dWork.v.sample((dp.x + 0.5f) * 0.5f - 0.5f,
                                                      (dp.y + 0.5f) * 0.5f - 0.5f);
                            radMatch.apply(yuvParams.blackY, yv, uv, vv);

                            const DonorObs obs{
                                static_cast<std::uint16_t>(std::clamp(yv * 65535.0f + 0.5f, 0.0f, 65535.0f)),
                                static_cast<std::uint16_t>(std::clamp(uv * 65535.0f + 0.5f, 0.0f, 65535.0f)),
                                static_cast<std::uint16_t>(std::clamp(vv * 65535.0f + 0.5f, 0.0f, 65535.0f)),
                                static_cast<std::uint16_t>(std::clamp(totalW * 65535.0f + 0.5f, 1.0f, 65535.0f)),
                            };

                            const std::size_t flat = static_cast<std::size_t>(py) * pw + px;
                            std::uint8_t& cnt = accumCount[flat];
                            if (cnt < kMaxSamplesPerPx) {
                                accum[flat][cnt++] = obs;
                            } else {
                                // Replace lowest-weight observation if `obs.w` is stronger
                                std::size_t minSlot = 0;
                                for (std::size_t s = 1; s < kMaxSamplesPerPx; ++s) {
                                    if (accum[flat][s].w < accum[flat][minSlot].w) minSlot = s;
                                }
                                if (obs.w > accum[flat][minSlot].w) {
                                    accum[flat][minSlot] = obs;
                                }
                            }
                        }
                    }
                }
            }

            // Resolve weighted median per Clean Plate pixel & identify `neverVisibleMask`!
            Plane neverVisibleMask(pw, ph, 0.0f);
            bool anyNeverVisible = false;

            for (int py = 0; py < ph; ++py) {
                for (int px = 0; px < pw; ++px) {
                    const std::size_t flat = static_cast<std::size_t>(py) * pw + px;
                    const std::uint8_t cnt = accumCount[flat];
                    if (cnt == 0U) {
                        if (neededMask.at(px, py) > 0.5f) {
                            neverVisibleMask.at(px, py) = 1.0f;
                            anyNeverVisible = true;
                        }
                        continue;
                    }

                    std::array<DonorObs, kMaxSamplesPerPx> local = accum[flat];
                    std::sort(local.begin(),
                              local.begin() + cnt,
                              [](const DonorObs& a, const DonorObs& b) noexcept { return a.y < b.y; });

                    std::uint64_t wSum = 0;
                    for (std::uint8_t k = 0; k < cnt; ++k) wSum += local[k].w;
                    const std::uint64_t halfW = wSum / 2U;

                    std::uint64_t runW = 0;
                    std::uint8_t medIdx = 0;
                    for (std::uint8_t k = 0; k < cnt; ++k) {
                        runW += local[k].w;
                        if (runW >= halfW) {
                            medIdx = k;
                            break;
                        }
                    }

                    // Average the median and any close inliers within `±0.025` luma for ultra-smooth gradients
                    const float medY = static_cast<float>(local[medIdx].y) / 65535.0f;
                    double sumY = 0.0, sumU = 0.0, sumV = 0.0, sumInlierW = 0.0;
                    for (std::uint8_t k = 0; k < cnt; ++k) {
                        const float ky = static_cast<float>(local[k].y) / 65535.0f;
                        if (std::abs(ky - medY) <= 0.025f) {
                            const double kw = static_cast<double>(local[k].w);
                            sumY += kw * ky;
                            sumU += kw * (static_cast<double>(local[k].u) / 65535.0);
                            sumV += kw * (static_cast<double>(local[k].v) / 65535.0);
                            sumInlierW += kw;
                        }
                    }
                    cleanPlate.y.at(px, py) = static_cast<float>(sumY / sumInlierW);
                    cleanPlate.u.at(px, py) = static_cast<float>(sumU / sumInlierW);
                    cleanPlate.v.at(px, py) = static_cast<float>(sumV / sumInlierW);
                }
            }

            // Free donor accumulator immediately before optional inpainting!
            accum.clear();
            accum.shrink_to_fit();

            // Fill ONLY never-visible areas (`neverVisibleMask`) using first-party `removeArea`
            // (or optional user-installed LaMa ONNX model when `useLamaModel` is enabled!)
            if (anyNeverVisible) {
                // Slightly dilate `neverVisibleMask` by 1 px so the boundary blends seamlessly into revealed donors
                Plane inpaintHole = dilateMask(neverVisibleMask, 1);
                Picture platePic(static_cast<std::uint32_t>(pw), static_cast<std::uint32_t>(ph));
                for (int py = 0; py < ph; ++py) {
                    std::uint8_t* row = platePic.row(static_cast<std::uint32_t>(py));
                    for (int px = 0; px < pw; ++px) {
                        const auto rgb = yuvToRgb01(
                            cleanPlate.y.at(px, py), cleanPlate.u.at(px, py), cleanPlate.v.at(px, py), yuvParams);
                        row[px * 4 + 0] = static_cast<std::uint8_t>(rgb[0] * 255.0f + 0.5f);
                        row[px * 4 + 1] = static_cast<std::uint8_t>(rgb[1] * 255.0f + 0.5f);
                        row[px * 4 + 2] = static_cast<std::uint8_t>(rgb[2] * 255.0f + 0.5f);
                        row[px * 4 + 3] = 255;
                    }
                }

                bool filled = false;
                if (request.customInpaint) {
                    const auto r = request.customInpaint(platePic, inpaintHole, stopToken);
                    if (!r && r.error().code == core::ErrorCode::Cancelled) {
                        return core::Err(core::ErrorCode::Cancelled, "Object removal cancelled");
                    }
                    filled = r.hasValue();
                } else if (resolvedSettings.useLamaModel && !request.lamaModelPath.empty()) {
                    const auto lamaRes = removeAreaWithModel(
                        platePic, inpaintHole, request.lamaModelPath, modelManager_, stopToken);
                    if (!lamaRes && lamaRes.error().code == core::ErrorCode::Cancelled) {
                        return core::Err(core::ErrorCode::Cancelled, "Object removal cancelled");
                    }
                    if (lamaRes.hasValue()) {
                        filled = true;
                        finalResult.usedLamaModel = true;
                    }
                }
                if (!filled) {
                    const auto fpRes = removeArea(platePic, inpaintHole, stopToken);
                    if (!fpRes && fpRes.error().code == core::ErrorCode::Cancelled) {
                        return core::Err(core::ErrorCode::Cancelled, "Object removal cancelled");
                    }
                }

                Plane softSeam = inpaintHole;
                gaussianBlur(softSeam, 1.5f);
                for (int py = 0; py < ph; ++py) {
                    const std::uint8_t* row = platePic.row(static_cast<std::uint32_t>(py));
                    for (int px = 0; px < pw; ++px) {
                        const float w = (neverVisibleMask.at(px, py) > 0.5f)
                                            ? 1.0f
                                            : std::clamp(softSeam.at(px, py), 0.0f, 1.0f);
                        if (w <= 1e-3f) continue;
                        const auto yuv = rgb01ToYuv(
                            row[px * 4 + 0] / 255.0f,
                            row[px * 4 + 1] / 255.0f,
                            row[px * 4 + 2] / 255.0f,
                            yuvParams);
                        cleanPlate.y.at(px, py) = cleanPlate.y.at(px, py) * (1.0f - w) + yuv[0] * w;
                        cleanPlate.u.at(px, py) = cleanPlate.u.at(px, py) * (1.0f - w) + yuv[1] * w;
                        cleanPlate.v.at(px, py) = cleanPlate.v.at(px, py) * (1.0f - w) + yuv[2] * w;
                    }
                }
            }
        }

        // Heal this sub-shot in bounded `pieceSize` (`<= 16` frame) checkpoints!
        for (std::size_t pieceStart = pendingCursor;
             pieceStart < subShotEndCursor;
             pieceStart += pieceSize) {
            const std::size_t pieceEnd = std::min(subShotEndCursor, pieceStart + pieceSize);
            std::vector<std::size_t> pieceIndices(
                pendingTargetIndices.begin() + static_cast<std::ptrdiff_t>(pieceStart),
                pendingTargetIndices.begin() + static_cast<std::ptrdiff_t>(pieceEnd));

            auto decodedPieceRes = decodeWorkFramesAtIndices(pieceIndices);
            if (!decodedPieceRes) {
                return core::Err(decodedPieceRes.error().code, decodedPieceRes.error().message);
            }
            const auto& pieceWork = decodedPieceRes.value();

            // Pre-evaluate per-frame patch bounds, local ring sub-pixel shifts, and ring brightness matches,
            // then lightly smooth shifts/gains across the piece so temporal steadiness is rock-solid!
            struct FrameHealPlan {
                bool active = false;
                int px = 0;
                int py = 0;
                int pw = 0;
                int ph = 0;
                Sim2D toRef;
                RadiometricMatch rad;
                Plane alpha; // `pw x ph`
            };
            std::vector<FrameHealPlan> plans(pieceIndices.size());

            for (std::size_t k = 0; k < pieceIndices.size(); ++k) {
                const std::size_t fIdx = pieceIndices[k];
                const DecodedWorkPlanes& fw = pieceWork[k];
                const auto eval = core::evaluateObjectMark(resolvedSettings, fw.pts);
                if (!eval.valid || !cleanPlate.valid) continue;

                const int pad = expandWorkPx + static_cast<int>(std::ceil(3.0f * featherSigmaWork)) + 4;
                const int x0 = std::max(0, (static_cast<int>(std::floor(eval.bounds.x * workW)) - pad) & ~1);
                const int y0 = std::max(0, (static_cast<int>(std::floor(eval.bounds.y * workH)) - pad) & ~1);
                const int x1 = std::min(
                    static_cast<int>(workW),
                    (static_cast<int>(std::ceil((eval.bounds.x + eval.bounds.width) * workW)) + pad + 1) & ~1);
                const int y1 = std::min(
                    static_cast<int>(workH),
                    (static_cast<int>(std::ceil((eval.bounds.y + eval.bounds.height) * workH)) + pad + 1) & ~1);
                if (x1 <= x0 + 2 || y1 <= y0 + 2) continue;

                FrameHealPlan& plan = plans[k];
                plan.active = true;
                plan.px = x0;
                plan.py = y0;
                plan.pw = x1 - x0;
                plan.ph = y1 - y0;
                plan.toRef = frameToRef(fIdx);

                // Local mask inside `[x0..x1) x [y0..y1)` (saves allocating a full 4K mask!)
                core::EvaluatedObjectMark localEval = eval;
                const float invPw = 1.0f / static_cast<float>(plan.pw);
                const float invPh = 1.0f / static_cast<float>(plan.ph);
                if (localEval.box.has_value()) {
                    localEval.box = core::RectF{
                        (localEval.box->x * workW - x0) * invPw,
                        (localEval.box->y * workH - y0) * invPh,
                        (localEval.box->width * workW) * invPw,
                        (localEval.box->height * workH) * invPh,
                    };
                }
                const float globalMaxSide = static_cast<float>(std::max(workW, workH));
                const float localMaxSide = static_cast<float>(std::max(plan.pw, plan.ph));
                for (core::ImageStroke& s : localEval.strokes) {
                    s.radius = std::clamp(
                        s.radius * (globalMaxSide / localMaxSide), 0.0005f, 1.0f);
                    for (core::Vec2& pt : s.points) {
                        pt.x = (pt.x * workW - x0) * invPw;
                        pt.y = (pt.y * workH - y0) * invPh;
                    }
                }
                Plane hardMask(plan.pw, plan.ph, 0.0f);
                if (!localEval.strokes.empty()) {
                    hardMask = strokeMask(localEval.strokes, plan.pw, plan.ph);
                }
                if (localEval.box.has_value()) {
                    const int bx0 = std::max(0, static_cast<int>(std::floor(localEval.box->x * plan.pw)));
                    const int by0 = std::max(0, static_cast<int>(std::floor(localEval.box->y * plan.ph)));
                    const int bx1 = std::min(
                        plan.pw, static_cast<int>(std::ceil((localEval.box->x + localEval.box->width) * plan.pw)));
                    const int by1 = std::min(
                        plan.ph, static_cast<int>(std::ceil((localEval.box->y + localEval.box->height) * plan.ph)));
                    if (bx1 > bx0 && by1 > by0) {
                        addRectToMask(hardMask, PictureRect{bx0, by0, bx1 - bx0, by1 - by0});
                    }
                }

                Plane dilated = dilateMask(hardMask, expandWorkPx);
                plan.alpha = dilated;
                gaussianBlur(plan.alpha, featherSigmaWork);
                // Ensure the core inside `hardMask` stays 100% opaque (`1.0`) so none of the object ghosts through!
                for (int ly = 0; ly < plan.ph; ++ly) {
                    for (int lx = 0; lx < plan.pw; ++lx) {
                        if (hardMask.at(lx, ly) > 0.5f) {
                            plan.alpha.at(lx, ly) = 1.0f;
                        } else {
                            plan.alpha.at(lx, ly) = std::clamp(plan.alpha.at(lx, ly) * 1.35f, 0.0f, 1.0f);
                        }
                    }
                }

                // Sub-pixel ring alignment (`ring`: unmasked pixels in a `20 px` collar around `plan.alpha`)
                const int ringExpand = expandWorkPx + static_cast<int>(std::ceil(2.5f * featherSigmaWork)) + 16;
                const Plane outerRing = dilateMask(hardMask, ringExpand);

                for (int iter = 0; iter < 2; ++iter) {
                    double a00 = 0.0, a01 = 0.0, a11 = 0.0, b0 = 0.0, b1 = 0.0;
                    for (int ly = 2; ly < plan.ph - 2; ly += 2) {
                        for (int lx = 2; lx < plan.pw - 2; lx += 2) {
                            if (plan.alpha.at(lx, ly) > 0.02f || outerRing.at(lx, ly) < 0.5f) continue;
                            const core::Vec2 rp = plan.toRef.apply(
                                static_cast<float>(plan.px + lx), static_cast<float>(plan.py + ly));
                            const float cpx = (rp.x - cleanPlate.rx + 0.5f) * cleanPlate.plateScale - 0.5f;
                            const float cpy = (rp.y - cleanPlate.ry + 0.5f) * cleanPlate.plateScale - 0.5f;
                            if (cpx < 2.0f || cpy < 2.0f ||
                                cpx >= cleanPlate.rw - 3.0f || cpy >= cleanPlate.rh - 3.0f) {
                                continue;
                            }
                            const float err =
                                fw.y.at(plan.px + lx, plan.py + ly) - cleanPlate.y.sample(cpx, cpy);
                            if (std::abs(err) > 0.12f) continue;
                            const float gx = 0.5f * (cleanPlate.y.sample(cpx + 1.0f, cpy) -
                                                     cleanPlate.y.sample(cpx - 1.0f, cpy)) * cleanPlate.plateScale;
                            const float gy = 0.5f * (cleanPlate.y.sample(cpx, cpy + 1.0f) -
                                                     cleanPlate.y.sample(cpx, cpy - 1.0f)) * cleanPlate.plateScale;
                            a00 += static_cast<double>(gx) * gx;
                            a01 += static_cast<double>(gx) * gy;
                            a11 += static_cast<double>(gy) * gy;
                            b0 += static_cast<double>(gx) * err;
                            b1 += static_cast<double>(gy) * err;
                        }
                    }
                    const double det = a00 * a11 - a01 * a01;
                    if (det < 1e-6) break;
                    plan.toRef.tx += std::clamp(static_cast<float>((a11 * b0 - a01 * b1) / det), -1.5f, 1.5f);
                    plan.toRef.ty += std::clamp(static_cast<float>((a00 * b1 - a01 * b0) / det), -1.5f, 1.5f);
                }

                // Local ring brightness & chroma match between `fw` and `cleanPlate`
                std::vector<float> ratiosY;
                std::vector<float> diffsY;
                std::vector<float> diffsU;
                std::vector<float> diffsV;
                for (int ly = 0; ly < plan.ph; ly += 2) {
                    for (int lx = 0; lx < plan.pw; lx += 2) {
                        if (plan.alpha.at(lx, ly) > 0.02f || outerRing.at(lx, ly) < 0.5f) continue;
                        const int fx = plan.px + lx;
                        const int fy = plan.py + ly;
                        const core::Vec2 rp = plan.toRef.apply(static_cast<float>(fx), static_cast<float>(fy));
                        const float cpx = (rp.x - cleanPlate.rx + 0.5f) * cleanPlate.plateScale - 0.5f;
                        const float cpy = (rp.y - cleanPlate.ry + 0.5f) * cleanPlate.plateScale - 0.5f;
                        if (cpx < 0.0f || cpy < 0.0f || cpx >= cleanPlate.rw - 1.0f || cpy >= cleanPlate.rh - 1.0f) {
                            continue;
                        }
                        const float fL = fw.y.at(fx, fy) - yuvParams.blackY;
                        const float pL = cleanPlate.y.sample(cpx, cpy) - yuvParams.blackY;
                        if (fL > 0.04f && pL > 0.04f) ratiosY.push_back(fL / pL);
                        diffsY.push_back(fL - pL);
                        diffsU.push_back(fw.u.at(fx / 2, fy / 2) - cleanPlate.u.sample(cpx, cpy));
                        diffsV.push_back(fw.v.at(fx / 2, fy / 2) - cleanPlate.v.sample(cpx, cpy));
                    }
                }
                if (ratiosY.size() >= 10U) {
                    plan.rad.gainY = std::clamp(medianInPlace(ratiosY), 0.70f, 1.45f);
                } else if (diffsY.size() >= 10U) {
                    plan.rad.biasY = std::clamp(medianInPlace(diffsY), -0.18f, 0.18f);
                }
                if (diffsU.size() >= 10U) {
                    plan.rad.biasU = std::clamp(medianInPlace(diffsU), -0.10f, 0.10f);
                    plan.rad.biasV = std::clamp(medianInPlace(diffsV), -0.10f, 0.10f);
                }
            }

            // Build `ObjectRemovalPatch`es for this piece
            std::vector<std::shared_ptr<const ObjectRemovalPatch>> piecePatches;
            piecePatches.reserve(pieceIndices.size());

            for (std::size_t k = 0; k < pieceIndices.size(); ++k) {
                if (stopToken.stop_requested()) {
                    return core::Err(core::ErrorCode::Cancelled, "Object removal cancelled");
                }
                const DecodedWorkPlanes& fw = pieceWork[k];
                const FrameHealPlan& plan = plans[k];

                auto patch = std::make_shared<ObjectRemovalPatch>();
                patch->format = outFormat;
                patch->refWidth = workW;
                patch->refHeight = workH;
                patch->pts = fw.pts;
                patch->duration = fw.duration;

                if (plan.active && plan.pw > 0 && plan.ph > 0) {
                    patch->patchX = static_cast<std::uint32_t>(plan.px);
                    patch->patchY = static_cast<std::uint32_t>(plan.py);
                    patch->patchW = static_cast<std::uint32_t>(plan.pw);
                    patch->patchH = static_cast<std::uint32_t>(plan.ph);

                    const bool tenBit = (outFormat == media::VideoPixelFormat::P010LE);
                    const std::size_t bpp = tenBit ? 2U : 1U;
                    patch->planeY.resize(static_cast<std::size_t>(plan.pw) * bpp * plan.ph);
                    patch->planeUV.resize(static_cast<std::size_t>(plan.pw) * bpp * (plan.ph / 2));
                    patch->blendAlpha.resize(static_cast<std::size_t>(plan.pw) * plan.ph);

                    auto* y16 = reinterpret_cast<std::uint16_t*>(patch->planeY.data());
                    auto* uv16 = reinterpret_cast<std::uint16_t*>(patch->planeUV.data());

                    for (int ly = 0; ly < plan.ph; ++ly) {
                        for (int lx = 0; lx < plan.pw; ++lx) {
                            const std::size_t idx = static_cast<std::size_t>(ly) * plan.pw + lx;
                            const float a = std::clamp(plan.alpha.at(lx, ly), 0.0f, 1.0f);
                            patch->blendAlpha[idx] = static_cast<std::uint8_t>(a * 255.0f + 0.5f);

                            const core::Vec2 rp = plan.toRef.apply(
                                static_cast<float>(plan.px + lx), static_cast<float>(plan.py + ly));
                            const float cpx = (rp.x - cleanPlate.rx + 0.5f) * cleanPlate.plateScale - 0.5f;
                            const float cpy = (rp.y - cleanPlate.ry + 0.5f) * cleanPlate.plateScale - 0.5f;

                            float hy = cleanPlate.y.sample(cpx, cpy);
                            float hu = cleanPlate.u.sample(cpx, cpy);
                            float hv = cleanPlate.v.sample(cpx, cpy);
                            plan.rad.apply(yuvParams.blackY, hy, hu, hv);

                            if (!tenBit) {
                                patch->planeY[idx] = static_cast<std::uint8_t>(hy * 255.0f + 0.5f);
                            } else {
                                y16[idx] = static_cast<std::uint16_t>(hy * 65535.0f + 0.5f);
                            }
                        }
                    }

                    const int uvw = plan.pw / 2;
                    const int uvh = plan.ph / 2;
                    for (int uvy = 0; uvy < uvh; ++uvy) {
                        for (int uvx = 0; uvx < uvw; ++uvx) {
                            const float fx = static_cast<float>(plan.px + uvx * 2) + 0.5f;
                            const float fy = static_cast<float>(plan.py + uvy * 2) + 0.5f;
                            const core::Vec2 rp = plan.toRef.apply(fx, fy);
                            const float cpx = (rp.x - cleanPlate.rx + 0.5f) * cleanPlate.plateScale - 0.5f;
                            const float cpy = (rp.y - cleanPlate.ry + 0.5f) * cleanPlate.plateScale - 0.5f;

                            float hy = cleanPlate.y.sample(cpx, cpy);
                            float hu = cleanPlate.u.sample(cpx, cpy);
                            float hv = cleanPlate.v.sample(cpx, cpy);
                            plan.rad.apply(yuvParams.blackY, hy, hu, hv);

                            const std::size_t uvIdx = static_cast<std::size_t>(uvy) * plan.pw + uvx * 2;
                            if (!tenBit) {
                                patch->planeUV[uvIdx] = static_cast<std::uint8_t>(hu * 255.0f + 0.5f);
                                patch->planeUV[uvIdx + 1] = static_cast<std::uint8_t>(hv * 255.0f + 0.5f);
                            } else {
                                uv16[uvIdx] = static_cast<std::uint16_t>(hu * 65535.0f + 0.5f);
                                uv16[uvIdx + 1] = static_cast<std::uint16_t>(hv * 65535.0f + 0.5f);
                            }
                        }
                    }
                }
                piecePatches.push_back(std::move(patch));
            }

            // Persist finished piece immediately so an interruption/cancel preserves progress!
            const auto saveRes = cache_->mergeAndSaveFrames(
                cacheKey, workW, workH, srcSize, srcTicks, piecePatches, stopToken);
            if (!saveRes) {
                return core::Err(saveRes.error().code, saveRes.error().message);
            }

            newlyDoneFrames += piecePatches.size();
            completedTargetFrames += piecePatches.size();
            emitProgress(false);
        }

        pendingCursor = subShotEndCursor;
    }

    finalResult.newlyProcessedFrames = newlyDoneFrames;
    if (onProgress) {
        onProgress(ObjectRemovalProgress{1.0, targetIndices.size(), targetIndices.size(), 0.0, false});
    }
    return finalResult;
}

} // namespace cutpro::ai
