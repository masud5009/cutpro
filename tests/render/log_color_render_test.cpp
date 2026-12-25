#include <cutpro/core/math/cube_lut.h>
#include <cutpro/core/math/log_color_space.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/passes/cube_lut_cache.h>
#include <cutpro/render/rhi/readback_helper.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace cutpro::render {
namespace {

// Builds a Full-Range 10-bit `P010LE` neutral frame where every pixel carries exact 10-bit code
// `code10` (`0..1023`, shifted left by 6 bits into the high 10 bits of `uint16_t`).
[[nodiscard]] std::shared_ptr<media::VideoFrame> makeP010NeutralCode10(std::uint32_t w,
                                                                       std::uint32_t h,
                                                                       std::uint16_t code10) {
    auto vf = std::make_shared<media::VideoFrame>();
    vf->format = media::VideoPixelFormat::P010LE;
    vf->width = w;
    vf->height = h;
    vf->strideY = w * 2U;
    vf->strideUV = w * 2U;
    vf->colorSpace = core::ColorSpace{
        core::ColorPrimaries::BT709,
        core::TransferCharacteristics::BT709,
        core::MatrixCoefficients::BT709,
        core::ColorRange::Full,
    };

    const std::uint16_t y16 = static_cast<std::uint16_t>(std::min<std::uint16_t>(code10, 1023U) << 6U);
    const std::uint16_t uv16 = static_cast<std::uint16_t>(512U << 6U);

    vf->planeY.resize(static_cast<std::size_t>(vf->strideY) * h);
    for (std::size_t i = 0; i + 1 < vf->planeY.size(); i += 2) {
        vf->planeY[i + 0] = static_cast<std::uint8_t>(y16 & 0xFFU);
        vf->planeY[i + 1] = static_cast<std::uint8_t>((y16 >> 8U) & 0xFFU);
    }
    vf->planeUV.resize(static_cast<std::size_t>(vf->strideUV) * (h / 2U));
    for (std::size_t i = 0; i + 3 < vf->planeUV.size(); i += 4) {
        vf->planeUV[i + 0] = static_cast<std::uint8_t>(uv16 & 0xFFU);
        vf->planeUV[i + 1] = static_cast<std::uint8_t>((uv16 >> 8U) & 0xFFU);
        vf->planeUV[i + 2] = static_cast<std::uint8_t>(uv16 & 0xFFU);
        vf->planeUV[i + 3] = static_cast<std::uint8_t>((uv16 >> 8U) & 0xFFU);
    }
    return vf;
}

// Builds a Limited-Range BT.709 10-bit `P010LE` frame encoding normalized RGB `[0..1]`.
[[nodiscard]] std::shared_ptr<media::VideoFrame> makeP010LimitedRgb(std::uint32_t w,
                                                                    std::uint32_t h,
                                                                    const core::Vec3& rgb) {
    constexpr double kKr = 0.2126;
    constexpr double kKb = 0.0722;
    constexpr double kKg = 1.0 - kKr - kKb;

    const double r = std::clamp(static_cast<double>(rgb.x), 0.0, 1.0);
    const double g = std::clamp(static_cast<double>(rgb.y), 0.0, 1.0);
    const double b = std::clamp(static_cast<double>(rgb.z), 0.0, 1.0);
    const double yNorm = kKr * r + kKg * g + kKb * b;
    const double cbNorm = (b - yNorm) / (2.0 * (1.0 - kKb));
    const double crNorm = (r - yNorm) / (2.0 * (1.0 - kKr));

    const auto toP010Word = [](double code10) -> std::uint16_t {
        const auto c = static_cast<std::uint16_t>(std::clamp(std::llround(code10), 0LL, 1023LL));
        return static_cast<std::uint16_t>(c << 6U);
    };
    const std::uint16_t y16 = toP010Word(64.0 + yNorm * 876.0);
    const std::uint16_t u16 = toP010Word(512.0 + cbNorm * 896.0);
    const std::uint16_t v16 = toP010Word(512.0 + crNorm * 896.0);

    auto vf = std::make_shared<media::VideoFrame>();
    vf->format = media::VideoPixelFormat::P010LE;
    vf->width = w;
    vf->height = h;
    vf->strideY = w * 2U;
    vf->strideUV = w * 2U;
    vf->colorSpace = core::ColorSpace::bt709Limited();
    vf->planeY.resize(static_cast<std::size_t>(vf->strideY) * h);
    for (std::size_t i = 0; i + 1 < vf->planeY.size(); i += 2) {
        vf->planeY[i + 0] = static_cast<std::uint8_t>(y16 & 0xFFU);
        vf->planeY[i + 1] = static_cast<std::uint8_t>((y16 >> 8U) & 0xFFU);
    }
    vf->planeUV.resize(static_cast<std::size_t>(vf->strideUV) * (h / 2U));
    for (std::size_t i = 0; i + 3 < vf->planeUV.size(); i += 4) {
        vf->planeUV[i + 0] = static_cast<std::uint8_t>(u16 & 0xFFU);
        vf->planeUV[i + 1] = static_cast<std::uint8_t>((u16 >> 8U) & 0xFFU);
        vf->planeUV[i + 2] = static_cast<std::uint8_t>(v16 & 0xFFU);
        vf->planeUV[i + 3] = static_cast<std::uint8_t>((v16 >> 8U) & 0xFFU);
    }
    return vf;
}

// Builds a Limited-Range BT.709 8-bit `NV12` gradient frame for Rec.709 bit-identical checks.
[[nodiscard]] std::shared_ptr<media::VideoFrame> makeNv12Pattern(std::uint32_t w, std::uint32_t h) {
    auto vf = std::make_shared<media::VideoFrame>();
    vf->format = media::VideoPixelFormat::NV12;
    vf->width = w;
    vf->height = h;
    vf->strideY = w;
    vf->strideUV = w;
    vf->colorSpace = core::ColorSpace::bt709Limited();
    vf->planeY.resize(static_cast<std::size_t>(w) * h);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            vf->planeY[static_cast<std::size_t>(y) * w + x] =
                static_cast<std::uint8_t>(16U + ((x * 219U) / std::max(1U, w - 1U)));
        }
    }
    vf->planeUV.resize(static_cast<std::size_t>(w) * (h / 2U));
    for (std::uint32_t cy = 0; cy < h / 2U; ++cy) {
        for (std::uint32_t cx = 0; cx < w / 2U; ++cx) {
            const std::size_t off = static_cast<std::size_t>(cy) * w + cx * 2U;
            vf->planeUV[off + 0] =
                static_cast<std::uint8_t>(64U + ((cx * 128U) / std::max(1U, w / 2U - 1U)));
            vf->planeUV[off + 1] =
                static_cast<std::uint8_t>(64U + ((cy * 128U) / std::max(1U, h / 2U - 1U)));
        }
    }
    return vf;
}

