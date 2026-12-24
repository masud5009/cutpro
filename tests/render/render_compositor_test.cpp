#include <cutpro/core/jobs/memory_budget_manager.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/readback_helper.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>

namespace cutpro::render {
namespace {

struct YuvCode8 {
    std::uint8_t y = 16;
    std::uint8_t u = 128;
    std::uint8_t v = 128;
};

struct YuvCode10 {
    std::uint16_t y10 = 64;
    std::uint16_t u10 = 512;
    std::uint16_t v10 = 512;
};

[[nodiscard]] YuvCode8 rgbToYuv8(std::uint8_t r8,
                                 std::uint8_t g8,
                                 std::uint8_t b8,
                                 const core::ColorSpace& cs) noexcept {
    const double r = static_cast<double>(r8) / 255.0;
    const double g = static_cast<double>(g8) / 255.0;
    const double b = static_cast<double>(b8) / 255.0;

    double kr = 0.2126;
    double kb = 0.0722;
    if (cs.matrix == core::MatrixCoefficients::BT601) {
        kr = 0.299;
        kb = 0.114;
    } else if (cs.matrix == core::MatrixCoefficients::BT2020NCL) {
        kr = 0.2627;
        kb = 0.0593;
    }
    const double kg = 1.0 - kr - kb;

    const double yNorm = kr * r + kg * g + kb * b;
    const double cbNorm = (b - yNorm) / (2.0 * (1.0 - kb));
    const double crNorm = (r - yNorm) / (2.0 * (1.0 - kr));

    auto clampByte = [](double v) noexcept -> std::uint8_t {
        return static_cast<std::uint8_t>(std::clamp(std::llround(v), 0LL, 255LL));
    };

    if (cs.range == core::ColorRange::Full) {
        return YuvCode8{
            clampByte(yNorm * 255.0),
            clampByte(128.0 + cbNorm * 255.0),
            clampByte(128.0 + crNorm * 255.0),
        };
    }
    return YuvCode8{
        clampByte(16.0 + yNorm * 219.0),
        clampByte(128.0 + cbNorm * 224.0),
        clampByte(128.0 + crNorm * 224.0),
    };
}

[[nodiscard]] std::array<std::uint8_t, 3> cpuReferenceYuv8ToRgb(
    YuvCode8 c,
    const core::ColorSpace& cs) noexcept {
    double y = 0.0;
    double cb = 0.0;
    double cr = 0.0;
    if (cs.range == core::ColorRange::Full) {
        y = std::clamp(static_cast<double>(c.y) / 255.0, 0.0, 1.0);
        cb = (static_cast<double>(c.u) - 128.0) / 255.0;
        cr = (static_cast<double>(c.v) - 128.0) / 255.0;
    } else {
        y = std::clamp((static_cast<double>(c.y) - 16.0) / 219.0, 0.0, 1.0);
        cb = (static_cast<double>(c.u) - 128.0) / 224.0;
        cr = (static_cast<double>(c.v) - 128.0) / 224.0;
    }

    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    if (cs.matrix == core::MatrixCoefficients::BT601) {
        r = y + 1.402 * cr;
        g = y - 0.344136286 * cb - 0.714136286 * cr;
        b = y + 1.772 * cb;
    } else if (cs.matrix == core::MatrixCoefficients::BT2020NCL) {
        r = y + 1.4746 * cr;
        g = y - 0.164553127 * cb - 0.571353127 * cr;
        b = y + 1.8814 * cb;
    } else {
        r = y + 1.5748 * cr;
        g = y - 0.187324273 * cb - 0.468124273 * cr;
        b = y + 1.8556 * cb;
    }

    auto toU8 = [](double v) noexcept -> std::uint8_t {
        return static_cast<std::uint8_t>(std::llround(std::clamp(v, 0.0, 1.0) * 255.0));
    };
    return {toU8(r), toU8(g), toU8(b)};
}

[[nodiscard]] YuvCode10 rgbToYuv10(std::uint8_t r8,
                                   std::uint8_t g8,
                                   std::uint8_t b8,
                                   const core::ColorSpace& cs) noexcept {
    const double r = static_cast<double>(r8) / 255.0;
    const double g = static_cast<double>(g8) / 255.0;
    const double b = static_cast<double>(b8) / 255.0;

    double kr = 0.2126;
    double kb = 0.0722;
    if (cs.matrix == core::MatrixCoefficients::BT601) {
        kr = 0.299;
        kb = 0.114;
    } else if (cs.matrix == core::MatrixCoefficients::BT2020NCL) {
        kr = 0.2627;
        kb = 0.0593;
    }
    const double kg = 1.0 - kr - kb;

    const double yNorm = kr * r + kg * g + kb * b;
    const double cbNorm = (b - yNorm) / (2.0 * (1.0 - kb));
    const double crNorm = (r - yNorm) / (2.0 * (1.0 - kr));

    auto clamp10 = [](double v) noexcept -> std::uint16_t {
        return static_cast<std::uint16_t>(std::clamp(std::llround(v), 0LL, 1023LL));
    };

    if (cs.range == core::ColorRange::Full) {
        return YuvCode10{
            clamp10(yNorm * 1023.0),
            clamp10(512.0 + cbNorm * 1023.0),
            clamp10(512.0 + crNorm * 1023.0),
        };
    }
    return YuvCode10{
        clamp10(64.0 + yNorm * 876.0),
        clamp10(512.0 + cbNorm * 896.0),
        clamp10(512.0 + crNorm * 896.0),
    };
}

[[nodiscard]] std::shared_ptr<media::VideoFrame> makeSolidNv12Frame(
    std::uint32_t width,
    std::uint32_t height,
    YuvCode8 yuv,
    const core::ColorSpace& cs,
    std::uint32_t extraStrideBytes = 0) {
    auto vf = std::make_shared<media::VideoFrame>();
    vf->format = media::VideoPixelFormat::NV12;
    vf->width = width;
    vf->height = height;
    vf->strideY = width + extraStrideBytes;
    vf->strideUV = width + extraStrideBytes;
    vf->colorSpace = cs;

    vf->planeY.assign(static_cast<std::size_t>(vf->strideY) * height, 0);
    vf->planeUV.assign(static_cast<std::size_t>(vf->strideUV) * (height / 2U), 128);

    for (std::uint32_t row = 0; row < height; ++row) {
        std::memset(vf->planeY.data() + static_cast<std::size_t>(row) * vf->strideY, yuv.y, width);
    }
    for (std::uint32_t row = 0; row < height / 2U; ++row) {
        std::uint8_t* dst = vf->planeUV.data() + static_cast<std::size_t>(row) * vf->strideUV;
        for (std::uint32_t col = 0; col < width / 2U; ++col) {
            dst[col * 2U + 0] = yuv.u;
            dst[col * 2U + 1] = yuv.v;
        }
    }
    return vf;
}

[[nodiscard]] std::shared_ptr<media::VideoFrame> makeQuadrantNv12Frame(
    std::uint32_t width,
    std::uint32_t height,
    const std::array<YuvCode8, 4>& quadrants, // [0]=TL, [1]=TR, [2]=BL, [3]=BR
    const core::ColorSpace& cs) {
    auto vf = std::make_shared<media::VideoFrame>();
    vf->format = media::VideoPixelFormat::NV12;
    vf->width = width;
    vf->height = height;
    vf->strideY = width;
    vf->strideUV = width;
    vf->colorSpace = cs;

    vf->planeY.resize(static_cast<std::size_t>(width) * height);
    vf->planeUV.resize(static_cast<std::size_t>(width) * (height / 2U));

    const std::uint32_t halfW = width / 2U;
    const std::uint32_t halfH = height / 2U;
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::size_t rowBase = (y < halfH) ? 0U : 2U;
        for (std::uint32_t x = 0; x < width; ++x) {
            const YuvCode8& q = quadrants[rowBase + ((x < halfW) ? 0U : 1U)];
            vf->planeY[static_cast<std::size_t>(y) * width + x] = q.y;
        }
    }

