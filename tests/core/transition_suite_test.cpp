#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/model/custom_transition_preset.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>
#include <cutpro/core/serialization/transition_preset_serializer.h>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <string>

namespace {

using namespace cutpro::core;
using Json = nlohmann::json;

class TransitionSuiteTest : public ::testing::Test {
protected:
    void SetUp() override {
        dir_ = std::filesystem::temp_directory_path() /
               ("cutpro_transition_suite_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir_);
    }
    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }

    [[nodiscard]] static std::string utf8(const std::filesystem::path& p) {
        const std::u8string u8 = p.u8string();
        return std::string(u8.begin(), u8.end());
    }
    static void writeText(const std::filesystem::path& p, const std::string& text) {
        std::ofstream(p, std::ios::binary) << text;
    }

    [[nodiscard]] static CustomTransitionPreset makeFullPreset() {
        CustomTransitionPreset p;
        p.id = "amber_spin";
        p.name = "Amber Spin \xC3\xA9";
        p.baseTransitionId = "spin_ccw";
        p.duration = RationalTime{23, Rational{24000, 1001}};
        p.alignment = CutAlignment::Out;
        p.softness = 0.21f;
        p.blurRadius = 0.11f;
        p.zoomFactor = 2.4f;
        p.directionAngle = -35.5f;
        p.easing = TransitionEasing::Bounce;
        p.colorTint = ColorRGBA{0.9f, 0.6f, 0.1f, 0.4f};
        return p;
    }

