#include <cutpro/ai/tracking/motion_tracker.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <numbers>
#include <numeric>

namespace cutpro::ai {

namespace {

struct LumaImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> pixels; // `[0.0 .. 255.0]` tight row-major

    [[nodiscard]] float atClamped(int x, int y) const noexcept {
        const int cx = std::clamp(x, 0, static_cast<int>(width) - 1);
        const int cy = std::clamp(y, 0, static_cast<int>(height) - 1);
        return pixels[static_cast<std::size_t>(cy) * width + static_cast<std::size_t>(cx)];
    }

    [[nodiscard]] float sampleBilinear(float x, float y) const noexcept {
        const float maxX = static_cast<float>(width - 1U);
        const float maxY = static_cast<float>(height - 1U);
        const float cx = std::clamp(x, 0.0f, maxX);
        const float cy = std::clamp(y, 0.0f, maxY);

        const int x0 = static_cast<int>(std::floor(cx));
        const int y0 = static_cast<int>(std::floor(cy));
        const int x1 = std::min(x0 + 1, static_cast<int>(width) - 1);
        const int y1 = std::min(y0 + 1, static_cast<int>(height) - 1);

        const float fx = cx - static_cast<float>(x0);
        const float fy = cy - static_cast<float>(y0);

        const float v00 = pixels[static_cast<std::size_t>(y0) * width + x0];
        const float v10 = pixels[static_cast<std::size_t>(y0) * width + x1];
        const float v01 = pixels[static_cast<std::size_t>(y1) * width + x0];
        const float v11 = pixels[static_cast<std::size_t>(y1) * width + x1];

        const float top = v00 + fx * (v10 - v00);
        const float bot = v01 + fx * (v11 - v01);
        return top + fy * (bot - top);
    }
};

[[nodiscard]] LumaImage extractLumaFromU8(const std::uint8_t* src,
                                          std::uint32_t w,
                                          std::uint32_t h,
                                          std::uint32_t stride) {
    LumaImage img;
    img.width = w;
    img.height = h;
    img.pixels.resize(static_cast<std::size_t>(w) * h);
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint8_t* row = src + static_cast<std::size_t>(y) * stride;
        float* dst = img.pixels.data() + static_cast<std::size_t>(y) * w;
        for (std::uint32_t x = 0; x < w; ++x) {
            dst[x] = static_cast<float>(row[x]);
        }
    }
    return img;
}

[[nodiscard]] core::Result<LumaImage> extractLumaFromVideoFrame(const media::VideoFrame& vf) {
    if (vf.width < 8U || vf.height < 8U || vf.planeY.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "VideoFrame too small or empty Y plane for motion tracking");
    }
    if (vf.format == media::VideoPixelFormat::NV12) {
        return extractLumaFromU8(vf.planeY.data(), vf.width, vf.height, vf.strideY);
    }
    if (vf.format == media::VideoPixelFormat::P010LE) {
        LumaImage img;
        img.width = vf.width;
        img.height = vf.height;
        img.pixels.resize(static_cast<std::size_t>(vf.width) * vf.height);
        for (std::uint32_t y = 0; y < vf.height; ++y) {
            const auto* row16 = reinterpret_cast<const std::uint16_t*>(
                vf.planeY.data() + static_cast<std::size_t>(y) * vf.strideY);
            float* dst = img.pixels.data() + static_cast<std::size_t>(y) * vf.width;
            for (std::uint32_t x = 0; x < vf.width; ++x) {
                dst[x] = static_cast<float>(row16[x]) * (255.0f / 65535.0f);
            }
        }
        return img;
    }
    return core::Err(core::ErrorCode::InvalidArgument, "Unsupported pixel format for tracker");
}

// Smooth 2x2 anti-aliased pyramid downsample (`[1, 2, 1] / 4` separable tent kernel + 2x decimate)
[[nodiscard]] LumaImage downsample2x(const LumaImage& src) {
    const std::uint32_t dstW = std::max<std::uint32_t>(4U, src.width / 2U);
    const std::uint32_t dstH = std::max<std::uint32_t>(4U, src.height / 2U);
    LumaImage dst;
    dst.width = dstW;
    dst.height = dstH;
    dst.pixels.resize(static_cast<std::size_t>(dstW) * dstH);

    for (std::uint32_t dy = 0; dy < dstH; ++dy) {
        const int sy = static_cast<int>(dy) * 2;
        for (std::uint32_t dx = 0; dx < dstW; ++dx) {
            const int sx = static_cast<int>(dx) * 2;
            const float sum =
                1.0f * src.atClamped(sx - 1, sy - 1) + 2.0f * src.atClamped(sx, sy - 1) +
                1.0f * src.atClamped(sx + 1, sy - 1) + 2.0f * src.atClamped(sx - 1, sy) +
                4.0f * src.atClamped(sx, sy) + 2.0f * src.atClamped(sx + 1, sy) +
                1.0f * src.atClamped(sx - 1, sy + 1) + 2.0f * src.atClamped(sx, sy + 1) +
                1.0f * src.atClamped(sx + 1, sy + 1);
            dst.pixels[static_cast<std::size_t>(dy) * dstW + dx] = sum * (1.0f / 16.0f);
        }
    }
    return dst;
}

[[nodiscard]] std::vector<LumaImage> buildPyramid(LumaImage base, int requestedLevels) {
    const int maxLevels = std::clamp(requestedLevels, 1, 4);
    std::vector<LumaImage> pyr;
    pyr.reserve(static_cast<std::size_t>(maxLevels));
    pyr.push_back(std::move(base));
    for (int l = 1; l < maxLevels; ++l) {
        if (pyr.back().width < 24U || pyr.back().height < 24U) {
            break;
        }
        pyr.push_back(downsample2x(pyr.back()));
    }
    return pyr;
}