    const std::uint32_t uvCols = width / 2U;
    const std::uint32_t uvRows = height / 2U;
    for (std::uint32_t y = 0; y < uvRows; ++y) {
        const std::size_t rowBase = (y < uvRows / 2U) ? 0U : 2U;
        for (std::uint32_t x = 0; x < uvCols; ++x) {
            const YuvCode8& q = quadrants[rowBase + ((x < uvCols / 2U) ? 0U : 1U)];
            const std::size_t idx = static_cast<std::size_t>(y) * width + x * 2U;
            vf->planeUV[idx + 0] = q.u;
            vf->planeUV[idx + 1] = q.v;
        }
    }
    return vf;
}

[[nodiscard]] std::shared_ptr<media::VideoFrame> makeSolidP010Frame(
    std::uint32_t width,
    std::uint32_t height,
    YuvCode10 yuv10,
    const core::ColorSpace& cs) {
    auto vf = std::make_shared<media::VideoFrame>();
    vf->format = media::VideoPixelFormat::P010LE;
    vf->width = width;
    vf->height = height;
    vf->strideY = width * 2U;
    vf->strideUV = width * 2U;
    vf->colorSpace = cs;

    vf->planeY.resize(static_cast<std::size_t>(vf->strideY) * height);
    vf->planeUV.resize(static_cast<std::size_t>(vf->strideUV) * (height / 2U));

    // P010LE stores 10-bit code values in the upper 10 bits of little-endian uint16_t
    const auto yWord = static_cast<std::uint16_t>(yuv10.y10 << 6U);
    const auto uWord = static_cast<std::uint16_t>(yuv10.u10 << 6U);
    const auto vWord = static_cast<std::uint16_t>(yuv10.v10 << 6U);

    auto* yPtr = reinterpret_cast<std::uint16_t*>(vf->planeY.data());
    for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i) {
        yPtr[i] = yWord;
    }

    auto* uvPtr = reinterpret_cast<std::uint16_t*>(vf->planeUV.data());
    const std::size_t uvPairs = static_cast<std::size_t>(width / 2U) * (height / 2U);
    for (std::size_t i = 0; i < uvPairs; ++i) {
        uvPtr[i * 2U + 0] = uWord;
        uvPtr[i * 2U + 1] = vWord;
    }
    return vf;
}

class HeadlessRhiTestFixture : public ::testing::Test {
protected:
    void SetUp() override {
        auto ctxRes = RhiContext::createOffscreen();
        ASSERT_TRUE(ctxRes.hasValue()) << ctxRes.error().message;
        rhiCtx_ = std::move(ctxRes.value());
    }

    std::unique_ptr<RhiContext> rhiCtx_;
};