    std::filesystem::path dir_;
};

TEST_F(TransitionSuiteTest, CatalogKeepsTheOriginalElevenAndCategorizesEveryAddition) {
    const std::map<std::string, std::pair<int, TransitionCategory>> expected = {
        {"cross_dissolve", {0, TransitionCategory::Basic}},
        {"dip_to_black", {1, TransitionCategory::Basic}},
        {"dip_to_white", {2, TransitionCategory::Basic}},
        {"wipe_left", {3, TransitionCategory::Basic}},
        {"wipe_right", {4, TransitionCategory::Basic}},
        {"wipe_up", {5, TransitionCategory::Basic}},
        {"wipe_down", {6, TransitionCategory::Basic}},
        {"slide_left", {7, TransitionCategory::Slide}},
        {"slide_right", {8, TransitionCategory::Slide}},
        {"zoom_in", {9, TransitionCategory::Zoom}},
        {"blur_dissolve", {10, TransitionCategory::Blur}},
        {"zoom_out", {11, TransitionCategory::Zoom}},
        {"slide_up", {12, TransitionCategory::Slide}},
        {"slide_down", {13, TransitionCategory::Slide}},
        {"spin_cw", {14, TransitionCategory::Spin}},
        {"spin_ccw", {15, TransitionCategory::Spin}},
        {"iris_circle", {16, TransitionCategory::Mask}},
        {"wipe_diamond", {17, TransitionCategory::Mask}},
        {"wipe_diagonal", {18, TransitionCategory::Mask}},
        {"camera_flash", {19, TransitionCategory::Flash}},
        {"split_horizontal", {20, TransitionCategory::Split}},
        {"split_vertical", {21, TransitionCategory::Split}},
        {"zoom_blur_through", {22, TransitionCategory::Zoom}},
        {"glitch_rgb", {23, TransitionCategory::Glitch}},
        {"glitch_scanline", {24, TransitionCategory::Glitch}},
        {"whip_pan_left", {25, TransitionCategory::Camera}},
        {"whip_pan_right", {26, TransitionCategory::Camera}},
        {"camera_shake_cut", {27, TransitionCategory::Camera}},
        {"flip_3d_y", {28, TransitionCategory::ThreeD}},
        {"cube_rotate_3d", {29, TransitionCategory::ThreeD}},
        {"motion_pull_in", {30, TransitionCategory::Motion}},
        {"motion_push_blur", {31, TransitionCategory::Motion}},
        {"custom_luma_wipe", {32, TransitionCategory::Custom}},
    };
    ASSERT_EQ(TransitionCatalog::builtInTransitions().size(), expected.size());
    for (const auto& [id, want] : expected) {
        const auto* spec = TransitionCatalog::findTransition(id);
        ASSERT_NE(spec, nullptr) << id;
        EXPECT_EQ(spec->shaderMode, want.first) << id;
        EXPECT_EQ(spec->category, want.second) << id;
        EXPECT_TRUE(spec->supportsSingleClip) << id;
        EXPECT_EQ(TransitionCatalog::isAdvancedShaderMode(spec->shaderMode), want.first >= 22);
    }

    // Every category chip leads somewhere, and together they cover the catalog exactly once
    EXPECT_EQ(TransitionCatalog::allCategories().size(), 13u);
    std::size_t total = 0;
    for (const TransitionCategory cat : TransitionCatalog::allCategories()) {
        const auto hits = TransitionCatalog::filterTransitions(TransitionCatalog::categoryName(cat));
        EXPECT_FALSE(hits.empty()) << TransitionCatalog::categoryName(cat);
        total += hits.size();
    }
    EXPECT_EQ(total, expected.size());

    EXPECT_EQ(TransitionCatalog::filterTransitions("All").size(), expected.size());
    EXPECT_EQ(TransitionCatalog::filterTransitions("", "  RGB  ").size(), 1u);
    EXPECT_EQ(TransitionCatalog::filterTransitions("Split", "vertical").size(), 1u);
    EXPECT_TRUE(TransitionCatalog::filterTransitions("Zoom", "cube").empty());
}

TEST_F(TransitionSuiteTest, EasingCurvesAreBoundedWithExactEndpoints) {
    for (const TransitionEasing e : {TransitionEasing::Linear,
                                     TransitionEasing::EaseIn,
                                     TransitionEasing::EaseOut,
                                     TransitionEasing::EaseInOut,
                                     TransitionEasing::Bounce}) {
        const char* name = TransitionCatalog::easingName(e);
        EXPECT_EQ(TransitionCatalog::parseEasing(name), e);
        EXPECT_EQ(TransitionCatalog::applyEasing(e, 0.0f), 0.0f) << name;
        EXPECT_EQ(TransitionCatalog::applyEasing(e, 1.0f), 1.0f) << name;
        EXPECT_EQ(TransitionCatalog::applyEasing(e, -3.0f), 0.0f) << name;
        EXPECT_EQ(TransitionCatalog::applyEasing(e, 7.0f), 1.0f) << name;
        EXPECT_EQ(TransitionCatalog::applyEasing(e, std::numeric_limits<float>::quiet_NaN()), 0.0f);
        float previous = 0.0f;
        for (int i = 0; i <= 1000; ++i) {
            const float u = static_cast<float>(i) / 1000.0f;
            const float v = TransitionCatalog::applyEasing(e, u);
            EXPECT_GE(v, 0.0f) << name << " u=" << u;
            EXPECT_LE(v, 1.0f) << name << " u=" << u;
            if (e == TransitionEasing::Linear) {
                EXPECT_EQ(v, u); // Projects without easing must render unchanged
            } else if (e != TransitionEasing::Bounce) {
                EXPECT_GE(v, previous - 1e-6f) << name << " u=" << u;
            }
            previous = v;
        }
    }
    EXPECT_LT(TransitionCatalog::applyEasing(TransitionEasing::EaseIn, 0.5f), 0.45f);
    EXPECT_GT(TransitionCatalog::applyEasing(TransitionEasing::EaseOut, 0.5f), 0.55f);
    EXPECT_FALSE(TransitionCatalog::parseEasing("Elastic").has_value());
}

TEST_F(TransitionSuiteTest, PresetJsonRoundTripIsLossless) {
    const CustomTransitionPreset preset = makeFullPreset();
    const auto json = serializeTransitionPresetToJson(preset);
    ASSERT_TRUE(json.hasValue()) << json.error().message;
    const Json root = Json::parse(json.value());
    EXPECT_EQ(root["format"], "cutpro-transition-preset");
    EXPECT_EQ(root["schemaVersion"], 1);

    const auto back = deserializeTransitionPresetFromJson(json.value());
    ASSERT_TRUE(back.hasValue()) << back.error().message;
    EXPECT_EQ(back.value(), preset);

    // Transition -> preset -> transition keeps bindings and carries every parameter
    Transition tr;
    tr.id = TransitionId{"t"};
    tr.fromClipId = ClipId{"a"};
    ASSERT_TRUE(applyPresetToTransition(preset, tr, kRate30));
    EXPECT_EQ(tr.fromClipId, ClipId{"a"});
    EXPECT_EQ(tr.duration, (RationalTime{29, kRate30})); // 23 frames at 23.976 = 0.959 s
    EXPECT_EQ(TransitionCatalog::displayNameFor(tr), preset.name);
    const auto again = makePresetFromTransition(tr, "Again");
    ASSERT_TRUE(again.hasValue()) << again.error().message;
    EXPECT_EQ(again->baseTransitionId, "spin_ccw");
    EXPECT_EQ(again->easing, TransitionEasing::Bounce);
    EXPECT_EQ(again->colorTint, preset.colorTint);
    EXPECT_FLOAT_EQ(again->zoomFactor, 2.4f);
    EXPECT_FALSE(makePresetFromTransition(tr, "   ").hasValue());
}

TEST_F(TransitionSuiteTest, PresetLoaderRejectsInvalidFilesAndClampsRanges) {
    const Json good = Json::parse(serializeTransitionPresetToJson(makeFullPreset()).value());
    const auto codeAfter = [&](const std::function<void(Json&)>& edit) {
        Json j = good;
        edit(j);
        const auto res = deserializeTransitionPresetFromJson(j.dump());
        return res.hasValue() ? std::string("ok") : std::string("error");
    };
    EXPECT_EQ(codeAfter([](Json&) {}), "ok");
    EXPECT_EQ(codeAfter([](Json& j) { j["format"] = "cutpro-template"; }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j.erase("schemaVersion"); }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j["schemaVersion"] = 999; }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j["baseTransitionId"] = "page_curl"; }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j["name"] = ""; }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j["duration"]["value"] = 0; }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j["duration"]["value"] = 100000; }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j["duration"]["rate"]["den"] = 0; }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j["alignment"] = "sideways"; }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j.erase("parameters"); }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j["parameters"]["softness"] = "soft"; }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j["parameters"]["easing"] = "Elastic"; }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j["parameters"]["colorTint"] = 3; }), "error");
    EXPECT_EQ(codeAfter([](Json& j) { j["parameters"]["invert"] = 1; }), "error");
    for (const char* name : {"../secret.png", "C:\\m.png", "a/b.png", "..", ""}) {
        EXPECT_EQ(codeAfter([&](Json& j) { j["parameters"]["lumaMatteFile"] = name; }), "error")
            << name;
    }
    EXPECT_FALSE(deserializeTransitionPresetFromJson("").hasValue());
    EXPECT_FALSE(deserializeTransitionPresetFromJson("{ not json").hasValue());
    EXPECT_FALSE(deserializeTransitionPresetFromJson("[]").hasValue());

    Json wild = good;
    wild["parameters"]["zoomFactor"] = 500.0;
    wild["parameters"]["blurRadius"] = -2.0;
    wild["parameters"].erase("softness");
    const auto clamped = deserializeTransitionPresetFromJson(wild.dump());
    ASSERT_TRUE(clamped.hasValue());
    EXPECT_FLOAT_EQ(clamped->zoomFactor, TransitionCatalog::kMaxZoomFactor);
    EXPECT_FLOAT_EQ(clamped->blurRadius, 0.0f);
    EXPECT_FLOAT_EQ(clamped->softness,
                    TransitionCatalog::findTransition("spin_ccw")->defaultSoftness);

    // Files: missing, oversized, garbage
    EXPECT_FALSE(loadTransitionPresetFromFile(dir_ / "missing.cptran").hasValue());
    writeText(dir_ / "big.cptran", std::string(2U * 1024U * 1024U, ' '));
    EXPECT_FALSE(loadTransitionPresetFromFile(dir_ / "big.cptran").hasValue());
    writeText(dir_ / "bad.cptran", "\x01\x02 nope");
    EXPECT_FALSE(loadTransitionPresetFromFile(dir_ / "bad.cptran").hasValue());
}