struct ShaderAnchorCase {
    core::InputColorProfile profile;
    std::uint16_t grey18Code10;
    std::uint16_t white90Code10;
};

constexpr ShaderAnchorCase kShaderAnchors[] = {
    {core::InputColorProfile::SonySLog3SGamut3, 420U, 598U},
    {core::InputColorProfile::SonySLog3SGamut3Cine, 420U, 598U},
    {core::InputColorProfile::PanasonicVLog, 433U, 602U},
    {core::InputColorProfile::CanonLog2, 407U, 575U},
    {core::InputColorProfile::CanonLog3, 351U, 577U},
    {core::InputColorProfile::ArriLogC3, 400U, 572U},
    {core::InputColorProfile::ArriLogC4, 285U, 428U},
    {core::InputColorProfile::FujifilmFLog, 470U, 705U},
    {core::InputColorProfile::FujifilmFLog2, 400U, 570U},
    {core::InputColorProfile::NikonNLog, 372U, 603U},
    {core::InputColorProfile::DjiDLog, 408U, 586U},
};

TEST(LogColorRenderTest, Rec709FootageStaysExactBitIdenticalOnNv12AndP010) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    // 1. NV12 gradient frame: untouched baseline vs explicit Rec709 / Auto / bypassed log
    const auto nv12 = makeNv12Pattern(128, 72);
    RenderFrameDescriptor baseDesc;
    baseDesc.targetWidth = 128;
    baseDesc.targetHeight = 72;
    LayerRenderItem item;
    item.videoFrame = nv12;
    baseDesc.layers.push_back(item);

    RenderFrameDescriptor rec709Desc = baseDesc;
    rec709Desc.layers[0].inputColor = core::EvaluatedInputColor{core::InputColorProfile::Rec709, 0.0f};

    const auto imgBase = comp.renderToRgba8(baseDesc);
    const auto imgRec709 = comp.renderToRgba8(rec709Desc);
    ASSERT_TRUE(imgBase.hasValue());
    ASSERT_TRUE(imgRec709.hasValue());
    ASSERT_EQ(imgBase->pixels.size(), imgRec709->pixels.size());
    EXPECT_EQ(std::memcmp(imgBase->pixels.data(), imgRec709->pixels.data(), imgBase->pixels.size()), 0);

    // 2. P010 frame: untouched baseline vs explicit Rec709
    const auto p010 = makeP010LimitedRgb(64, 36, core::Vec3{0.37f, 0.61f, 0.24f});
    baseDesc.targetWidth = 64;
    baseDesc.targetHeight = 36;
    baseDesc.layers[0].videoFrame = p010;
    rec709Desc.targetWidth = 64;
    rec709Desc.targetHeight = 36;
    rec709Desc.layers[0].videoFrame = p010;

    const auto p010Base = comp.renderToRgba8(baseDesc);
    const auto p010Rec709 = comp.renderToRgba8(rec709Desc);
    ASSERT_TRUE(p010Base.hasValue());
    ASSERT_TRUE(p010Rec709.hasValue());
    EXPECT_EQ(std::memcmp(p010Base->pixels.data(), p010Rec709->pixels.data(), p010Base->pixels.size()), 0);
}

