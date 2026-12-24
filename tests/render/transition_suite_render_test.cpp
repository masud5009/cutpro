#include <cutpro/core/model/project.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/passes/luma_matte_cache.h>
#include <cutpro/render/rhi/readback_helper.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <QtCore/QString>
#include <QtGui/QImage>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cutpro::render {
namespace {

constexpr std::uint32_t kW = 200;
constexpr std::uint32_t kH = 120;

using Rgb = std::array<int, 3>;

[[nodiscard]] LayerRenderItem makePicture(const std::function<Rgb(std::uint32_t, std::uint32_t)>& f) {
    auto img = std::make_shared<RgbaImageFrame>();
    img->width = kW;
    img->height = kH;
    img->strideBytes = kW * 4U;
    img->referenceCanvasWidth = static_cast<float>(kW);
    img->referenceCanvasHeight = static_cast<float>(kH);
    img->premulRgbaPixels.resize(static_cast<std::size_t>(img->strideBytes) * kH, 255);
    for (std::uint32_t y = 0; y < kH; ++y) {
        for (std::uint32_t x = 0; x < kW; ++x) {
            const Rgb c = f(x, y);
            for (std::size_t i = 0; i < 3; ++i) {
                img->premulRgbaPixels[(static_cast<std::size_t>(y) * kW + x) * 4U + i] =
                    static_cast<std::uint8_t>(c[i]);
            }
        }
    }
    LayerRenderItem item;
    item.rgbaFrame = std::move(img);
    item.fitMode = SpatialFitMode::Stretch;
    return item;
}

// Two busy, asymmetric pictures so any movement, mirror or swap changes pixels. Never dark.
[[nodiscard]] LayerRenderItem pictureA() {
    return makePicture([](std::uint32_t x, std::uint32_t y) -> Rgb {
        const int check = ((x / 20U + y / 20U) % 2U == 0U) ? 60 : 0;
        return {195 + check, 40 + static_cast<int>(x) / 4, 40 + static_cast<int>(y) / 4};
    });
}
[[nodiscard]] LayerRenderItem pictureB() {
    return makePicture([](std::uint32_t x, std::uint32_t y) -> Rgb {
        const int stripe = ((x + 2U * y) % 48U < 24U) ? 60 : 0;
        return {40 + static_cast<int>(y) / 4, 60 + static_cast<int>(x) / 3, 195 + stripe};
    });
}
[[nodiscard]] LayerRenderItem solid(int r, int g, int b) {
    return makePicture([=](std::uint32_t, std::uint32_t) -> Rgb { return {r, g, b}; });
}

[[nodiscard]] std::array<int, 4> px(const ReadbackRgbaFrame& img, std::uint32_t x, std::uint32_t y) {
    const std::size_t off = static_cast<std::size_t>(y) * img.strideBytes + x * 4ULL;
    return {img.pixels[off], img.pixels[off + 1], img.pixels[off + 2], img.pixels[off + 3]};
}
[[nodiscard]] bool isRed(const std::array<int, 4>& p) { return p[0] > 200 && p[2] < 50; }
[[nodiscard]] bool isBlue(const std::array<int, 4>& p) { return p[2] > 200 && p[0] < 50; }
[[nodiscard]] bool isEmpty(const std::array<int, 4>& p) { return p[0] + p[1] + p[2] < 12; }

[[nodiscard]] double meanAbsDiff(const ReadbackRgbaFrame& a, const ReadbackRgbaFrame& b) {
    double sum = 0.0;
    for (std::uint32_t y = 0; y < kH; ++y) {
        for (std::uint32_t x = 0; x < kW; ++x) {
            const auto pa = px(a, x, y);
            const auto pb = px(b, x, y);
            for (std::size_t i = 0; i < 3; ++i) sum += std::abs(pa[i] - pb[i]);
        }
    }
    return sum / (3.0 * kW * kH);
}
[[nodiscard]] int maxAbsDiff(const ReadbackRgbaFrame& a, const ReadbackRgbaFrame& b) {
    int worst = 0;
    for (std::uint32_t y = 0; y < kH; ++y) {
        for (std::uint32_t x = 0; x < kW; ++x) {
            const auto pa = px(a, x, y);
            const auto pb = px(b, x, y);
            for (std::size_t i = 0; i < 4; ++i) worst = std::max(worst, std::abs(pa[i] - pb[i]));
        }
    }
    return worst;
}

class TransitionSuiteRenderTest : public ::testing::Test {
protected:
    void SetUp() override {
        auto rhiRes = RhiContext::createOffscreen();
        ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
        rhi_ = std::move(rhiRes.value());
        pool_ = std::make_unique<TexturePool>(rhi_->rhi(), 64ULL * 1024ULL * 1024ULL);
        compositor_ = std::make_unique<Compositor>(*rhi_, *pool_);
        dir_ = std::filesystem::temp_directory_path() /
               ("cutpro_transition_render_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir_);
    }
    void TearDown() override {
        compositor_.reset();
        pool_.reset();
        rhi_.reset();
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }

    [[nodiscard]] ReadbackRgbaFrame renderLayer(LayerRenderItem item) {
        RenderFrameDescriptor desc;
        desc.targetWidth = kW;
        desc.targetHeight = kH;
        desc.layers.push_back(std::move(item));
        auto res = compositor_->renderToRgba8(desc);
        EXPECT_TRUE(res.hasValue()) << (res.hasValue() ? "" : res.error().message);
        return res.hasValue() ? std::move(res.value()) : ReadbackRgbaFrame{};
    }

    // Renders with the catalog defaults of `slug`, optionally tweaked by `edit`.
    [[nodiscard]] ReadbackRgbaFrame render(
        const std::string& slug,
        float u,
        std::vector<LayerRenderItem> out,
        std::vector<LayerRenderItem> in,
        const std::function<void(TransitionSubPass&)>& edit = {}) {
        const auto* spec = core::TransitionCatalog::findTransition(slug);
        EXPECT_NE(spec, nullptr) << slug;
        auto sub = std::make_shared<TransitionSubPass>();
        sub->shaderMode = spec->shaderMode;
        sub->progress01 = u;
        sub->softness = spec->defaultSoftness;
        sub->blurRadius = spec->defaultBlurRadius;
        sub->zoomFactor = spec->defaultZoomFactor;
        sub->directionAngleDegrees = spec->defaultDirectionAngle;
        sub->outgoingLayers = std::move(out);
        sub->incomingLayers = std::move(in);
        if (edit) edit(*sub);
        LayerRenderItem item;
        item.transitionPass = std::move(sub);
        item.fitMode = SpatialFitMode::Stretch;
        return renderLayer(std::move(item));
    }

    [[nodiscard]] std::filesystem::path writeImage(const char* name, const QImage& img) const {
        const auto path = dir_ / name;
        EXPECT_TRUE(img.save(QString::fromStdWString(path.wstring())));
        return path;
    }
    // Bright on the LEFT, so it cannot be mistaken for the built-in left-to-right fallback
    [[nodiscard]] static QImage rampImage(int w = 256, int h = 16) {
        QImage img(w, h, QImage::Format_Grayscale8);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) img.scanLine(y)[x] = static_cast<uchar>(255 - 255 * x / (w - 1));
        }
        return img;
    }

