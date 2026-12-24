#include <cutpro/core/commands/template_commands.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/stock_catalog.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/model/video_template_catalog.h>
#include <cutpro/core/serialization/template_serializer.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>

namespace cutpro::core {
namespace {

[[nodiscard]] const Sequence& mainSequence(const Project& project) {
    return project.sequences.at(*project.activeSequenceId);
}

TEST(StockCatalog, ItemsAreCompleteAndFindable) {
    std::set<std::string_view> ids;
    int overlays = 0;
    for (const StockItem& item : stockLibrary()) {
        EXPECT_TRUE(ids.insert(item.id).second) << item.id;
        EXPECT_FALSE(item.name.empty());
        EXPECT_FALSE(item.category.empty());
        EXPECT_EQ(findStockItem(item.id), &item);
        EXPECT_EQ(item.kind == StockKind::Video, item.seconds > 0.0) << item.id;
        overlays += item.overlay ? 1 : 0;
    }
    EXPECT_GE(overlays, 5);
    EXPECT_EQ(findStockItem("nothing"), nullptr);
    std::size_t videos = 0;
    for (const std::string_view category : stockCategories(StockKind::Video)) {
        videos += searchStock(StockKind::Video, category, "").size();
    }
    EXPECT_EQ(videos, searchStock(StockKind::Video, "All", "").size());
    EXPECT_GE(videos, 30U);
    EXPECT_GE(searchStock(StockKind::Image, "", "").size(), 30U);
    EXPECT_EQ(searchStock(StockKind::Video, "All", "OCEAN sunset").size(), 1U);
}

TEST(StockCatalog, ShapesFollowTheProject) {
    EXPECT_EQ(stockShapeFor(1920, 1080), StockShape::Landscape);
    EXPECT_EQ(stockShapeFor(1080, 1920), StockShape::Portrait);
    EXPECT_EQ(stockShapeFor(1080, 1350), StockShape::Square);
    EXPECT_EQ(stockShapeFor(0, 0), StockShape::Landscape);
}

TEST(StockCatalog, OverlayGoesAboveWhatPlaysAtTheSameTime) {
    Sequence seq;
    seq.id = SequenceId{"s"};
    const auto clip = [](const char* id, std::int64_t start, std::int64_t length) {
        Clip c;
        c.id = ClipId{id};
        c.timelineStart = RationalTime{start, kRate30};
        c.duration = RationalTime{length, kRate30};
        return c;
    };
    for (const char* id : {"v1", "v2", "a1"}) {
        Track t;
        t.id = TrackId{id};
        t.type = id[0] == 'a' ? TrackType::Audio : TrackType::Video;
        seq.tracks.push_back(t);
    }
    ASSERT_EQ(placeClipAtEnd(seq, clip("a", 500, 60)).value(), TrackId{"v1"});
    EXPECT_EQ(seq.tracks[0].clips[0].timelineStart.value(), 0);
    ASSERT_EQ(placeClipAtEnd(seq, clip("b", 0, 60)).value(), TrackId{"v1"});
    EXPECT_EQ(seq.tracks[0].clips[1].timelineStart.value(), 60);
    EXPECT_EQ(placeClipOnTop(seq, clip("c", 30, 60)).value(), TrackId{"v2"});
    EXPECT_EQ(placeClipOnTop(seq, clip("d", 200, 60)).value(), TrackId{"v1"}); // Nothing plays there
    EXPECT_EQ(placeClipOnTop(seq, clip("e", 40, 60)).value(), TrackId{"v3"});  // New, below the audio track
    ASSERT_EQ(seq.tracks.size(), 4U);
    EXPECT_EQ(seq.tracks[2].id, TrackId{"v3"});
    EXPECT_EQ(seq.tracks[3].type, TrackType::Audio);
    EXPECT_FALSE(placeClipOnTop(seq, clip("f", 0, 0)).hasValue());
    for (Track& t : seq.tracks) t.locked = true;
    EXPECT_FALSE(placeClipAtEnd(seq, clip("g", 0, 60)).hasValue());
}

TEST(VideoTemplates, EveryShelfIsStocked) {
    std::map<std::string_view, int> shelves;
    std::set<std::string_view> ids;
    for (const VideoTemplateInfo& info : videoTemplates()) {
        EXPECT_TRUE(ids.insert(info.id).second) << info.id;
        ++shelves[info.category];
    }
    ASSERT_EQ(videoTemplateCategories().size(), 10U);
    for (const std::string_view category : videoTemplateCategories()) {
        EXPECT_GE(shelves[category], 4) << category;
    }
    EXPECT_EQ(shelves.size(), 10U);
    // Earlier templates find a place too
    std::set<std::string_view> old;
    for (const TemplatePackage& package : buildBuiltInStarterTemplates()) {
        old.insert(browserCategoryOf(package.manifest));
    }
    EXPECT_EQ(old, (std::set<std::string_view>{"Reels", "Intro", "Business"}));
    TemplateManifest unknown;
    unknown.category = "Pets";
    EXPECT_EQ(browserCategoryOf(unknown), "Custom");
    EXPECT_FALSE(buildVideoTemplate("nothing").hasValue());
}

TEST(VideoTemplates, EachBuildsAValidProjectAndSurvivesAFile) {
    for (const VideoTemplateInfo& info : videoTemplates()) {
        SCOPED_TRACE(std::string(info.id));
        const auto package = buildVideoTemplate(info.id);
        ASSERT_TRUE(package.hasValue()) << package.error().message;
        ASSERT_TRUE(validateTemplateSlots(package->templateProject, package->manifest).hasValue());
        EXPECT_EQ(package->manifest.musicId, info.musicId);
        EXPECT_FALSE(package->manifest.placeholders.empty());
        const Sequence& seq = mainSequence(package->templateProject);
        EXPECT_EQ(seq.width, info.width);
        EXPECT_EQ(seq.height, info.height);
        EXPECT_EQ(seq.aspectLabel, package->manifest.aspectLabel);
        const double seconds = package->manifest.totalDuration.toSecondsDouble();
        EXPECT_GE(seconds, 5.0);
        EXPECT_LE(seconds, 40.0);
        EXPECT_LT(info.stillSeconds, seconds);
        std::set<std::string> clipIds;
        for (const Track& track : seq.tracks) {
            for (std::size_t i = 0; i < track.clips.size(); ++i) {
                const Clip& c = track.clips[i];
                EXPECT_TRUE(clipIds.insert(c.id.value()).second) << c.id.value();
                EXPECT_GT(c.duration.value(), 0);
                EXPECT_LE(c.timelineRange().end(), package->manifest.totalDuration);
                if (i > 0) {
                    EXPECT_LE(track.clips[i - 1].timelineRange().end(), c.timelineStart) << c.id.value();
                }
            }
        }
        const auto json = serializeTemplateToJson(package.value());
        ASSERT_TRUE(json.hasValue());
        const auto back = deserializeTemplateFromJson(json.value());
        ASSERT_TRUE(back.hasValue()) << back.error().message;
        EXPECT_EQ(back->manifest, package->manifest);
        EXPECT_EQ(back->templateProject, package->templateProject);
        EXPECT_TRUE(instantiateTemplate(package.value()).hasValue());
    }
}

TEST(VideoTemplates, MediaOfAnyShapeCoversItsPlace) {
    const auto package = buildVideoTemplate("insta_photo_dump");
    ASSERT_TRUE(package.hasValue());
    Project project = instantiateTemplate(package.value()).value();
    const PlaceholderSlot slot = project.templateManifest.placeholders.front();
    ASSERT_TRUE(slot.frame.has_value());

    MediaAsset video;
    video.id = AssetId{"phone"};
    video.name = "phone";
    video.kind = MediaKind::Video;
    video.filePath = "phone.mp4";
    video.duration = RationalTime{900, kRate30};
    video.video = VideoStreamInfo{1920, 1080, kRate30, false, "nv12", "h264", ColorSpace::bt709Limited()};
    video.video->rotationDegrees = 90; // Upright: 1080 x 1920
    const Project before = project;
    ReplacePlaceholderMediaCommand command(slot.id, video);
    ASSERT_TRUE(command.execute(project).hasValue());

    const Clip* clip = nullptr;
    for (const Track& t : mainSequence(project).tracks) {
        for (const Clip& c : t.clips) {
            if (c.id == slot.boundClipId) clip = &c;
        }
    }
    ASSERT_NE(clip, nullptr);
    const RationalTime zero{0, kRate30};
    const float scale = clip->transform.scale.evaluate(zero).x;
    const float left = clip->transform.crop.left.evaluate(zero);
    const float top = clip->transform.crop.top.evaluate(zero);
    // Fitted to the square canvas the video is 0.5625 wide and 1 high; what is seen must be the frame
    EXPECT_NEAR(0.5625f * scale * (1.0f - 2.0f * left), slot.frame->width, 0.002f);
    EXPECT_NEAR(scale * (1.0f - 2.0f * top), slot.frame->height, 0.002f);
    EXPECT_GT(clip->sourceIn.value(), 0); // Room for the transition into it
    ASSERT_TRUE(command.undo(project).hasValue());
    EXPECT_EQ(project, before);
}

TEST(VideoTemplates, NewFieldsAreOptionalAndChecked) {
    const TemplatePackage starter = buildBuiltInStarterTemplates().front();
    const std::string plain = serializeTemplateToJson(starter).value();
    EXPECT_EQ(plain.find("musicId"), std::string::npos); // Earlier files stay as they were
    EXPECT_EQ(plain.find("\"frame\""), std::string::npos);

    std::string json = serializeTemplateToJson(buildVideoTemplate("insta_quote").value()).value();
    const auto broken = [&json](std::string_view from, std::string_view to) {
        std::string copy = json;
        const std::size_t at = copy.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        copy.replace(at, from.size(), to);
        return deserializeTemplateFromJson(copy).hasValue();
    };
    EXPECT_FALSE(broken("\"musicId\"", "\"musicId\": 5, \"other\""));
    EXPECT_FALSE(broken("\"frame\"", "\"frame\": [0, 0, 1], \"other\""));
    EXPECT_FALSE(broken("\"frame\"", "\"frame\": [0, 0, 1, \"x\"], \"other\""));
    EXPECT_TRUE(broken("\"frame\"", "\"frame\": [0, 0, 99, 1], \"other\"")); // Clamped
}

TEST(FilterLibrary, EveryCategoryHasLooks) {
    std::map<std::string, int> count;
    for (const FilterPresetSpec& f : FilterPresetCatalog::builtInPresets()) {
        ++count[FilterPresetCatalog::categoryName(f.category)];
    }
    EXPECT_GE(FilterPresetCatalog::builtInPresets().size(), 33U);
    EXPECT_GE(count.size(), 7U);
    for (const auto& [name, n] : count) {
        EXPECT_GE(n, 3) << name;
    }
}

} // namespace
} // namespace cutpro::core
