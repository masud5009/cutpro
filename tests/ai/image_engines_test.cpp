#include <cutpro/ai/imaging/cutout.h>
#include <cutpro/ai/imaging/image_generator.h>
#include <cutpro/ai/imaging/image_pipeline.h>
#include <cutpro/ai/imaging/inpaint.h>
#include <cutpro/ai/imaging/retouch.h>

#include "tiny_onnx_builder.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <fstream>
#include <functional>

namespace cutpro::ai {
namespace {

using Rgb = std::array<int, 3>;

[[nodiscard]] Picture paint(std::uint32_t w, std::uint32_t h, const std::function<Rgb(int, int)>& f) {
    Picture p(w, h);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const Rgb c = f(static_cast<int>(x), static_cast<int>(y));
            for (std::size_t i = 0; i < 3; ++i) p.row(y)[x * 4 + i] = static_cast<std::uint8_t>(std::clamp(c[i], 0, 255));
        }
    }
    return p;
}

[[nodiscard]] Rgb at(const Picture& p, int x, int y) {
    const std::uint8_t* s = p.row(static_cast<std::uint32_t>(y)) + static_cast<std::size_t>(x) * 4U;
    return {s[0], s[1], s[2]};
}

[[nodiscard]] int apart(const Rgb& a, const Rgb& b) {
    return std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])});
}

// The same noise on every run
[[nodiscard]] int grain(int x, int y, int amount) {
    std::uint32_t v = static_cast<std::uint32_t>(x) * 374761393U + static_cast<std::uint32_t>(y) * 668265263U;
    v = (v ^ (v >> 13U)) * 1274126177U;
    return static_cast<int>((v >> 16U) % static_cast<std::uint32_t>(2 * amount + 1)) - amount;
}

[[nodiscard]] double spread(const Picture& p, const PictureRect& r) {
    double sum = 0.0;
    double squares = 0.0;
    for (int y = r.y; y < r.y + r.height; ++y) {
        for (int x = r.x; x < r.x + r.width; ++x) {
            const double v = at(p, x, y)[1];
            sum += v;
            squares += v * v;
        }
    }
    const double n = r.width * r.height;
    return std::sqrt(std::max(0.0, squares / n - sum / n * sum / n));
}

[[nodiscard]] core::ImageStroke dot(float x, float y, float radius) {
    return core::ImageStroke{{{x, y}}, radius};
}

constexpr PictureRect kFace{70, 60, 60, 70};

// A drawn head: skin oval with eyes, mouth and a few spots on a plain wall
[[nodiscard]] Picture drawnFace() {
    return paint(200, 220, [](int x, int y) -> Rgb {
        const auto within = [x, y](double cx, double cy, double rx, double ry) { return std::pow((x - cx) / rx, 2) + std::pow((y - cy) / ry, 2) < 1.0; };
        if (within(88, 87, 6, 3) || within(112, 87, 6, 3)) return within(88, 87, 2, 3) || within(112, 87, 2, 3) ? Rgb{40, 30, 30} : Rgb{205, 200, 195};
        if (within(100, 115, 9, 3)) return {215, 205, 160}; // Yellow teeth
        if (within(100, 115, 13, 6)) return {170, 70, 75};
        if (within(82, 103, 2, 2) || within(118, 101, 2, 2)) return {165, 95, 80}; // Spots
        if (within(100, 95, 33, 42)) return {205 + grain(x, y, 9), 155 + grain(x, y, 9), 130 + grain(x, y, 9)};
        if (y > 150 && std::abs(x - 100) < 60) return {40, 60, 120};
        return {120, 150, 130};
    });
}

class FixedFaces final : public IFaceFinder {
public:
    explicit FixedFaces(std::vector<PictureRect> boxes) : boxes_(std::move(boxes)) {}
    core::Result<std::vector<PictureRect>> find(const Picture&) override {
        ++calls;
        return boxes_;
    }
    int calls = 0;

private:
    std::vector<PictureRect> boxes_;
};

class FixedText final : public ITextFinder {
public:
    core::Result<std::vector<PictureRect>> find(const Picture&) override {
        ++calls;
        return boxes;
    }
    std::vector<PictureRect> boxes;
    int calls = 0;
};