    std::unique_ptr<RhiContext> rhi_;
    std::unique_ptr<TexturePool> pool_;
    std::unique_ptr<Compositor> compositor_;
    std::filesystem::path dir_;
};

TEST_F(TransitionSuiteRenderTest, EveryTransitionHasExactEndpointsAndAnActiveValidMidpoint) {
    const LayerRenderItem a = pictureA();
    const LayerRenderItem b = pictureB();
    const auto refA = renderLayer(a);
    const auto refB = renderLayer(b);

    for (const auto& spec : core::TransitionCatalog::builtInTransitions()) {
        SCOPED_TRACE(spec.id);
        EXPECT_LE(maxAbsDiff(render(spec.id, 0.0f, {a}, {b}), refA), 2);
        EXPECT_LE(maxAbsDiff(render(spec.id, 1.0f, {a}, {b}), refB), 2);

        // Continuous next to the ends too, not only because of an endpoint special case
        EXPECT_LT(meanAbsDiff(render(spec.id, 0.004f, {a}, {b}), refA), 6.0);
        EXPECT_LT(meanAbsDiff(render(spec.id, 0.996f, {a}, {b}), refB), 6.0);

        const auto mid = render(spec.id, 0.5f, {a}, {b});
        EXPECT_GT(meanAbsDiff(mid, refA), 8.0);
        EXPECT_GT(meanAbsDiff(mid, refB), 8.0);

        // A NaN or Inf reaches an RGBA8 target as 0 (or full) in every channel, alpha included. The
        // sources are opaque and never dark, so outside the cases that show empty space or
        // darken on purpose every pixel must stay opaque and lit.
        const bool showsEmptySpace = spec.category == core::TransitionCategory::ThreeD;
        const bool darkens = spec.id == "dip_to_black";
        for (const float u : {0.13f, 0.31f, 0.5f, 0.69f, 0.87f}) {
            const auto img = render(spec.id, u, {a}, {b});
            int bad = 0;
            for (std::uint32_t y = 0; y < kH; ++y) {
                for (std::uint32_t x = 0; x < kW; ++x) {
                    const auto p = px(img, x, y);
                    bad += (p[3] < 253) ? 1 : 0;
                    bad += (!showsEmptySpace && !darkens && p[0] + p[1] + p[2] < 60) ? 1 : 0;
                }
            }
            EXPECT_EQ(bad, 0) << "u=" << u;
        }
    }
}

