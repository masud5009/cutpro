#include <cutpro/core/math/color_match.h>
#include <cutpro/core/math/cube_lut.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace {

using namespace cutpro::core;

// Synthesizes a rich, deterministic natural scene frame (`width x height`) containing sky, foliage,
// skin-tone portrait region, warm wood, neutral concrete ramp, shadows, and highlights.
ColorMatchFrame makeRichSceneFrame(std::uint32_t width = 128U, std::uint32_t height = 72U) {
    ColorMatchFrame f;
    f.width = width;
    f.height = height;
    f.rgb.resize(static_cast<std::size_t>(width) * height);

    for (std::uint32_t y = 0; y < height; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
        for (std::uint32_t x = 0; x < width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
            Vec3 c;
            if (v < 0.30f) {
                // Sky gradient with soft clouds
                const float t = v / 0.30f;
                c = Vec3{0.34f + 0.28f * t, 0.54f + 0.22f * t, 0.84f + 0.08f * t};
            } else if (u > 0.36f && u < 0.64f && v >= 0.30f && v < 0.72f) {
                // Portrait skin-tone region with gentle shading
                const float shade = 0.78f + 0.32f * (1.0f - std::abs(u - 0.50f) * 4.0f);
                c = Vec3{0.73f * shade, 0.54f * shade, 0.44f * shade};
            } else if (u <= 0.36f) {
                // Foliage & shadowed greenery
                const float shade = 0.45f + 0.65f * u / 0.36f;
                c = Vec3{0.24f * shade, 0.48f * shade, 0.22f * shade};
            } else {
                // Warm wood + neutral stone ramp across bottom/right
                const float ramp = 0.12f + 0.76f * ((u - 0.64f) / 0.36f * 0.6f + (v - 0.30f) * 0.5f);
                if (v < 0.65f) {
                    c = Vec3{ramp * 1.12f, ramp * 0.94f, ramp * 0.76f};
                } else {
                    c = Vec3{ramp, ramp, ramp};
                }
            }
            f.rgb[static_cast<std::size_t>(y) * width + x] = Vec3{
                std::clamp(c.x, 0.0f, 1.0f),
                std::clamp(c.y, 0.0f, 1.0f),
                std::clamp(c.z, 0.0f, 1.0f),
            };
        }
    }
    return f;
}

float meanAbsRgbDiff(const ColorMatchFrame& a, const ColorMatchFrame& b) {
    if (!a.valid() || !b.valid() || a.width != b.width || a.height != b.height) {
        return 1.0f;
    }
    double sum = 0.0;
    for (std::size_t i = 0; i < a.rgb.size(); ++i) {
        sum += static_cast<double>(std::abs(a.rgb[i].x - b.rgb[i].x) +
                                   std::abs(a.rgb[i].y - b.rgb[i].y) +
                                   std::abs(a.rgb[i].z - b.rgb[i].z)) /
               3.0;
    }
    return static_cast<float>(sum / static_cast<double>(a.rgb.size()));
}

TEST(ColorMatchCoreTest, MatchingClipToItselfChangesAlmostNothingAndIsDeterministic) {
    const ColorMatchFrame scene = makeRichSceneFrame();
    const std::vector<ColorMatchFrame> frames{scene, scene, scene};
    const ColorMatchSampleSet set = buildColorMatchSampleSet(frames);
    ASSERT_TRUE(set.usable);
    EXPECT_EQ(set.framesUsed, 3U);

    const ColorMatchResult selfMatch = solveColorMatchGrade(set, set);
    ASSERT_TRUE(selfMatch.usable);
    // Editable controls Only: zero LUT baked
    EXPECT_TRUE(selfMatch.grade.lut.lutPath.empty());
    EXPECT_FALSE(selfMatch.grade.lut.enabled);
    EXPECT_TRUE(isColorGradeIdentity(selfMatch.grade));

    const ColorMatchFrame after = evaluateGradeOnColorMatchFrame(scene, selfMatch.grade);
    EXPECT_LT(meanAbsRgbDiff(scene, after), 1e-5f);

    // Determinism across repeated runs
    for (int run = 0; run < 5; ++run) {
        const ColorMatchSampleSet setAgain = buildColorMatchSampleSet(frames);
        const ColorMatchResult again = solveColorMatchGrade(setAgain, setAgain);
        EXPECT_EQ(again.grade, selfMatch.grade);
    }
}

