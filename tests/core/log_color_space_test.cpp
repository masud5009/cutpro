#include <cutpro/core/commands/color_grade_commands.h>
#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/math/log_color_space.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/core/timeline/span_fingerprint.h>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace cutpro::core;

struct OfficialLogAnchor {
    InputColorProfile profile;
    const char* name;
    float code10Black0Pct;  // Published 10-bit code value (0..1023) for 0% black
    float code10Grey18Pct;  // Published 10-bit code value (0..1023) for 18% middle grey
    float code10White90Pct; // Published 10-bit code value (0..1023) for 90% diffuse white
    float linearTolGrey;
    float linearTolWhite;
};

// Reference code values directly from each camera maker's official published specification:
// - Sony: "Technical Summary for S-Gamut3.Cine/S-Log3 and S-Gamut3/S-Log3", Ver. 1.00 (Table 1)
// - Panasonic: "VARICAM V-Log/V-Gamut" Reference Manual, Rev. 1.0 (Section 2, Table of Code Values)
// - Canon: "White Paper: Canon Log Gamma Curves" (Tables for Canon Log 2 & Canon Log 3)
// - ARRI LogC3: "ALEXA Log C Curve - Usage in VFX", 09-Mar-2017 (EI 800 Table)
// - ARRI LogC4: "ARRI LogC4 Logarithmic Color Space Specification", D5000013 (Section 3)
// - Fujifilm F-Log: "F-Log Data Sheet Ver.1.0"
// - Fujifilm F-Log2: "F-Log2 Data Sheet Ver.1.0"
// - Nikon N-Log: "N-Log Specification Document Version 1.0.0" (J35304R01)
// - DJI D-Log: "White Paper on D-Log and D-Gamut", Ver. 1.0
constexpr OfficialLogAnchor kOfficialAnchors[] = {
    {InputColorProfile::SonySLog3SGamut3, "Sony S-Log3 / S-Gamut3", 95.0f, 420.0f, 598.0f, 0.002f, 0.006f},
    {InputColorProfile::SonySLog3SGamut3Cine, "Sony S-Log3 / S-Gamut3.Cine", 95.0f, 420.0f, 598.0f, 0.002f, 0.006f},
    {InputColorProfile::PanasonicVLog, "Panasonic V-Log / V-Gamut", 128.0f, 433.0f, 602.0f, 0.003f, 0.008f},
    {InputColorProfile::CanonLog2, "Canon Log 2 / Cinema Gamut", 95.0f, 407.0f, 575.0f, 0.003f, 0.008f},
    {InputColorProfile::CanonLog3, "Canon Log 3 / Cinema Gamut", 128.0f, 351.0f, 577.0f, 0.003f, 0.008f},
    {InputColorProfile::ArriLogC3, "ARRI LogC3 / Wide Gamut 3", 95.0f, 400.0f, 572.0f, 0.003f, 0.008f},
    {InputColorProfile::ArriLogC4, "ARRI LogC4 / Wide Gamut 4", 95.0f, 285.0f, 428.0f, 0.003f, 0.008f},
    {InputColorProfile::FujifilmFLog, "Fujifilm F-Log / F-Gamut", 95.0f, 470.0f, 705.0f, 0.003f, 0.008f},
    {InputColorProfile::FujifilmFLog2, "Fujifilm F-Log2 / F-Gamut", 95.0f, 400.0f, 570.0f, 0.003f, 0.008f},
    {InputColorProfile::NikonNLog, "Nikon N-Log / Rec.2020", 127.0f, 372.0f, 603.0f, 0.003f, 0.008f},
    {InputColorProfile::DjiDLog, "DJI D-Log / D-Gamut", 95.0f, 408.0f, 586.0f, 0.003f, 0.008f},
};