// Solves symmetric positive-definite `4x4` system `A x = b` via Gaussian elimination with partial pivoting.
[[nodiscard]] bool solveLinear4x4(std::array<std::array<double, 4>, 4> A,
                                  std::array<double, 4> b,
                                  int activeDofs,
                                  std::array<double, 4>& outX) noexcept {
    outX = {0.0, 0.0, 0.0, 0.0};
    const int n = std::clamp(activeDofs, 1, 4);

    for (int col = 0; col < n; ++col) {
        int pivot = col;
        double maxAbs = std::abs(A[col][col]);
        for (int row = col + 1; row < n; ++row) {
            const double v = std::abs(A[row][col]);
            if (v > maxAbs) {
                maxAbs = v;
                pivot = row;
            }
        }
        if (maxAbs < 1e-10) {
            return false;
        }
        if (pivot != col) {
            std::swap(A[col], A[pivot]);
            std::swap(b[col], b[pivot]);
        }
        const double invDiag = 1.0 / A[col][col];
        for (int row = col + 1; row < n; ++row) {
            const double factor = A[row][col] * invDiag;
            for (int k = col; k < n; ++k) {
                A[row][k] -= factor * A[col][k];
            }
            b[row] -= factor * b[col];
        }
    }

    for (int row = n - 1; row >= 0; --row) {
        double sum = b[row];
        for (int k = row + 1; k < n; ++k) {
            sum -= A[row][k] * outX[k];
        }
        outX[row] = sum / A[row][row];
        if (!std::isfinite(outX[row])) {
            outX = {0.0, 0.0, 0.0, 0.0};
            return false;
        }
    }
    return true;
}

// Precomputed reference template at a single pyramid level for zero-drift 4-DOF Similarity IC-LK & ZNCC.
struct ReferenceLevelTemplate {
    float levelScale = 1.0f; // `0.5^level` (`1.0`, `0.5`, `0.25`, ...)
    int gridW = 0;
    int gridH = 0;
    std::vector<float> sampleU;     // Template-local X offset in this level's pixels
    std::vector<float> sampleV;     // Template-local Y offset in this level's pixels
    std::vector<float> normT;       // Zero-mean, unit-std normalized `T_0` (`sum=0`, `sum(normT^2)=N`)
    std::vector<std::array<float, 4>> jacobians; // `[gx, gy, u*gx + v*gy, -v*gx + u*gy]`
    std::array<std::array<double, 4>, 4> hessian{};
    bool valid = false;
};

[[nodiscard]] ReferenceLevelTemplate buildReferenceTemplateAtLevel(const LumaImage& levelImg,
                                                                   float refCxLevel,
                                                                   float refCyLevel,
                                                                   float roiWLevel,
                                                                   float roiHLevel,
                                                                   float levelScale) {
    ReferenceLevelTemplate tpl;
    tpl.levelScale = levelScale;

    // Sample up to a `33 x 33` grid across the ROI (`step >= 1.0 px`) so large 400x400 ROIs stay `< 5 us`!
    const float halfW = std::max(3.0f, 0.5f * roiWLevel);
    const float halfH = std::max(3.0f, 0.5f * roiHLevel);
    const int gW = std::clamp(static_cast<int>(std::llround(2.0f * halfW)) | 1, 7, 33);
    const int gH = std::clamp(static_cast<int>(std::llround(2.0f * halfH)) | 1, 7, 33);
    tpl.gridW = gW;
    tpl.gridH = gH;

    const std::size_t totalPts = static_cast<std::size_t>(gW) * gH;
    tpl.sampleU.resize(totalPts);
    tpl.sampleV.resize(totalPts);
    tpl.normT.resize(totalPts);
    tpl.jacobians.resize(totalPts);

    std::vector<float> rawVals(totalPts, 0.0f);
    std::vector<float> rawGx(totalPts, 0.0f);
    std::vector<float> rawGy(totalPts, 0.0f);

    const float stepU = (gW > 1) ? ((2.0f * halfW) / static_cast<float>(gW - 1)) : 1.0f;
    const float stepV = (gH > 1) ? ((2.0f * halfH) / static_cast<float>(gH - 1)) : 1.0f;

    double sum = 0.0;
    std::size_t idx = 0;
    for (int iy = 0; iy < gH; ++iy) {
        const float v = -halfH + static_cast<float>(iy) * stepV;
        for (int ix = 0; ix < gW; ++ix) {
            const float u = -halfW + static_cast<float>(ix) * stepU;
            tpl.sampleU[idx] = u;
            tpl.sampleV[idx] = v;

            const float sx = refCxLevel + u;
            const float sy = refCyLevel + v;
            const float val = levelImg.sampleBilinear(sx, sy);
            rawVals[idx] = val;
            sum += static_cast<double>(val);

            // Central finite-difference spatial gradient scaled into `step`-units / pixel-units
            rawGx[idx] = 0.5f * (levelImg.sampleBilinear(sx + 1.0f, sy) -
                                 levelImg.sampleBilinear(sx - 1.0f, sy));
            rawGy[idx] = 0.5f * (levelImg.sampleBilinear(sx, sy + 1.0f) -
                                 levelImg.sampleBilinear(sx, sy - 1.0f));
            ++idx;
        }
    }

    const double mean = sum / static_cast<double>(totalPts);
    double varSum = 0.0;
    for (float v : rawVals) {
        const double d = static_cast<double>(v) - mean;
        varSum += d * d;
    }

    const double stdDev = std::sqrt(varSum / static_cast<double>(totalPts));
    if (stdDev < 1.0e-2) {
        tpl.valid = false;
        return tpl;
    }

    const auto invStd = static_cast<float>(1.0 / stdDev);
    for (std::size_t k = 0; k < totalPts; ++k) {
        tpl.normT[k] = static_cast<float>((static_cast<double>(rawVals[k]) - mean) * invStd);
        const float gx = rawGx[k] * invStd;
        const float gy = rawGy[k] * invStd;
        const float u = tpl.sampleU[k];
        const float v = tpl.sampleV[k];
        tpl.jacobians[k] = {
            gx,
            gy,
            u * gx + v * gy,
            -v * gx + u * gy,
        };
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                tpl.hessian[r][c] +=
                    static_cast<double>(tpl.jacobians[k][r]) * static_cast<double>(tpl.jacobians[k][c]);
            }
        }
    }

    // Mild Tikhonov damping on diagonal so ill-conditioned 1D aperture patches never explode
    for (int d = 0; d < 4; ++d) {
        tpl.hessian[d][d] += 1e-2;
    }
    tpl.valid = true;
    return tpl;
}