TEST_F(TransitionSuiteRenderTest, SingleClipInAndOutWorkForEveryTransition) {
    const LayerRenderItem a = pictureA();
    const auto refA = renderLayer(a);
    for (const auto& spec : core::TransitionCatalog::builtInTransitions()) {
        SCOPED_TRACE(spec.id);
        // Out: the clip leaves to nothing. In: it arrives from nothing.
        EXPECT_LE(maxAbsDiff(render(spec.id, 0.0f, {a}, {}), refA), 2);
        EXPECT_TRUE(isEmpty(px(render(spec.id, 1.0f, {a}, {}), 100, 60)));
        EXPECT_TRUE(isEmpty(px(render(spec.id, 0.0f, {}, {a}), 100, 60)));
        EXPECT_LE(maxAbsDiff(render(spec.id, 1.0f, {}, {a}), refA), 2);
        EXPECT_GT(meanAbsDiff(render(spec.id, 0.5f, {}, {a}), refA), 8.0);
    }
}

TEST_F(TransitionSuiteRenderTest, ShapeSplitAndSlideGeometry) {
    const LayerRenderItem red = solid(255, 0, 0);
    const LayerRenderItem blue = solid(0, 0, 255);

    // Doors: incoming shows through the middle gap, outgoing is still at the edges
    const auto h = render("split_horizontal", 0.5f, {red}, {blue});
    EXPECT_TRUE(isBlue(px(h, 100, 10)));
    EXPECT_TRUE(isBlue(px(h, 100, 110)));
    EXPECT_TRUE(isRed(px(h, 10, 60)));
    EXPECT_TRUE(isRed(px(h, 190, 60)));
    const auto v = render("split_vertical", 0.5f, {red}, {blue});
    EXPECT_TRUE(isBlue(px(v, 10, 60)));
    EXPECT_TRUE(isBlue(px(v, 190, 60)));
    EXPECT_TRUE(isRed(px(v, 100, 6)));
    EXPECT_TRUE(isRed(px(v, 100, 114)));
    // Inverted: incoming doors close in from the edges
    const auto closing =
        render("split_horizontal", 0.5f, {red}, {blue}, [](auto& s) { s.invert = true; });
    EXPECT_TRUE(isRed(px(closing, 100, 60)));
    EXPECT_TRUE(isBlue(px(closing, 10, 60)));

    for (const char* id : {"iris_circle", "wipe_diamond"}) {
        SCOPED_TRACE(id);
        const auto iris = render(id, 0.5f, {red}, {blue});
        EXPECT_TRUE(isBlue(px(iris, 100, 60)));
        for (const std::uint32_t x : {3U, 196U}) {
            for (const std::uint32_t y : {3U, 116U}) EXPECT_TRUE(isRed(px(iris, x, y)));
        }
        const auto inv = render(id, 0.5f, {red}, {blue}, [](auto& s) { s.invert = true; });
        EXPECT_TRUE(isRed(px(inv, 100, 60)));
        EXPECT_TRUE(isBlue(px(inv, 3, 3)));
    }
    // The iris is round in pixels, not stretched with the 5:3 frame
    const auto small = render("iris_circle", 0.3f, {red}, {blue});
    EXPECT_TRUE(isBlue(px(small, 100, 60 - 25)));
    EXPECT_TRUE(isBlue(px(small, 100 - 25, 60)));
    EXPECT_TRUE(isRed(px(small, 100, 60 - 50)));
    EXPECT_TRUE(isRed(px(small, 100 - 50, 60)));

    const auto diag = render("wipe_diagonal", 0.5f, {red}, {blue});
    EXPECT_TRUE(isBlue(px(diag, 5, 5)));
    EXPECT_TRUE(isRed(px(diag, 194, 114)));
    const auto diagBack = render(
        "wipe_diagonal", 0.5f, {red}, {blue}, [](auto& s) { s.directionAngleDegrees = 225.0f; });
    EXPECT_TRUE(isRed(px(diagBack, 5, 5)));
    EXPECT_TRUE(isBlue(px(diagBack, 194, 114)));

    EXPECT_TRUE(isBlue(px(render("slide_up", 0.5f, {red}, {blue}), 100, 110)));
    EXPECT_TRUE(isBlue(px(render("slide_down", 0.5f, {red}, {blue}), 100, 10)));
    EXPECT_TRUE(isBlue(px(render("whip_pan_left", 0.55f, {red}, {blue}), 190, 60)));
    EXPECT_TRUE(isBlue(px(render("whip_pan_right", 0.55f, {red}, {blue}), 10, 60)));
    // Default push direction is up; pull-in enters from the right
    EXPECT_TRUE(isBlue(px(render("motion_push_blur", 0.5f, {red}, {blue}), 100, 112)));
    EXPECT_TRUE(isBlue(px(render("motion_pull_in", 0.5f, {red}, {blue}), 192, 60)));

    // Clockwise and counter-clockwise are mirror images: a marker in the top-right corner of the
    // outgoing picture moves down for one and left for the other
    const LayerRenderItem marker = makePicture([](std::uint32_t x, std::uint32_t y) -> Rgb {
        return (x >= 100U && y < 60U) ? Rgb{255, 0, 0} : Rgb{0, 255, 0};
    });
    const auto still = [](TransitionSubPass& s) {
        s.blurRadius = 0.0f;
        s.zoomFactor = 1.1f;
    };
    const float quarter = 0.3f; // 38 degrees of outgoing rotation
    EXPECT_TRUE(isRed(px(render("spin_cw", quarter, {marker}, {marker}, still), 150, 65)));
    EXPECT_FALSE(isRed(px(render("spin_ccw", quarter, {marker}, {marker}, still), 150, 65)));
    EXPECT_TRUE(isRed(px(render("spin_ccw", quarter, {marker}, {marker}, still), 95, 20)));
}

