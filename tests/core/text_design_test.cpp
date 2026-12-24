#include <cutpro/core/commands/caption_commands.h>
#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/math/text_unit_animation.h>
#include <cutpro/core/model/text_preset.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/text_preset_serializer.h>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <variant>

namespace cutpro::core {
namespace {

[[nodiscard]] RationalTime f30(std::int64_t frames) {
    return RationalTime{frames, kRate30};
}

[[nodiscard]] Clip textClip(CaptionStyle style = {}) {
    Clip c;
    c.id = ClipId{"t1"};
    c.name = "Title";
    TextClipSource src;
    src.text = "Name\nRole";
    src.style = std::move(style);
    c.source = std::move(src);
    c.timelineStart = f30(0);
    c.duration = f30(90);
    c.sourceIn = f30(0);
    return c;
}

[[nodiscard]] CaptionStyle fullDesign() {
    CaptionStyle s;
    s.outline = TextOutlineStyle{true, ColorRGBA{0.25f, 0.5f, 0.75f, 1.0f}, 8.0f};
    s.gradient = TextGradientStyle{true, ColorRGBA{0.5f, 0.0f, 1.0f, 1.0f}, 45.0f};
    s.extrusion = TextExtrusionStyle{true, ColorRGBA{0.0f, 0.25f, 0.5f, 1.0f}, 20.0f, 120.0f, 0.75f};
    s.secondaryLine = TextSecondaryLineStyle{true, ColorRGBA{1.0f, 0.5f, 0.0f, 1.0f}, 0.5f, true, 3.0f};
    s.accent = TextAccentStyle{TextAccentType::Underline, ColorRGBA{1.0f, 0.0f, 0.0f, 1.0f}, 4.0f, 10.0f};
    s.unitAnimation = TextUnitAnimation{
        TextUnitAnimationType::Spin, TextAnimationUnit::Character, f30(24), 0.5f, true, true};
    return s;
}

[[nodiscard]] std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const auto at = text.find(from);
    EXPECT_NE(at, std::string::npos) << from;
    return at == std::string::npos ? text : text.replace(at, from.size(), to);
}

TEST(TextDesignTest, JsonRoundTripsAndDefaultsAreNotWritten) {
    const Clip designed = textClip(fullDesign());
    const auto json = serializeClipToJson(designed, -1);
    ASSERT_TRUE(json.hasValue());
    const auto back = deserializeClipFromJson(json.value());
    ASSERT_TRUE(back.hasValue()) << back.error().message;
    EXPECT_EQ(back.value(), designed);

    const auto plain = serializeClipToJson(textClip(), -1);
    ASSERT_TRUE(plain.hasValue());
    for (const char* key :
         {"\"outline\"", "gradient", "extrusion", "secondaryLine", "accent", "unitAnimation"}) {
        EXPECT_EQ(plain->find(key), std::string::npos) << key; // Same file as before this feature
        EXPECT_NE(json->find(key), std::string::npos) << key;
    }
    EXPECT_EQ(deserializeClipFromJson(plain.value()).value(), textClip());
}

TEST(TextDesignTest, JsonClampsNumbersAndRejectsWrongTypes) {
    const std::string json = serializeClipToJson(textClip(fullDesign()), -1).value();
    const auto clamped = deserializeClipFromJson(replaced(json, "\"depth\":20.0", "\"depth\":5000"));
    ASSERT_TRUE(clamped.hasValue()) << clamped.error().message;
    EXPECT_EQ(std::get<TextClipSource>(clamped->source).style.extrusion.depth,
              TextExtrusionStyle::kMaxDepth);

    EXPECT_FALSE(deserializeClipFromJson(replaced(json, "\"depth\":20.0", "\"depth\":\"deep\"")).hasValue());
    const auto typeAt = json.find("\"type\":", json.find("\"unitAnimation\""));
    ASSERT_NE(typeAt, std::string::npos);
    const auto end = json.find_first_of(",}", typeAt);
    EXPECT_FALSE(
        deserializeClipFromJson(json.substr(0, typeAt) + "\"type\":\"nonsense\"" + json.substr(end))
            .hasValue());
}

TEST(TextDesignTest, UnitsRevealInOrderSettleAndLeave) {
    using Eval = TextUnitAnimationEvaluator;
    const TextUnitAnimation rise{
        TextUnitAnimationType::Rise, TextAnimationUnit::Word, f30(30), 1.0f, true, false};
    const RationalTime clip = f30(120);

    const auto first = Eval::evaluateUnit(rise, 0, 4, f30(8), clip, nullptr);
    const auto last = Eval::evaluateUnit(rise, 3, 4, f30(8), clip, nullptr);
    EXPECT_GT(first.opacity, last.opacity);
    EXPECT_EQ(last.opacity, 0.0f);
    for (std::size_t i = 0; i < 4; ++i) {
        EXPECT_EQ(Eval::evaluateUnit(rise, i, 4, f30(60), clip, nullptr), EvaluatedTextUnit{});
        EXPECT_NEAR(Eval::evaluateUnit(rise, i, 4, clip, clip, nullptr).opacity, 0.0f, 1e-4f);
    }
    EXPECT_TRUE(Eval::isMoving(rise, f30(5), clip, nullptr));
    EXPECT_FALSE(Eval::isMoving(rise, f30(60), clip, nullptr));
    EXPECT_TRUE(Eval::isMoving(rise, f30(110), clip, nullptr));

    // A clip shorter than In + Out still gets fully visible in the middle
    EXPECT_NEAR(Eval::evaluateUnit(rise, 3, 4, f30(10), f30(20), nullptr).opacity, 1.0f, 1e-3f);

    // Typewriter: hard cut, letter by letter
    TextUnitAnimation type = rise;
    type.type = TextUnitAnimationType::Typewriter;
    type.animateOut = false;
    EXPECT_EQ(Eval::evaluateUnit(type, 4, 10, f30(11), clip, nullptr).opacity, 0.0f);
    EXPECT_EQ(Eval::evaluateUnit(type, 4, 10, f30(13), clip, nullptr).opacity, 1.0f);
}

TEST(TextDesignTest, WordUnitsFollowSpokenWordTimings) {
    using Eval = TextUnitAnimationEvaluator;
    const std::vector<TimedWord> words{{"One", f30(0), f30(10), 1.0f}, {"two", f30(45), f30(10), 1.0f}};
    const TextUnitAnimation fade{
        TextUnitAnimationType::Fade, TextAnimationUnit::Word, f30(10), 1.0f, false, false};
    EXPECT_EQ(Eval::evaluateUnit(fade, 1, 2, f30(40), f30(90), &words).opacity, 0.0f);
    EXPECT_EQ(Eval::evaluateUnit(fade, 1, 2, f30(55), f30(90), &words).opacity, 1.0f);
    EXPECT_TRUE(Eval::isMoving(fade, f30(46), f30(90), &words));
    EXPECT_FALSE(Eval::isMoving(fade, f30(60), f30(90), &words));

    TextUnitAnimation highlight = fade;
    highlight.type = TextUnitAnimationType::Highlight;
    highlight.duration = f30(40);
    EXPECT_EQ(Eval::highlightedWord(highlight, 4, f30(0)), 0);
    EXPECT_EQ(Eval::highlightedWord(highlight, 4, f30(25)), 2);
    EXPECT_EQ(Eval::highlightedWord(highlight, 4, f30(41)), -1);
}

TEST(TextDesignTest, EveryBuiltInPresetIsUniqueAndSurvivesItsFileFormat) {
    std::set<std::string> ids;
    std::set<TextPresetCategory> categories;
    for (const TextPreset& p : TextPresetCatalog::builtInPresets()) {
        EXPECT_TRUE(ids.insert(p.id).second) << p.id;
        categories.insert(p.category);
        EXPECT_FALSE(p.name.empty() || p.source.text.empty()) << p.id;
        EXPECT_EQ(TextPresetCatalog::find(p.id), &p);

        const auto json = serializeTextPresetToJson(p);
        ASSERT_TRUE(json.hasValue()) << p.id;
        const auto back = deserializeTextPresetFromJson(json.value());
        ASSERT_TRUE(back.hasValue()) << p.id << ": " << back.error().message;
        TextPreset expected = p;
        expected.category = TextPresetCategory::Custom;
        EXPECT_EQ(back.value(), expected) << p.id;
    }
    EXPECT_EQ(ids.size(), 55u);
    EXPECT_EQ(categories.size(), TextPresetCatalog::allCategories().size() - 1); // All but Custom
    EXPECT_EQ(TextPresetCatalog::find("nope"), nullptr);
}

TEST(TextDesignTest, PresetFilesRejectGarbage) {
    const std::string good =
        serializeTextPresetToJson(*TextPresetCatalog::find("lower_news"), -1).value();
    EXPECT_FALSE(deserializeTextPresetFromJson("").hasValue());
    EXPECT_FALSE(deserializeTextPresetFromJson("[1]").hasValue());
    EXPECT_FALSE(deserializeTextPresetFromJson(good.substr(0, good.size() / 2)).hasValue());
    EXPECT_FALSE(
        deserializeTextPresetFromJson(replaced(good, "cutpro-text-preset", "other")).hasValue());
    EXPECT_FALSE(deserializeTextPresetFromJson(
                     replaced(good, "\"schemaVersion\":1", "\"schemaVersion\":99"))
                     .hasValue());

    const auto dir = std::filesystem::temp_directory_path() /
                     ("cutpro_text_preset_" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto file = dir / std::filesystem::path(u8"শিরোনাম.cptext");
    ASSERT_TRUE(saveTextPresetToFile(*TextPresetCatalog::find("lower_news"), file).hasValue());
    EXPECT_EQ(loadTextPresetFromFile(file)->name, TextPresetCatalog::find("lower_news")->name);
    std::ofstream(file, std::ios::binary | std::ios::trunc) << std::string(1100U * 1024U, ' ');
    EXPECT_FALSE(loadTextPresetFromFile(file).hasValue()); // Over the size limit
    EXPECT_FALSE(loadTextPresetFromFile(dir / "missing.cptext").hasValue());
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST(TextDesignTest, ApplyingAPresetKeepsWordingTimingAndPosition) {
    Clip clip = textClip();
    clip.transform.position.setStaticValue(Vec2{0.2f, -0.1f});
    clip.animation.inAnimation.type = ClipInOutAnimationType::SpinIn;
    const Clip before = clip;

    const TextPreset& style = *TextPresetCatalog::find("style_neon_glow");
    ASSERT_TRUE(applyTextPresetToClip(style, clip).hasValue());
    const auto& text = std::get<TextClipSource>(clip.source);
    EXPECT_EQ(text.text, "Name\nRole");
    EXPECT_EQ(text.style, style.source.style);
    EXPECT_EQ(clip.transform, before.transform);
    EXPECT_EQ(clip.animation, before.animation); // Styles leave the clip animation alone
    EXPECT_EQ(clip.duration, before.duration);

    const TextPreset& tilt = *TextPresetCatalog::find("three_d_tilt");
    ASSERT_TRUE(applyTextPresetToClip(tilt, clip).hasValue());
    EXPECT_EQ(clip.animation, tilt.animation);
    EXPECT_EQ(clip.transform.rotateYDegrees.staticValue(), tilt.tiltDegrees.y);
    EXPECT_EQ(clip.transform.position, before.transform.position);

    Clip media = textClip();
    media.source = MediaClipSource{AssetId{"a"}};
    EXPECT_FALSE(applyTextPresetToClip(style, media).hasValue());
    EXPECT_FALSE(makeTextPresetFromClip(media, "X", 0.1f).hasValue());
    EXPECT_FALSE(makeTextPresetFromClip(textClip(), "  \t", 0.1f).hasValue());
}

TEST(TextDesignTest, AlignedEdgeIsIndependentOfTheTextWidth) {
    TextPreset p = *TextPresetCatalog::find("lower_accent_bar");
    ASSERT_EQ(p.source.style.alignment, TextAlignment::Left);
    const Clip narrow = makeClipFromTextPreset(p, ClipId{"a"}, f30(0), kRate30, 0.1f);
    const Clip wide = makeClipFromTextPreset(p, ClipId{"b"}, f30(0), kRate30, 0.5f);
    EXPECT_NEAR(narrow.transform.position.staticValue().x - 0.05f, p.position.x, 1e-5f);
    EXPECT_NEAR(wide.transform.position.staticValue().x - 0.25f, p.position.x, 1e-5f);

    const auto saved = makeTextPresetFromClip(wide, "  My Lower Third ", 0.5f);
    ASSERT_TRUE(saved.hasValue());
    EXPECT_EQ(saved->name, "My Lower Third");
    EXPECT_EQ(saved->id, "my_lower_third");
    EXPECT_NEAR(saved->position.x, p.position.x, 1e-5f);
}

TEST(TextDesignTest, CaptionTrackEditsKeepOtherStylingAndMergeIntoOneUndoStep) {
    Project project;
    Sequence seq;
    seq.id = SequenceId{"s"};
    seq.frameRate = kRate30;
    project.activeSequenceId = seq.id;
    project.sequences.emplace(seq.id, seq);
    const SequenceId sid{"s"};
    CommandStack stack;

    TimedCaptionCue a;
    a.startTime = f30(0);
    a.duration = f30(30);
    a.text = "One two";
    TimedCaptionCue b = a;
    b.startTime = f30(40);
    ASSERT_TRUE(stack.execute(std::make_unique<GenerateCaptionsCommand>(
                                  sid, std::vector{a, b}, fullDesign()),
                              project)
                    .hasValue());
    const Project original = project;

    const auto cueStyle = [&project, &sid](std::size_t i) -> const CaptionStyle& {
        for (const Track& t : project.sequences.at(sid).tracks) {
            if (t.type == TrackType::Caption) {
                return std::get<TextClipSource>(t.clips.at(i).source).style;
            }
        }
        throw std::runtime_error("no caption track");
    };
    for (const float size : {60.0f, 70.0f, 80.0f}) {
        ASSERT_TRUE(stack.execute(std::make_unique<ApplyCaptionTrackStyleCommand>(
                                      sid,
                                      [size](CaptionStyle& s) { s.fontSize = size; },
                                      "size",
                                      Vec2{0.0f, -0.36f}),
                                  project)
                        .hasValue());
    }
    CaptionStyle expected = fullDesign();
    expected.fontSize = 80.0f;
    EXPECT_EQ(cueStyle(0), expected);
    EXPECT_EQ(cueStyle(1), expected);
    const Project edited = project;

    ASSERT_TRUE(stack.undo(project).hasValue());
    EXPECT_EQ(project, original);
    ASSERT_TRUE(stack.redo(project).hasValue());
    EXPECT_EQ(project, edited);
}

} // namespace
} // namespace cutpro::core