// Evaluates zero-mean normalized cross-correlation `[-1 .. +1]` of warped `img` against `tpl`
// (and optionally populates normalized warped samples `outNormWarped`).
[[nodiscard]] float evaluateWarpedZncc(const LumaImage& img,
                                       const ReferenceLevelTemplate& tpl,
                                       float cxLevel,
                                       float cyLevel,
                                       float scale,
                                       float rotRad,
                                       std::vector<float>* outNormWarped = nullptr) {
    if (!tpl.valid || tpl.normT.empty()) {
        return 0.0f;
    }

    // Reject poses whose center left the frame bounds completely
    if (cxLevel < -4.0f || cyLevel < -4.0f ||
        cxLevel > static_cast<float>(img.width) + 4.0f ||
        cyLevel > static_cast<float>(img.height) + 4.0f) {
        return -1.0f;
    }

    const std::size_t n = tpl.normT.size();
    thread_local std::vector<float> sRawBuf;
    sRawBuf.resize(n);

    const float cosT = std::cos(rotRad) * scale;
    const float sinT = std::sin(rotRad) * scale;

    double sum = 0.0;
    for (std::size_t k = 0; k < n; ++k) {
        const float u = tpl.sampleU[k];
        const float v = tpl.sampleV[k];
        const float wx = cxLevel + (cosT * u - sinT * v);
        const float wy = cyLevel + (sinT * u + cosT * v);
        const float val = img.sampleBilinear(wx, wy);
        sRawBuf[k] = val;
        sum += static_cast<double>(val);
    }

    const double mean = sum / static_cast<double>(n);
    double varSum = 0.0;
    for (std::size_t k = 0; k < n; ++k) {
        const double d = static_cast<double>(sRawBuf[k]) - mean;
        varSum += d * d;
    }

    const double stdDev = std::sqrt(varSum / static_cast<double>(n));
    if (stdDev < 0.75) {
        // Uniform / flat occluded region!
        if (outNormWarped != nullptr) {
            outNormWarped->assign(n, 0.0f);
        }
        return 0.0f;
    }

    const auto invStd = static_cast<float>(1.0 / stdDev);
    if (outNormWarped != nullptr) {
        outNormWarped->resize(n);
    }

    double dot = 0.0;
    for (std::size_t k = 0; k < n; ++k) {
        const float nj = static_cast<float>((static_cast<double>(sRawBuf[k]) - mean) * invStd);
        if (outNormWarped != nullptr) {
            (*outNormWarped)[k] = nj;
        }
        dot += static_cast<double>(nj) * static_cast<double>(tpl.normT[k]);
    }
    const double zncc = dot / static_cast<double>(n);
    return std::isfinite(zncc) ? static_cast<float>(std::clamp(zncc, -1.0, 1.0)) : 0.0f;
}

// Damped Inverse-Compositional 4-DOF Similarity Gauss-Newton refinement at one pyramid level.
void refinePoseSimilarityIcLk(const LumaImage& levelImg,
                              const ReferenceLevelTemplate& tpl,
                              int activeDofs,
                              int maxIters,
                              float& ioCxLevel,
                              float& ioCyLevel,
                              float& ioScale,
                              float& ioRotRad,
                              float& outZncc) {
    std::vector<float> normWarped;
    float bestZncc = evaluateWarpedZncc(
        levelImg, tpl, ioCxLevel, ioCyLevel, ioScale, ioRotRad, &normWarped);
    outZncc = bestZncc;
    if (!tpl.valid || bestZncc < -0.5f) {
        return;
    }

    const std::size_t n = tpl.normT.size();
    for (int iter = 0; iter < maxIters; ++iter) {
        std::array<double, 4> rhs{0.0, 0.0, 0.0, 0.0};
        for (std::size_t k = 0; k < n; ++k) {
            const double err =
                static_cast<double>(tpl.normT[k]) - static_cast<double>(normWarped[k]);
            for (int d = 0; d < activeDofs; ++d) {
                rhs[d] += static_cast<double>(tpl.jacobians[k][d]) * err;
            }
        }

        std::array<double, 4> delta{};
        if (!solveLinear4x4(tpl.hessian, rhs, activeDofs, delta)) {
            break;
        }

        const double stepMag = std::hypot(delta[0], delta[1]) +
                               12.0 * (std::abs(delta[2]) + std::abs(delta[3]));
        if (stepMag < 1e-4) {
            break;
        }

        // Backtracking line search (`alpha in {1.0, 0.5, 0.25}`) guarantees monotonic ZNCC increase!
        bool accepted = false;
        for (const float alpha : {1.0f, 0.5f, 0.25f}) {
            const auto du = static_cast<float>(delta[0]) * alpha;
            const auto dv = static_cast<float>(delta[1]) * alpha;
            const auto ds = (activeDofs >= 3)
                                ? std::clamp(static_cast<float>(delta[2]) * alpha, -0.25f, 0.25f)
                                : 0.0f;
            const auto dth = (activeDofs >= 4)
                                 ? std::clamp(static_cast<float>(delta[3]) * alpha, -0.35f, 0.35f)
                                 : 0.0f;

            const float cosT = std::cos(ioRotRad);
            const float sinT = std::sin(ioRotRad);
            const float candCx = ioCxLevel + ioScale * (cosT * du - sinT * dv);
            const float candCy = ioCyLevel + ioScale * (sinT * du + cosT * dv);
            const float candScale = std::clamp(
                ioScale * std::hypot(1.0f + ds, dth), 0.20f, 5.0f);
            const float candRot =
                (activeDofs >= 4) ? (ioRotRad + std::atan2(dth, 1.0f + ds)) : ioRotRad;

            std::vector<float> candWarped;
            const float candZncc = evaluateWarpedZncc(
                levelImg, tpl, candCx, candCy, candScale, candRot, &candWarped);
            if (candZncc >= bestZncc - 1e-6f) {
                const bool tinyGain = (candZncc - bestZncc) < 1e-6f && stepMag < 2e-3;
                ioCxLevel = candCx;
                ioCyLevel = candCy;
                ioScale = candScale;
                ioRotRad = candRot;
                bestZncc = candZncc;
                normWarped = std::move(candWarped);
                accepted = true;
                if (tinyGain) {
                    iter = maxIters; // Converged!
                }
                break;
            }
        }

        if (!accepted) {
            break;
        }
    }

    outZncc = bestZncc;
}