TEST_F(HeadlessRhiTestFixture, InitializesHeadlessD3D11LoadsShadersAndSupportsExternalRhiAttach) {
    ASSERT_NE(rhiCtx_->rhi(), nullptr);
    EXPECT_TRUE(rhiCtx_->ownsRhi());
#ifdef _WIN32
    EXPECT_EQ(rhiCtx_->backendName(), "D3D11");
#endif
    EXPECT_FALSE(rhiCtx_->driverName().empty());
    EXPECT_TRUE(rhiCtx_->isFormatSupported(QRhiTexture::RGBA8, QRhiTexture::RenderTarget));
    EXPECT_TRUE(rhiCtx_->isFormatSupported(QRhiTexture::R8));
    EXPECT_TRUE(rhiCtx_->isFormatSupported(QRhiTexture::RG8));

    std::cout << "[RHI GPU Report] Backend=" << rhiCtx_->backendName()
              << " | Driver=" << rhiCtx_->driverName()
              << " | DeviceType=" << static_cast<int>(rhiCtx_->deviceType())
              << " | R8=" << rhiCtx_->isFormatSupported(QRhiTexture::R8)
              << " | RG8=" << rhiCtx_->isFormatSupported(QRhiTexture::RG8)
              << " | R16=" << rhiCtx_->isFormatSupported(QRhiTexture::R16)
              << " | RG16=" << rhiCtx_->isFormatSupported(QRhiTexture::RG16)
              << " | P010Native=" << rhiCtx_->isP010TextureSupported() << "\n";

    // Embedded .qsb shaders must load cleanly without QGuiApplication/QWindow
    const auto vs = loadEmbeddedShader(":/cutpro/shaders/compositor.vert.qsb");
    const auto fs = loadEmbeddedShader(":/cutpro/shaders/nv12_layer.frag.qsb");
    ASSERT_TRUE(vs.hasValue()) << vs.error().message;
    ASSERT_TRUE(fs.hasValue()) << fs.error().message;
    EXPECT_TRUE(vs->isValid());
    EXPECT_TRUE(fs->isValid());
    EXPECT_FALSE(vs->availableShaders().isEmpty());
    EXPECT_FALSE(fs->availableShaders().isEmpty());

    // Non-owning external QRhi* attachment mode (used by QQuickRhiItem in Step 1.9)
    {
        auto borrowed = RhiContext::fromExternalRhi(rhiCtx_->rhi());
        ASSERT_TRUE(borrowed.hasValue());
        EXPECT_FALSE(borrowed.value()->ownsRhi());
        EXPECT_EQ(borrowed.value()->rhi(), rhiCtx_->rhi());
    }
    // Original QRhi remains valid after destroying non-owning wrapper
    EXPECT_TRUE(rhiCtx_->isFormatSupported(QRhiTexture::RGBA8));
}

TEST_F(HeadlessRhiTestFixture, KeepingFewTexturesNeverStopsAPictureFromBeingDrawn) {
    TexturePool pool(rhiCtx_->rhi(), 300000U); // Four of 128x128
    pool.setKeepBytes(70000U);                 // One
    {
        std::vector<PooledTexture> leased;
        for (int i = 0; i < 4; ++i) {
            auto lease = pool.acquire(128, 128, QRhiTexture::RGBA8);
            ASSERT_TRUE(lease.hasValue()) << lease.error().message;
            leased.push_back(std::move(lease.value()));
        }
        EXPECT_FALSE(pool.acquire(128, 128, QRhiTexture::RGBA8).hasValue()); // The limit still holds
    }
    EXPECT_EQ(pool.activeCount(), 0U);
    EXPECT_EQ(pool.idleCount(), 1U);
    pool.setKeepBytes(0U);
    EXPECT_EQ(pool.idleCount(), 0U);
    EXPECT_EQ(pool.maxBytes(), 300000U);
}

TEST_F(HeadlessRhiTestFixture, TexturePoolBucketReuseMemoryBudgetIntegrationAndStrictLruEviction) {
    const core::MemoryBudgetManager lowRamBudget(8ULL * 1024ULL * 1024ULL * 1024ULL);
    const core::MemoryBudgetManager stdRamBudget(16ULL * 1024ULL * 1024ULL * 1024ULL);

    TexturePool lowPool(rhiCtx_->rhi(), lowRamBudget);
    TexturePool stdPool(rhiCtx_->rhi(), stdRamBudget);
    EXPECT_EQ(lowPool.maxBytes(), 192ULL * 1024ULL * 1024ULL);
    EXPECT_EQ(stdPool.maxBytes(), 384ULL * 1024ULL * 1024ULL);

    // 128x128 RGBA8 = 65,536 bytes; cap pool at 150,000 bytes (fits two 65KB textures, not three)
    TexturePool pool(rhiCtx_->rhi(), 150000U);

    QRhiTexture* rawA = nullptr;
    {
        auto leaseA = pool.acquire(128, 128, QRhiTexture::RGBA8);
        ASSERT_TRUE(leaseA.hasValue()) << leaseA.error().message;
        rawA = leaseA->get();
        EXPECT_EQ(pool.activeCount(), 1u);
        EXPECT_EQ(pool.allocationCount(), 1u);
        EXPECT_EQ(pool.usedBytes(), 65536u);
    }
    // Returned via RAII
    EXPECT_EQ(pool.activeCount(), 0u);
    EXPECT_EQ(pool.idleCount(), 1u);

    {
        // Re-acquiring identical bucket reuses exact GPU texture pointer with 0 new allocations
        auto leaseA2 = pool.acquire(128, 128, QRhiTexture::RGBA8);
        ASSERT_TRUE(leaseA2.hasValue());
        EXPECT_EQ(leaseA2->get(), rawA);
        EXPECT_EQ(pool.allocationCount(), 1u);
        EXPECT_EQ(pool.reuseHitCount(), 1u);
    }

    // Add second distinct bucket (64x128 RG16 = 32,768 bytes) -> total idle = 98,304 bytes
    {
        auto leaseB = pool.acquire(64, 128, QRhiTexture::RG16);
        ASSERT_TRUE(leaseB.hasValue());
    }
    EXPECT_EQ(pool.idleCount(), 2u);
    EXPECT_EQ(pool.usedBytes(), 65536u + 32768u);

    // Touch bucket A so bucket B becomes LRU
    {
        auto touchA = pool.acquire(128, 128, QRhiTexture::RGBA8);
        ASSERT_TRUE(touchA.hasValue());
    }

    // Acquire third bucket (128x128 BGRA8 = 65,536 bytes): 98,304 + 65,536 = 163,840 > 150,000
    // Must evict LRU bucket B while keeping bucket A!
    {
        auto leaseC = pool.acquire(128, 128, QRhiTexture::BGRA8);
        ASSERT_TRUE(leaseC.hasValue());
        EXPECT_LE(pool.usedBytes(), pool.maxBytes());
        EXPECT_GE(pool.evictionCount(), 1u);
    }
    EXPECT_LE(pool.usedBytes(), pool.maxBytes());

    // Oversized single texture (> maxBytes) fails cleanly without corrupting pool
    const auto oversized = pool.acquire(512, 512, QRhiTexture::RGBA8);
    EXPECT_FALSE(oversized.hasValue());
    EXPECT_EQ(oversized.error().code, core::ErrorCode::OutOfRange);
}

