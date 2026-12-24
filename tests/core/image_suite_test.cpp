#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/image_commands.h>
#include <cutpro/core/commands/nesting_commands.h>
#include <cutpro/core/model/design_catalog.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <set>

using namespace cutpro::core;

namespace {

MediaAsset picture(const char* id, std::uint32_t w, std::uint32_t h) {
    MediaAsset a;
    a.id = AssetId{id};
    a.name = std::string(id) + ".png";
    a.filePath = std::string("C:/pictures/") + id + ".png";
    a.kind = MediaKind::Image;
    a.video = VideoStreamInfo{w, h, kRate30, false, "rgb24", "png", ColorSpace::bt709Limited()};
    return a;
}

// The part of the canvas that a photo clip covers, computed the way the compositor does it
RectF visibleRect(const Clip& c, float mediaW, float mediaH, float canvasW, float canvasH) {
    const RationalTime t{0, kRate30};
    const float fit = std::min(canvasW / mediaW, canvasH / mediaH);
    const float w = mediaW * fit * c.transform.evaluateScale(t).x;
    const float h = mediaH * fit * c.transform.evaluateScale(t).y;
    const float x0 = canvasW * (0.5f + c.transform.evaluatePosition(t).x) - w / 2;
    const float y0 = canvasH * (0.5f + c.transform.evaluatePosition(t).y) - h / 2;
    const auto& crop = c.transform.crop;
    const float left = x0 + w * crop.left.evaluate(t);
    const float top = y0 + h * crop.top.evaluate(t);
    return RectF{left / canvasW, top / canvasH, (x0 + w * (1 - crop.right.evaluate(t)) - left) / canvasW,
                 (y0 + h * (1 - crop.bottom.evaluate(t)) - top) / canvasH};
}

void expectRect(const RectF& a, const RectF& b) {
    EXPECT_NEAR(a.x, b.x, 1e-3f);
    EXPECT_NEAR(a.y, b.y, 1e-3f);
    EXPECT_NEAR(a.width, b.width, 1e-3f);
    EXPECT_NEAR(a.height, b.height, 1e-3f);
}

Clip* clipNamed(Sequence& s, const std::string& id) {
    for (Track& t : s.tracks) {
        for (Clip& c : t.clips) {
            if (c.id.value() == id) return &c;
        }
    }
    return nullptr;
}

} // namespace

TEST(ImageEditTest, SizeFollowsUpscaleAndResize) {
    ImageEdit e;
    EXPECT_EQ(editedImageSize(e, 800, 600), (ImageSize{800, 600}));
    e.upscale = 2;
    EXPECT_EQ(editedImageSize(e, 800, 600), (ImageSize{1600, 1200}));
    e.resizeWidth = 400;
    EXPECT_EQ(editedImageSize(e, 800, 600), (ImageSize{400, 300}));
    e.resizeHeight = 400;
    EXPECT_EQ(editedImageSize(e, 800, 600), (ImageSize{400, 400}));
    e = {};
    e.upscale = 4;
    EXPECT_EQ(editedImageSize(e, 4000, 2000), (ImageSize{7680, 3840}));
    EXPECT_EQ(editedImageSize(e, 0, 5), ImageSize{});
}