// Fast Shi-Tomasi corner detection + small-patch (`9x9`) frame-to-frame feature matcher
// for closed-form Procrustes `(tx, ty, scale, rot)` large-motion initialization!
struct CornerPt {
    float x = 0.0f;
    float y = 0.0f;
    float score = 0.0f;
};

[[nodiscard]] std::vector<CornerPt> detectRoiCorners(const LumaImage& img,
                                                     float cx,
                                                     float cy,
                                                     float roiW,
                                                     float roiH,
                                                     std::size_t maxCorners = 20) {
    const int x0 = std::max(6, static_cast<int>(std::floor(cx - 0.45f * roiW)));
    const int x1 = std::min(static_cast<int>(img.width) - 7,
                            static_cast<int>(std::ceil(cx + 0.45f * roiW)));
    const int y0 = std::max(6, static_cast<int>(std::floor(cy - 0.45f * roiH)));
    const int y1 = std::min(static_cast<int>(img.height) - 7,
                            static_cast<int>(std::ceil(cy + 0.45f * roiH)));
    if (x1 <= x0 + 2 || y1 <= y0 + 2) {
        return {};
    }

    const int strideX = std::max(1, (x1 - x0) / 28);
    const int strideY = std::max(1, (y1 - y0) / 28);

    std::vector<CornerPt> candidates;
    for (int y = y0; y <= y1; y += strideY) {
        for (int x = x0; x <= x1; x += strideX) {
            double ixx = 0.0;
            double iyy = 0.0;
            double ixy = 0.0;
            for (int wy = -2; wy <= 2; ++wy) {
                for (int wx = -2; wx <= 2; ++wx) {
                    const float gx =
                        0.5f * (img.atClamped(x + wx + 1, y + wy) - img.atClamped(x + wx - 1, y + wy));
                    const float gy =
                        0.5f * (img.atClamped(x + wx, y + wy + 1) - img.atClamped(x + wx, y + wy - 1));
                    ixx += static_cast<double>(gx) * gx;
                    iyy += static_cast<double>(gy) * gy;
                    ixy += static_cast<double>(gx) * gy;
                }
            }
            const double trace = ixx + iyy;
            const double disc = std::sqrt(std::max(0.0, (ixx - iyy) * (ixx - iyy) + 4.0 * ixy * ixy));
            const auto lambdaMin = static_cast<float>(0.5 * (trace - disc));
            if (lambdaMin > 8.0f) {
                candidates.push_back(CornerPt{static_cast<float>(x), static_cast<float>(y), lambdaMin});
            }
        }
    }

    std::sort(candidates.begin(),
              candidates.end(),
              [](const CornerPt& a, const CornerPt& b) noexcept { return a.score > b.score; });

    const float minSep = std::max(4.0f, std::min(roiW, roiH) * 0.14f);
    const float minSep2 = minSep * minSep;
    std::vector<CornerPt> selected;
    selected.reserve(maxCorners);
    for (const CornerPt& c : candidates) {
        bool tooClose = false;
        for (const CornerPt& s : selected) {
            const float dx = c.x - s.x;
            const float dy = c.y - s.y;
            if (dx * dx + dy * dy < minSep2) {
                tooClose = true;
                break;
            }
        }
        if (!tooClose) {
            selected.push_back(c);
            if (selected.size() >= maxCorners) {
                break;
            }
        }
    }
    return selected;
}

[[nodiscard]] float patchZncc9x9(const LumaImage& imgA,
                                 float ax,
                                 float ay,
                                 const LumaImage& imgB,
                                 float bx,
                                 float by) noexcept {
    constexpr int kR = 4;
    constexpr int kN = (2 * kR + 1) * (2 * kR + 1);
    float aVals[kN];
    float bVals[kN];
    double sumA = 0.0;
    double sumB = 0.0;
    int idx = 0;
    for (int dy = -kR; dy <= kR; ++dy) {
        for (int dx = -kR; dx <= kR; ++dx) {
            const float va = imgA.sampleBilinear(ax + static_cast<float>(dx),
                                                 ay + static_cast<float>(dy));
            const float vb = imgB.sampleBilinear(bx + static_cast<float>(dx),
                                                 by + static_cast<float>(dy));
            aVals[idx] = va;
            bVals[idx] = vb;
            sumA += va;
            sumB += vb;
            ++idx;
        }
    }
    const auto meanA = static_cast<float>(sumA / kN);
    const auto meanB = static_cast<float>(sumB / kN);
    double varA = 0.0;
    double varB = 0.0;
    double cov = 0.0;
    for (int k = 0; k < kN; ++k) {
        const double da = aVals[k] - meanA;
        const double db = bVals[k] - meanB;
        varA += da * da;
        varB += db * db;
        cov += da * db;
    }
    if (varA < 25.0 || varB < 25.0) {
        return 0.0f;
    }
    return static_cast<float>(cov / std::sqrt(varA * varB));
}

[[nodiscard]] bool trackSinglePointPyramidal(const std::vector<LumaImage>& prevPyr,
                                             const std::vector<LumaImage>& nextPyr,
                                             float startX,
                                             float startY,
                                             int coarseRadius,
                                             float& outX,
                                             float& outY) {
    const int levels = static_cast<int>(std::min(prevPyr.size(), nextPyr.size()));
    if (levels <= 0) {
        return false;
    }

    const float topScale = std::ldexp(1.0f, -(levels - 1));
    float estX = startX * topScale;
    float estY = startY * topScale;
    float lastBestZncc = -1.0f;

    for (int l = levels - 1; l >= 0; --l) {
        const LumaImage& pImg = prevPyr[static_cast<std::size_t>(l)];
        const LumaImage& nImg = nextPyr[static_cast<std::size_t>(l)];
        const float pRefX = startX * std::ldexp(1.0f, -l);
        const float pRefY = startY * std::ldexp(1.0f, -l);

        const int rad = (l == levels - 1) ? std::max(4, coarseRadius) : 3;
        float bestX = estX;
        float bestY = estY;
        float bestC = -2.0f;

        for (int dy = -rad; dy <= rad; ++dy) {
            for (int dx = -rad; dx <= rad; ++dx) {
                const float cx = std::round(estX) + static_cast<float>(dx);
                const float cy = std::round(estY) + static_cast<float>(dy);
                const float c = patchZncc9x9(pImg, pRefX, pRefY, nImg, cx, cy);
                if (c > bestC) {
                    bestC = c;
                    bestX = cx;
                    bestY = cy;
                }
            }
        }

        // Parabolic 1D separable sub-pixel peak refinement
        const float cL = patchZncc9x9(pImg, pRefX, pRefY, nImg, bestX - 1.0f, bestY);
        const float cR = patchZncc9x9(pImg, pRefX, pRefY, nImg, bestX + 1.0f, bestY);
        const float denomX = 2.0f * (cL - 2.0f * bestC + cR);
        if (std::abs(denomX) > 1e-5f && denomX < 0.0f) {
            bestX += std::clamp((cL - cR) / denomX, -0.5f, 0.5f);
        }

        const float cU = patchZncc9x9(pImg, pRefX, pRefY, nImg, bestX, bestY - 1.0f);
        const float cD = patchZncc9x9(pImg, pRefX, pRefY, nImg, bestX, bestY + 1.0f);
        const float denomY = 2.0f * (cU - 2.0f * bestC + cD);
        if (std::abs(denomY) > 1e-5f && denomY < 0.0f) {
            bestY += std::clamp((cU - cD) / denomY, -0.5f, 0.5f);
        }

        lastBestZncc = bestC;
        estX = (l > 0) ? (bestX * 2.0f) : bestX;
        estY = (l > 0) ? (bestY * 2.0f) : bestY;
    }

    if (lastBestZncc < 0.55f) {
        return false;
    }
    outX = estX;
    outY = estY;
    return true;
}

} // namespace