TEST_F(TransitionSuiteTest, LumaPresetTravelsWithItsMatteAndLeaksNoLocalPath) {
    const auto privateDir = dir_ / "private_user_folder";
    std::filesystem::create_directories(privateDir);
    writeText(privateDir / "clouds.png", "matte-bytes");

    CustomTransitionPreset preset = makeFullPreset();
    preset.baseTransitionId = "custom_luma_wipe";
    preset.invert = true;
    preset.lumaMattePath = utf8(privateDir / "clouds.png");

    const auto file = dir_ / "out" / "clouds.cptran";
    const auto saved = saveTransitionPresetToFile(preset, file);
    ASSERT_TRUE(saved.hasValue()) << saved.error().message;
    std::ifstream ifs(file, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>()};
    ifs.close();
    EXPECT_EQ(text.find("private_user_folder"), std::string::npos);
    EXPECT_EQ(Json::parse(text)["parameters"]["lumaMatteFile"], "clouds.matte.png");

    // Moving the pair to another folder keeps it working; losing the image is reported
    const auto moved = dir_ / "friend";
    std::filesystem::rename(dir_ / "out", moved);
    std::filesystem::remove_all(privateDir);
    const auto loaded = loadTransitionPresetFromFile(moved / "clouds.cptran");
    ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;
    EXPECT_EQ(loaded->preset.lumaMattePath, utf8(moved / "clouds.matte.png"));
    EXPECT_TRUE(loaded->missingLumaMatteFile.empty());
    // Re-saving over itself must not destroy the sidecar
    ASSERT_TRUE(saveTransitionPresetToFile(loaded->preset, moved / "clouds.cptran").hasValue());
    EXPECT_EQ(std::filesystem::file_size(moved / "clouds.matte.png"), 11u);

    std::filesystem::remove(moved / "clouds.matte.png");
    const auto orphan = loadTransitionPresetFromFile(moved / "clouds.cptran");
    ASSERT_TRUE(orphan.hasValue());
    EXPECT_TRUE(orphan->preset.lumaMattePath.empty());
    EXPECT_EQ(orphan->missingLumaMatteFile, "clouds.matte.png");

    preset.lumaMattePath = utf8(dir_ / "gone.png");
    EXPECT_FALSE(saveTransitionPresetToFile(preset, dir_ / "x.cptran").hasValue());
}