TEST(LogColorSpaceCoreTest, OfficialReferenceCodeValuesMatchLinearReflectanceAndRoundTrip) {
    for (const OfficialLogAnchor& a : kOfficialAnchors) {
        SCOPED_TRACE(a.name);

        const float encBlack = a.code10Black0Pct / 1023.0f;
        const float encGrey = a.code10Grey18Pct / 1023.0f;
        const float encWhite = a.code10White90Pct / 1023.0f;

        const float linBlack = decodeLogCurveToLinear(a.profile, encBlack);
        const float linGrey = decodeLogCurveToLinear(a.profile, encGrey);
        const float linWhite = decodeLogCurveToLinear(a.profile, encWhite);

        EXPECT_NEAR(linBlack, 0.00f, 0.003f);
        EXPECT_NEAR(linGrey, 0.18f, a.linearTolGrey);
        EXPECT_NEAR(linWhite, 0.90f, a.linearTolWhite);

        // Forward/inverse round-trip across shadows, 18% middle grey, 90% white, and 400% super-white
        for (const float targetLin : {0.0f, 0.02f, 0.18f, 0.50f, 0.90f, 2.0f, 4.0f}) {
            const float encoded = encodeLinearToLogCurve(a.profile, targetLin);
            const float decoded = decodeLogCurveToLinear(a.profile, encoded);
            EXPECT_NEAR(decoded, targetLin, std::max(1e-4f, targetLin * 2e-3f))
                << "targetLin=" << targetLin;
        }
    }
}

TEST(LogColorSpaceCoreTest, GamutMatricesPreserveD65NeutralAndRollOffSmoothly) {
    for (const OfficialLogAnchor& a : kOfficialAnchors) {
        SCOPED_TRACE(a.name);
        const Mat3 m = gamutToRec709Matrix(a.profile);

        // Every row of a D65->D65 colour gamut matrix sums to 1.0 so neutral grey stays neutral
        const Vec3 unitWhite = m.multiply(Vec3{1.0f, 1.0f, 1.0f});
        EXPECT_NEAR(unitWhite.x, 1.0f, 1e-4f);
        EXPECT_NEAR(unitWhite.y, 1.0f, 1e-4f);
        EXPECT_NEAR(unitWhite.z, 1.0f, 1e-4f);

        // 18% middle grey (linear 0.18 < 0.50 roll-off knee) maps directly to BT.709 OETF(0.18)
        const float expectedGrey709 = encodeRec709Oetf(0.18f);
        const float greyCode = a.code10Grey18Pct / 1023.0f;
        const Vec3 outGrey =
            evaluateInputColorTransform(Vec3{greyCode, greyCode, greyCode}, a.profile, 0.0f);
        EXPECT_NEAR(outGrey.x, expectedGrey709, 0.004f);
        EXPECT_NEAR(outGrey.y, expectedGrey709, 0.004f);
        EXPECT_NEAR(outGrey.z, expectedGrey709, 0.004f);
        EXPECT_NEAR(outGrey.x, outGrey.y, 1e-5f);
        EXPECT_NEAR(outGrey.y, outGrey.z, 1e-5f);

        // 90% white rolls off smoothly into `[0.78 .. 0.90]` without hard clipping to 1.0
        const float whiteCode = a.code10White90Pct / 1023.0f;
        const Vec3 outWhite =
            evaluateInputColorTransform(Vec3{whiteCode, whiteCode, whiteCode}, a.profile, 0.0f);
        const float expectedWhite709 = encodeRec709Oetf(applyHighlightRollOffScalar(0.90f));
        EXPECT_NEAR(outWhite.x, expectedWhite709, 0.005f);
        EXPECT_LT(outWhite.x, 0.95f);
        EXPECT_GT(outWhite.x, outGrey.x + 0.25f);

        // Super-white highlights (2x, 4x, 8x linear) remain strictly monotonic and unclipped
        const float c1 = encodeLinearToLogCurve(a.profile, 1.0f);
        const float c2 = encodeLinearToLogCurve(a.profile, 2.0f);
        const float c4 = encodeLinearToLogCurve(a.profile, 4.0f);
        const float c8 = encodeLinearToLogCurve(a.profile, 8.0f);
        const float y1 = evaluateInputColorTransform(Vec3{c1, c1, c1}, a.profile).x;
        const float y2 = evaluateInputColorTransform(Vec3{c2, c2, c2}, a.profile).x;
        const float y4 = evaluateInputColorTransform(Vec3{c4, c4, c4}, a.profile).x;
        const float y8 = evaluateInputColorTransform(Vec3{c8, c8, c8}, a.profile).x;
        EXPECT_LT(y1, y2);
        EXPECT_LT(y2, y4);
        EXPECT_LT(y4, y8);
        EXPECT_LT(y8, 1.0f);
    }

    // Rec.709 and Auto stay exact bit-identical pass-through
    const Vec3 sample{0.123456f, 0.654321f, 0.987654f};
    EXPECT_EQ(evaluateInputColorTransform(sample, InputColorProfile::Rec709, 2.0f), sample);
    EXPECT_EQ(evaluateInputColorTransform(sample, InputColorProfile::Auto, -2.0f), sample);

    // Pre-conversion exposure adjustment (+1 EV doubles scene-linear light: 0.09 -> 0.18)
    const float slog3NinePct = encodeLinearToLogCurve(InputColorProfile::SonySLog3SGamut3Cine, 0.09f);
    const Vec3 plusOneEv = evaluateInputColorTransform(
        Vec3{slog3NinePct, slog3NinePct, slog3NinePct},
        InputColorProfile::SonySLog3SGamut3Cine,
        1.0f);
    EXPECT_NEAR(plusOneEv.x, encodeRec709Oetf(0.18f), 0.002f);
}