TEST(ColorMatchCoreTest, KnownArtificialShiftsComeMeasurablyCloserToOriginal) {
    const ColorMatchFrame original = makeRichSceneFrame(160U, 90U);
    const ColorMatchSampleSet refSet = buildColorMatchSampleSet(original);
    ASSERT_TRUE(refSet.usable);

    // Shift A: Dark, flat contrast, cold blue-green cast, desaturated
    ColorGrade shiftAGrade;
    shiftAGrade.basic.exposure = -0.70f;
    shiftAGrade.basic.contrast = 0.72f;
    shiftAGrade.basic.temperature = -0.45f;
    shiftAGrade.basic.tint = -0.30f;
    shiftAGrade.basic.saturation = 0.58f;
    const ColorMatchFrame shiftedA = evaluateGradeOnColorMatchFrame(original, shiftAGrade);

    const float diffBeforeA = meanAbsRgbDiff(original, shiftedA);
    ASSERT_GT(diffBeforeA, 0.08f);

    const ColorMatchSampleSet targetSetA = buildColorMatchSampleSet(shiftedA);
    const ColorMatchResult matchA = solveColorMatchGrade(refSet, targetSetA);
    ASSERT_TRUE(matchA.usable);
    EXPECT_TRUE(matchA.grade.lut.lutPath.empty()); // Never baked into a LUT!
    EXPECT_GT(matchA.grade.basic.exposure, 0.25f);
    EXPECT_GT(matchA.grade.basic.contrast, 1.08f);
    // Stage-1 temperature runs before ~3.8x downstream `exp2(exposure)*contrast*saturation` gain,
    // so `+0.09..+0.13` in Stage 1 produces the full `+0.40` output warmth recovery!
    EXPECT_GT(matchA.grade.basic.temperature, 0.08f);
    EXPECT_GT(matchA.grade.basic.saturation, 1.15f);

    const ColorMatchFrame recoveredA = evaluateGradeOnColorMatchFrame(shiftedA, matchA.grade);
    const float diffAfterA = meanAbsRgbDiff(original, recoveredA);
    EXPECT_LT(diffAfterA, diffBeforeA * 0.35f)
        << "before=" << diffBeforeA << " after=" << diffAfterA;

    // Shift B: Over-bright, warm amber/magenta cast, oversaturated + split-toned wheels
    ColorGrade shiftBGrade;
    shiftBGrade.basic.exposure = 0.55f;
    shiftBGrade.basic.contrast = 1.25f;
    shiftBGrade.basic.temperature = 0.42f;
    shiftBGrade.basic.tint = 0.32f;
    shiftBGrade.basic.saturation = 1.45f;
    shiftBGrade.wheels.lift = wheelDiscToRgbOffset(0.30f, -0.20f, 0.0f);
    shiftBGrade.wheels.gain = wheelDiscToRgbOffset(-0.25f, 0.30f, 0.0f);
    const ColorMatchFrame shiftedB = evaluateGradeOnColorMatchFrame(original, shiftBGrade);

    const float diffBeforeB = meanAbsRgbDiff(original, shiftedB);
    ASSERT_GT(diffBeforeB, 0.07f);

    const ColorMatchSampleSet targetSetB = buildColorMatchSampleSet(shiftedB);
    const ColorMatchResult matchB = solveColorMatchGrade(refSet, targetSetB);
    ASSERT_TRUE(matchB.usable);

    const ColorMatchFrame recoveredB = evaluateGradeOnColorMatchFrame(shiftedB, matchB.grade);
    const float diffAfterB = meanAbsRgbDiff(original, recoveredB);
    EXPECT_LT(diffAfterB, diffBeforeB * 0.45f)
        << "before=" << diffBeforeB << " after=" << diffAfterB;

    // Exact determinism on non-trivial solved grade
    const ColorMatchResult matchB2 = solveColorMatchGrade(refSet, targetSetB);
    EXPECT_EQ(matchB.grade, matchB2.grade);
}