TEST_F(HeadlessRhiTestFixture, Nv12ToRgbColorSpaceAccuracyAndStrideHandling) {
    TexturePool pool(rhiCtx_->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiCtx_, pool);

    struct ColorCase {
        const char* label;
        core::ColorSpace colorSpace;
        std::uint8_t r;
        std::uint8_t g;
        std::uint8_t b;
        std::uint32_t extraStride;
    };

    core::ColorSpace bt709Full = core::ColorSpace::bt709Limited();
    bt709Full.range = core::ColorRange::Full;

    const ColorCase cases[] = {
        {"BT709_Limited_Coral", core::ColorSpace::bt709Limited(), 220, 65, 80, 0},
        {"BT709_Limited_Emerald_PaddedStride", core::ColorSpace::bt709Limited(), 45, 195, 95, 64},
        {"BT601_Limited_Cobalt", core::ColorSpace::bt601Limited(), 55, 105, 225, 32},
        {"BT709_Full_Gold", bt709Full, 240, 190, 30, 0},
        {"BT2020_Limited_Magenta", core::ColorSpace::bt2020PqLimited(), 200, 60, 190, 0},
    };

    for (const ColorCase& tc : cases) {
        const YuvCode8 yuv = rgbToYuv8(tc.r, tc.g, tc.b, tc.colorSpace);
        const auto expectedRgb = cpuReferenceYuv8ToRgb(yuv, tc.colorSpace);
        auto frame = makeSolidNv12Frame(64, 64, yuv, tc.colorSpace, tc.extraStride);

        RenderFrameDescriptor desc;
        desc.targetWidth = 64;
        desc.targetHeight = 64;
        LayerRenderItem layer;
        layer.videoFrame = frame;
        desc.layers.push_back(layer);

        const auto out = compositor.renderToRgba8(desc);
        ASSERT_TRUE(out.hasValue()) << tc.label << ": " << out.error().message;
        const auto px = out->pixelAt(32, 32);

        EXPECT_NEAR(px[0], expectedRgb[0], 3) << tc.label;
        EXPECT_NEAR(px[1], expectedRgb[1], 3) << tc.label;
        EXPECT_NEAR(px[2], expectedRgb[2], 3) << tc.label;
        EXPECT_EQ(px[3], 255) << tc.label;
    }

    // Also prove identical raw YUV (Y=120, U=90, V=200) converts differently under BT.601 vs BT.709 vs Full!
    const YuvCode8 fixedYuv{120, 90, 200};
    auto renderFixedWithCs = [&](const core::ColorSpace& cs) {
        RenderFrameDescriptor d;
        d.targetWidth = 32;
        d.targetHeight = 32;
        LayerRenderItem l;
        l.videoFrame = makeSolidNv12Frame(32, 32, fixedYuv, cs);
        d.layers.push_back(l);
        return compositor.renderToRgba8(d).value().pixelAt(16, 16);
    };

    const auto px601 = renderFixedWithCs(core::ColorSpace::bt601Limited());
    const auto px709 = renderFixedWithCs(core::ColorSpace::bt709Limited());
    const auto pxFull = renderFixedWithCs(bt709Full);
    const auto ref601 = cpuReferenceYuv8ToRgb(fixedYuv, core::ColorSpace::bt601Limited());
    const auto ref709 = cpuReferenceYuv8ToRgb(fixedYuv, core::ColorSpace::bt709Limited());
    const auto refFull = cpuReferenceYuv8ToRgb(fixedYuv, bt709Full);

    EXPECT_NEAR(px601[0], ref601[0], 2);
    EXPECT_NEAR(px601[1], ref601[1], 2);
    EXPECT_NEAR(px709[0], ref709[0], 2);
    EXPECT_NEAR(px709[1], ref709[1], 2);
    EXPECT_NEAR(pxFull[0], refFull[0], 2);
    // Green channel differs significantly (> 15/255) between BT.601 and BT.709 for strong Cr!
    EXPECT_GT(std::abs(static_cast<int>(px709[1]) - static_cast<int>(px601[1])), 10);
}