struct PlanarPointMotionTracker::Impl {
    bool initialized = false;
    std::uint32_t frameWidth = 0;
    std::uint32_t frameHeight = 0;
    MotionTrackerConfig config{};

    float refCenterX = 0.0f;
    float refCenterY = 0.0f;
    float refRoiW = 32.0f;
    float refRoiH = 32.0f;

    std::vector<ReferenceLevelTemplate> refTemplates;
    std::vector<LumaImage> prevPyramid;

    PlanarTrackFrameResult current{};
    float prevDeltaX = 0.0f;
    float prevDeltaY = 0.0f;

    [[nodiscard]] int activeDofs() const noexcept {
        switch (config.mode) {
            case core::TrackerBindingMode::Position:
                return 2;
            case core::TrackerBindingMode::PositionScale:
                return 3;
            case core::TrackerBindingMode::PositionScaleRotation:
            default:
                return 4;
        }
    }

    [[nodiscard]] core::Result<PlanarTrackFrameResult> initFromBaseImage(
        LumaImage base,
        const core::RectF& roiRectNorm,
        const MotionTrackerConfig& cfg) {
        if (base.width < 8U || base.height < 8U) {
            return core::Err(core::ErrorCode::InvalidArgument, "Frame dimensions must be >= 8x8");
        }

        frameWidth = base.width;
        frameHeight = base.height;
        config = cfg;

        const auto wf = static_cast<float>(frameWidth);
        const auto hf = static_cast<float>(frameHeight);

        const float rx = std::clamp(roiRectNorm.x, 0.0f, 0.98f) * wf;
        const float ry = std::clamp(roiRectNorm.y, 0.0f, 0.98f) * hf;
        const float rw = std::clamp(roiRectNorm.width * wf, 8.0f, wf);
        const float rh = std::clamp(roiRectNorm.height * hf, 8.0f, hf);

        refCenterX = std::clamp(rx + 0.5f * rw, 4.0f, wf - 4.0f);
        refCenterY = std::clamp(ry + 0.5f * rh, 4.0f, hf - 4.0f);
        refRoiW = rw;
        refRoiH = rh;

        prevPyramid = buildPyramid(std::move(base), config.pyramidLevels);
        refTemplates.clear();
        refTemplates.reserve(prevPyramid.size());
        for (std::size_t l = 0; l < prevPyramid.size(); ++l) {
            const float ls = std::ldexp(1.0f, -static_cast<int>(l));
            refTemplates.push_back(buildReferenceTemplateAtLevel(
                prevPyramid[l], refCenterX * ls, refCenterY * ls, refRoiW * ls, refRoiH * ls, ls));
        }

        if (refTemplates.empty() || !refTemplates[0].valid) {
            initialized = false;
            return core::Err(core::ErrorCode::InvalidArgument,
                             "Selected ROI has zero texture contrast — place tracker over a textured feature");
        }

        current = PlanarTrackFrameResult{
            refCenterX,
            refCenterY,
            1.0f,
            0.0f,
            1.0f,
            false,
        };
        prevDeltaX = 0.0f;
        prevDeltaY = 0.0f;
        initialized = true;
        return current;
    }