class TempDir {
public:
    TempDir() : path(std::filesystem::temp_directory_path() / ("cutpro_imaging_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)))) {
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    std::filesystem::path path;
};

} // namespace

TEST(PictureTest, BlurMatchesTheDirectSum) {
    Plane p(23, 17);
    for (int y = 0; y < 17; ++y) {
        for (int x = 0; x < 23; ++x) p.at(x, y) = static_cast<float>(grain(x, y, 100)) / 100.0f;
    }
    for (const int radius : {1, 4, 30}) {
        Plane blurred = p;
        boxBlur(blurred, radius);
        for (const auto& [x, y] : {std::pair{0, 0}, {11, 8}, {22, 16}, {3, 15}}) {
            double sum = 0.0;
            int n = 0;
            for (int j = std::max(0, y - radius); j <= std::min(16, y + radius); ++j) {
                for (int i = std::max(0, x - radius); i <= std::min(22, x + radius); ++i, ++n) sum += p.at(i, j);
            }
            EXPECT_NEAR(blurred.at(x, y), sum / n, 1e-4) << radius;
        }
    }
}

TEST(PictureTest, ResizingKeepsColoursEdgesAndTransparency) {
    Picture p = paint(64, 48, [](int x, int) -> Rgb { return x < 32 ? Rgb{200, 40, 10} : Rgb{0, 255, 0}; });
    for (std::uint32_t y = 0; y < 48; ++y) {
        for (std::uint32_t x = 32; x < 64; ++x) p.row(y)[x * 4 + 3] = 0; // Invisible green
    }
    for (const auto& [w, h] : {std::pair{128U, 96U}, {20U, 15U}, {64U, 100U}}) {
        const Picture r = resizePicture(p, w, h);
        ASSERT_EQ(r.width, w);
        ASSERT_EQ(r.height, h);
        EXPECT_LE(apart(at(r, 2, 5), {200, 40, 10}), 2);
        const std::uint8_t* edge = r.row(h / 2) + static_cast<std::size_t>(w / 2 - 1) * 4U;
        EXPECT_LT(edge[1], 60) << "invisible colours must not bleed in";
        EXPECT_EQ(r.row(h / 2)[(w - 2) * 4 + 3], 0);
    }
}

TEST(PictureTest, EnlargingIsSharperThanScalingAndHasNoHalos) {
    const Picture p = paint(60, 60, [](int x, int y) -> Rgb { return std::hypot(x - 30, y - 30) < 15 ? Rgb{200, 200, 200} : Rgb{60, 60, 60}; });
    const Picture plain = resizePicture(p, 180, 180);
    const Picture sharp = enlargePicture(p, 180, 180);
    const auto steepest = [](const Picture& q) {
        int best = 0;
        for (int x = 1; x < 180; ++x) best = std::max(best, std::abs(at(q, x, 90)[0] - at(q, x - 1, 90)[0]));
        return best;
    };
    EXPECT_GT(steepest(sharp), steepest(plain) * 5 / 4);
    for (std::size_t i = 0; i < sharp.rgba.size(); i += 4) {
        ASSERT_GE(sharp.rgba[i], std::min<int>(plain.rgba[i], 59));
        ASSERT_LE(sharp.rgba[i], std::max<int>(plain.rgba[i], 201));
    }
}

TEST(InpaintTest, ContinuesThePatternAndTouchesNothingElse) {
    const auto wall = [](int x, int y) -> Rgb {
        const bool line = y % 16 < 3 || (x + (y / 16 % 2) * 12) % 24 < 3;
        return line ? Rgb{225, 220, 210} : Rgb{160 + grain(x, y, 6), 80 + grain(x, y, 6), 60};
    };
    const Picture clean = paint(260, 200, wall);
    Picture p = paint(260, 200, [&](int x, int y) -> Rgb { return std::hypot(x - 130, y - 100) < 22 ? Rgb{20, 40, 230} : wall(x, y); });
    const Plane mask = strokeMask({core::ImageStroke{{{0.5f, 0.5f}}, 0.1f}}, 260, 200);
    Picture again = p;
    const Picture before = p;
    double last = 0.0;
    ASSERT_TRUE(removeArea(p, mask, {}, [&](double v) { EXPECT_GE(v, last); last = v; }).hasValue());
    EXPECT_DOUBLE_EQ(last, 1.0);
    ASSERT_TRUE(removeArea(again, mask).hasValue());
    EXPECT_EQ(p.rgba, again.rgba);
    int close = 0;
    int all = 0;
    for (int y = 0; y < 200; ++y) {
        for (int x = 0; x < 260; ++x) {
            if (mask.at(x, y) < 0.5f) {
                ASSERT_EQ(at(p, x, y), at(before, x, y));
            } else {
                ++all;
                close += apart(at(p, x, y), at(clean, x, y)) < 60 ? 1 : 0;
                ASSERT_LT(at(p, x, y)[2], 225) << "the blue ball is still there";
            }
        }
    }
    EXPECT_GT(close, all * 85 / 100) << "bricks and joints continue";
}

TEST(InpaintTest, ReportsImpossibleAndCancelledWork) {
    Picture p = paint(80, 80, [](int x, int y) -> Rgb { return {x, y, 0}; });
    EXPECT_FALSE(removeArea(p, Plane(80, 80, 1.0f)).hasValue());
    EXPECT_FALSE(removeArea(p, Plane(40, 80)).hasValue());
    const Picture before = p;
    ASSERT_TRUE(removeArea(p, Plane(80, 80)).hasValue()); // Nothing marked
    std::stop_source stop;
    stop.request_stop();
    const auto cancelled = removeArea(p, strokeMask({dot(0.5f, 0.5f, 0.1f)}, 80, 80), stop.get_token());
    ASSERT_FALSE(cancelled.hasValue());
    EXPECT_EQ(cancelled.error().code, core::ErrorCode::Cancelled);
    EXPECT_EQ(p.rgba, before.rgba);
}

TEST(EnhanceTest, EachAmountDoesItsJob) {
    const PictureRect flat{20, 20, 60, 60};
    const Picture noisy = paint(200, 700, [](int x, int y) -> Rgb {
        const int base = x < 100 ? 90 : 170;
        return {base + grain(x, y, 14), base + grain(x + 7, y, 14), base + grain(x, y + 5, 14)};
    });
    Picture p = noisy;
    enhancePicture(p, core::ImageEnhance{0.0f, 1.0f, 0.0f, 0.0f});
    EXPECT_LT(spread(p, flat), spread(noisy, flat) * 0.45);
    EXPECT_GT(at(p, 110, 350)[1] - at(p, 90, 350)[1], 55) << "the edge stays";

    const Picture dull = paint(200, 700, [](int x, int y) -> Rgb { return {110 + x / 5, 100 + x / 5, 90 + x / 5 + y / 100}; });
    p = dull;
    enhancePicture(p, core::ImageEnhance{1.0f, 0.0f, 0.0f, 0.0f});
    EXPECT_GT(at(p, 199, 300)[1] - at(p, 0, 300)[1], 120);
    EXPECT_LT(std::abs(at(p, 100, 300)[0] - at(p, 100, 300)[2]), std::abs(at(dull, 100, 300)[0] - at(dull, 100, 300)[2])) << "less of a tint";

    const Picture dark = paint(200, 700, [](int x, int) -> Rgb { return x < 100 ? Rgb{20, 18, 16} : Rgb{235, 235, 235}; });
    p = dark;
    enhancePicture(p, core::ImageEnhance{0.0f, 0.0f, 0.0f, 1.0f});
    EXPECT_GT(at(p, 30, 300)[1], 45);
    EXPECT_LT(at(p, 170, 300)[1], 245);

    const Picture soft = paint(200, 700, [](int x, int y) -> Rgb { const int v = 128 + static_cast<int>(20 * std::sin(x * 0.7) + 10 * std::sin(y * 0.02)); return {v, v, v}; });
    p = soft;
    enhancePicture(p, core::ImageEnhance{0.0f, 0.0f, 1.0f, 0.0f});
    EXPECT_GT(spread(p, flat), spread(soft, flat) * 1.4);
    for (int y = 1; y < 700; ++y) { // Bands are worked on separately but must not show
        ASSERT_LE(std::abs(at(p, 50, y)[1] - at(p, 50, y - 1)[1]), 3) << y;
    }

    p = soft;
    enhancePicture(p, {});
    EXPECT_EQ(p.rgba, soft.rgba);
}

TEST(FaceRetouchTest, ChangesTheFaceOnly) {
    const Picture face = drawnFace();
    const FaceParts parts = locateFaceParts(face, kFace);
    EXPECT_NEAR(parts.leftEyeX, 88, 3);
    EXPECT_NEAR(parts.rightEyeX, 112, 3);
    EXPECT_NEAR(parts.leftEyeY, 87, 3);
    EXPECT_NEAR(parts.mouthY, 115, 4);
    const auto apply = [&](const core::FaceRetouch& r) {
        Picture p = face;
        retouchFace(p, parts, r);
        for (const auto& [x, y] : {std::pair{5, 5}, {195, 100}, {100, 210}}) EXPECT_EQ(at(p, x, y), at(face, x, y));
        return p;
    };
    const PictureRect forehead{88, 64, 24, 10};
    core::FaceRetouch r;
    r.smooth = 1.0f;
    EXPECT_LT(spread(apply(r), forehead), spread(face, forehead) * 0.6);
    EXPECT_LT(apart(at(apply(r), 88, 87), at(face, 88, 87)), 12) << "the eyes stay sharp";
    r = {};
    r.evenTone = 1.0f;
    EXPECT_GT(at(apply(r), 82, 103)[1], at(face, 82, 103)[1] + 10) << "spots fade";
    r = {};
    r.brighten = 1.0f;
    EXPECT_GT(at(apply(r), 100, 70)[1], at(face, 100, 70)[1] + 8);
    r = {};
    r.whitenTeeth = 1.0f;
    const Rgb teeth = at(apply(r), 100, 115);
    EXPECT_LT(teeth[0] - teeth[2], 35);
    EXPECT_GT(teeth[2], 175);
    r = {};
    r.brightenEyes = 1.0f;
    EXPECT_GT(at(apply(r), 91, 87)[1], at(face, 91, 87)[1] + 5);
    const auto count = [&](const Picture& p, const std::function<bool(const Rgb&)>& is) {
        int n = 0;
        for (int y = 40; y < 150; ++y) {
            for (int x = 40; x < 160; ++x) n += is(at(p, x, y)) ? 1 : 0;
        }
        return n;
    };
    const auto isPupil = [](const Rgb& c) { return c[0] < 90 && c[1] < 90 && c[2] < 90; };
    const auto isWall = [](const Rgb& c) { return apart(c, {120, 150, 130}) < 8; };
    r = {};
    r.enlargeEyes = 1.0f;
    EXPECT_GT(count(apply(r), isPupil), count(face, isPupil) * 5 / 4);
    r = {};
    r.slimFace = 1.0f;
    EXPECT_GT(count(apply(r), isWall), count(face, isWall) + 60) << "the narrower face shows more of the wall";
    EXPECT_EQ(apply({}).rgba, face.rgba);
}

TEST(BodyRetouchTest, ChangesWidthAndLegLength) {
    // Head of 40 x 40 at the top, a straight body 80 wide below it
    const auto figure = paint(400, 480, [](int x, int y) -> Rgb {
        if (y > 80 && y < 460 && std::abs(x - 200) < 40) return {30, 30, 140};
        return {200, 200, 190};
    });
    const FaceParts parts = locateFaceParts(figure, PictureRect{180, 30, 40, 40});
    const auto width = [](const Picture& p, int y) {
        int n = 0;
        for (int x = 0; x < 400; ++x) n += at(p, x, y)[0] < 110 ? 1 : 0;
        return n;
    };
    const int waist = 19 + static_cast<int>(3.1 * 54);
    const int shoulders = 19 + static_cast<int>(1.75 * 54);
    core::BodyRetouch b;
    b.slim = 1.0f;
    Picture p = figure;
    retouchBody(p, parts, b);
    EXPECT_LT(width(p, 300), 74);
    EXPECT_EQ(p.height, 480u);
    EXPECT_EQ(at(p, 20, 300), at(figure, 20, 300));
    b = {};
    b.waist = 1.0f;
    p = figure;
    retouchBody(p, parts, b);
    EXPECT_LT(width(p, waist), 72);
    EXPECT_GE(width(p, 400), 78);
    b = {};
    b.shoulders = 1.0f;
    p = figure;
    retouchBody(p, parts, b);
    EXPECT_GT(width(p, shoulders), 82);
    b = {};
    b.legs = 1.0f;
    p = figure;
    retouchBody(p, parts, b);
    EXPECT_GT(p.height, 520u);
    EXPECT_EQ(at(p, 200, 60), at(figure, 200, 60));
    EXPECT_GT(at(p, 200, static_cast<int>(p.height) - 3)[0], 150) << "the floor is still below the feet";
    b.legs = -1.0f;
    p = figure;
    retouchBody(p, parts, b);
    EXPECT_LT(p.height, 440u);
}

namespace {

[[nodiscard]] double overlap(const Plane& matte, const std::function<bool(int, int)>& inside) {
    double both = 0.0;
    double either = 0.0;
    for (int y = 0; y < matte.height; ++y) {
        for (int x = 0; x < matte.width; ++x) {
            const double truth = inside(x, y) ? 1.0 : 0.0;
            both += std::min<double>(truth, matte.at(x, y));
            either += std::max<double>(truth, matte.at(x, y));
        }
    }
    return both / either;
}

} // namespace

TEST(CutoutTest, CopesWithDifferentScenes) {
    // A mug left of the centre on a two-coloured desk
    const auto mug = [](int x, int y) { return x > 70 && x < 170 && y > 90 && y < 230; };
    const Picture desk = paint(400, 300, [&](int x, int y) -> Rgb {
        const int n = grain(x, y, 6);
        if (mug(x, y)) return {40 + n + x / 8, 120 + n, 90 + n};
        return y > 180 ? Rgb{150 + n, 105 + n, 70 + n} : Rgb{225 + n, 222 + n, 215 + n};
    });
    const auto first = findSubject(desk, {}, {}, {});
    ASSERT_TRUE(first.hasValue());
    EXPECT_GT(overlap(*first, mug), 0.9);

    // A person cut off by the lower edge in front of a sky and a hedge; the face is known
    const auto person = [](int x, int y) {
        const bool head = std::pow((x - 200) / 32.0, 2) + std::pow((y - 90) / 42.0, 2) < 1.0;
        return head || (y > 125 && std::abs(x - 200) < std::min(85, 20 + (y - 125) * 3));
    };
    const Picture garden = paint(400, 400, [&](int x, int y) -> Rgb {
        const int n = grain(x, y, 8);
        if (person(x, y)) {
            if (y < 72 && y < 60 + std::abs(x - 200) / 2) return {60 + n, 40 + n, 30 + n};
            return y > 128 ? Rgb{170 + n, 40 + n, 60 + n} : Rgb{215 + n, 165 + n, 140 + n};
        }
        return y < 190 ? Rgb{130 + y / 4 + n, 175 + y / 5 + n, 235 + n / 2} : Rgb{50 + 2 * n, 95 + 3 * n, 40 + 2 * n};
    });
    const auto second = findSubject(garden, {PictureRect{172, 62, 56, 62}}, {}, {});
    ASSERT_TRUE(second.hasValue());
    EXPECT_GT(overlap(*second, person), 0.93);
}

TEST(CutoutTest, FindsTheSubjectWithoutAModel) {
    const auto inside = [](int x, int y) { return std::hypot(x - 170, y - 120) < 60 || (std::abs(x - 170) < 28 && y > 150 && y < 260); };
    const Picture p = paint(340, 280, [&](int x, int y) -> Rgb {
        const int n = grain(x, y, 5);
        if (inside(x, y)) return (x / 14 + y / 14) % 2 == 0 ? Rgb{210 + n, 90 + n, 40 + n} : Rgb{240 + n, 170 + n, 60 + n};
        return {60 + y / 4 + n, 110 + y / 5 + n, 150 + x / 8 + n};
    });
    const auto matte = findSubject(p, {}, {}, {});
    ASSERT_TRUE(matte.hasValue()) << matte.error().message;
    EXPECT_GT(overlap(*matte, inside), 0.93);

    const auto corrected = findSubject(p, {}, {dot(0.06f, 0.1f, 0.03f)}, {dot(0.5f, 0.42f, 0.05f)});
    ASSERT_TRUE(corrected.hasValue());
    EXPECT_GT(corrected->at(20, 28), 0.9f);
    EXPECT_LT(corrected->at(170, 118), 0.1f);
}

TEST(CutoutTest, BackgroundsReplaceWhatIsAroundTheSubject) {
    const Picture p = paint(120, 100, [](int x, int) -> Rgb { return x >= 40 && x < 80 ? Rgb{220, 60, 50} : Rgb{40, 90, 200}; });
    Plane matte(120, 100);
    for (int y = 0; y < 100; ++y) {
        for (int x = 40; x < 80; ++x) matte.at(x, y) = 1.0f;
    }
    core::ImageBackground b;
    b.feather = 0.0f;
    EXPECT_EQ(replaceBackground(p, matte, b)->rgba, p.rgba);
    b.mode = core::ImageBackgroundMode::Transparent;
    const auto clear = replaceBackground(p, matte, b);
    ASSERT_TRUE(clear.hasValue());
    EXPECT_EQ(clear->row(50)[10 * 4 + 3], 0);
    EXPECT_EQ(clear->row(50)[60 * 4 + 3], 255);
    EXPECT_LT(at(*clear, 38, 50)[2], 90) << "hidden pixels at the edge take the colour of the subject";
    b.mode = core::ImageBackgroundMode::Gradient;
    b.color = {1.0f, 1.0f, 1.0f, 1.0f};
    b.color2 = {0.0f, 0.0f, 0.0f, 1.0f};
    const auto shade = replaceBackground(p, matte, b);
    EXPECT_GT(at(*shade, 5, 0)[0], 250);
    EXPECT_LT(at(*shade, 5, 99)[0], 5);
    EXPECT_EQ(at(*shade, 60, 50), (Rgb{220, 60, 50}));
    b.mode = core::ImageBackgroundMode::Blur;
    const auto blurred = replaceBackground(p, matte, b);
    EXPECT_LE(apart(at(*blurred, 36, 50), {40, 90, 200}), 12) << "the subject does not smear into the background";
    b.mode = core::ImageBackgroundMode::Picture;
    EXPECT_FALSE(replaceBackground(p, matte, b).hasValue());
    const Picture beach = paint(50, 200, [](int, int y) -> Rgb { return y >= 75 && y < 125 ? Rgb{10, 200, 30} : Rgb{0, 0, 0}; });
    const auto trip = replaceBackground(p, matte, b, &beach);
    ASSERT_TRUE(trip.hasValue());
    EXPECT_LE(apart(at(*trip, 5, 50), {10, 200, 30}), 3);
    EXPECT_EQ(trip->row(1)[3], 255);
}

TEST(ImagePipelineTest, RunsTheRecipeInOrderAndReusesSlowSteps) {
    const Picture face = drawnFace();
    FixedFaces faces{{kFace}};
    FixedText text;
    text.boxes = {PictureRect{10, 180, 30, 12}};
    ImageEditTools tools;
    tools.faces = &faces;
    tools.texts = &text;
    ImageEditCache cache;
    core::ImageEdit e;
    auto same = applyImageEdit(face, e, tools, &cache);
    ASSERT_TRUE(same.hasValue());
    EXPECT_EQ(same->picture.rgba, face.rgba);
    EXPECT_EQ(faces.calls, 0);

    e.removeText = true;
    e.removeStrokes = {dot(0.1f, 0.1f, 0.04f)};
    e.upscale = 2;
    e.background.mode = core::ImageBackgroundMode::Transparent;
    const auto first = applyImageEdit(face, e, tools, &cache);
    ASSERT_TRUE(first.hasValue()) << first.error().message;
    EXPECT_TRUE(first->notes.empty());
    EXPECT_EQ(first->picture.width, 400u);
    EXPECT_EQ(first->picture.row(20)[20 * 4 + 3], 0);
    EXPECT_EQ(first->picture.row(200)[200 * 4 + 3], 255);
    EXPECT_GT(cache.bytes(), 0u);
    EXPECT_EQ(text.calls, 1);
    e.background.mode = core::ImageBackgroundMode::Color;
    e.background.color = {0.0f, 1.0f, 0.0f, 1.0f};
    const auto second = applyImageEdit(face, e, tools, &cache);
    ASSERT_TRUE(second.hasValue());
    EXPECT_EQ(text.calls, 1) << "the removal is not repeated";
    EXPECT_EQ(at(second->picture, 20, 20), (Rgb{0, 255, 0}));

    e = {};
    e.background.mode = core::ImageBackgroundMode::Transparent;
    e.background.subject = core::CutoutSubject::Face;
    const auto head = applyImageEdit(face, e, tools);
    ASSERT_TRUE(head.hasValue());
    EXPECT_LT(head->picture.width, 100u);
    EXPECT_EQ(head->picture.row(1)[3], 0);

    FixedFaces nobody{{}};
    tools.faces = &nobody;
    EXPECT_FALSE(applyImageEdit(face, e, tools).hasValue());
    e = {};
    e.face.smooth = 1.0f;
    e.body.slim = 1.0f;
    const auto noted = applyImageEdit(face, e, tools);
    ASSERT_TRUE(noted.hasValue());
    EXPECT_EQ(noted->notes.size(), 2u);
    EXPECT_EQ(noted->picture.rgba, face.rgba);
    tools.texts = nullptr;
    e = {};
    e.removeText = true;
    EXPECT_EQ(applyImageEdit(face, e, tools)->notes.size(), 1u);
    std::stop_source stop;
    stop.request_stop();
    EXPECT_EQ(applyImageEdit(face, e, tools, nullptr, stop.get_token()).error().code, core::ErrorCode::Cancelled);
}

TEST(ImageModelsTest, OptionalModelsAreFoundAndUsed) {
    const TempDir dir;
    EXPECT_TRUE(findImageModels(dir.path).removal.empty());
    ASSERT_TRUE(test::writeTinyGraph(dir.path / "LaMa_fp32.onnx", {{"image", 1, {1, 3, 64, 64}}, {"mask", 1, {1, 1, 64, 64}}},
                                     {"output", 1, {1, 3, 64, 64}}, {}, {{"Add", {"image", "mask"}, "output", {}}}));
    ASSERT_TRUE(test::writeTinyGraph(dir.path / "realesrgan-x3.onnx", {{"input", 1, {1, 3, -1, -1}}}, {"output", 1, {1, 3, -1, -1}},
                                     {{"roi", {0}, {}}, {"scales", {4}, {1, 1, 3, 3}}}, {{"Resize", {"input", "roi", "scales"}, "output", {}}}));
    const ImageModels models = findImageModels(dir.path);
    EXPECT_EQ(models.removal.filename(), "LaMa_fp32.onnx");
    EXPECT_EQ(models.enlarge.filename(), "realesrgan-x3.onnx");

    EphemeralModelManager manager;
    Picture p = paint(300, 200, [](int, int) -> Rgb { return {40, 80, 120}; });
    const Picture before = p;
    const Plane mask = strokeMask({dot(0.5f, 0.5f, 0.05f)}, 300, 200);
    const auto removed = removeAreaWithModel(p, mask, models.removal, manager);
    ASSERT_TRUE(removed.hasValue()) << removed.error().message;
    EXPECT_GT(at(p, 150, 100)[0], 240); // The tiny model paints the mask white
    EXPECT_EQ(at(p, 100, 100), at(before, 100, 100));

    const Picture small = paint(230, 70, [](int x, int y) -> Rgb { return {x, y * 3, 77}; });
    const auto large = enlargeWithModel(small, models.enlarge, manager);
    ASSERT_TRUE(large.hasValue()) << large.error().message;
    EXPECT_EQ(large->width, 690u);
    EXPECT_EQ(large->height, 210u);
    for (const auto& [x, y] : {std::pair{0, 0}, {191, 20}, {192, 20}, {229, 69}}) {
        EXPECT_LE(apart(at(*large, x * 3 + 1, y * 3 + 1), at(small, x, y)), 1) << x;
    }
    EXPECT_FALSE(manager.isLoaded());
    std::ofstream(dir.path / "a_esrgan.onnx") << "this is not a model at all";
    EXPECT_FALSE(enlargeWithModel(small, findImageModels(dir.path).enlarge, manager).hasValue());
}

TEST(ImageGeneratorTest, TokenizesAndRunsAModelFolder) {
    const TempDir dir;
    const auto folder = dir.path / "tiny";
    std::filesystem::create_directories(folder / "tokenizer");
    std::ofstream(folder / "tokenizer" / "vocab.json", std::ios::binary)
        << R"({"a</w>":1,"c":2,"a":3,"t</w>":4,"ca":5,"cat</w>":6,"!</w>":7,"1</w>":8,"2</w>":9,"Ã":10,"©</w>":11,"<|startoftext|>":20,"<|endoftext|>":21})";
    std::ofstream(folder / "tokenizer" / "merges.txt", std::ios::binary) << "#version: 0.2\nc a\nca t</w>\n";
    auto found = findGeneratorModels(dir.path);
    ASSERT_EQ(found.size(), 1u);
    EXPECT_FALSE(found[0].problem.empty());

    const auto tokenizer = ClipTokenizer::load(folder / "tokenizer");
    ASSERT_TRUE(tokenizer.hasValue()) << tokenizer.error().message;
    const std::vector<std::int32_t> ids = tokenizer->encode("A  CAT! 12 \xC3\xA9");
    ASSERT_EQ(ids.size(), ClipTokenizer::kLength);
    EXPECT_EQ(std::vector<std::int32_t>(ids.begin(), ids.begin() + 10), (std::vector<std::int32_t>{20, 1, 6, 7, 8, 9, 10, 11, 21, 21}));
    std::string longText;
    for (int i = 0; i < 200; ++i) longText += "a ";
    EXPECT_EQ(tokenizer->encode(longText).back(), 21);

    ASSERT_TRUE(test::writeTinyGraph(folder / "text_encoder" / "model.onnx", {{"input_ids", 6, {1, 77}}}, {"last_hidden_state", 1, {1, 77, 1}}, {},
                                     {{"Cast", {"input_ids"}, "f", {{"to", {1}}}}, {"Unsqueeze", {"f"}, "last_hidden_state", {{"axes", {2}}}, true}}));
    const auto writeUnet = [&](bool fast) {
        std::vector<test::TinyTensorInfo> in{{"sample", 1, {-1, 4, -1, -1}}, {"timestep", 7, {1}}, {"encoder_hidden_states", 1, {-1, -1, 1}}};
        if (fast) in.push_back({"timestep_cond", 1, {-1, 256}});
        return test::writeTinyGraph(folder / "unet" / "model.onnx", in, {"out_sample", 1, {-1, 4, -1, -1}}, {{"k", {1}, {0.02f}}},
                                    {{"ReduceMean", {"encoder_hidden_states"}, "mean", {{"keepdims", {0}}}},
                                     {"Mul", {"mean", "k"}, "shift", {}},
                                     {"Add", {"sample", "shift"}, "out_sample", {}}});
    };
    ASSERT_TRUE(writeUnet(true));
    ASSERT_TRUE(test::writeTinyGraph(folder / "vae_decoder" / "model.onnx", {{"latent_sample", 1, {-1, 4, -1, -1}}}, {"sample", 1, {-1, 3, -1, -1}},
                                     {{"w", {3, 4, 1, 1}, {0.05f, 0, 0, 0, 0, 0.05f, 0, 0, 0, 0, 0.05f, 0}}, {"roi", {0}, {}}, {"scales", {4}, {1, 1, 8, 8}}},
                                     {{"Conv", {"latent_sample", "w"}, "rgb", {}}, {"Resize", {"rgb", "roi", "scales"}, "sample", {}}}));
    found = findGeneratorModels(dir.path);
    ASSERT_TRUE(found[0].problem.empty()) << found[0].problem;

    EphemeralModelManager manager;
    GenerateRequest r;
    r.prompt = "a cat";
    r.width = 320;
    r.height = 256;
    r.provider = ExecutionProviderPreference::ForceCpu;
    for (const bool fast : {true, false}) {
        ASSERT_TRUE(writeUnet(fast));
        r.seed = 1;
        r.prompt = "a cat";
        double last = 0.0;
        const auto one = generatePicture(found[0], r, manager, [&](double v) { EXPECT_GE(v, last); last = v; });
        ASSERT_TRUE(one.hasValue()) << one.error().message;
        EXPECT_EQ(one->width, 320u);
        EXPECT_EQ(one->height, 256u);
        EXPECT_DOUBLE_EQ(last, 1.0);
        EXPECT_EQ(generatePicture(found[0], r, manager)->rgba, one->rgba);
        r.prompt = "cat cat cat cat cat cat cat cat cat cat cat cat";
        EXPECT_NE(generatePicture(found[0], r, manager)->rgba, one->rgba);
        r.prompt = "a cat";
        r.seed = 2;
        EXPECT_NE(generatePicture(found[0], r, manager)->rgba, one->rgba);
    }
    EXPECT_FALSE(manager.isLoaded());
    std::stop_source stop;
    stop.request_stop();
    EXPECT_EQ(generatePicture(found[0], r, manager, {}, stop.get_token()).error().code, core::ErrorCode::Cancelled);
    r.width = 300;
    EXPECT_FALSE(generatePicture(found[0], r, manager).hasValue());
    r.width = 320;
    r.prompt = "  ";
    EXPECT_FALSE(generatePicture(found[0], r, manager).hasValue());
}

#ifdef _WIN32
TEST(SystemFindersTest, RunOnAnyPicture) {
    const auto faces = makeSystemFaceFinder();
    const auto words = makeSystemTextFinder();
    ASSERT_NE(faces, nullptr);
    ASSERT_NE(words, nullptr);
    const Picture wall = paint(300, 200, [](int x, int) -> Rgb { return {x / 2, 100, 90}; });
    const auto none = faces->find(wall);
    EXPECT_TRUE(!none.hasValue() || none->empty()); // Some editions of Windows have no detector
    const auto silent = words->find(wall);
    EXPECT_TRUE(!silent.hasValue() || silent->empty());
}
#endif

} // namespace cutpro::ai