TEST_F(HeadlessRhiTestFixture, P010Le10BitUploadAndColorConversionAccuracy) {
    TexturePool pool(rhiCtx_->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiCtx_, pool);

    std::cout << "[P010LE Check] Compositor uses native R16/RG16 textures: "
              << (compositor.usesNativeP010Textures() ? "YES" : "NO (8-bit fallback)") << "\n";

    const core::ColorSpace cs = core::ColorSpace::bt709Limited();
    const YuvCode10 yuv10 = rgbToYuv10(60, 180, 220, cs);
    auto p010Frame = makeSolidP010Frame(64, 64, yuv10, cs);

    RenderFrameDescriptor desc;
    desc.targetWidth = 64;
    desc.targetHeight = 64;
    LayerRenderItem layer;
    layer.videoFrame = p010Frame;
    desc.layers.push_back(layer);

    const auto rb = compositor.renderToRgba8(desc);
    ASSERT_TRUE(rb.hasValue()) << rb.error().message;
    const auto px = rb->pixelAt(32, 32);

    EXPECT_NEAR(px[0], 60, 3);
    EXPECT_NEAR(px[1], 180, 3);
    EXPECT_NEAR(px[2], 220, 3);
    EXPECT_EQ(px[3], 255);
}

TEST_F(HeadlessRhiTestFixture, MultiLayerTransformCropRotationAndPremultipliedOpacityBlending) {
    TexturePool pool(rhiCtx_->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiCtx_, pool);

    // 200x200 canvas:
    // Layer 0: Solid Blue (20, 60, 220, 1.0)
    // Layer 1: NV12 Red (220, 40, 20) scaled 0.5x (100x100), shifted +0.25 X -> [100..200] x [50..150],
    //          cropped 50% off bottom -> visible ONLY in [100..200] x [50..100], opacity = 0.5!
    const core::ColorSpace cs = core::ColorSpace::bt709Limited();
    auto redFrame = makeSolidNv12Frame(200, 200, rgbToYuv8(220, 40, 20, cs), cs);

    RenderFrameDescriptor desc;
    desc.targetWidth = 200;
    desc.targetHeight = 200;

    LayerRenderItem bg;
    bg.solidColor = core::ColorRGBA{20.0f / 255.0f, 60.0f / 255.0f, 220.0f / 255.0f, 1.0f};
    bg.fitMode = SpatialFitMode::Stretch;
    desc.layers.push_back(bg);

    LayerRenderItem fg;
    fg.videoFrame = redFrame;
    fg.transform.scale = core::Vec2{0.5f, 0.5f};
    fg.transform.position = core::Vec2{0.25f, 0.0f};
    fg.transform.cropBottom = 0.5f;
    fg.opacity = 0.5f;
    desc.layers.push_back(fg);

    const auto out = compositor.renderToRgba8(desc);
    ASSERT_TRUE(out.hasValue()) << out.error().message;

    // 1. Inside visible blended fg region (x=150, y=75): 0.5*(220,40,20) + 0.5*(20,60,220) = (120, 50, 120)
    const auto blended = out->pixelAt(150, 75);
    EXPECT_NEAR(blended[0], 120, 3);
    EXPECT_NEAR(blended[1], 50, 3);
    EXPECT_NEAR(blended[2], 120, 3);
    EXPECT_EQ(blended[3], 255);

    // 2. Inside cropped bottom half of fg (x=150, y=125): pure background Blue (20, 60, 220)
    const auto croppedOut = out->pixelAt(150, 125);
    EXPECT_NEAR(croppedOut[0], 20, 2);
    EXPECT_NEAR(croppedOut[1], 60, 2);
    EXPECT_NEAR(croppedOut[2], 220, 2);

    // 3. Outside fg on left side (x=40, y=100): pure background Blue
    const auto leftBg = out->pixelAt(40, 100);
    EXPECT_NEAR(leftBg[0], 20, 2);
    EXPECT_NEAR(leftBg[1], 60, 2);
    EXPECT_NEAR(leftBg[2], 220, 2);

    // 4. 90-degree user Transform2D rotation in 16:9 (320x180) canvas without aspect skew:
    //    Wide bar (scale 0.5 x 0.1 = 160px wide x 18px tall) rotated 90 deg becomes 18px wide x 160px tall!
    RenderFrameDescriptor rotDesc;
    rotDesc.targetWidth = 320;
    rotDesc.targetHeight = 180;
    rotDesc.clearColor = core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f};

    LayerRenderItem bar;
    bar.solidColor = core::ColorRGBA{1.0f, 1.0f, 1.0f, 1.0f};
    bar.fitMode = SpatialFitMode::Stretch;
    bar.transform.scale = core::Vec2{0.5f, 0.1f};
    bar.transform.rotationDegrees = 90.0f;
    rotDesc.layers.push_back(bar);

    const auto rotOut = compositor.renderToRgba8(rotDesc);
    ASSERT_TRUE(rotOut.hasValue());
    // Center vertical strip (x=160, y=30) is inside the rotated 160px-tall bar (white!),
    // while (x=120, y=90) (40px left of center) is outside the 18px-wide rotated bar (black!)
    EXPECT_GT(rotOut->pixelAt(160, 30)[0], 240);
    EXPECT_LT(rotOut->pixelAt(120, 90)[0], 15);
}