TEST(ColorMatchCoreTest, BlackBarsClippedPixelsAndTransparentAreasDoNotDisturbResult) {
    const ColorMatchFrame cleanRef = makeRichSceneFrame(160U, 54U);
    const ColorMatchSampleSet refSet = buildColorMatchSampleSet(cleanRef);

    // 1. Embed the exact `160x54` scene inside a `160x90` frame with 18px top & 18px bottom
    //    letterbox black bars (40% of total pixels are black!)
    ColorMatchFrame letterboxedSame;
    letterboxedSame.width = 160U;
    letterboxedSame.height = 90U;
    letterboxedSame.rgb.assign(160U * 90U, Vec3{0.008f, 0.008f, 0.010f});
    const std::uint32_t barH = 18U;
    for (std::uint32_t y = 0; y < cleanRef.height; ++y) {
        for (std::uint32_t x = 0; x < cleanRef.width; ++x) {
            letterboxedSame.rgb[static_cast<std::size_t>(y + barH) * letterboxedSame.width + x] =
                cleanRef.rgb[static_cast<std::size_t>(y) * cleanRef.width + x];
        }
    }

    const ActiveContentRect activeRect = detectActiveContentRect(letterboxedSame);
    EXPECT_TRUE(activeRect.strippedBars);
    EXPECT_EQ(activeRect.y, barH);
    EXPECT_EQ(activeRect.height, cleanRef.height);

    // Matching clean scene to letterboxed identical scene changes almost nothing!
    const ColorMatchSampleSet letterboxedSameSet = buildColorMatchSampleSet(letterboxedSame);
    ASSERT_TRUE(letterboxedSameSet.usable);
    EXPECT_TRUE(letterboxedSameSet.hadBlackBars);
    const ColorMatchResult barSelfMatch = solveColorMatchGrade(refSet, letterboxedSameSet);
    ASSERT_TRUE(barSelfMatch.usable);
    EXPECT_NEAR(barSelfMatch.grade.basic.exposure, 0.0f, 0.02f);
    EXPECT_NEAR(barSelfMatch.grade.basic.contrast, 1.0f, 0.02f);
    EXPECT_NEAR(barSelfMatch.grade.basic.temperature, 0.0f, 0.02f);

    // 2. Pillarbox vertical bars (`32px` left & right around `96x54` shifted scene) + known shift
    ColorGrade coldDarkShift;
    coldDarkShift.basic.exposure = -0.60f;
    coldDarkShift.basic.temperature = -0.40f;
    const ColorMatchFrame cleanPillarSrc = makeRichSceneFrame(96U, 54U);
    const ColorMatchSampleSet pillarRefSet = buildColorMatchSampleSet(cleanPillarSrc);
    const ColorMatchFrame shiftedClean = evaluateGradeOnColorMatchFrame(cleanPillarSrc, coldDarkShift);

    ColorMatchFrame shiftedPillarbox;
    shiftedPillarbox.width = 160U;
    shiftedPillarbox.height = 54U;
    shiftedPillarbox.rgb.assign(160U * 54U, Vec3{0.0f, 0.0f, 0.0f});
    const std::uint32_t barW = 32U;
    for (std::uint32_t y = 0; y < shiftedClean.height; ++y) {
        for (std::uint32_t x = 0; x < shiftedClean.width; ++x) {
            shiftedPillarbox.rgb[static_cast<std::size_t>(y) * shiftedPillarbox.width + (x + barW)] =
                shiftedClean.rgb[static_cast<std::size_t>(y) * shiftedClean.width + x];
        }
    }
    const ColorMatchResult cleanSolve =
        solveColorMatchGrade(pillarRefSet, buildColorMatchSampleSet(shiftedClean));
    const ColorMatchResult pillarSolve =
        solveColorMatchGrade(pillarRefSet, buildColorMatchSampleSet(shiftedPillarbox));
    ASSERT_TRUE(pillarSolve.usable);
    EXPECT_NEAR(pillarSolve.grade.basic.exposure, cleanSolve.grade.basic.exposure, 0.03f);
    EXPECT_NEAR(pillarSolve.grade.basic.temperature, cleanSolve.grade.basic.temperature, 0.03f);

    // 3. Transparent areas (60% of frame has alpha == 0 with wild bright magenta RGB underneath)
    ColorMatchFrame transparentOverlay = shiftedClean;
    transparentOverlay.alpha.assign(transparentOverlay.rgb.size(), 1.0f);
    for (std::size_t i = 0; i < transparentOverlay.rgb.size(); ++i) {
        if ((i % 5U) < 3U) {
            transparentOverlay.alpha[i] = 0.0f;
            transparentOverlay.rgb[i] = Vec3{1.0f, 0.0f, 1.0f}; // Must be completely ignored!
        }
    }
    const ColorMatchResult alphaSolve =
        solveColorMatchGrade(pillarRefSet, buildColorMatchSampleSet(transparentOverlay));
    ASSERT_TRUE(alphaSolve.usable);
    EXPECT_NEAR(alphaSolve.grade.basic.exposure, cleanSolve.grade.basic.exposure, 0.08f);
    EXPECT_NEAR(alphaSolve.grade.basic.tint, cleanSolve.grade.basic.tint, 0.08f);

    // 4. Clipped specular highlights (top 15% blown to pure white `(1,1,1)`)
    ColorMatchFrame withClippedSky = shiftedClean;
    for (std::uint32_t y = 0; y < 8U; ++y) {
        for (std::uint32_t x = 0; x < withClippedSky.width; ++x) {
            withClippedSky.rgb[static_cast<std::size_t>(y) * withClippedSky.width + x] =
                Vec3{1.0f, 1.0f, 1.0f};
        }
    }
    const ColorMatchResult clippedSolve =
        solveColorMatchGrade(pillarRefSet, buildColorMatchSampleSet(withClippedSky));
    ASSERT_TRUE(clippedSolve.usable);
    EXPECT_GT(clippedSolve.grade.basic.exposure, 0.18f);
    EXPECT_GT(clippedSolve.grade.basic.temperature, 0.06f);
}