TEST_F(TransitionSuiteRenderTest, FlashGlitchTintAndDeterminism) {
    const LayerRenderItem a = pictureA();
    const LayerRenderItem b = pictureB();

    const auto flash = render("camera_flash", 0.5f, {a}, {b});
    for (const std::uint32_t x : {20U, 100U, 180U}) {
        const auto p = px(flash, x, 60);
        EXPECT_GT(std::min({p[0], p[1], p[2]}), 225);
    }
    const auto amber = px(render("camera_flash", 0.5f, {a}, {b},
                                 [](auto& s) { s.colorTint = {1.0f, 0.5f, 0.0f, 1.0f}; }),
                          100, 60);
    EXPECT_GT(amber[0], 220);
    EXPECT_LT(amber[2], amber[1]);

    // Channel separation: a white bar on black gets coloured fringes from the glitch
    const LayerRenderItem bar = makePicture([](std::uint32_t x, std::uint32_t) -> Rgb {
        return (x >= 80U && x < 120U) ? Rgb{255, 255, 255} : Rgb{0, 0, 0};
    });
    const auto glitch = render("glitch_rgb", 0.5f, {bar}, {bar});
    int redOnly = 0;
    int blueOnly = 0;
    for (std::uint32_t y = 0; y < kH; ++y) {
        for (std::uint32_t x = 0; x < kW; ++x) {
            const auto p = px(glitch, x, y);
            redOnly += (p[0] > 200 && p[2] < 50) ? 1 : 0;
            blueOnly += (p[2] > 200 && p[0] < 50) ? 1 : 0;
        }
    }
    EXPECT_GT(redOnly, 500);
    EXPECT_GT(blueOnly, 500);

    // Noise-driven modes repeat exactly, otherwise preview and export would differ
    for (const char* id : {"glitch_rgb", "glitch_scanline", "camera_shake_cut"}) {
        EXPECT_EQ(maxAbsDiff(render(id, 0.37f, {a}, {b}), render(id, 0.37f, {a}, {b})), 0) << id;
    }

    // Tint peaks mid-way and leaves both ends alone, in both shader programs
    const auto tint = [](TransitionSubPass& s) { s.colorTint = {0.0f, 1.0f, 0.0f, 1.0f}; };
    for (const char* id : {"cross_dissolve", "motion_push_blur"}) {
        const auto p = px(render(id, 0.5f, {a}, {b}, tint), 100, 60);
        EXPECT_GT(p[1], 250) << id;
        EXPECT_LT(p[0] + p[2], 5) << id;
        EXPECT_LE(maxAbsDiff(render(id, 0.0f, {a}, {b}, tint), renderLayer(a)), 2) << id;
    }
}