    [[nodiscard]] core::Result<PlanarTrackFrameResult> stepNextImage(LumaImage base) {
        if (!initialized) {
            return core::Err(core::ErrorCode::InvalidState,
                             "PlanarPointMotionTracker::initialize must be called before trackFrame");
        }
        if (base.width != frameWidth || base.height != frameHeight) {
            return core::Err(core::ErrorCode::InvalidArgument,
                             "VideoFrame resolution changed mid-track");
        }

        std::vector<LumaImage> nextPyramid = buildPyramid(std::move(base), config.pyramidLevels);
        const int numLevels =
            static_cast<int>(std::min(refTemplates.size(), nextPyramid.size()));
        const int dofs = activeDofs();

        const float prevCx = current.centerX;
        const float prevCy = current.centerY;
        const float prevScale = current.scale;
        const float prevRotRad =
            current.rotationDegrees * (std::numbers::pi_v<float> / 180.0f);

        struct PoseCandidate {
            float cx = 0.0f;
            float cy = 0.0f;
            float scale = 1.0f;
            float rotRad = 0.0f;
        };
        std::vector<PoseCandidate> candidates;
        candidates.push_back(PoseCandidate{prevCx, prevCy, prevScale, prevRotRad});
        candidates.push_back(PoseCandidate{
            prevCx + 0.5f * prevDeltaX, prevCy + 0.5f * prevDeltaY, prevScale, prevRotRad});

        // Candidate A: Multi-point Shi-Tomasi corner Procrustes consensus (`prevPyramid -> nextPyramid`)
        const auto corners = detectRoiCorners(
            prevPyramid[0], prevCx, prevCy, refRoiW * prevScale, refRoiH * prevScale, 20);
        if (corners.size() >= 3U) {
            struct MatchedPair {
                core::Vec2 p0;
                core::Vec2 p1;
            };
            std::vector<MatchedPair> inliers;
            inliers.reserve(corners.size());
            for (const CornerPt& c : corners) {
                float fwdX = 0.0f;
                float fwdY = 0.0f;
                if (!trackSinglePointPyramidal(prevPyramid,
                                               nextPyramid,
                                               c.x,
                                               c.y,
                                               config.coarseSearchRadiusPx,
                                               fwdX,
                                               fwdY)) {
                    continue;
                }
                float bwdX = 0.0f;
                float bwdY = 0.0f;
                if (!trackSinglePointPyramidal(nextPyramid,
                                               prevPyramid,
                                               fwdX,
                                               fwdY,
                                               4,
                                               bwdX,
                                               bwdY)) {
                    continue;
                }
                if (std::hypot(bwdX - c.x, bwdY - c.y) <= 1.75f) {
                    inliers.push_back(MatchedPair{core::Vec2{c.x, c.y}, core::Vec2{fwdX, fwdY}});
                }
            }

            if (inliers.size() >= 2U) {
                double m0x = 0.0, m0y = 0.0, m1x = 0.0, m1y = 0.0;
                for (const auto& mp : inliers) {
                    m0x += mp.p0.x;
                    m0y += mp.p0.y;
                    m1x += mp.p1.x;
                    m1y += mp.p1.y;
                }
                const double invM = 1.0 / static_cast<double>(inliers.size());
                m0x *= invM;
                m0y *= invM;
                m1x *= invM;
                m1y *= invM;

                double denom = 0.0;
                double dotTerm = 0.0;
                double crossTerm = 0.0;
                double norm1Sq = 0.0;
                for (const auto& mp : inliers) {
                    const double x0 = mp.p0.x - m0x;
                    const double y0 = mp.p0.y - m0y;
                    const double x1 = mp.p1.x - m1x;
                    const double y1 = mp.p1.y - m1y;
                    denom += x0 * x0 + y0 * y0;
                    norm1Sq += x1 * x1 + y1 * y1;
                    dotTerm += x0 * x1 + y0 * y1;
                    crossTerm += x0 * y1 - y0 * x1;
                }

                float dScale = 1.0f;
                float dRot = 0.0f;
                if (dofs >= 3 && denom > 16.0) {
                    if (dofs >= 4) {
                        const double a = dotTerm / denom;
                        const double b = crossTerm / denom;
                        dScale = std::clamp(static_cast<float>(std::hypot(a, b)), 0.75f, 1.35f);
                        dRot = std::clamp(static_cast<float>(std::atan2(b, a)), -0.45f, 0.45f);
                    } else {
                        dScale = std::clamp(
                            static_cast<float>(std::sqrt(norm1Sq / denom)), 0.75f, 1.35f);
                    }
                }

                // Map previous center `prevC` through the fitted frame-to-frame similarity!
                const float relX = prevCx - static_cast<float>(m0x);
                const float relY = prevCy - static_cast<float>(m0y);
                const float cR = std::cos(dRot) * dScale;
                const float sR = std::sin(dRot) * dScale;
                const float estCx = static_cast<float>(m1x) + (cR * relX - sR * relY);
                const float estCy = static_cast<float>(m1y) + (sR * relX + cR * relY);
                candidates.push_back(PoseCandidate{
                    estCx,
                    estCy,
                    std::clamp(prevScale * dScale, 0.20f, 5.0f),
                    prevRotRad + dRot,
                });
            }
        }

        // Candidate B: Coarse-level direct ZNCC grid search against `refTemplates.back()`
        const int topLvl = numLevels - 1;
        const ReferenceLevelTemplate& topTpl = refTemplates[static_cast<std::size_t>(topLvl)];
        const LumaImage& topImg = nextPyramid[static_cast<std::size_t>(topLvl)];
        if (topTpl.valid) {
            const float ls = topTpl.levelScale;
            const float baseTopX = (prevCx + 0.5f * prevDeltaX) * ls;
            const float baseTopY = (prevCy + 0.5f * prevDeltaY) * ls;
            const int rad = std::max(4, config.coarseSearchRadiusPx);

            float bestGridX = baseTopX;
            float bestGridY = baseTopY;
            float bestGridZncc = -2.0f;
            for (int dy = -rad; dy <= rad; ++dy) {
                for (int dx = -rad; dx <= rad; ++dx) {
                    const float tx = std::round(baseTopX) + static_cast<float>(dx);
                    const float ty = std::round(baseTopY) + static_cast<float>(dy);
                    const float z = evaluateWarpedZncc(
                        topImg, topTpl, tx, ty, prevScale, prevRotRad);
                    if (z > bestGridZncc) {
                        bestGridZncc = z;
                        bestGridX = tx;
                        bestGridY = ty;
                    }
                }
            }
            candidates.push_back(
                PoseCandidate{bestGridX / ls, bestGridY / ls, prevScale, prevRotRad});
        }

        // Pick best starting candidate on coarsest valid level, then run multi-scale 4-DOF IC-LK
        // all the way down to full-resolution `L0` directly against `refTemplates[l]`!
        PoseCandidate bestInit = candidates.front();
        float bestInitScore = -2.0f;
        for (const PoseCandidate& cand : candidates) {
            const int evalLvl = std::min(1, topLvl);
            const ReferenceLevelTemplate& eTpl =
                refTemplates[static_cast<std::size_t>(evalLvl)];
            if (!eTpl.valid) continue;
            const float score = evaluateWarpedZncc(
                nextPyramid[static_cast<std::size_t>(evalLvl)],
                eTpl,
                cand.cx * eTpl.levelScale,
                cand.cy * eTpl.levelScale,
                cand.scale,
                cand.rotRad);
            if (score > bestInitScore) {
                bestInitScore = score;
                bestInit = cand;
            }
        }

        float estCx = bestInit.cx;
        float estCy = bestInit.cy;
        float estScale = bestInit.scale;
        float estRotRad = bestInit.rotRad;
        float finalZncc = 0.0f;

        for (int l = topLvl; l >= 0; --l) {
            const ReferenceLevelTemplate& lTpl = refTemplates[static_cast<std::size_t>(l)];
            if (!lTpl.valid) {
                continue;
            }
            float lvlCx = estCx * lTpl.levelScale;
            float lvlCy = estCy * lTpl.levelScale;
            float lvlZncc = 0.0f;
            refinePoseSimilarityIcLk(nextPyramid[static_cast<std::size_t>(l)],
                                     lTpl,
                                     dofs,
                                     (l == 0) ? 14 : 8,
                                     lvlCx,
                                     lvlCy,
                                     estScale,
                                     estRotRad,
                                     lvlZncc);
            estCx = lvlCx / lTpl.levelScale;
            estCy = lvlCy / lTpl.levelScale;
            finalZncc = lvlZncc;
        }

        const float clampedConf =
            std::isfinite(finalZncc) ? std::clamp(finalZncc, 0.0f, 1.0f) : 0.0f;
        const bool isOccluded = (clampedConf < config.minConfidenceThreshold);

        if (isOccluded) {
            // Hold last reliable pose cleanly during occlusion — NEVER emit NaN or wild teleports!
            PlanarTrackFrameResult held = current;
            held.confidence = clampedConf;
            held.occluded = true;
            prevDeltaX = 0.0f;
            prevDeltaY = 0.0f;
            return held;
        }

        prevDeltaX = estCx - current.centerX;
        prevDeltaY = estCy - current.centerY;
        prevPyramid = std::move(nextPyramid);

        current.centerX = estCx;
        current.centerY = estCy;
        current.scale = (dofs >= 3) ? estScale : 1.0f;
        current.rotationDegrees =
            (dofs >= 4) ? (estRotRad * (180.0f / std::numbers::pi_v<float>)) : 0.0f;
        current.confidence = clampedConf;
        current.occluded = false;
        return current;
    }
};