TEST(LogColorSpaceCoreTest, MetadataDetectionIsStrictAndNeverGuessesWhenUncertain) {
    const auto detectTags = [](std::initializer_list<std::pair<std::string, std::string>> tags,
                               std::string_view xml = {}) {
        const std::vector<std::pair<std::string, std::string>> vec(tags);
        return detectLogProfileFromMetadata(vec, xml);
    };

    // Unambiguous camera tags and Sony NonRealTimeMeta XML
    const std::string sonyCineXml = R"(<?xml version="1.0" encoding="UTF-8"?>
<NonRealTimeMeta xmlns="urn:schemas-professionalDisc:nonRealTimeMeta:ver.2.00">
  <AcquisitionRecord>
    <Group name="CameraUnitMetadataSet">
      <Item name="CaptureGammaEquation" value="s-log3"/>
      <Item name="CaptureColorPrimaries" value="s-gamut3.cine"/>
    </Group>
  </AcquisitionRecord>
</NonRealTimeMeta>)";
    EXPECT_EQ(detectTags({}, sonyCineXml), InputColorProfile::SonySLog3SGamut3Cine);

    const std::string sonyWideXml = R"(<NonRealTimeMeta>
      <Item name="CaptureGammaEquation" value="rec2100-slog3"/>
      <Item name="CaptureColorPrimaries" value="s-gamut3"/>
    </NonRealTimeMeta>)";
    EXPECT_EQ(detectTags({}, sonyWideXml), InputColorProfile::SonySLog3SGamut3);

    EXPECT_EQ(detectTags({{"com.panasonic.Semi-Pro.metadata.xml",
                           "<ClipMain><Gamma>V-Log</Gamma></ClipMain>"}}),
              InputColorProfile::PanasonicVLog);
    EXPECT_EQ(detectTags({{"gamma", "Canon-Log2"}}), InputColorProfile::CanonLog2);
    EXPECT_EQ(detectTags({{"gamma", "Canon Log 3"}}), InputColorProfile::CanonLog3);
    EXPECT_EQ(detectTags({{"com.arri.camera.ColorGammaSxS", "LOG-C"}}),
              InputColorProfile::ArriLogC3);
    EXPECT_EQ(detectTags({{"com.arri.camera.ColorGamma", "LogC4"}}),
              InputColorProfile::ArriLogC4);
    EXPECT_EQ(detectTags({{"fujifilm_gamma", "F-Log"}}), InputColorProfile::FujifilmFLog);
    EXPECT_EQ(detectTags({{"fujifilm_gamma", "F-Log2"}}), InputColorProfile::FujifilmFLog2);
    EXPECT_EQ(detectTags({{"nikon_gamma", "N-Log"}}), InputColorProfile::NikonNLog);
    EXPECT_EQ(detectTags({{"dji_color_mode", "D-Log"}}), InputColorProfile::DjiDLog);

    // Ambiguous, unsupported, or non-colour tags MUST stay on Rec.709 (never guess)
    EXPECT_EQ(detectTags({}), InputColorProfile::Rec709);
    // S-Log3 without S-Gamut3 vs S-Gamut3.Cine primaries is ambiguous -> stays Rec.709
    EXPECT_EQ(detectTags({{"CaptureGammaEquation", "s-log3"}}), InputColorProfile::Rec709);
    // DJI D-Log M is a different unpublished curve from DJI D-Log -> stays Rec.709
    EXPECT_EQ(detectTags({{"dji_color_mode", "D-Log M"}}), InputColorProfile::Rec709);
    EXPECT_EQ(detectTags({{"dji_color_mode", "DLog-M"}}), InputColorProfile::Rec709);
    // Sony S-Log2 / Canon Log (1) / F-Log2 C / HLG / PQ -> stay Rec.709
    EXPECT_EQ(detectTags({{"CaptureGammaEquation", "s-log2"}}), InputColorProfile::Rec709);
    EXPECT_EQ(detectTags({{"gamma", "Canon Log"}}), InputColorProfile::Rec709);
    EXPECT_EQ(detectTags({{"fujifilm_gamma", "F-Log2 C"}}), InputColorProfile::Rec709);
    EXPECT_EQ(detectTags({{"transfer_characteristics", "arib-std-b67"}}),
              InputColorProfile::Rec709);
    // Arbitrary user title/comment mentioning log must NOT trigger automatic conversion
    EXPECT_EQ(detectTags({{"title", "Test S-Log3 D-Log clip"}, {"comment", "V-Log notes"}}),
              InputColorProfile::Rec709);
}