TEST_F(TransitionSuiteRenderTest, FlipAndCubeUseTruePerspective) {
    const LayerRenderItem red = solid(255, 0, 0);
    const LayerRenderItem blue = solid(0, 0, 255);
    const auto columnHeight = [](const ReadbackRgbaFrame& img, std::uint32_t x, auto&& pred) {
        int n = 0;
        for (std::uint32_t y = 0; y < kH; ++y) n += pred(px(img, x, y)) ? 1 : 0;
        return n;
    };
    const auto lit = [](const std::array<int, 4>& p) { return !isEmpty(p); };
    const auto extent = [&](const ReadbackRgbaFrame& img, auto&& pred) {
        std::pair<std::uint32_t, std::uint32_t> r{kW, 0};
        for (std::uint32_t x = 0; x < kW; ++x) {
            if (columnHeight(img, x, pred) > 0) {
                r.first = std::min(r.first, x);
                r.second = std::max(r.second, x);
            }
        }
        return r;
    };

    // Flip: narrower than the frame, and one vertical edge is taller than the other (an
    // orthographic squash would keep them equal). The near side swaps in the second half.
    const auto early = render("flip_3d_y", 0.35f, {red}, {blue});
    const auto [l0, r0] = extent(early, lit);
    EXPECT_GT(l0, 5U);
    EXPECT_LT(r0, kW - 6U);
    const int leftA = columnHeight(early, l0 + 3U, lit);
    const int rightA = columnHeight(early, r0 - 3U, lit);
    EXPECT_GT(std::abs(leftA - rightA), 10);
    EXPECT_GT(px(early, (l0 + r0) / 2U, 60)[0], 60);
    EXPECT_LT(px(early, (l0 + r0) / 2U, 60)[2], 10);

    const auto late = render("flip_3d_y", 0.65f, {red}, {blue});
    const auto [l1, r1] = extent(late, lit);
    const int leftB = columnHeight(late, l1 + 3U, lit);
    const int rightB = columnHeight(late, r1 - 3U, lit);
    EXPECT_GT(std::abs(leftB - rightB), 10);
    EXPECT_NE(leftA > rightA, leftB > rightB);
    EXPECT_GT(px(late, (l1 + r1) / 2U, 60)[2], 60);

    // More perspective = stronger foreshortening
    const auto strong =
        render("flip_3d_y", 0.35f, {red}, {blue}, [](auto& s) { s.zoomFactor = 2.8f; });
    const auto [l2, r2] = extent(strong, lit);
    EXPECT_GT(std::abs(columnHeight(strong, l2 + 3U, lit) - columnHeight(strong, r2 - 3U, lit)),
              std::abs(leftA - rightA));

    // Cube: both faces at once, meeting at a shared edge nearest the viewer (tallest column)
    const auto cube = render("cube_rotate_3d", 0.5f, {red}, {blue});
    const auto redish = [](const std::array<int, 4>& p) { return p[0] > 60 && p[2] < 30; };
    const auto blueish = [](const std::array<int, 4>& p) { return p[2] > 60 && p[0] < 30; };
    const auto [redL, redR] = extent(cube, redish);
    const auto [blueL, blueR] = extent(cube, blueish);
    EXPECT_LT(redL, redR);
    EXPECT_LT(blueL, blueR);
    EXPECT_LT(redR, blueL + 3U);
    EXPECT_NEAR(static_cast<double>(redR), 100.0, 3.0);
    EXPECT_GT(columnHeight(cube, redR - 2U, redish), columnHeight(cube, redL + 3U, redish) + 8);
    EXPECT_GT(columnHeight(cube, blueL + 2U, blueish), columnHeight(cube, blueR - 3U, blueish) + 8);
}