PlanarPointMotionTracker::PlanarPointMotionTracker() : impl_(std::make_unique<Impl>()) {}
PlanarPointMotionTracker::~PlanarPointMotionTracker() = default;
PlanarPointMotionTracker::PlanarPointMotionTracker(PlanarPointMotionTracker&&) noexcept = default;
PlanarPointMotionTracker& PlanarPointMotionTracker::operator=(
    PlanarPointMotionTracker&&) noexcept = default;

core::Result<PlanarTrackFrameResult> PlanarPointMotionTracker::initialize(
    const media::VideoFrame& referenceFrame,
    const core::RectF& roiRectNorm,
    const MotionTrackerConfig& config) {
    auto lumaRes = extractLumaFromVideoFrame(referenceFrame);
    if (!lumaRes) {
        return core::Err(lumaRes.error().code, lumaRes.error().message);
    }
    return impl_->initFromBaseImage(std::move(lumaRes.value()), roiRectNorm, config);
}

core::Result<PlanarTrackFrameResult> PlanarPointMotionTracker::initializeLuma8(
    const std::uint8_t* lumaPlane,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t strideBytes,
    const core::RectF& roiRectNorm,
    const MotionTrackerConfig& config) {
    if (lumaPlane == nullptr || width < 8U || height < 8U || strideBytes < width) {
        return core::Err(core::ErrorCode::InvalidArgument, "Invalid luma8 plane parameters");
    }
    return impl_->initFromBaseImage(
        extractLumaFromU8(lumaPlane, width, height, strideBytes), roiRectNorm, config);
}

core::Result<PlanarTrackFrameResult> PlanarPointMotionTracker::trackFrame(
    const media::VideoFrame& nextFrame) {
    auto lumaRes = extractLumaFromVideoFrame(nextFrame);
    if (!lumaRes) {
        return core::Err(lumaRes.error().code, lumaRes.error().message);
    }
    return impl_->stepNextImage(std::move(lumaRes.value()));
}

core::Result<PlanarTrackFrameResult> PlanarPointMotionTracker::trackLuma8(
    const std::uint8_t* lumaPlane,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t strideBytes) {
    if (lumaPlane == nullptr || strideBytes < width) {
        return core::Err(core::ErrorCode::InvalidArgument, "Invalid luma8 plane parameters");
    }
    return impl_->stepNextImage(extractLumaFromU8(lumaPlane, width, height, strideBytes));
}

bool PlanarPointMotionTracker::isInitialized() const noexcept {
    return impl_ && impl_->initialized;
}

core::Vec2 PlanarPointMotionTracker::referenceCenterPx() const noexcept {
    return core::Vec2{impl_->refCenterX, impl_->refCenterY};
}

core::Vec2 PlanarPointMotionTracker::referenceCenterNorm() const noexcept {
    const float wf = static_cast<float>(std::max<std::uint32_t>(1U, impl_->frameWidth));
    const float hf = static_cast<float>(std::max<std::uint32_t>(1U, impl_->frameHeight));
    return core::Vec2{impl_->refCenterX / wf, impl_->refCenterY / hf};
}

PlanarTrackFrameResult PlanarPointMotionTracker::currentPose() const noexcept {
    return impl_->current;
}

// ---- MotionTrackWorker ----

MotionTrackWorker::MotionTrackWorker(std::size_t decoderPoolCapacity)
    : decoderPool_(std::max<std::size_t>(1U, decoderPoolCapacity)) {}

MotionTrackWorker::~MotionTrackWorker() {
    cancelAsync();
    waitForIdle();
}

void MotionTrackWorker::setPlaybackActive(bool active) noexcept {
    playbackActive_.store(active, std::memory_order_release);
}

void MotionTrackWorker::cancelAsync() {
    if (worker_.joinable()) {
        worker_.request_stop();
    }
}

void MotionTrackWorker::waitForIdle() {
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false, std::memory_order_release);
}

bool MotionTrackWorker::startAsync(MotionTrackJobRequest request,
                                   ProgressCallback onProgress,
                                   CompletionCallback onComplete) {
    if (running_.exchange(true, std::memory_order_acq_rel)) {
        return false;
    }
    if (worker_.joinable()) {
        worker_.join();
    }

    worker_ = std::jthread([this,
                            req = std::move(request),
                            progCb = std::move(onProgress),
                            doneCb = std::move(onComplete)](std::stop_token st) mutable {
        auto res = run(req, std::move(progCb), st);
        running_.store(false, std::memory_order_release);
        if (doneCb) {
            doneCb(std::move(res));
        }
    });
    return true;
}