TEST(LogColorRenderTest, OfficialCodeValuesAndColorPatchesMatchBetweenCpuFormulaAndGpuShader) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    for (const ShaderAnchorCase& tc : kShaderAnchors) {
        const auto& info = core::inputColorProfileInfo(tc.profile);
        SCOPED_TRACE(std::string(info.displayName));

        // Check 18% grey and 90% white official 10-bit code values on GPU
        for (const std::uint16_t code10 : {tc.grey18Code10, tc.white90Code10}) {
            const float norm = static_cast<float>(code10) / 1023.0f;
            const core::Vec3 cpuRgb =
                core::evaluateInputColorTransform(core::Vec3{norm, norm, norm}, tc.profile, 0.0f);

            RenderFrameDescriptor desc;
            desc.targetWidth = 32;
            desc.targetHeight = 32;
            LayerRenderItem layer;
            layer.videoFrame = makeP010NeutralCode10(32, 32, code10);
            layer.inputColor = core::EvaluatedInputColor{tc.profile, 0.0f};
            desc.layers.push_back(std::move(layer));

            const auto gpuImg = comp.renderToRgba8(desc);
            ASSERT_TRUE(gpuImg.hasValue()) << gpuImg.error().message;
            const auto px = gpuImg->pixelAt(16, 16);

            EXPECT_NEAR(static_cast<int>(px[0]), static_cast<int>(std::lround(cpuRgb.x * 255.0f)), 1);
            EXPECT_NEAR(static_cast<int>(px[1]), static_cast<int>(std::lround(cpuRgb.y * 255.0f)), 1);
            EXPECT_NEAR(static_cast<int>(px[2]), static_cast<int>(std::lround(cpuRgb.z * 255.0f)), 1);
            EXPECT_EQ(px[3], 255U);
        }

        // Check chromatic camera-gamut patch + pre-conversion exposure EV (+0.75 EV)
        const core::Vec3 logPatch{
            core::encodeLinearToLogCurve(tc.profile, 0.28f),
            core::encodeLinearToLogCurve(tc.profile, 0.16f),
            core::encodeLinearToLogCurve(tc.profile, 0.10f),
        };
        const core::Vec3 cpuPatch = core::evaluateInputColorTransform(logPatch, tc.profile, 0.75f);

        RenderFrameDescriptor patchDesc;
        patchDesc.targetWidth = 32;
        patchDesc.targetHeight = 32;
        LayerRenderItem patchLayer;
        patchLayer.videoFrame = makeP010LimitedRgb(32, 32, logPatch);
        patchLayer.inputColor = core::EvaluatedInputColor{tc.profile, 0.75f};
        patchDesc.layers.push_back(std::move(patchLayer));

        const auto patchImg = comp.renderToRgba8(patchDesc);
        ASSERT_TRUE(patchImg.hasValue());
        const auto ppx = patchImg->pixelAt(16, 16);
        EXPECT_NEAR(static_cast<int>(ppx[0]), static_cast<int>(std::lround(cpuPatch.x * 255.0f)), 2);
        EXPECT_NEAR(static_cast<int>(ppx[1]), static_cast<int>(std::lround(cpuPatch.y * 255.0f)), 2);
        EXPECT_NEAR(static_cast<int>(ppx[2]), static_cast<int>(std::lround(cpuPatch.z * 255.0f)), 2);
    }
}