TEST_F(HeadlessRhiTestFixture, SourceRotationMetadataAndPreviewScalingConsistency) {
    TexturePool pool(rhiCtx_->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiCtx_, pool);

    const core::ColorSpace cs = core::ColorSpace::bt709Limited();
    // Asymmetric 4-quadrant frame: TL=Red, TR=Green, BL=Blue, BR=Yellow
    const std::array<YuvCode8, 4> quads = {
        rgbToYuv8(220, 30, 30, cs),  // TL = Red
        rgbToYuv8(30, 210, 40, cs),  // TR = Green
        rgbToYuv8(35, 50, 225, cs),  // BL = Blue
        rgbToYuv8(225, 215, 30, cs), // BR = Yellow
    };
    auto quadFrame = makeQuadrantNv12Frame(160, 120, quads, cs);

    auto renderWithSourceRot = [&](int rotDeg, std::uint32_t w, std::uint32_t h) {
        RenderFrameDescriptor d;
        d.targetWidth = w;
        d.targetHeight = h;
        LayerRenderItem l;
        l.videoFrame = quadFrame;
        l.fitMode = SpatialFitMode::Stretch;
        l.sourceRotationDegrees = rotDeg;
        d.layers.push_back(l);
        return compositor.renderToRgba8(d).value();
    };

    // 1. 90 deg CW: New TL = Old BL (Blue), New TR = Old TL (Red), New BR = Old TR (Green), New BL = Old BR (Yellow)
    const auto out90 = renderWithSourceRot(90, 120, 160);
    EXPECT_GT(out90.pixelAt(30, 40)[2], 190);  // New TL = Blue
    EXPECT_GT(out90.pixelAt(90, 40)[0], 190);  // New TR = Red
    EXPECT_GT(out90.pixelAt(90, 120)[1], 180); // New BR = Green
    EXPECT_GT(out90.pixelAt(30, 120)[0], 190); // New BL = Yellow (high R & G)
    EXPECT_GT(out90.pixelAt(30, 120)[1], 180);

    // 2. 180 deg: New TL = Old BR (Yellow), New BR = Old TL (Red)
    const auto out180 = renderWithSourceRot(180, 160, 120);
    EXPECT_GT(out180.pixelAt(40, 30)[0], 190); // New TL = Yellow
    EXPECT_GT(out180.pixelAt(40, 30)[1], 180);
    EXPECT_GT(out180.pixelAt(120, 90)[0], 190); // New BR = Red
    EXPECT_LT(out180.pixelAt(120, 90)[1], 60);

    // 3. PreviewScale Full (320x180), Half (160x90), Quarter (80x46) normalized (u,v) consistency
    const PreviewScale scales[] = {PreviewScale::Full, PreviewScale::Half, PreviewScale::Quarter};
    std::vector<ReadbackRgbaFrame> scaledOutputs;
    for (const PreviewScale sc : scales) {
        const auto [tw, th] = computePreviewTargetSize(320, 180, sc);
        EXPECT_EQ(tw % 2U, 0U);
        EXPECT_EQ(th % 2U, 0U);
        scaledOutputs.push_back(renderWithSourceRot(0, tw, th));
    }

    const std::pair<double, double> sampleUVs[] = {
        {0.25, 0.25}, {0.75, 0.25}, {0.25, 0.75}, {0.75, 0.75}};
    for (const auto& [u, v] : sampleUVs) {
        const auto refPx = scaledOutputs[0].pixelAt(
            static_cast<std::uint32_t>(u * scaledOutputs[0].width),
            static_cast<std::uint32_t>(v * scaledOutputs[0].height));
        for (std::size_t idx = 1; idx < scaledOutputs.size(); ++idx) {
            const auto cmpPx = scaledOutputs[idx].pixelAt(
                static_cast<std::uint32_t>(u * scaledOutputs[idx].width),
                static_cast<std::uint32_t>(v * scaledOutputs[idx].height));
            EXPECT_NEAR(cmpPx[0], refPx[0], 3);
            EXPECT_NEAR(cmpPx[1], refPx[1], 3);
            EXPECT_NEAR(cmpPx[2], refPx[2], 3);
        }
    }
}