TEST_F(TransitionSuiteRenderTest, LumaWipeFollowsTheMatteFromDarkToLight) {
    const LayerRenderItem red = solid(255, 0, 0);
    const LayerRenderItem blue = solid(0, 0, 255);
    LumaMatteCache cache;
    const auto matte = cache.getOrLoad(writeImage("ramp.png", rampImage()));
    ASSERT_TRUE(matte.hasValue()) << matte.error().message;
    const auto withMatte = [&](TransitionSubPass& s) { s.lumaMatte = matte.value(); };

    // The ramp is dark on the right, so blue grows from the right edge monotonically
    int previous = 0;
    for (const float u : {0.2f, 0.4f, 0.6f, 0.8f}) {
        const auto img = render("custom_luma_wipe", u, {red}, {blue}, withMatte);
        int blueCount = 0;
        for (std::uint32_t x = 0; x < kW; ++x) blueCount += isBlue(px(img, x, 60)) ? 1 : 0;
        EXPECT_GT(blueCount, previous + 15) << u;
        EXPECT_TRUE(isBlue(px(img, 197, 60))) << u;
        EXPECT_TRUE(isRed(px(img, 2, 60))) << u;
        previous = blueCount;
    }

    const auto inverted = render("custom_luma_wipe", 0.5f, {red}, {blue}, [&](auto& s) {
        s.lumaMatte = matte.value();
        s.invert = true;
    });
    EXPECT_TRUE(isBlue(px(inverted, 10, 60)));
    EXPECT_TRUE(isRed(px(inverted, 190, 60)));

    // Without a matte: linear gradient, revealing from the left
    const auto fallback = render("custom_luma_wipe", 0.5f, {red}, {blue});
    EXPECT_TRUE(isBlue(px(fallback, 10, 60)));
    EXPECT_TRUE(isRed(px(fallback, 190, 60)));

    // Softness widens the blended band
    const auto bandWidth = [&](float softness) {
        const auto img = render("custom_luma_wipe", 0.5f, {red}, {blue}, [&](auto& s) {
            s.lumaMatte = matte.value();
            s.softness = softness;
        });
        int n = 0;
        for (std::uint32_t x = 0; x < kW; ++x) {
            n += (!isRed(px(img, x, 60)) && !isBlue(px(img, x, 60))) ? 1 : 0;
        }
        return n;
    };
    EXPECT_GT(bandWidth(0.5f), bandWidth(0.02f) + 20);

    // The matte's top row is the top of the picture (dark top reveals first)
    QImage vertical(4, 64, QImage::Format_Grayscale8);
    for (int y = 0; y < 64; ++y) std::fill_n(vertical.scanLine(y), 4, static_cast<uchar>(y * 4));
    const auto vMatte = cache.getOrLoad(writeImage("vertical.bmp", vertical));
    ASSERT_TRUE(vMatte.hasValue()) << vMatte.error().message;
    const auto top = render(
        "custom_luma_wipe", 0.5f, {red}, {blue}, [&](auto& s) { s.lumaMatte = vMatte.value(); });
    EXPECT_TRUE(isBlue(px(top, 100, 8)));
    EXPECT_TRUE(isRed(px(top, 100, 112)));

    // More mattes than GPU cache slots inside one session still draw correctly
    for (int i = 0; i < 6; ++i) {
        const auto m = cache.getOrLoad(
            writeImage(("m" + std::to_string(i) + ".png").c_str(), rampImage(32 + i, 8)));
        ASSERT_TRUE(m.hasValue());
        const auto img = render(
            "custom_luma_wipe", 0.5f, {red}, {blue}, [&](auto& s) { s.lumaMatte = m.value(); });
        EXPECT_TRUE(isBlue(px(img, 190, 60)));
        EXPECT_TRUE(isRed(px(img, 10, 60)));
    }
}