TEST(LogColorSpaceCoreTest, MultiAssetAndMultiClipCommandsUndoRedoAndCoalesce) {
    Project project;
    Sequence seq;
    seq.id = SequenceId{"seq_1"};
    Track vTrack;
    vTrack.id = TrackId{"v1"};
    vTrack.type = TrackType::Video;

    for (const char* suffix : {"1", "2", "3"}) {
        MediaAsset asset;
        asset.id = AssetId{std::string("asset_") + suffix};
        asset.name = std::string("Cam_") + suffix + ".mov";
        asset.filePath = std::string("D:/media/cam_") + suffix + ".mov";
        asset.video = VideoStreamInfo{};
        project.assets.emplace(asset.id, asset);

        Clip clip;
        clip.id = ClipId{std::string("clip_") + suffix};
        clip.name = asset.name;
        clip.source = MediaClipSource{asset.id};
        clip.timelineStart = RationalTime{0, kRate30};
        clip.duration = RationalTime{30, kRate30};
        vTrack.clips.push_back(clip);
    }
    seq.tracks.push_back(std::move(vTrack));
    project.sequences.emplace(seq.id, std::move(seq));
    project.activeSequenceId = SequenceId{"seq_1"};

    CommandStack stack;

    // 1. Multi-file profile change is a single undo step
    ASSERT_TRUE(stack
                    .execute(
                        std::make_unique<SetAssetsInputColorCommand>(
                            std::vector<AssetId>{AssetId{"asset_1"},
                                                 AssetId{"asset_2"},
                                                 AssetId{"asset_3"}},
                            InputColorProfile::PanasonicVLog),
                        project)
                    .hasValue());
    EXPECT_EQ(stack.undoCount(), 1U);
    for (const char* suffix : {"1", "2", "3"}) {
        EXPECT_EQ(project.assets.at(AssetId{std::string("asset_") + suffix}).inputColorProfile,
                  InputColorProfile::PanasonicVLog);
    }
    ASSERT_TRUE(stack.undo(project).hasValue());
    for (const char* suffix : {"1", "2", "3"}) {
        EXPECT_EQ(project.assets.at(AssetId{std::string("asset_") + suffix}).inputColorProfile,
                  InputColorProfile::Auto);
    }
    ASSERT_TRUE(stack.redo(project).hasValue());
    EXPECT_EQ(project.assets.at(AssetId{"asset_2"}).inputColorProfile,
              InputColorProfile::PanasonicVLog);

    // 2. Multi-clip override + coalesced exposure drag + compare toggle each take 1 undo step
    const std::vector<ClipId> allClips{ClipId{"clip_1"}, ClipId{"clip_2"}, ClipId{"clip_3"}};
    ClipInputColorPatch overridePatch;
    overridePatch.setProfileOverride = true;
    overridePatch.profileOverride = InputColorProfile::CanonLog3;
    ASSERT_TRUE(stack
                    .execute(std::make_unique<SetClipsInputColorCommand>(
                                 SequenceId{"seq_1"}, allClips, overridePatch),
                             project)
                    .hasValue());
    EXPECT_EQ(stack.undoCount(), 2U);

    for (const float ev : {0.3f, 0.7f, 1.25f}) {
        ClipInputColorPatch evPatch;
        evPatch.exposureEv = ev;
        ASSERT_TRUE(stack
                        .execute(std::make_unique<SetClipsInputColorCommand>(
                                     SequenceId{"seq_1"},
                                     allClips,
                                     evPatch,
                                     "inputcolor.exposure.1"),
                                 project)
                        .hasValue());
    }
    // All 3 slider drag ticks merged into 1 undo step!
    EXPECT_EQ(stack.undoCount(), 3U);

    const auto& clipsNow = project.sequences.at(SequenceId{"seq_1"}).tracks[0].clips;
    for (const Clip& c : clipsNow) {
        EXPECT_EQ(c.inputColor.profileOverride, InputColorProfile::CanonLog3);
        EXPECT_FLOAT_EQ(c.inputColor.exposureEv, 1.25f);
        EXPECT_TRUE(c.inputColor.enabled);
    }

    // Undo exposure drag in one step -> override remains CanonLog3, exposure returns to 0.0
    ASSERT_TRUE(stack.undo(project).hasValue());
    for (const Clip& c : project.sequences.at(SequenceId{"seq_1"}).tracks[0].clips) {
        EXPECT_EQ(c.inputColor.profileOverride, InputColorProfile::CanonLog3);
        EXPECT_FLOAT_EQ(c.inputColor.exposureEv, 0.0f);
    }

    // Undo multi-clip override in one step -> all 3 clips return to default
    ASSERT_TRUE(stack.undo(project).hasValue());
    for (const Clip& c : project.sequences.at(SequenceId{"seq_1"}).tracks[0].clips) {
        EXPECT_TRUE(c.inputColor.isDefault());
    }
}

