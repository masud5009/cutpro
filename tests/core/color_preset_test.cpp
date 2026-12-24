#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/model/color_preset.h>
#include <cutpro/core/serialization/color_preset_serializer.h>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

namespace {

using namespace cutpro::core;
using Json = nlohmann::json;
namespace fs = std::filesystem;

const RationalTime kZero{0, Rational{30, 1}};

class ColorPresetTest : public ::testing::Test {
protected:
    void SetUp() override {
        dir_ = fs::temp_directory_path() /
               ("cutpro_color_preset_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir_);
    }
    void TearDown() override {
        std::error_code ec;
        fs::remove_all(dir_, ec);
    }

    static void write(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; }
    [[nodiscard]] static std::string read(const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }
    // Something in every part of the Color tab
    [[nodiscard]] static ColorGrade fullGrade() {
        ColorGrade g;
        g.basic.exposure = 0.5f;
        g.basic.tint = -0.25f;
        g.wheels.gamma = Vec4{0.1f, -0.05f, 0.02f, 0.3f};
        g.wheels.lumaMix = 0.5f;
        g.curves.red = CurveSpline{{{0.0f, 0.1f}, {0.5f, 0.6f}, {1.0f, 0.9f}}};
        g.curves.hueVsSat = CurveSpline{{{0.0f, 0.5f}, {0.4f, 0.8f}, {1.0f, 0.5f}}};
        g.hslSecondary[HslColorRange::Blue].hueShift = 0.4f;
        g.sharpen = 0.3f;
        return g;
    }

    fs::path dir_;
};

TEST_F(ColorPresetTest, BuiltInPresetsAreDifferentVisibleAndWithinTheLimits) {
    const auto& all = ColorPresetCatalog::builtInPresets();
    EXPECT_GE(all.size(), 6U);
    std::set<std::string> ids;
    std::set<std::string> names;
    for (const ColorPreset& p : all) {
        EXPECT_TRUE(ids.insert(p.id).second) << p.id;
        EXPECT_TRUE(names.insert(p.name).second) << p.name;
        EXPECT_FALSE(isColorGradeIdentity(p.grade)) << p.id;
        EXPECT_EQ(clampColorGrade(p.grade), p.grade) << p.id;
        EXPECT_TRUE(p.grade.lut.lutPath.empty()) << p.id;
        EXPECT_EQ(ColorPresetCatalog::find(p.id), &p);
    }
    EXPECT_EQ(ColorPresetCatalog::find("nothing"), nullptr);
}

TEST_F(ColorPresetTest, IdsAreSafeFileNames) {
    EXPECT_EQ(makeColorPresetId("My Look 2!"), "color_my_look_2");
    EXPECT_EQ(makeColorPresetId("CON"), "color_con");
    EXPECT_EQ(makeColorPresetId("../../x"), "color_x");
    EXPECT_EQ(makeColorPresetId("\xE0\xA6\xB0\xE0\xA6\x82"), "color_preset"); // Bengali
    EXPECT_LE(makeColorPresetId(std::string(500, 'a')).size(), 64U);
}

TEST_F(ColorPresetTest, SavingKeepsTheLookOfTheMoment) {
    ColorGrade g = fullGrade();
    g.enabled = false; // Compared with the original just now
    const auto p = makeColorPreset(g, "  Mine ", kZero);
    ASSERT_TRUE(p.hasValue());
    EXPECT_EQ(p->name, "Mine");
    EXPECT_TRUE(p->grade.enabled);
    EXPECT_EQ(p->grade.curves, g.curves);

    // A fading LUT is kept as strong as it is at the playhead; one that is off is left out
    g.lut.enabled = true;
    g.lut.lutPath = "look.cube";
    Keyframe<float> from;
    from.time = kZero;
    from.value = 0.0f;
    from.interpolation = InterpolationMode::Linear;
    Keyframe<float> to = from;
    to.time = RationalTime{30, Rational{30, 1}};
    to.value = 1.0f;
    g.lut.intensity.setKeyframes({from, to});
    const auto faded = makeColorPreset(g, "Mine", RationalTime{15, Rational{30, 1}});
    ASSERT_TRUE(faded.hasValue());
    EXPECT_FALSE(faded->grade.lut.intensity.isAnimated());
    EXPECT_NEAR(faded->grade.lut.intensity.staticValue(), 0.5f, 1e-3f);
    g.lut.enabled = false;
    EXPECT_EQ(makeColorPreset(g, "Mine", kZero)->grade.lut, LutReference{});

    EXPECT_FALSE(makeColorPreset(fullGrade(), " \t", kZero).hasValue());
    EXPECT_FALSE(makeColorPreset(ColorGrade{}, "Empty", kZero).hasValue());
}

TEST_F(ColorPresetTest, FilesRoundTripTogetherWithTheirLut) {
    fs::create_directories(dir_ / "private");
    const fs::path lut = dir_ / "private" / "Client Look.CUBE";
    write(lut, "LUT_3D_SIZE 2\n");
    ColorPreset preset{"color_mine", "Mine \xC3\xA9", fullGrade()};
    preset.grade.lut.enabled = true;
    preset.grade.lut.lutPath = lut;
    preset.grade.lut.intensity.setStaticValue(0.6f);

    const auto saved = saveColorPresetToFile(preset, dir_ / "out" / "mine.cpcolor");
    ASSERT_TRUE(saved.hasValue()) << saved.error().message;
    EXPECT_EQ(saved->grade.lut.lutPath, dir_ / "out" / "mine.lut.cube");
    const std::string text = read(dir_ / "out" / "mine.cpcolor");
    EXPECT_EQ(text.find("private"), std::string::npos); // No folder of this computer
    EXPECT_NE(text.find("mine.lut.cube"), std::string::npos);

    // The pair works anywhere, without the original LUT
    fs::remove_all(dir_ / "private");
    fs::rename(dir_ / "out", dir_ / "elsewhere");
    const auto loaded = loadColorPresetFromFile(dir_ / "elsewhere" / "mine.cpcolor");
    ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;
    EXPECT_EQ(loaded->preset.name, preset.name);
    EXPECT_EQ(loaded->preset.grade.lut.lutPath, dir_ / "elsewhere" / "mine.lut.cube");
    ColorGrade expected = preset.grade;
    expected.lut.lutPath = loaded->preset.grade.lut.lutPath;
    EXPECT_EQ(loaded->preset.grade, expected);
    EXPECT_TRUE(loaded->missingLutFile.empty());

    // Saved over itself
    ASSERT_TRUE(saveColorPresetToFile(loaded->preset, dir_ / "elsewhere" / "mine.cpcolor").hasValue());
    EXPECT_EQ(read(dir_ / "elsewhere" / "mine.lut.cube"), "LUT_3D_SIZE 2\n");
    EXPECT_EQ(std::distance(fs::directory_iterator(dir_ / "elsewhere"), fs::directory_iterator{}), 2);

    fs::remove(dir_ / "elsewhere" / "mine.lut.cube");
    const auto alone = loadColorPresetFromFile(dir_ / "elsewhere" / "mine.cpcolor");
    ASSERT_TRUE(alone.hasValue());
    EXPECT_EQ(alone->missingLutFile, "mine.lut.cube");
    EXPECT_EQ(alone->preset.grade.lut, LutReference{});
    EXPECT_FALSE(saveColorPresetToFile(preset, dir_ / "again.cpcolor").hasValue()); // Its LUT is gone
    EXPECT_FALSE(fs::exists(dir_ / "again.cpcolor"));
}

TEST_F(ColorPresetTest, BrokenAndForeignFilesAreRejectedAndWildValuesClamped) {
    const Json good = Json::parse(serializeColorPresetToJson({"x", "X", fullGrade()}).value());
    ASSERT_TRUE(deserializeColorPresetFromJson(good.dump()).hasValue());
    const auto rejects = [&](const auto& change) {
        Json j = good;
        change(j);
        return !deserializeColorPresetFromJson(j.dump()).hasValue();
    };
    EXPECT_TRUE(rejects([](Json& j) { j["format"] = "cutpro-text-preset"; }));
    EXPECT_TRUE(rejects([](Json& j) { j["schemaVersion"] = 9999; }));
    EXPECT_TRUE(rejects([](Json& j) { j.erase("name"); }));
    EXPECT_TRUE(rejects([](Json& j) { j["name"] = "  "; }));
    EXPECT_TRUE(rejects([](Json& j) { j.erase("colorGrade"); }));
    EXPECT_TRUE(rejects([](Json& j) { j["colorGrade"] = 5; }));
    EXPECT_TRUE(rejects([](Json& j) { j["colorGrade"]["basic"]["exposure"] = "high"; }));
    EXPECT_TRUE(rejects([](Json& j) { j["colorGrade"]["curves"]["red"] = Json::array(); }));
    for (const char* path : {"../x.cube", "C:\\x.cube", "/etc/x.cube", "..", ""}) {
        EXPECT_TRUE(rejects([&](Json& j) {
            j["colorGrade"]["lut"]["enabled"] = true;
            j["colorGrade"]["lut"]["lutPath"] = path;
        })) << path;
    }
    for (const char* text : {"", "{", "[]", "null"}) {
        EXPECT_FALSE(deserializeColorPresetFromJson(text).hasValue()) << text;
    }

    Json wild = good;
    wild["colorGrade"]["basic"]["exposure"] = 1e30;
    wild["colorGrade"]["wheels"]["gain"]["x"] = -50.0;
    wild["colorGrade"]["curves"]["red"][0]["y"] = -9.0;
    const auto clamped = deserializeColorPresetFromJson(wild.dump());
    ASSERT_TRUE(clamped.hasValue());
    EXPECT_FLOAT_EQ(clamped->grade.basic.exposure, 4.0f);
    EXPECT_FLOAT_EQ(clamped->grade.wheels.gain.x, -0.75f);
    EXPECT_FLOAT_EQ(clamped->grade.curves.red.points().front().y, 0.0f);

    EXPECT_FALSE(loadColorPresetFromFile(dir_ / "missing.cpcolor").hasValue());
    write(dir_ / "big.cpcolor", std::string(1024U * 1024U + 1U, ' '));
    EXPECT_FALSE(loadColorPresetFromFile(dir_ / "big.cpcolor").hasValue());
}

} // namespace