core::Result<MotionTrackJobResult> MotionTrackWorker::run(const MotionTrackJobRequest& request,
                                                          ProgressCallback onProgress,
                                                          std::stop_token stopToken) {
    if (request.mediaPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "MotionTrackJobRequest mediaPath empty");
    }
    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Motion tracking cancelled");
    }

    const core::Rational fps =
        (request.sequenceFrameRate.num > 0 && request.sequenceFrameRate.den > 0)
            ? request.sequenceFrameRate
            : core::kRate30;
    const core::RationalTime zeroLocal{0, fps};
    const core::RationalTime clipDur = request.sourceClip.duration.rescaledTo(fps);
    if (clipDur.value() <= 0) {
        return core::Err(core::ErrorCode::InvalidArgument, "Source clip duration must be > 0");
    }

    const std::int64_t startFrameIdx = std::clamp<std::int64_t>(
        request.startClipLocalTime.toFrameIndex(fps, core::RoundingMode::Nearest),
        0,
        std::max<std::int64_t>(0, clipDur.value() - 1));
    const core::RationalTime refLocalTime{startFrameIdx, fps};

    const std::int64_t maxPossibleSteps =
        (request.direction == TrackDirection::Forward)
            ? std::max<std::int64_t>(0, (clipDur.value() - 1) - startFrameIdx)
            : startFrameIdx;
    const std::size_t stepCount =
        (request.maxFrames > 0U)
            ? std::min<std::size_t>(request.maxFrames, static_cast<std::size_t>(maxPossibleSteps))
            : static_cast<std::size_t>(maxPossibleSteps);

    media::FrameCache trackCache(48ULL * 1024ULL * 1024ULL);
    media::VideoDecoderOptions decOpts;
    decOpts.hwMode = media::HwAccelMode::Auto;
    decOpts.allowSoftwareFallback = true;
    const bool reverseHint = (request.direction == TrackDirection::Backward) ^
                             request.sourceClip.timeRemap.reverse;

    auto decodeAtLocalFrame =
        [&](std::int64_t localIdx) -> core::Result<std::shared_ptr<const media::VideoFrame>> {
        const core::RationalTime localT{localIdx, fps};
        const core::RationalTime srcPts = request.sourceClip.mapToSourceTime(localT);
        return decoderPool_.decodeCachedFrame(trackCache,
                                              core::AssetId{"trk_src"},
                                              request.mediaPath,
                                              "track",
                                              srcPts,
                                              reverseHint,
                                              decOpts,
                                              stopToken);
    };

    auto refFrameRes = decodeAtLocalFrame(startFrameIdx);
    if (!refFrameRes) {
        return core::Err(refFrameRes.error().code, refFrameRes.error().message);
    }

    PlanarPointMotionTracker tracker;
    auto initRes =
        tracker.initialize(*refFrameRes.value(), request.initialRoiNorm, request.trackerConfig);
    if (!initRes) {
        return core::Err(initRes.error().code, initRes.error().message);
    }

    const float wf = static_cast<float>(std::max<std::uint32_t>(1U, refFrameRes.value()->width));
    const float hf = static_cast<float>(std::max<std::uint32_t>(1U, refFrameRes.value()->height));
    const core::Vec2 refCenterPx = tracker.referenceCenterPx();

    MotionTrackJobResult out;
    out.referenceLocalTime = refLocalTime;
    out.referencePivotNorm = tracker.referenceCenterNorm();
    out.initialRoiNorm = request.initialRoiNorm;
    out.frameAspectWOverH = wf / hf;
    out.samples.reserve(stepCount + 1U);
    out.samples.push_back(core::SimilarityDelta2D{
        refLocalTime,
        core::Vec2{0.0f, 0.0f},
        1.0f,
        0.0f,
        1.0f,
        false,
    });

    double confSum = 1.0;
    float minConf = 1.0f;

    for (std::size_t step = 1; step <= stepCount; ++step) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Motion tracking cancelled");
        }

        // Throttle gently while live timeline playback is running (`AGENTS.md` Rule 2)
        while (playbackActive_.load(std::memory_order_acquire) && !stopToken.stop_requested()) {
            if (onProgress) {
                onProgress(MotionTrackProgress{
                    static_cast<double>(step - 1U) / static_cast<double>( std::max<std::size_t>(1U, stepCount)),
                    step - 1U,
                    stepCount,
                    minConf,
                    false,
                    true,
                });
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Motion tracking cancelled");
        }

        const std::int64_t fIdx =
            (request.direction == TrackDirection::Forward)
                ? (startFrameIdx + static_cast<std::int64_t>(step))
                : (startFrameIdx - static_cast<std::int64_t>(step));

        auto frameRes = decodeAtLocalFrame(fIdx);
        if (!frameRes) {
            return core::Err(frameRes.error().code, frameRes.error().message);
        }

        auto poseRes = tracker.trackFrame(*frameRes.value());
        if (!poseRes) {
            return core::Err(poseRes.error().code, poseRes.error().message);
        }

        const PlanarTrackFrameResult& p = poseRes.value();
        minConf = std::min(minConf, p.confidence);
        confSum += static_cast<double>(p.confidence);
        if (p.occluded) {
            ++out.occludedFrameCount;
        }

        out.samples.push_back(core::SimilarityDelta2D{
            core::RationalTime{fIdx, fps},
            core::Vec2{(p.centerX - refCenterPx.x) / wf, (p.centerY - refCenterPx.y) / hf},
            p.scale,
            p.rotationDegrees,
            p.confidence,
            p.occluded,
        });

        if (onProgress) {
            onProgress(MotionTrackProgress{
                static_cast<double>(step) / static_cast<double>(std::max<std::size_t>(1U, stepCount)),
                step,
                stepCount,
                p.confidence,
                p.occluded,
                false,
            });
        }

        if (p.occluded && request.trackerConfig.stopOnOcclusion) {
            break;
        }
    }

    // Ensure samples are sorted chronologically when tracking backward!
    std::sort(out.samples.begin(),
              out.samples.end(),
              [](const core::SimilarityDelta2D& a, const core::SimilarityDelta2D& b) noexcept {
                  return a.clipLocalTime < b.clipLocalTime;
              });

    out.minConfidence = minConf;
    out.meanConfidence =
        static_cast<float>(confSum / static_cast<double>(std::max<std::size_t>(1U, out.samples.size())));
    return out;
}

} // namespace cutpro::ai