[[nodiscard]] Project makeTwoClipProject() {
    Project proj;
    MediaAsset a;
    a.id = AssetId{"a1"};
    a.name = "a1";
    a.filePath = "D:/media/test_clip.mp4";
    a.kind = MediaKind::Video;
    a.duration = RationalTime{240, kRate30};
    a.video = VideoStreamInfo{1920, 1080, kRate30, false, "nv12", "h264", ColorSpace::bt709Limited()};
    proj.assets.emplace(a.id, a);

    Sequence seq;
    seq.id = SequenceId{"seq_1"};
    seq.name = "Main";
    seq.frameRate = kRate30;
    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    for (int i = 0; i < 2; ++i) {
        Clip c;
        c.id = ClipId{i == 0 ? "c1" : "c2"};
        c.name = c.id.value();
        c.source = MediaClipSource{a.id};
        c.timelineStart = RationalTime{60 * i, kRate30};
        c.duration = RationalTime{60, kRate30};
        c.sourceIn = RationalTime{30, kRate30};
        v1.clips.push_back(c);
    }
    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);
    return proj;
}

TEST_F(TransitionSuiteTest, UndoRedoProjectJsonAndTemplateExport) {
    Project proj = makeTwoClipProject();
    const SequenceId seqId = proj.activeSequenceId.value();
    CommandStack stack;
    const auto transitions = [&]() -> const std::vector<Transition>& {
        return proj.sequences.at(seqId).tracks[0].transitions;
    };

    Transition tr;
    tr.id = TransitionId{"tr"};
    tr.fromClipId = ClipId{"c1"};
    tr.toClipId = ClipId{"c2"};
    tr.duration = RationalTime{20, kRate30};
    TransitionCatalog::applyDefaultParameters(
        tr, *TransitionCatalog::findTransition("custom_luma_wipe"));
    ASSERT_TRUE(stack.execute(
        std::make_unique<SetTransitionCommand>(seqId, TrackId{"v1"}, tr), proj));
    const auto initial = transitions();

    // A whole slider drag plus nothing else = one undo step back to the exact starting state
    for (int i = 1; i <= 10; ++i) {
        TransitionCatalog::writeSoftness(tr, 0.04f * static_cast<float>(i));
        ASSERT_TRUE(stack.execute(
            std::make_unique<SetTransitionCommand>(seqId, TrackId{"v1"}, tr, "soft:tr:1"), proj));
    }
    TransitionCatalog::writeEasing(tr, TransitionEasing::EaseOut);
    TransitionCatalog::writeColorTint(tr, ColorRGBA{1.0f, 0.2f, 0.0f, 0.5f});
    TransitionCatalog::writeInvert(tr, true);
    TransitionCatalog::writeLumaMattePath(tr, "C:/Users/someone/mattes/clouds.png");
    ASSERT_TRUE(stack.execute(
        std::make_unique<SetTransitionCommand>(seqId, TrackId{"v1"}, tr), proj));
    const auto finalState = transitions();
    ASSERT_TRUE(stack.undo(proj));
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(transitions(), initial);
    ASSERT_TRUE(stack.redo(proj));
    ASSERT_TRUE(stack.redo(proj));
    EXPECT_EQ(transitions(), finalState);

    // Project files keep every parameter, matte path included (schemaVersion stays 1)
    const auto json = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(json.hasValue()) << json.error().message;
    EXPECT_EQ(Json::parse(json.value())["schemaVersion"], 1);
    const auto loaded = deserializeProjectFromJson(json.value());
    ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;
    EXPECT_EQ(loaded->sequences.at(seqId).tracks[0].transitions, finalState);

    // Templates drop the local matte path but nothing else about the transition
    const auto pkg = exportProjectToTemplate(proj, {}, {});
    ASSERT_TRUE(pkg.hasValue()) << pkg.error().message;
    const auto pkgJson = serializeTemplateToJson(pkg.value());
    ASSERT_TRUE(pkgJson.hasValue()) << pkgJson.error().message;
    EXPECT_EQ(pkgJson->find("clouds.png"), std::string::npos);
    EXPECT_EQ(pkgJson->find("lumaMattePath"), std::string::npos);
    EXPECT_NE(pkgJson->find("custom_luma_wipe"), std::string::npos);
    EXPECT_EQ(TransitionCatalog::readLumaMattePath(transitions()[0]),
              "C:/Users/someone/mattes/clouds.png"); // The open project is untouched
}

} // namespace