TEST(ImageEditTest, RecipeRoundTripsAndIsClamped) {
    ImageEdit e;
    e.sourceAssetId = AssetId{"photo"};
    EXPECT_TRUE(e.changesNothing());
    EXPECT_EQ(imageEditToJson(e), R"({"source":"photo"})");

    e.background.color = ColorRGBA{0.1f, 0.2f, 0.3f, 1.0f};
    EXPECT_TRUE(e.changesNothing()); // A colour that is not used
    e.removeStrokes.push_back(ImageStroke{{{0.25f, 0.5f}, {0.5f, 0.75f}}, 0.05f});
    e.removeText = true;
    e.enhance.denoise = 0.5f;
    e.face.smooth = 0.25f;
    e.body.legs = -0.5f;
    e.upscale = 3;
    e.resizeHeight = 720;
    e.background.mode = ImageBackgroundMode::Picture;
    e.background.subject = CutoutSubject::Face;
    e.background.picture = std::filesystem::path(u8"C:/bilder/str\u00e4nd.jpg");
    e.background.keepStrokes.push_back(ImageStroke{{{0.5f, 0.5f}}, 0.0625f});
    EXPECT_FALSE(e.changesNothing());
    const auto back = imageEditFromJson(imageEditToJson(e));
    ASSERT_TRUE(back.hasValue()) << back.error().message;
    EXPECT_EQ(*back, e);

    const auto wild = imageEditFromJson(
        R"({"source":"p","face":{"smooth":7},"body":{"waist":-9},"upscale":50,"resizeWidth":99999,)"
        R"("removeStrokes":[{"radius":5,"points":[0.5,9]},{"radius":0.1,"points":[]}]})");
    ASSERT_TRUE(wild.hasValue());
    EXPECT_EQ(wild->face.smooth, 1.0f);
    EXPECT_EQ(wild->body.waist, -1.0f);
    EXPECT_EQ(wild->upscale, 4u);
    EXPECT_EQ(wild->resizeWidth, ImageEdit::kMaxSide);
    ASSERT_EQ(wild->removeStrokes.size(), 1u);
    EXPECT_EQ(wild->removeStrokes[0].radius, ImageStroke::kMaxRadius);
    EXPECT_EQ(wild->removeStrokes[0].points[0].y, 1.5f);

    for (const char* bad : {"[]", "{}", R"({"source":3})", R"({"source":"p","removeText":1})", "{",
                            R"({"source":"p","background":{"mode":"magic"}})", R"({"source":"p","face":4})",
                            R"({"source":"p","removeStrokes":[{"radius":0.1,"points":[1]}]})",
                            R"({"source":"p","background":{"keepStrokes":{}}})"}) {
        EXPECT_FALSE(imageEditFromJson(bad).hasValue()) << bad;
    }
}

TEST(ImageEditTest, IsStoredWithTheAssetAndLeftOutOfTemplates) {
    Project p;
    p.assets[AssetId{"photo"}] = picture("photo", 800, 600);
    MediaAsset made = picture("made", 800, 600);
    made.imageEdit = ImageEdit{};
    made.imageEdit->sourceAssetId = AssetId{"photo"};
    made.imageEdit->background.mode = ImageBackgroundMode::Picture;
    made.imageEdit->background.picture = "C:/Users/someone/beach.jpg";
    p.assets[made.id] = made;
    Sequence s;
    s.id = SequenceId{"seq"};
    Track t;
    t.id = TrackId{"v1"};
    Clip c;
    c.id = ClipId{"c"};
    c.source = MediaClipSource{made.id};
    c.duration = RationalTime{30, kRate30};
    t.clips.push_back(c);
    s.tracks.push_back(t);
    p.sequences[s.id] = s;
    p.activeSequenceId = s.id;

    const auto json = serializeProjectToJson(p);
    ASSERT_TRUE(json.hasValue());
    const auto back = deserializeProjectFromJson(*json);
    ASSERT_TRUE(back.hasValue()) << back.error().message;
    EXPECT_EQ(*back, p);
    EXPECT_FALSE(nlohmann::json::parse(*json)["assets"][1].contains("imageEdit")); // "photo"

    TemplateManifest manifest;
    manifest.templateName = "T";
    const auto package = exportProjectToTemplate(p, manifest);
    ASSERT_TRUE(package.hasValue()) << package.error().message;
    for (const auto& [_, a] : package->templateProject.assets) {
        EXPECT_FALSE(a.imageEdit.has_value());
    }
}