TEST_F(TransitionSuiteRenderTest, LumaMatteCacheIsBoundedAndRejectsUnsupportedFiles) {
    LumaMatteCache cache(3U * 64U * 64U);
    std::vector<std::filesystem::path> files;
    for (int i = 0; i < 5; ++i) {
        files.push_back(writeImage(("c" + std::to_string(i) + ".png").c_str(), rampImage(64, 64)));
    }
    std::shared_ptr<const R8MattePlane> first;
    for (const auto& f : files) {
        const auto r = cache.getOrLoad(f);
        ASSERT_TRUE(r.hasValue());
        EXPECT_EQ(r.value()->byteSize(), 64U * 64U); // One byte per pixel
        if (!first) first = r.value();
        EXPECT_LE(cache.usedBytes(), cache.maxBytes());
    }
    EXPECT_EQ(cache.entryCount(), 3u);
    EXPECT_EQ(cache.getOrLoad(files[4]).value(), cache.getOrLoad(files[4]).value()); // Hit
    EXPECT_NE(cache.getOrLoad(files[0]).value(), first);                             // Evicted
    cache.clear();
    EXPECT_EQ(cache.usedBytes(), 0u);

    // Oversized images are scaled down with their aspect ratio kept
    LumaMatteCache big;
    const auto large = big.getOrLoad(writeImage("large.jpg", rampImage(4000, 1000)));
    ASSERT_TRUE(large.hasValue()) << large.error().message;
    EXPECT_EQ(large.value()->width, 1920u);
    EXPECT_EQ(large.value()->height, 480u);

    EXPECT_FALSE(big.getOrLoad(dir_ / "missing.png").hasValue());
    EXPECT_FALSE(big.getOrLoad(dir_).hasValue());
    std::ofstream(dir_ / "fake.png", std::ios::binary) << "not an image";
    EXPECT_FALSE(big.getOrLoad(dir_ / "fake.png").hasValue());
    EXPECT_FALSE(big.getOrLoad(dir_ / "fake.png").hasValue());
    std::ofstream(dir_ / "image.svg", std::ios::binary)
        << "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'/>";
    EXPECT_FALSE(big.getOrLoad(dir_ / "image.svg").hasValue());
}

