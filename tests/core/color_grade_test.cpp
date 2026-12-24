#include <cutpro/core/commands/color_grade_commands.h>
#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/math/auto_color_correction.h>
#include <cutpro/core/math/cube_lut.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

namespace {

using namespace cutpro::core;

std::string serializeSyntheticCubeText(std::uint32_t n,
                                       const std::string& title = "Synthetic Test LUT",
                                       Vec3 domMin = Vec3{0.0f, 0.0f, 0.0f},
                                       Vec3 domMax = Vec3{1.0f, 1.0f, 1.0f},
                                       bool crlf = false) {
    const char* nl = crlf ? "\r\n" : "\n";
    std::ostringstream oss;
    oss << "\xEF\xBB\xBF"; // UTF-8 BOM
    oss << "# CutPro synthetic 3D LUT" << nl;
    oss << "TITLE \"" << title << "\"" << nl;
    oss << "DOMAIN_MIN " << domMin.x << " " << domMin.y << " " << domMin.z << " # min" << nl;
    oss << "DOMAIN_MAX +" << domMax.x << " +" << domMax.y << " +" << domMax.z << nl;
    oss << "LUT_3D_SIZE " << n << nl << nl;

    const float denom = static_cast<float>(n - 1U);
    for (std::uint32_t ib = 0; ib < n; ++ib) {
        const float b = static_cast<float>(ib) / denom;
        for (std::uint32_t ig = 0; ig < n; ++ig) {
            const float g = static_cast<float>(ig) / denom;
            for (std::uint32_t ir = 0; ir < n; ++ir) {
                const float r = static_cast<float>(ir) / denom;
                // Deterministic warm filmic curve
                const float outR = std::clamp(0.90f * r + 0.10f * g, 0.0f, 1.0f);
                const float outG = std::clamp(0.95f * g + 0.03f * b, 0.0f, 1.0f);
                const float outB = std::clamp(0.82f * b + 0.08f * r, 0.0f, 1.0f);
                oss << outR << " " << outG << " " << outB << nl;
            }
        }
    }
    return oss.str();
}

TEST(ColorGradeCoreTest, CubeLutParserValidSizesUtf8FileAndMalformedRejections) {
    // 1. Valid 3x3x3, 17x17x17, and 33x33x33 .cube LUTs with BOM, comments, TITLE, CRLF & custom domain
    for (const std::uint32_t sz : {3U, 17U, 33U}) {
        const std::string text = serializeSyntheticCubeText(
            sz, "Warm Film #4", Vec3{-0.1f, 0.0f, 0.0f}, Vec3{1.1f, 1.0f, 1.0f}, /*crlf=*/true);
        const auto parsed = CubeLut::parseFromString(text);
        ASSERT_TRUE(parsed.hasValue()) << "Size " << sz << ": " << parsed.error().message;
        EXPECT_TRUE(parsed->isValid());
        EXPECT_EQ(parsed->size, sz);
        EXPECT_EQ(parsed->title, "Warm Film #4");
        EXPECT_NEAR(parsed->domainMin.x, -0.1f, 1e-6f);
        EXPECT_NEAR(parsed->domainMax.x, 1.1f, 1e-6f);
        EXPECT_EQ(parsed->table.size(), static_cast<std::size_t>(sz) * sz * sz);
    }

    // 2. UTF-8 Windows path `.cube` file read
    static std::atomic<std::uint64_t> sCounter{1};
    const auto tmpDir = std::filesystem::temp_directory_path() /
                        ("cutpro_step44_cube_" + std::to_string(sCounter.fetch_add(1)) + "_" +
                         std::to_string(
                             std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(tmpDir);
    const auto utf8CubePath = tmpDir / std::filesystem::path(u8"রঙ_cinematic_17.cube");
    {
        std::ofstream ofs(utf8CubePath, std::ios::binary);
        ofs << serializeSyntheticCubeText(17U, "Bangla UTF8 LUT");
    }
    const auto fileLut = CubeLut::parseFromFile(utf8CubePath);
    ASSERT_TRUE(fileLut.hasValue()) << fileLut.error().message;
    EXPECT_EQ(fileLut->size, 17U);
    EXPECT_EQ(fileLut->title, "Bangla UTF8 LUT");

    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);

    // 3. Strict malformed rejections
    // Missing LUT_3D_SIZE
    EXPECT_FALSE(CubeLut::parseFromString("TITLE \"NoSize\"\n0 0 0\n1 1 1\n").hasValue());
    // Unsupported size (< 2 or > 65)
    EXPECT_EQ(CubeLut::parseFromString("LUT_3D_SIZE 1\n0 0 0\n").error().code,
              ErrorCode::OutOfRange);
    EXPECT_EQ(CubeLut::parseFromString("LUT_3D_SIZE 128\n0 0 0\n").error().code,
              ErrorCode::OutOfRange);
    // Unsupported 1D LUT
    EXPECT_EQ(CubeLut::parseFromString("LUT_1D_SIZE 256\n0 0 0\n").error().code,
              ErrorCode::InvalidArgument);
    // Entry count mismatch (2x2x2 expects 8 rows, give 7)
    EXPECT_FALSE(CubeLut::parseFromString(
                     "LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n")
                     .hasValue());
    // NaN / non-numeric token
    EXPECT_FALSE(CubeLut::parseFromString(
                     "LUT_3D_SIZE 2\n0 0 0\nNaN 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n")
                     .hasValue());
    // Invalid domain (DOMAIN_MAX <= DOMAIN_MIN)
    EXPECT_FALSE(
        CubeLut::parseFromString(
            "LUT_3D_SIZE 2\nDOMAIN_MIN 0.5 0 0\nDOMAIN_MAX 0.5 1 1\n"
            "0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n")
            .hasValue());
}

TEST(ColorGradeCoreTest, TetrahedralInterpolationExactVerticesNeutralAxisAndSixSimplices) {
    // 1. Exact affine function `f(r,g,b) = (0.2*r + 0.5*g + 0.3*b, 1.0 - 0.4*r, 0.6*b + 0.1)`
    //    must be reproduced to floating-point precision across ALL 6 Sakamoto tetrahedra!
    CubeLut affineLut;
    affineLut.size = 5U;
    affineLut.table.resize(125U);
    auto exactFn = [](float r, float g, float b) noexcept -> Vec3 {
        return Vec3{0.2f * r + 0.5f * g + 0.3f * b, 1.0f - 0.4f * r, 0.6f * b + 0.1f};
    };
    for (std::uint32_t ib = 0; ib < 5U; ++ib) {
        for (std::uint32_t ig = 0; ig < 5U; ++ig) {
            for (std::uint32_t ir = 0; ir < 5U; ++ir) {
                affineLut.table[(ib * 5U + ig) * 5U + ir] =
                    exactFn(ir / 4.0f, ig / 4.0f, ib / 4.0f);
            }
        }
    }

    // Probe all 6 ordering permutations of `(dr, dg, db)` inside a cell!
    const Vec3 probes[] = {
        {0.45f, 0.35f, 0.30f}, // dr >= dg >= db
        {0.45f, 0.28f, 0.38f}, // dr >= db > dg
        {0.35f, 0.28f, 0.46f}, // db > dr >= dg
        {0.36f, 0.46f, 0.28f}, // dg > dr >= db
        {0.28f, 0.46f, 0.38f}, // dg >= db > dr
        {0.28f, 0.36f, 0.47f}, // db > dg > dr
    };
    for (const Vec3& p : probes) {
        const Vec3 got = affineLut.sampleTetrahedral(p);
        const Vec3 exp = exactFn(p.x, p.y, p.z);
        EXPECT_NEAR(got.x, exp.x, 1e-5f);
        EXPECT_NEAR(got.y, exp.y, 1e-5f);
        EXPECT_NEAR(got.z, exp.z, 1e-5f);
    }

    // 2. Non-linear off-axis LUT whose neutral gray diagonal `c(k,k,k) = (k^2, k^2, k^2)`:
    //    Tetrahedral interpolation along `r == g == b` NEVER touches off-diagonal chroma vertices!
    CubeLut neutralGuardLut = CubeLut::makeIdentity(9U);
    for (std::uint32_t ib = 0; ib < 9U; ++ib) {
        for (std::uint32_t ig = 0; ig < 9U; ++ig) {
            for (std::uint32_t ir = 0; ir < 9U; ++ir) {
                Vec3& entry = neutralGuardLut.table[(ib * 9U + ig) * 9U + ir];
                if (ir == ig && ig == ib) {
                    const float k = static_cast<float>(ir) / 8.0f;
                    entry = Vec3{k * k, k * k, k * k};
                } else {
                    // Wild chroma tint off the neutral axis
                    entry = Vec3{1.0f, 0.0f, 0.5f};
                }
            }
        }
    }
    for (int step = 0; step <= 40; ++step) {
        const float gray = static_cast<float>(step) / 40.0f;
        const Vec3 out = neutralGuardLut.sampleTetrahedral(gray, gray, gray);
        EXPECT_NEAR(out.x, out.y, 1e-6f);
        EXPECT_NEAR(out.y, out.z, 1e-6f);
    }
}

TEST(ColorGradeCoreTest,
     IdentityCheckCurveBakerWheelBijectionUndoCoalescingJsonAndTemplateLutStrip) {
    ColorGrade grade;
    EXPECT_TRUE(isColorGradeIdentity(grade));
    EXPECT_FALSE(hasStoredColorGradeAdjustments(grade));

    const auto idBake = bakeColorGradeCurveLut(grade, 256U);
    EXPECT_FALSE(idBake.primaryActive);
    EXPECT_FALSE(idBake.secondaryActive);
    EXPECT_EQ(idBake.rgbaFloatPixels.size(), 256U * 2U * 4U);
    EXPECT_NEAR(idBake.rgbaFloatPixels[0], 0.0f, 1e-6f);
    EXPECT_NEAR(idBake.rgbaFloatPixels[255U * 4U + 0], 1.0f, 1e-6f);
    // Row 1 (`hueVs*`) defaults to neutral `0.5`
    EXPECT_NEAR(idBake.rgbaFloatPixels[256U * 4U + 0], 0.5f, 1e-6f);

    // Monotonic S-curve on Master RGB
    grade.curves.masterRgb.setPoints(
        {Vec2{0.0f, 0.0f}, Vec2{0.25f, 0.15f}, Vec2{0.75f, 0.88f}, Vec2{1.0f, 1.0f}});
    EXPECT_FALSE(isColorGradeIdentity(grade));
    const auto sBake = bakeColorGradeCurveLut(grade, 256U);
    EXPECT_TRUE(sBake.primaryActive);
    for (std::size_t i = 1; i < 256U; ++i) {
        const float prevM = sBake.rgbaFloatPixels[(i - 1U) * 4U + 3U];
        const float curM = sBake.rgbaFloatPixels[i * 4U + 3U];
        EXPECT_GE(curM, prevM - 1e-6f); // Strictly monotonic without overshoot!
    }

    // Bypass (`enabled = false`) makes `isColorGradeIdentity == true` while preserving stored edits!
    grade.enabled = false;
    EXPECT_TRUE(isColorGradeIdentity(grade));
    EXPECT_TRUE(hasStoredColorGradeAdjustments(grade));
    grade.enabled = true;

    // 2D Color Wheel zero-mean chroma bijection
    for (const Vec2& pt : {Vec2{0.0f, 0.0f},
                           Vec2{0.65f, -0.35f},
                           Vec2{-0.40f, 0.70f},
                           Vec2{-0.55f, -0.55f}}) {
        const Vec4 rgbOff = wheelDiscToRgbOffset(pt.x, pt.y, 0.15f, 0.5f);
        EXPECT_NEAR(rgbOff.x + rgbOff.y + rgbOff.z, 0.0f, 1e-5f); // Zero luma crosstalk!
        EXPECT_NEAR(rgbOff.w, 0.15f, 1e-6f);
        const Vec2 recovered = rgbOffsetToWheelDisc(rgbOff, 0.5f);
        EXPECT_NEAR(recovered.x, pt.x, 1e-5f);
        EXPECT_NEAR(recovered.y, pt.y, 1e-5f);
    }

    // SetColorGradeCommand Undo/Redo, locked track protection, `mergeKey` coalescing & JSON round-trip
    Project proj;
    proj.name = "Color Grade Core Project";
    MediaAsset asset;
    asset.id = AssetId{"a1"};
    asset.filePath = "C:/Users/Creator/Videos/clip.mp4";
    asset.kind = MediaKind::Video;
    asset.duration = RationalTime{90, kRate30};
    asset.video = VideoStreamInfo{
        1920, 1080, kRate30, false, "nv12", "h264", ColorSpace::bt709Limited()};
    proj.assets.emplace(asset.id, asset);

    Sequence seq;
    seq.id = SequenceId{"seq_cg"};
    seq.frameRate = kRate30;
    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    Clip clip;
    clip.id = ClipId{"c1"};
    clip.source = MediaClipSource{asset.id};
    clip.timelineStart = RationalTime{0, kRate30};
    clip.duration = RationalTime{60, kRate30};
    v1.clips.push_back(clip);
    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const Project cleanSnapshot = proj;
    CommandStack stack;

    // Locked track check
    proj.sequences.at(seq.id).tracks[0].locked = true;
    EXPECT_EQ(
        stack.execute(std::make_unique<SetColorGradeCommand>(seq.id, clip.id, grade), proj)
            .error()
            .code,
        ErrorCode::InvalidState);
    proj.sequences.at(seq.id).tracks[0].locked = false;

    // 4-step coalesced wheel drag -> 1 Undo step!
    for (float step : {0.1f, 0.25f, 0.45f, 0.60f}) {
        ColorGrade dragG = grade;
        dragG.basic.exposure = 0.75f;
        dragG.wheels.lift = wheelDiscToRgbOffset(-step, 0.2f, -0.05f);
        dragG.lut.enabled = true;
        dragG.lut.lutPath = std::filesystem::path("C:/Users/Creator/LUTs/private_film.cube");
        dragG.lut.intensity.setStaticValue(0.8f);
        ASSERT_TRUE(stack
                        .execute(std::make_unique<SetColorGradeCommand>(
                                     seq.id, clip.id, dragG, "drag_lift_wheel"),
                                 proj)
                        .hasValue());
    }
    EXPECT_EQ(stack.undoCount(), 1U);

    // Lossless JSON round-trip
    const auto jsonRes = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(jsonRes.hasValue());
    const auto parsedProj = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(parsedProj.hasValue());
    EXPECT_EQ(parsedProj.value(), proj);

    // `.cptpl` template export strips private absolute `.cube` path while preserving Wheels & Curves!
    TemplateManifest mf;
    mf.templateName = "Graded Template";
    const auto tplRes = exportProjectToTemplate(proj, mf, {clip.id});
    ASSERT_TRUE(tplRes.hasValue()) << tplRes.error().message;
    const Clip& tplClip = tplRes->templateProject.sequences.at(seq.id).tracks[0].clips[0];
    EXPECT_TRUE(tplClip.colorGrade.lut.lutPath.empty());
    EXPECT_FALSE(tplClip.colorGrade.lut.enabled);
    EXPECT_NEAR(tplClip.colorGrade.basic.exposure, 0.75f, 1e-6f);
    EXPECT_FALSE(isColorWheelsIdentity(tplClip.colorGrade.wheels));

    // Single Undo restores exact ungraded project!
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, cleanSnapshot);
    ASSERT_TRUE(stack.redo(proj).hasValue());
    EXPECT_FALSE(isColorGradeIdentity(proj.sequences.at(seq.id).tracks[0].clips[0].colorGrade));
}

TEST(ColorGradeCoreTest, HslSecondaryWeightsAreSmoothCompleteAndSelective) {
    // The eight weights add up to one at every hue and change without a jump
    for (std::size_t i = 0; i < kHslColorRangeCount; ++i) {
        const auto range = static_cast<HslColorRange>(i);
        float prev = hslColorRangeWeight(range, 0.0f);
        for (float hue = 0.5f; hue <= 360.0f; hue += 0.5f) {
            const float w = hslColorRangeWeight(range, hue);
            EXPECT_LT(std::abs(w - prev), 0.03f) << hslColorRangeId(range) << " at " << hue;
            prev = w;
        }
    }
    for (float hue = -90.0f; hue <= 450.0f; hue += 1.0f) {
        float sum = 0.0f;
        for (std::size_t i = 0; i < kHslColorRangeCount; ++i) {
            sum += hslColorRangeWeight(static_cast<HslColorRange>(i), hue);
        }
        EXPECT_NEAR(sum, 1.0f, 1e-5f) << hue;
    }
    EXPECT_FLOAT_EQ(hslColorRangeWeight(HslColorRange::Green, 120.0f), 1.0f);
    EXPECT_FLOAT_EQ(hslColorRangeWeight(HslColorRange::Red, 360.0f), 1.0f);

    // Neutral settings return the input for any colour
    for (int r = 0; r <= 4; ++r) {
        for (int g = 0; g <= 4; ++g) {
            for (int b = 0; b <= 4; ++b) {
                const Vec3 in{r / 4.0f, g / 4.0f, b / 4.0f};
                const Vec3 out = applyHslSecondary(in, HslSecondary{});
                EXPECT_NEAR(out.x, in.x, 1e-4f);
                EXPECT_NEAR(out.y, in.y, 1e-4f);
                EXPECT_NEAR(out.z, in.z, 1e-4f);
            }
        }
    }

    // Desaturating Green turns green grey; red, blue, and grey stay exactly as they were
    ColorGrade grade;
    grade.hslSecondary[HslColorRange::Green].saturationShift = -1.0f;
    EXPECT_FALSE(isColorGradeIdentity(grade));
    EXPECT_TRUE(hasStoredColorGradeAdjustments(grade));
    const Vec3 green = evaluateColorGradeCpu(Vec3{0.2f, 0.8f, 0.2f}, grade);
    EXPECT_NEAR(green.x, green.y, 1e-4f);
    EXPECT_NEAR(green.y, 0.5f, 1e-4f);
    for (const Vec3& in :
         {Vec3{0.8f, 0.1f, 0.1f}, Vec3{0.1f, 0.1f, 0.8f}, Vec3{0.5f, 0.5f, 0.5f}}) {
        const Vec3 out = evaluateColorGradeCpu(in, grade);
        EXPECT_NEAR(out.x, in.x, 1e-4f);
        EXPECT_NEAR(out.y, in.y, 1e-4f);
        EXPECT_NEAR(out.z, in.z, 1e-4f);
    }

    // Full hue shift turns pure red by 30 degrees; lightness moves half way to white and black
    HslSecondary red;
    red[HslColorRange::Red].hueShift = 1.0f;
    const Vec3 orange = applyHslSecondary(Vec3{1.0f, 0.0f, 0.0f}, red);
    EXPECT_NEAR(orange.x, 1.0f, 1e-4f);
    EXPECT_NEAR(orange.y, 0.5f, 1e-3f);
    EXPECT_NEAR(orange.z, 0.0f, 1e-4f);
    red = {};
    red[HslColorRange::Red].lightnessShift = 1.0f;
    EXPECT_NEAR(applyHslSecondary(Vec3{1.0f, 0.0f, 0.0f}, red).y, 0.5f, 1e-3f);
    red[HslColorRange::Red].lightnessShift = -1.0f;
    EXPECT_NEAR(applyHslSecondary(Vec3{1.0f, 0.0f, 0.0f}, red).x, 0.5f, 1e-3f);
}

TEST(ColorGradeCoreTest, SharpenAndHslSecondaryJsonIsOptionalClampedAndValidated) {
    Project proj;
    Sequence seq;
    seq.id = SequenceId{"seq"};
    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    Clip clip;
    clip.id = ClipId{"c1"};
    clip.source = SolidColorSource{};
    clip.timelineStart = RationalTime{0, kRate30};
    clip.duration = RationalTime{30, kRate30};
    v1.clips.push_back(clip);
    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    // Neutral grades write neither field, so files stay identical to earlier versions
    const std::string neutral = serializeProjectToJson(proj, -1).value();
    EXPECT_EQ(neutral.find("sharpen"), std::string::npos);
    EXPECT_EQ(neutral.find("hslSecondary"), std::string::npos);
    EXPECT_EQ(deserializeProjectFromJson(neutral).value(), proj);

    ColorGrade& grade = proj.sequences.at(seq.id).tracks[0].clips[0].colorGrade;
    grade.sharpen = 0.5f;
    EXPECT_FALSE(isColorGradeIdentity(grade));
    EXPECT_TRUE(hasStoredColorGradeAdjustments(grade));
    grade.hslSecondary[HslColorRange::Cyan] = {0.25f, -0.5f, 0.75f};
    grade.hslSecondary[HslColorRange::Magenta].hueShift = -1.0f;
    const std::string json = serializeProjectToJson(proj, -1).value();
    EXPECT_EQ(deserializeProjectFromJson(json).value(), proj);

    const auto edited = [&json](const std::string& from, const std::string& to) {
        std::string s = json;
        const std::size_t at = s.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        return deserializeProjectFromJson(s.replace(at, from.size(), to));
    };
    const auto clamped = edited("\"sharpen\":0.5", "\"sharpen\":9.0");
    ASSERT_TRUE(clamped.hasValue());
    EXPECT_FLOAT_EQ(clamped->sequences.at(seq.id).tracks[0].clips[0].colorGrade.sharpen, 1.0f);
    EXPECT_FALSE(edited("\"sharpen\":0.5", "\"sharpen\":\"lots\"").hasValue());
    EXPECT_FALSE(edited("\"saturationShift\":-0.5", "\"saturationShift\":true").hasValue());
}

TEST(ColorGradeCoreTest, AutoColorCorrectionStretchesLevelsAndNeutralizesCast) {
    // Ramp from `lo` to `hi` with an optional warm (+) or cold (-) cast
    const auto analyze = [](float lo, float hi, float cast) {
        AutoColorHistogram h;
        for (int i = 0; i < 2000; ++i) {
            const float v = lo + (hi - lo) * static_cast<float>(i) / 1999.0f;
            h.addSample(Vec3{v + cast, v, v - cast});
        }
        return computeAutoColorCorrection(h);
    };
    const auto graded = [](const AutoColorCorrection& c, Vec3 in) {
        ColorGrade g;
        applyAutoColorCorrection(g, c);
        return evaluateColorGradeCpu(in, g);
    };

    // Under-exposed: brighter, white point lands near the top without clipping
    const auto dark = analyze(0.02f, 0.35f, 0.0f);
    ASSERT_TRUE(dark.usable);
    EXPECT_GT(dark.exposure, 0.8f);
    EXPECT_FLOAT_EQ(dark.temperature, 0.0f);
    EXPECT_NEAR(graded(dark, Vec3{0.35f, 0.35f, 0.35f}).y, 0.95f, 0.04f);
    EXPECT_LT(graded(dark, Vec3{0.02f, 0.02f, 0.02f}).y, 0.08f);

    // Over-exposed: darker with more contrast
    const auto bright = analyze(0.55f, 1.0f, 0.0f);
    ASSERT_TRUE(bright.usable);
    EXPECT_LT(bright.exposure, -0.2f);
    EXPECT_GT(bright.contrast, 1.2f);
    EXPECT_LT(graded(bright, Vec3{0.55f, 0.55f, 0.55f}).y, 0.35f);

    // Flat grey haze: contrast is limited, and the range ends up centred
    const auto haze = analyze(0.40f, 0.60f, 0.0f);
    ASSERT_TRUE(haze.usable);
    EXPECT_FLOAT_EQ(haze.contrast, 1.8f);
    EXPECT_NEAR(graded(haze, Vec3{0.5f, 0.5f, 0.5f}).y, 0.485f, 0.03f);

    // A frame that already uses the full range is left alone
    const auto good = analyze(0.01f, 0.97f, 0.0f);
    ASSERT_TRUE(good.usable);
    EXPECT_NEAR(good.exposure, 0.0f, 0.06f);
    EXPECT_NEAR(good.contrast, 1.0f, 0.06f);
    EXPECT_FLOAT_EQ(good.temperature, 0.0f);

    // Warm and cold casts are pulled back to neutral
    for (const float cast : {0.05f, -0.05f}) {
        const auto c = analyze(0.10f, 0.90f, cast);
        ASSERT_TRUE(c.usable);
        EXPECT_LT(c.temperature * cast, 0.0f);
        const Vec3 mid = graded(c, Vec3{0.5f + cast, 0.5f, 0.5f - cast});
        EXPECT_LT(std::abs(mid.x - mid.z), 0.02f);
    }

    // Nothing to analyse
    EXPECT_FALSE(computeAutoColorCorrection(AutoColorHistogram{}).usable);
    EXPECT_FALSE(analyze(0.0f, 0.0f, 0.0f).usable);
    EXPECT_FALSE(analyze(0.5f, 0.5f, 0.0f).usable);
    ColorGrade untouched;
    untouched.basic.exposure = 0.7f;
    const ColorGrade before = untouched;
    applyAutoColorCorrection(untouched, analyze(0.5f, 0.5f, 0.0f));
    EXPECT_EQ(untouched, before);

    // Only exposure, contrast, and temperature change
    untouched.basic.saturation = 1.4f;
    untouched.sharpen = 0.3f;
    applyAutoColorCorrection(untouched, dark);
    EXPECT_FLOAT_EQ(untouched.basic.saturation, 1.4f);
    EXPECT_FLOAT_EQ(untouched.sharpen, 0.3f);
    EXPECT_FLOAT_EQ(untouched.basic.exposure, dark.exposure);
}

} // namespace