TEST(DesignCatalogTest, EveryTemplateBuildsWithinTheCanvas) {
    std::set<std::string> ids;
    std::set<DesignKind> kinds;
    Project p;
    p.assets[AssetId{"wide"}] = picture("wide", 1600, 900);
    p.assets[AssetId{"tall"}] = picture("tall", 600, 1200);
    for (const DesignTemplate& t : DesignCatalog::templates()) {
        SCOPED_TRACE(t.id);
        EXPECT_TRUE(ids.insert(t.id).second);
        kinds.insert(t.kind);
        EXPECT_EQ(DesignCatalog::palette(t.paletteId).id, t.paletteId);
        DesignRequest request;
        request.settings.templateId = t.id;
        for (int i = 0; i < t.photoCount(); ++i) {
            request.photos.push_back(AssetId{i % 2 == 0 ? "wide" : "tall"});
        }
        const auto built = buildDesign(p, request, SequenceId{"d"}, {});
        ASSERT_TRUE(built.hasValue()) << built.error().message;
        EXPECT_TRUE(built->placeholders.empty());
        EXPECT_EQ(designPhotos(built->sequence), request.photos);
        EXPECT_EQ(static_cast<int>(designTexts(built->sequence).size()), t.textCount());
        EXPECT_EQ(built->sequence.tracks.size(), t.elements.size() + 1); // And one for sound
        const auto w = static_cast<float>(built->sequence.width);
        const auto h = static_cast<float>(built->sequence.height);
        for (const Track& track : built->sequence.tracks) {
            for (const Clip& c : track.clips) {
                EXPECT_EQ(c.duration.toSecondsDouble(), 5.0);
                if (const auto* m = std::get_if<MediaClipSource>(&c.source)) {
                    const bool wide = m->assetId.value() == "wide";
                    const RectF r = wide ? visibleRect(c, 1600, 900, w, h) : visibleRect(c, 600, 1200, w, h);
                    EXPECT_GE(r.x, -1e-3f);
                    EXPECT_GE(r.y, -1e-3f);
                    EXPECT_LE(r.x + r.width, 1.001f);
                    EXPECT_LE(r.y + r.height, 1.001f);
                    EXPECT_GT(r.width * r.height, 0.03f);
                } else if (const auto* text = std::get_if<TextClipSource>(&c.source)) {
                    EXPECT_GE(text->style.fontSize, 6.0f);
                    EXPECT_FALSE(text->text.empty());
                }
            }
        }
    }
    EXPECT_EQ(kinds.size(), 6u);
    DesignRequest unknown;
    unknown.settings.templateId = "nope";
    EXPECT_FALSE(buildDesign(p, unknown, SequenceId{"d"}, {}).hasValue());
}

TEST(DesignCatalogTest, CollageCellsGetEvenGapsAndRoundCorners) {
    Project p;
    p.assets[AssetId{"wide"}] = picture("wide", 1600, 900);
    DesignRequest request;
    request.settings.templateId = "collage_4_grid";
    request.settings.gap = 0.04f;
    request.settings.corner = 0.05f;
    request.settings.background = ColorRGBA{0.5f, 0.25f, 0.0f, 1.0f};
    request.photos.assign(4, AssetId{"wide"});
    const auto built = buildDesign(p, request, SequenceId{"d"}, {});
    ASSERT_TRUE(built.hasValue());
    Sequence s = built->sequence;
    EXPECT_EQ(s.background.solidColor, *request.settings.background);
    expectRect(visibleRect(*clipNamed(s, "d_photo_1"), 1600, 900, 1080, 1080), RectF{0.04f, 0.04f, 0.44f, 0.44f});
    expectRect(visibleRect(*clipNamed(s, "d_photo_4"), 1600, 900, 1080, 1080), RectF{0.52f, 0.52f, 0.44f, 0.44f});
    ASSERT_EQ(clipNamed(s, "d_photo_1")->masks.size(), 1u);
    EXPECT_EQ(clipNamed(s, "d_photo_1")->masks[0].path.staticValue().vertices.size(), 8u);
}