TEST_F(TransitionSuiteRenderTest, GraphCompilerAppliesEasingMatteAndParameters) {
    core::Sequence seq;
    seq.id = core::SequenceId{"s"};
    seq.frameRate = core::kRate30;
    core::Track track;
    track.id = core::TrackId{"v1"};
    track.type = core::TrackType::Video;
    for (int i = 0; i < 2; ++i) {
        core::Clip c;
        c.id = core::ClipId{i == 0 ? "c1" : "c2"};
        c.source = core::SolidColorSource{{0.2f, 0.4f, 0.6f, 1.0f}};
        c.timelineStart = core::RationalTime{60 * i, core::kRate30};
        c.duration = core::RationalTime{60, core::kRate30};
        track.clips.push_back(c);
    }
    core::Transition tr;
    tr.id = core::TransitionId{"t"};
    tr.fromClipId = core::ClipId{"c1"};
    tr.toClipId = core::ClipId{"c2"};
    tr.duration = core::RationalTime{20, core::kRate30};
    core::TransitionCatalog::applyDefaultParameters(
        tr, *core::TransitionCatalog::findTransition("custom_luma_wipe"));
    core::TransitionCatalog::writeInvert(tr, true);
    core::TransitionCatalog::writeColorTint(tr, {0.1f, 0.2f, 0.3f, 0.4f});
    const std::u8string u8 = writeImage("graph.png", rampImage()).u8string();
    core::TransitionCatalog::writeLumaMattePath(tr, std::string(u8.begin(), u8.end()));

    const auto compileAt = [&](const core::Transition& t, int frame) {
        core::Sequence s = seq;
        core::Track tk = track;
        tk.transitions = {t};
        s.tracks = {tk};
        core::Project proj;
        proj.activeSequenceId = s.id;
        proj.sequences.emplace(s.id, s);
        const auto snap = core::SequenceSnapshot::create(proj, s.id, 1).value();
        const auto desc = RenderGraphCompiler::compileForTargetSize(
            *snap, core::RationalTime{frame, core::kRate30}, kW, kH, {});
        for (const auto& layer : desc.layers) {
            if (layer.transitionPass) return *layer.transitionPass;
        }
        ADD_FAILURE() << "no transition pass";
        return TransitionSubPass{};
    };

    const TransitionSubPass linear = compileAt(tr, 55);
    EXPECT_EQ(linear.shaderMode, 32);
    EXPECT_TRUE(linear.invert);
    EXPECT_FLOAT_EQ(linear.colorTint.a, 0.4f);
    ASSERT_NE(linear.lumaMatte, nullptr);
    EXPECT_EQ(linear.lumaMatte->width, 256u);

    core::TransitionCatalog::writeEasing(tr, core::TransitionEasing::EaseIn);
    const TransitionSubPass eased = compileAt(tr, 55);
    EXPECT_FLOAT_EQ(eased.progress01,
                    core::TransitionCatalog::applyEasing(core::TransitionEasing::EaseIn,
                                                         linear.progress01));
    EXPECT_LT(eased.progress01, linear.progress01);

    // A matte that has gone missing must not break rendering
    core::TransitionCatalog::writeLumaMattePath(tr, "Z:/nowhere/none.png");
    EXPECT_EQ(compileAt(tr, 55).lumaMatte, nullptr);
}

} // namespace
} // namespace cutpro::render