TEST(LogColorRenderTest, P010PreservesSubEightBitPrecisionAndRunsBeforeColorGradeAndLut) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    // 1. 10-bit P010 precision: consecutive 10-bit ARRI LogC4 shadow/midtone steps (codes 280..295)
    // With +2.0 EV pre-conversion exposure, 10-bit P010 resolves strictly more distinct levels than
    // an 8-bit NV12 buffer quantized to `code10 >> 2`.
    auto p010Ramp = std::make_shared<media::VideoFrame>();
    p010Ramp->format = media::VideoPixelFormat::P010LE;
    p010Ramp->width = 32;
    p010Ramp->height = 8;
    p010Ramp->strideY = 64;
    p010Ramp->strideUV = 64;
    p010Ramp->colorSpace = core::ColorSpace{
        core::ColorPrimaries::BT709,
        core::TransferCharacteristics::BT709,
        core::MatrixCoefficients::BT709,
        core::ColorRange::Full,
    };
    p010Ramp->planeY.resize(64U * 8U);
    p010Ramp->planeUV.resize(64U * 4U);

    auto nv12Ramp = std::make_shared<media::VideoFrame>();
    nv12Ramp->format = media::VideoPixelFormat::NV12;
    nv12Ramp->width = 32;
    nv12Ramp->height = 8;
    nv12Ramp->strideY = 32;
    nv12Ramp->strideUV = 32;
    nv12Ramp->colorSpace = p010Ramp->colorSpace;
    nv12Ramp->planeY.resize(32U * 8U);
    nv12Ramp->planeUV.assign(32U * 4U, 128U);

    for (std::uint32_t y = 0; y < 8U; ++y) {
        for (std::uint32_t x = 0; x < 32U; ++x) {
            const std::uint16_t code10 = static_cast<std::uint16_t>(260U + x / 2U); // 16 distinct 10-bit codes
            const std::uint16_t y16 = static_cast<std::uint16_t>(code10 << 6U);
            const std::size_t off16 = static_cast<std::size_t>(y) * 64U + x * 2U;
            p010Ramp->planeY[off16 + 0] = static_cast<std::uint8_t>(y16 & 0xFFU);
            p010Ramp->planeY[off16 + 1] = static_cast<std::uint8_t>((y16 >> 8U) & 0xFFU);
            nv12Ramp->planeY[static_cast<std::size_t>(y) * 32U + x] =
                static_cast<std::uint8_t>(code10 >> 2U); // 8-bit collapses 4 codes into 1!
        }
    }
    for (std::size_t i = 0; i + 1 < p010Ramp->planeUV.size(); i += 2) {
        const std::uint16_t mid = static_cast<std::uint16_t>(512U << 6U);
        p010Ramp->planeUV[i + 0] = static_cast<std::uint8_t>(mid & 0xFFU);
        p010Ramp->planeUV[i + 1] = static_cast<std::uint8_t>((mid >> 8U) & 0xFFU);
    }

    RenderFrameDescriptor d10;
    d10.targetWidth = 32;
    d10.targetHeight = 8;
    LayerRenderItem l10;
    l10.videoFrame = p010Ramp;
    l10.inputColor = core::EvaluatedInputColor{core::InputColorProfile::ArriLogC4, 2.0f};
    d10.layers.push_back(l10);

    RenderFrameDescriptor d8 = d10;
    d8.layers[0].videoFrame = nv12Ramp;

    const auto img10 = comp.renderToRgba8(d10);
    const auto img8 = comp.renderToRgba8(d8);
    ASSERT_TRUE(img10.hasValue());
    ASSERT_TRUE(img8.hasValue());

    std::vector<int> unique10;
    std::vector<int> unique8;
    for (std::uint32_t k = 0; k < 16U; ++k) {
        const int v10 = img10->pixelAt(k * 2U, 4U)[0];
        const int v8 = img8->pixelAt(k * 2U, 4U)[0];
        if (unique10.empty() || unique10.back() != v10) unique10.push_back(v10);
        if (unique8.empty() || unique8.back() != v8) unique8.push_back(v8);
    }
    EXPECT_GE(unique10.size(), 12U);
    EXPECT_GT(unique10.size(), unique8.size() + 4U);

    // 2. Pipeline order: Log->Rec.709 runs BEFORE ColorGrade AND `.cube` 3D LUT
    core::CubeLut lut;
    lut.title = "SwapChannelsAndCurve17";
    lut.size = 17U;
    lut.table.resize(17U * 17U * 17U);
    for (std::uint32_t ib = 0; ib < 17U; ++ib) {
        const float b = static_cast<float>(ib) / 16.0f;
        for (std::uint32_t ig = 0; ig < 17U; ++ig) {
            const float g = static_cast<float>(ig) / 16.0f;
            for (std::uint32_t ir = 0; ir < 17U; ++ir) {
                const float r = static_cast<float>(ir) / 16.0f;
                lut.table[(ib * 17U + ig) * 17U + ir] =
                    core::Vec3{std::pow(r, 0.8f) * 0.85f, g * 0.90f + 0.05f, std::pow(b, 1.25f)};
            }
        }
    }
    const auto packedLut = CubeLutCache::packCubeLut(lut, "log_order_lut");
    ASSERT_NE(packedLut, nullptr);

    core::ColorGrade grade;
    grade.enabled = true;
    grade.basic.exposure = 0.65f;
    grade.basic.contrast = 1.35f;
    grade.basic.temperature = 0.25f;
    grade.lut.enabled = true;
    grade.lut.intensity.setStaticValue(1.0f);

    ColorGradeRenderParams cgp;
    cgp.grade = grade;
    cgp.packedLut3D = packedLut;
    cgp.evaluatedLutIntensity = 1.0f;

    // Render A: P010 S-Log3 18% grey (code 420) converted on GPU + ColorGrade + LUT
    RenderFrameDescriptor logPlusGradeDesc;
    logPlusGradeDesc.targetWidth = 32;
    logPlusGradeDesc.targetHeight = 32;
    LayerRenderItem logLayer;
    logLayer.videoFrame = makeP010NeutralCode10(32, 32, 420U);
    logLayer.inputColor = core::EvaluatedInputColor{core::InputColorProfile::SonySLog3SGamut3Cine, 0.0f};
    logLayer.colorGrade = cgp;
    logPlusGradeDesc.layers.push_back(logLayer);

    // Render B: Pre-converted Rec.709 RGB of 18% grey fed into the exact same ColorGrade + LUT
    const float slogGrey = 420.0f / 1023.0f;
    const core::Vec3 rec709Grey = core::evaluateInputColorTransform(
        core::Vec3{slogGrey, slogGrey, slogGrey},
        core::InputColorProfile::SonySLog3SGamut3Cine,
        0.0f);
    RenderFrameDescriptor preConvPlusGradeDesc;
    preConvPlusGradeDesc.targetWidth = 32;
    preConvPlusGradeDesc.targetHeight = 32;
    LayerRenderItem preConvLayer;
    preConvLayer.videoFrame = makeP010LimitedRgb(32, 32, rec709Grey);
    preConvLayer.colorGrade = cgp;
    preConvPlusGradeDesc.layers.push_back(preConvLayer);

    const auto imgLogAndGrade = comp.renderToRgba8(logPlusGradeDesc);
    const auto imgPreAndGrade = comp.renderToRgba8(preConvPlusGradeDesc);
    ASSERT_TRUE(imgLogAndGrade.hasValue());
    ASSERT_TRUE(imgPreAndGrade.hasValue());

    const auto pa = imgLogAndGrade->pixelAt(16, 16);
    const auto pb = imgPreAndGrade->pixelAt(16, 16);
    EXPECT_NEAR(static_cast<int>(pa[0]), static_cast<int>(pb[0]), 2);
    EXPECT_NEAR(static_cast<int>(pa[1]), static_cast<int>(pb[1]), 2);
    EXPECT_NEAR(static_cast<int>(pa[2]), static_cast<int>(pb[2]), 2);
}

} // namespace
} // namespace cutpro::render