TEST(DesignCatalogTest, JoinedPicturesAreNotCropped) {
    Project p;
    p.assets[AssetId{"wide"}] = picture("wide", 1600, 900);
    p.assets[AssetId{"tall"}] = picture("tall", 600, 1200);
    for (const char* id : {"combine_side", "combine_stack"}) {
        DesignRequest request;
        request.settings.templateId = id;
        request.settings.gap = 0.0f;
        request.photos = {AssetId{"wide"}, AssetId{"tall"}};
        auto built = buildDesign(p, request, SequenceId{"d"}, {});
        ASSERT_TRUE(built.hasValue());
        for (const char* clip : {"d_photo_1", "d_photo_2"}) {
            const Clip& c = *clipNamed(built->sequence, clip);
            EXPECT_LT(c.transform.crop.left.staticValue(), 0.003f);
            EXPECT_LT(c.transform.crop.top.staticValue(), 0.003f);
        }
    }
}

TEST(DesignCatalogTest, TextFillsItsBoxAndIsBroken) {
    Project p;
    DesignRequest request;
    request.settings.templateId = "meme_classic";
    request.texts = {"one two three four five six seven eight nine ten eleven", ""};
    int calls = 0;
    const auto measure = [&calls](const TextClipSource& s, std::uint32_t, std::uint32_t) {
        ++calls;
        std::size_t longest = 0;
        std::size_t start = 0;
        std::size_t rows = 1;
        for (std::size_t i = 0; i <= s.text.size(); ++i) {
            if (i == s.text.size() || s.text[i] == '\n') {
                longest = std::max(longest, i - start);
                start = i + 1;
                rows += i < s.text.size() ? 1 : 0;
            }
        }
        return Vec2{static_cast<float>(longest) * s.style.fontSize * 0.5f / 1080.0f,
                    static_cast<float>(rows) * s.style.fontSize * 1.05f / 1080.0f};
    };
    auto built = buildDesign(p, request, SequenceId{"d"}, measure);
    ASSERT_TRUE(built.hasValue());
    EXPECT_GT(calls, 2);
    const auto& top = std::get<TextClipSource>(clipNamed(built->sequence, "d_text_1")->source);
    EXPECT_NE(top.text.find('\n'), std::string::npos);
    EXPECT_EQ(top.text.substr(0, 7), "ONE TWO");
    const Vec2 size = measure(top, 0, 0);
    EXPECT_LE(size.x, 0.921f);
    EXPECT_LE(size.y, 0.201f);
    EXPECT_GT(std::max(size.x / 0.92f, size.y / 0.20f), 0.95f);
    EXPECT_EQ(designTexts(built->sequence)[1], "AND YOU DON'T KNOW WHY");
    ASSERT_EQ(built->placeholders.size(), 1u);
    EXPECT_TRUE(isOpenDesignPhoto(*clipNamed(built->sequence, "d_photo_1")));
    EXPECT_EQ(designPhotos(built->sequence), std::vector<AssetId>(1));
}

TEST(DesignCatalogTest, ANewLayoutKeepsPhotosTextsLooksAndOwnLayers) {
    Project p;
    p.assets[AssetId{"wide"}] = picture("wide", 1600, 900);
    p.assets[AssetId{"tall"}] = picture("tall", 600, 1200);
    DesignRequest request;
    request.settings.templateId = "collage_3_left";
    request.photos = {AssetId{"wide"}, AssetId{"tall"}};
    auto built = buildDesign(p, request, SequenceId{"d"}, {});
    ASSERT_TRUE(built.hasValue());
    Sequence design = built->sequence;
    clipNamed(design, "d_photo_2")->opacity = AnimatableProperty<float>{0.5f};
    clipNamed(design, "d_photo_2")->colorGrade.basic.exposure = 0.7f;
    clipNamed(design, "d_photo_1")->transform.crop.left = AnimatableProperty<float>{0.01f};
    Track own;
    own.id = TrackId{"layer_1"}; // The same id as a layer of the design
    Clip sticker;
    sticker.id = ClipId{"mine"};
    sticker.duration = RationalTime{30, kRate30};
    own.clips.push_back(sticker);
    design.tracks.push_back(own);

    request.photos = designPhotos(design);
    ASSERT_EQ(request.photos.size(), 3u);
    const auto same = buildDesign(p, request, SequenceId{"d"}, {}, &design);
    ASSERT_TRUE(same.hasValue());
    Sequence again = same->sequence;
    EXPECT_EQ(clipNamed(again, "d_photo_1")->transform.crop.left.staticValue(), 0.01f); // Moved by hand

    request.settings.gap = 0.06f;
    request.settings.templateId = "collage_4_grid";
    const auto next = buildDesign(p, request, SequenceId{"d"}, {}, &design);
    ASSERT_TRUE(next.hasValue());
    Sequence s = next->sequence;
    EXPECT_EQ(clipNamed(s, "d_photo_2")->colorGrade.basic.exposure, 0.7f);
    EXPECT_NE(clipNamed(s, "mine"), nullptr);
    std::set<std::string> tracks;
    for (const Track& t : s.tracks) {
        EXPECT_TRUE(tracks.insert(t.id.value()).second) << t.id.value();
    }
    EXPECT_EQ(designPhotos(s), (std::vector<AssetId>{AssetId{"wide"}, AssetId{"tall"}, AssetId{}, AssetId{}}));
}