TEST(ColorMatchCoreTest, StrengthSliderSkinProtectionExistingExtrasAndProjectSaveLoad) {
    const ColorMatchFrame targetScene = makeRichSceneFrame(128U, 72U);
    // Strong stylized cold cyan/blue reference
    ColorGrade stylizedLook;
    stylizedLook.basic.exposure = -0.35f;
    stylizedLook.basic.temperature = -0.65f;
    stylizedLook.basic.tint = -0.25f;
    stylizedLook.basic.saturation = 0.60f;
    const ColorMatchFrame stylizedRef = evaluateGradeOnColorMatchFrame(targetScene, stylizedLook);

    const ColorMatchSampleSet refSet = buildColorMatchSampleSet(stylizedRef);
    const ColorMatchSampleSet tgtSet = buildColorMatchSampleSet(targetScene);

    // 1. Strength slider `0% -> 50% -> 100%`
    ColorMatchOptions opt0{.strength = 0.0f};
    ColorMatchOptions opt50{.strength = 0.5f};
    ColorMatchOptions opt100{.strength = 1.0f};

    const ColorGrade g0 = solveColorMatchGrade(refSet, tgtSet, {}, opt0).grade;
    const ColorGrade g50 = solveColorMatchGrade(refSet, tgtSet, {}, opt50).grade;
    const ColorGrade g100 = solveColorMatchGrade(refSet, tgtSet, {}, opt100).grade;

    EXPECT_TRUE(isColorGradeIdentity(g0));
    const float d0 = meanAbsRgbDiff(stylizedRef, evaluateGradeOnColorMatchFrame(targetScene, g0));
    const float d50 = meanAbsRgbDiff(stylizedRef, evaluateGradeOnColorMatchFrame(targetScene, g50));
    const float d100 =
        meanAbsRgbDiff(stylizedRef, evaluateGradeOnColorMatchFrame(targetScene, g100));
    EXPECT_GT(d0, d50);
    EXPECT_GT(d50, d100);

    // 2. "Protect skin tones" keeps skin pixels measurably closer to natural skin while still
    //    shifting non-skin sky/foliage toward the stylized reference!
    ColorMatchOptions optSkin{.strength = 1.0f, .protectSkinTones = true};
    const ColorGrade gSkin = solveColorMatchGrade(refSet, tgtSet, {}, optSkin).grade;
    EXPECT_FALSE(isSecondaryHueCurvesIdentity(gSkin.curves)); // Uses editable Hue curves!

    const Vec3 naturalSkin{0.72f, 0.53f, 0.43f};
    const Vec3 unprotectedSkin = evaluateColorGradeCpu(naturalSkin, g100);
    const Vec3 protectedSkin = evaluateColorGradeCpu(naturalSkin, gSkin);
    // Measure chromaticity / opponent-chroma preservation `(R - B, G - 0.5*(R+B))` normalized by luma
    // so scene-level exposure matching is separated from skin colour cast!
    auto skinChromaError = [&](const Vec3& c) {
        const float yOrig = 0.2126f * naturalSkin.x + 0.7152f * naturalSkin.y + 0.0722f * naturalSkin.z;
        const float yCur = std::max(0.05f, 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z);
        const Vec3 scaled{c.x * (yOrig / yCur), c.y * (yOrig / yCur), c.z * (yOrig / yCur)};
        return std::abs(scaled.x - naturalSkin.x) + std::abs(scaled.y - naturalSkin.y) +
               std::abs(scaled.z - naturalSkin.z);
    };
    const float skinErrUnprotected = skinChromaError(unprotectedSkin);
    const float skinErrProtected = skinChromaError(protectedSkin);
    EXPECT_LT(skinErrProtected, skinErrUnprotected * 0.50f)
        << "unprotected=" << skinErrUnprotected << " protected=" << skinErrProtected;
    // Meanwhile non-skin sky (`h ~ 0.60`) still shifts strongly toward the stylized reference!
    const Vec3 skyOrig{0.38f, 0.56f, 0.85f};
    const Vec3 skyRef = evaluateColorGradeCpu(skyOrig, stylizedLook);
    const Vec3 skyProtected = evaluateColorGradeCpu(skyOrig, gSkin);
    const float skyDiffBefore = std::abs(skyOrig.x - skyRef.x) + std::abs(skyOrig.y - skyRef.y) +
                                std::abs(skyOrig.z - skyRef.z);
    const float skyDiffAfter = std::abs(skyProtected.x - skyRef.x) +
                               std::abs(skyProtected.y - skyRef.y) +
                               std::abs(skyProtected.z - skyRef.z);
    EXPECT_LT(skyDiffAfter, skyDiffBefore * 0.55f);

    // 3. Existing LUT, HSL secondary, and sharpening kept vs replaced + overwrite detection
    ColorGrade existing;
    existing.lut.enabled = true;
    existing.lut.lutPath = "C:/LUTs/creative.cube";
    existing.lut.intensity.setStaticValue(0.75f);
    existing.hslSecondary[HslColorRange::Blue].saturationShift = 0.35f;
    existing.sharpen = 0.45f;

    EXPECT_FALSE(willColorMatchOverwriteExistingGrade(existing, /*keepExistingExtras=*/true));
    EXPECT_TRUE(willColorMatchOverwriteExistingGrade(existing, /*keepExistingExtras=*/false));
    existing.basic.exposure = 0.5f;
    EXPECT_TRUE(willColorMatchOverwriteExistingGrade(existing, /*keepExistingExtras=*/true));

    const ColorGrade kept =
        solveColorMatchGrade(refSet, tgtSet, existing, {.keepExistingExtras = true}).grade;
    EXPECT_EQ(kept.lut, existing.lut);
    EXPECT_EQ(kept.hslSecondary, existing.hslSecondary);
    EXPECT_FLOAT_EQ(kept.sharpen, 0.45f);

    const ColorGrade replaced =
        solveColorMatchGrade(refSet, tgtSet, existing, {.keepExistingExtras = false}).grade;
    EXPECT_TRUE(replaced.lut.lutPath.empty());
    EXPECT_FALSE(replaced.lut.enabled);
    EXPECT_TRUE(isHslSecondaryIdentity(replaced.hslSecondary));
    EXPECT_FLOAT_EQ(replaced.sharpen, 0.0f);

    // 4. Project JSON round-trip at `schemaVersion == 1`
    Project proj;
    Sequence seq;
    seq.id = SequenceId{"seq"};
    Track tr;
    tr.id = TrackId{"v1"};
    tr.type = TrackType::Video;
    Clip clip;
    clip.id = ClipId{"c1"};
    clip.source = SolidColorSource{};
    clip.duration = RationalTime{60, kRate30};
    clip.colorGrade = gSkin;
    clip.colorGrade.hslSecondary = kept.hslSecondary;
    clip.colorGrade.sharpen = kept.sharpen;
    tr.clips.push_back(clip);
    seq.tracks.push_back(tr);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto json = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(json.hasValue());
    EXPECT_NE(json->find("\"schemaVersion\": 1"), std::string::npos);
    const auto loaded = deserializeProjectFromJson(*json);
    ASSERT_TRUE(loaded.hasValue());
    EXPECT_EQ(loaded->sequences.at(seq.id).tracks[0].clips[0].colorGrade, clip.colorGrade);
}

} // namespace