TEST(LogColorSpaceCoreTest, SerializationBackwardCompatibilityTemplateStrippingAndFingerprint) {
    Project project;
    project.name = "Log Project";

    MediaAsset asset;
    asset.id = AssetId{"a1"};
    asset.name = "A001C001.MOV";
    asset.filePath = "D:/footage/A001C001.MOV";
    asset.duration = RationalTime{60, kRate30};
    VideoStreamInfo vi;
    vi.width = 3840;
    vi.height = 2160;
    vi.detectedColorProfile = InputColorProfile::ArriLogC4;
    asset.video = vi;
    asset.inputColorProfile = InputColorProfile::SonySLog3SGamut3Cine;
    project.assets.emplace(asset.id, asset);

    Sequence seq;
    seq.id = SequenceId{"s1"};

    Track vTrack;
    vTrack.id = TrackId{"v1"};
    vTrack.type = TrackType::Video;
    Clip clip;
    clip.id = ClipId{"c1"};
    clip.name = "Shot 1";
    clip.source = MediaClipSource{AssetId{"a1"}};
    clip.timelineStart = RationalTime{0, kRate30};
    clip.duration = RationalTime{60, kRate30};
    clip.inputColor.enabled = false;
    clip.inputColor.profileOverride = InputColorProfile::NikonNLog;
    clip.inputColor.exposureEv = -1.5f;
    vTrack.clips.push_back(clip);
    seq.tracks.push_back(std::move(vTrack));
    project.sequences.emplace(seq.id, std::move(seq));
    project.activeSequenceId = SequenceId{"s1"};

    // 1. Round-trip save & load at schemaVersion 1
    const auto jsonRes = serializeProjectToJson(project);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;
    const auto parsedJson = nlohmann::json::parse(jsonRes.value());
    EXPECT_EQ(parsedJson.at("schemaVersion").get<int>(), 1);

    const auto loadedRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(loadedRes.hasValue()) << loadedRes.error().message;
    const Project& loaded = loadedRes.value();
    const MediaAsset& la = loaded.assets.at(AssetId{"a1"});
    EXPECT_EQ(la.inputColorProfile, InputColorProfile::SonySLog3SGamut3Cine);
    ASSERT_TRUE(la.video.has_value());
    EXPECT_EQ(la.video->detectedColorProfile, InputColorProfile::ArriLogC4);

    const Clip& lc = loaded.sequences.at(SequenceId{"s1"}).tracks[0].clips[0];
    EXPECT_FALSE(lc.inputColor.enabled);
    EXPECT_EQ(lc.inputColor.profileOverride, InputColorProfile::NikonNLog);
    EXPECT_FLOAT_EQ(lc.inputColor.exposureEv, -1.5f);

    // 2. Old schemaVersion 1 project without any inputColor fields opens unchanged as Rec.709
    nlohmann::json legacyJson = parsedJson;
    for (auto& aJson : legacyJson["assets"]) {
        aJson.erase("inputColorProfile");
        if (aJson.contains("video")) {
            aJson["video"].erase("detectedColorProfile");
        }
    }
    for (auto& sJson : legacyJson["sequences"]) {
        for (auto& tJson : sJson["tracks"]) {
            for (auto& cJson : tJson["clips"]) {
                cJson.erase("inputColor");
            }
        }
    }
    const auto legacyRes = deserializeProjectFromJson(legacyJson.dump());
    ASSERT_TRUE(legacyRes.hasValue()) << legacyRes.error().message;
    const MediaAsset& legAsset = legacyRes->assets.at(AssetId{"a1"});
    const Clip& legClip = legacyRes->sequences.at(SequenceId{"s1"}).tracks[0].clips[0];
    EXPECT_EQ(legAsset.inputColorProfile, InputColorProfile::Auto);
    EXPECT_EQ(legAsset.video->detectedColorProfile, InputColorProfile::Rec709);
    EXPECT_TRUE(legClip.inputColor.isDefault());
    EXPECT_FALSE(resolveClipInputColor(&legAsset, legClip.inputColor).active());

    // 3. Exporting a .cptpl template strips local paths and per-file detectedColorProfile
    TemplateManifest manifest;
    manifest.templateId = "tpl_log_check";
    manifest.templateName = "Log Check Template";
    const auto pkgRes = exportProjectToTemplate(project, manifest, {ClipId{"c1"}});
    ASSERT_TRUE(pkgRes.hasValue()) << pkgRes.error().message;
    const auto tplRes = serializeTemplateToJson(pkgRes.value());
    ASSERT_TRUE(tplRes.hasValue()) << tplRes.error().message;
    EXPECT_EQ(tplRes.value().find("D:/footage"), std::string::npos);
    EXPECT_EQ(tplRes.value().find("detectedColorProfile"), std::string::npos);

    // 4. Span fingerprint changes whenever asset inputColorProfile or clip inputColor changes
    const FrameSpan span{0, 30};
    const auto snapA = SequenceSnapshot::create(loaded, SequenceId{"s1"}, 1).value();
    Project modifiedAsset = loaded;
    modifiedAsset.assets.at(AssetId{"a1"}).inputColorProfile = InputColorProfile::FujifilmFLog2;
    modifiedAsset.sequences.at(SequenceId{"s1"}).tracks[0].clips[0].inputColor = ClipInputColorSettings{};
    const auto snapB = SequenceSnapshot::create(modifiedAsset, SequenceId{"s1"}, 2).value();
    Project modifiedClip = modifiedAsset;
    modifiedClip.sequences.at(SequenceId{"s1"}).tracks[0].clips[0].inputColor.exposureEv = 0.75f;
    const auto snapC = SequenceSnapshot::create(modifiedClip, SequenceId{"s1"}, 3).value();

    const std::string fpA = spanFingerprint(*snapA, span);
    const std::string fpB = spanFingerprint(*snapB, span);
    const std::string fpC = spanFingerprint(*snapC, span);
    EXPECT_NE(fpA, fpB);
    EXPECT_NE(fpB, fpC);
}

} // namespace