TEST(DesignCatalogTest, AnotherPhotoTakesTheSameCell) {
    Project p;
    p.assets[AssetId{"wide"}] = picture("wide", 1600, 900);
    p.assets[AssetId{"tall"}] = picture("tall", 600, 1200);
    DesignRequest request;
    request.settings.templateId = "collage_shapes";
    request.photos = {AssetId{"wide"}};
    const auto built = buildDesign(p, request, SequenceId{"d"}, {});
    ASSERT_TRUE(built.hasValue());
    for (const MediaAsset& a : built->placeholders) p.assets[a.id] = a;
    Sequence s = built->sequence;
    for (const char* id : {"d_photo_1", "d_photo_2"}) {
        const Clip before = *clipNamed(s, id);
        const auto& old = p.assets.at(std::get<MediaClipSource>(before.source).assetId);
        const RectF cell = visibleRect(before, static_cast<float>(old.video->width), static_cast<float>(old.video->height), 1080, 1080);
        ASSERT_TRUE(replaceDesignPhoto(p, s, ClipId{id}, AssetId{"tall"}).hasValue());
        const Clip& after = *clipNamed(s, id);
        expectRect(visibleRect(after, 600, 1200, 1080, 1080), cell);
        ASSERT_EQ(after.masks.size(), 1u);
        EXPECT_FALSE(isOpenDesignPhoto(after));
    }
    EXPECT_FALSE(replaceDesignPhoto(p, s, ClipId{"nope"}, AssetId{"tall"}).hasValue());
    EXPECT_FALSE(replaceDesignPhoto(p, s, ClipId{"d_photo_1"}, AssetId{"nope"}).hasValue());
}

TEST(DesignCatalogTest, ChangesUndoAsOneStepAndSettingsAreSaved) {
    auto p = std::make_shared<Project>();
    Project& project = *p;
    DesignRequest request;
    request.settings.templateId = "collage_2_side";
    auto built = buildDesign(project, request, SequenceId{"d"}, {});
    ASSERT_TRUE(built.hasValue());
    CreateSequenceCommand create{built->sequence, true};
    ASSERT_TRUE(create.execute(project).hasValue());
    for (const MediaAsset& a : built->placeholders) project.assets[a.id] = a;
    const Project before = project;

    std::unique_ptr<ReplaceSequenceCommand> first;
    for (const float gap : {0.03f, 0.05f}) {
        request.settings.templateId = "collage_3_rows";
        request.settings.gap = gap;
        request.settings.background = ColorRGBA{1.0f, 0.0f, 0.0f, 1.0f};
        const Sequence current = project.sequences.at(SequenceId{"d"});
        built = buildDesign(project, request, SequenceId{"d"}, {}, &current);
        ASSERT_TRUE(built.hasValue());
        auto cmd = std::make_unique<ReplaceSequenceCommand>(built->sequence, built->placeholders, "gap", "Change gap");
        ASSERT_TRUE(cmd->execute(project).hasValue());
        if (first == nullptr) {
            first = std::move(cmd);
        } else {
            EXPECT_TRUE(first->tryMergeWith(*cmd));
        }
    }
    const Project after = project;
    EXPECT_EQ(after.sequences.at(SequenceId{"d"}).height, 1920u);
    const auto json = serializeProjectToJson(project);
    ASSERT_TRUE(json.hasValue());
    const auto back = deserializeProjectFromJson(*json);
    ASSERT_TRUE(back.hasValue()) << back.error().message;
    EXPECT_EQ(back->sequences.at(SequenceId{"d"}).design, request.settings);

    ASSERT_TRUE(first->undo(project).hasValue());
    EXPECT_EQ(project, before);
    ASSERT_TRUE(first->execute(project).hasValue());
    EXPECT_EQ(project, after);
}