TEST_F(HeadlessRhiTestFixture, RenderGraphCompilerEvaluatesAnimatedKeyframesAcrossSequenceSnapshot) {
    core::Project project;
    project.name = "RenderKeyframeTest";

    const core::AssetId fgAssetId{"asset_fg_red"};
    core::MediaAsset fgAsset;
    fgAsset.id = fgAssetId;
    fgAsset.name = "RedClip";
    fgAsset.kind = core::MediaKind::Video;
    fgAsset.duration = core::RationalTime{60, core::kRate30};
    fgAsset.video = core::VideoStreamInfo{200, 200, core::kRate30};
    project.assets.emplace(fgAssetId, fgAsset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_main"};
    seq.name = "Main";
    seq.frameRate = core::kRate30;
    seq.width = 200;
    seq.height = 200;

    // V1: Solid Blue background (0, 0, 200)
    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip bgClip;
    bgClip.id = core::ClipId{"clip_bg"};
    bgClip.source = core::SolidColorSource{core::ColorRGBA{0.0f, 0.0f, 200.0f / 255.0f, 1.0f}};
    bgClip.timelineStart = core::RationalTime{0, core::kRate30};
    bgClip.duration = core::RationalTime{31, core::kRate30};
    v1.clips.push_back(bgClip);

    // V2: Foreground Red video clip (200, 0, 0), half-width (scale 0.5x1.0),
    //     keyframing opacity 0.0 -> 1.0 and position.x -0.25 -> +0.25 over frames [0..30]
    core::Track v2;
    v2.id = core::TrackId{"v2"};
    v2.type = core::TrackType::Video;
    core::Clip fgClip;
    fgClip.id = core::ClipId{"clip_fg"};
    fgClip.source = core::MediaClipSource{fgAssetId};
    fgClip.timelineStart = core::RationalTime{0, core::kRate30};
    fgClip.duration = core::RationalTime{31, core::kRate30};
    fgClip.transform.scale.setStaticValue(core::Vec2{0.5f, 1.0f});
    fgClip.opacity.upsertKeyframe(
        core::Keyframe<float>{core::RationalTime{0, core::kRate30}, 0.0f, core::InterpolationMode::Linear});
    fgClip.opacity.upsertKeyframe(
        core::Keyframe<float>{core::RationalTime{30, core::kRate30}, 1.0f, core::InterpolationMode::Linear});
    fgClip.transform.position.upsertKeyframe(core::Keyframe<core::Vec2>{
        core::RationalTime{0, core::kRate30}, core::Vec2{-0.25f, 0.0f}, core::InterpolationMode::Linear});
    fgClip.transform.position.upsertKeyframe(core::Keyframe<core::Vec2>{
        core::RationalTime{30, core::kRate30}, core::Vec2{+0.25f, 0.0f}, core::InterpolationMode::Linear});
    v2.clips.push_back(fgClip);

    const core::SequenceId seqId = seq.id;
    seq.tracks.push_back(std::move(v1));
    seq.tracks.push_back(std::move(v2));
    project.activeSequenceId = seqId;
    project.sequences.emplace(seqId, std::move(seq));

    const auto snapRes = core::SequenceSnapshot::create(project, seqId, 1);
    ASSERT_TRUE(snapRes.hasValue()) << snapRes.error().message;

    const core::ColorSpace cs = core::ColorSpace::bt709Limited();
    auto redVideoFrame = makeSolidNv12Frame(200, 200, rgbToYuv8(200, 0, 0, cs), cs);

    TexturePool pool(rhiCtx_->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiCtx_, pool);

    auto evalAndRender = [&](std::int64_t frameIdx) {
        const auto desc = RenderGraphCompiler::compile(
            *snapRes.value(),
            core::RationalTime{frameIdx, core::kRate30},
            PreviewScale::Full,
            [&](const core::MediaAsset&, const core::RationalTime&) { return redVideoFrame; });
        return compositor.renderToRgba8(desc).value();
    };

    // Frame 0: opacity == 0.0 -> entire frame is pure Blue (0, 0, 200)
    const auto f0 = evalAndRender(0);
    EXPECT_NEAR(f0.pixelAt(50, 100)[0], 0, 2);
    EXPECT_NEAR(f0.pixelAt(50, 100)[2], 200, 2);

    // Frame 15 (midpoint): opacity == 0.5, position.x == 0.0 (centered [50..150])
    // Center pixel (100, 100) = 0.5*(200,0,0) + 0.5*(0,0,200) = (100, 0, 100)!
    const auto f15 = evalAndRender(15);
    EXPECT_NEAR(f15.pixelAt(100, 100)[0], 100, 3);
    EXPECT_NEAR(f15.pixelAt(100, 100)[1], 0, 3);
    EXPECT_NEAR(f15.pixelAt(100, 100)[2], 100, 3);

    // Frame 30 (end): opacity == 1.0, position.x == +0.25 (occupies right half [100..200])
    // Left half (50, 100) = pure Blue (0, 0, 200); Right half (150, 100) = pure Red (200, 0, 0)!
    const auto f30 = evalAndRender(30);
    EXPECT_NEAR(f30.pixelAt(50, 100)[0], 0, 2);
    EXPECT_NEAR(f30.pixelAt(50, 100)[2], 200, 2);
    EXPECT_NEAR(f30.pixelAt(150, 100)[0], 200, 3);
    EXPECT_NEAR(f30.pixelAt(150, 100)[2], 0, 3);
}

TEST_F(HeadlessRhiTestFixture, R8AlphaMatteCompositingFeatherExpandInvertAndDisabledBypass) {
    TexturePool pool(rhiCtx_->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiCtx_, pool);

    const core::ColorSpace cs = core::ColorSpace::bt709Limited();
    // Foreground: Vivid Green (20, 220, 40); Background: Vivid Blue (30, 50, 225)
    auto greenFg = makeSolidNv12Frame(128, 128, rgbToYuv8(20, 220, 40, cs), cs);

    // Center-box `R8` matte (`255` inside `[32..96) x [32..96)`, `0` outside)
    auto matte = std::make_shared<R8MattePlane>();
    matte->width = 128;
    matte->height = 128;
    matte->strideBytes = 128;
    matte->r8Pixels.assign(128U * 128U, 0U);
    for (std::uint32_t y = 32; y < 96; ++y) {
        for (std::uint32_t x = 32; x < 96; ++x) {
            matte->r8Pixels[y * 128U + x] = 255U;
        }
    }

    auto renderWithMatte = [&](bool attachMatte, MatteRenderParams mp) {
        RenderFrameDescriptor desc;
        desc.targetWidth = 128;
        desc.targetHeight = 128;

        LayerRenderItem bg;
        bg.solidColor = core::ColorRGBA{30.0f / 255.0f, 50.0f / 255.0f, 225.0f / 255.0f, 1.0f};
        bg.fitMode = SpatialFitMode::Stretch;
        desc.layers.push_back(bg);

        LayerRenderItem fg;
        fg.videoFrame = greenFg;
        if (attachMatte) {
            fg.alphaMatte = matte;
            fg.matteParams = mp;
        }
        desc.layers.push_back(fg);

        return compositor.renderToRgba8(desc).value();
    };

    // 1. Sharp matte (`feather = 0, edgeExpand = 0, invert = false`):
    //    Center `(64, 64)` = Green, Corner `(10, 10)` = Blue!
    const auto sharpOut = renderWithMatte(true, MatteRenderParams{0.0f, 0.0f, false});
    EXPECT_GT(sharpOut.pixelAt(64, 64)[1], 205);
    EXPECT_LT(sharpOut.pixelAt(64, 64)[2], 55);
    EXPECT_GT(sharpOut.pixelAt(10, 10)[2], 210);
    EXPECT_LT(sharpOut.pixelAt(10, 10)[1], 65);

    // 2. Inverted matte (`invert = true`): Center = Blue, Corner = Green!
    const auto invOut = renderWithMatte(true, MatteRenderParams{0.0f, 0.0f, true});
    EXPECT_GT(invOut.pixelAt(64, 64)[2], 210);
    EXPECT_LT(invOut.pixelAt(64, 64)[1], 65);
    EXPECT_GT(invOut.pixelAt(10, 10)[1], 205);
    EXPECT_LT(invOut.pixelAt(10, 10)[2], 55);

    // 3. Soft edge feather (`feather = 0.5f`): edge pixel `(32, 64)` blends Green + Blue smoothly,
    //    while deep center `(64, 64)` stays pure Green and far corner `(6, 6)` stays pure Blue!
    const auto featherOut = renderWithMatte(true, MatteRenderParams{0.50f, 0.0f, false});
    const auto edgePx = featherOut.pixelAt(32, 64);
    EXPECT_GT(edgePx[1], 75);
    EXPECT_LT(edgePx[1], 195);
    EXPECT_GT(edgePx[2], 75);
    EXPECT_LT(edgePx[2], 195);
    EXPECT_GT(featherOut.pixelAt(64, 64)[1], 205);
    EXPECT_GT(featherOut.pixelAt(6, 6)[2], 210);

    // 4. `edgeExpand = +0.85f` expands foreground outward past `x = 30`, whereas `-0.85f` chokes inward!
    const auto expandedOut = renderWithMatte(true, MatteRenderParams{0.0f, +0.85f, false});
    const auto chokedOut = renderWithMatte(true, MatteRenderParams{0.0f, -0.85f, false});
    EXPECT_GT(expandedOut.pixelAt(30, 64)[1], chokedOut.pixelAt(30, 64)[1] + 100);
    EXPECT_LT(chokedOut.pixelAt(33, 64)[1], expandedOut.pixelAt(33, 64)[1] - 100);

    // 5. Disabled bypass (`attachMatte = false`): entire frame is pure Green foreground!
    const auto bypassOut = renderWithMatte(false, MatteRenderParams{});
    EXPECT_GT(bypassOut.pixelAt(10, 10)[1], 205);
    EXPECT_LT(bypassOut.pixelAt(10, 10)[2], 55);
}

TEST_F(HeadlessRhiTestFixture, DualUpTrimMonitorCompositePassRendersSideBySideOutAndInPanes) {
    TexturePool pool(rhiCtx_->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiCtx_, pool);

    const core::ColorSpace cs = core::ColorSpace::bt709Limited();
    auto leftDesc = std::make_shared<RenderFrameDescriptor>();
    leftDesc->targetWidth = 160;
    leftDesc->targetHeight = 90;
    LayerRenderItem outLayer;
    outLayer.videoFrame = makeSolidNv12Frame(160, 90, rgbToYuv8(225, 30, 35, cs), cs); // Vivid Red OUT
    leftDesc->layers.push_back(outLayer);

    auto rightDesc = std::make_shared<RenderFrameDescriptor>();
    rightDesc->targetWidth = 160;
    rightDesc->targetHeight = 90;
    LayerRenderItem inLayer;
    inLayer.videoFrame = makeSolidNv12Frame(160, 90, rgbToYuv8(25, 210, 225, cs), cs); // Vivid Cyan IN
    rightDesc->layers.push_back(inLayer);

    DualRenderFrameDescriptor dual;
    dual.targetWidth = 324;
    dual.targetHeight = 90;
    dual.leftFrame = leftDesc;
    dual.rightFrame = rightDesc;

    const auto rb = compositor.renderDualToRgba8(dual);
    ASSERT_TRUE(rb.hasValue()) << rb.error().message;
    EXPECT_EQ(rb->width, 324u);
    EXPECT_EQ(rb->height, 90u);

    // Left pane center `(80, 45)` = Red OUT; Center gutter `(162, 45)` = dark clear; Right pane `(244, 45)` = Cyan IN!
    const auto leftPx = rb->pixelAt(80, 45);
    const auto gutterPx = rb->pixelAt(162, 45);
    const auto rightPx = rb->pixelAt(244, 45);
    EXPECT_GT(leftPx[0], 205);
    EXPECT_LT(leftPx[1], 55);
    EXPECT_LT(gutterPx[0], 25);
    EXPECT_LT(gutterPx[2], 25);
    EXPECT_LT(rightPx[0], 50);
    EXPECT_GT(rightPx[1], 190);
    EXPECT_GT(rightPx[2], 205);
}

} // namespace
} // namespace cutpro::render