TEST(SetClipPictureTest, SwitchesVersionsAndCleansUpAfterItself) {
    Project project;
    const MediaAsset photo = picture("photo", 400, 300);
    project.assets[photo.id] = photo;
    Sequence seq;
    seq.id = SequenceId{"s"};
    Track track;
    track.id = TrackId{"v"};
    for (const char* id : {"a", "b"}) {
        Clip c;
        c.id = ClipId{id};
        c.source = MediaClipSource{photo.id};
        c.timelineStart = RationalTime{track.clips.empty() ? 0 : 30, kRate30};
        c.duration = RationalTime{30, kRate30};
        track.clips.push_back(std::move(c));
    }
    seq.tracks.push_back(std::move(track));
    project.sequences[seq.id] = seq;
    project.activeSequenceId = seq.id;
    const Project before = project;

    const auto version = [&](const char* id, float amount) {
        MediaAsset a = picture(id, 400, 300);
        a.imageEdit = ImageEdit{};
        a.imageEdit->sourceAssetId = photo.id;
        a.imageEdit->enhance.detail = amount;
        return a;
    };
    const auto set = [&](const char* clip, const MediaAsset& a, const char* key) {
        return std::make_unique<SetClipPictureCommand>(seq.id, ClipId{clip}, a, key, "Edit");
    };
    const auto shown = [&](std::size_t i) { return std::get<MediaClipSource>(project.sequences.at(seq.id).tracks[0].clips[i].source).assetId.value(); };
    CommandStack stack;

    // Three results of one drag are one step, and only the last file stays in the project
    for (const auto& a : {version("e1", 0.1f), version("e2", 0.2f), version("e3", 0.3f)}) ASSERT_TRUE(stack.execute(set("a", a, "drag"), project).hasValue());
    EXPECT_EQ(shown(0), "e3");
    EXPECT_EQ(shown(1), "photo");
    EXPECT_EQ(project.assets.size(), 2u);
    EXPECT_TRUE(isAssetInUse(project, photo.id));
    EXPECT_FALSE(isAssetInUse(project, AssetId{"e1"}));
    const Project dragged = project;
    ASSERT_TRUE(stack.undo(project).hasValue());
    EXPECT_EQ(project, before);
    EXPECT_FALSE(stack.canUndo());
    ASSERT_TRUE(stack.redo(project).hasValue());
    EXPECT_EQ(project, dragged);

    // A version that another clip still shows stays
    ASSERT_TRUE(stack.execute(set("b", version("e3", 0.3f), ""), project).hasValue());
    ASSERT_TRUE(stack.execute(set("a", photo, ""), project).hasValue());
    EXPECT_TRUE(project.assets.contains(AssetId{"e3"}));
    ASSERT_TRUE(stack.execute(set("b", photo, ""), project).hasValue());
    EXPECT_FALSE(project.assets.contains(AssetId{"e3"}));
    EXPECT_TRUE(project.assets.contains(photo.id)) << "originals never leave";
    const Project cleaned = project;
    while (stack.canUndo()) ASSERT_TRUE(stack.undo(project).hasValue());
    EXPECT_EQ(project, before);
    while (stack.canRedo()) ASSERT_TRUE(stack.redo(project).hasValue());
    EXPECT_EQ(project, cleaned);

    EXPECT_FALSE(stack.execute(set("nope", version("e4", 0.4f), ""), project).hasValue());
    EXPECT_EQ(project, cleaned);
}
