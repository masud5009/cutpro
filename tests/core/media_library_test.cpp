#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/media_library_commands.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/serialization/project_collector.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>
#include <cutpro/core/timeline/span_fingerprint.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace cutpro::core {
namespace {

namespace fs = std::filesystem;

RationalTime f(std::int64_t frames) { return RationalTime{frames, kRate30}; }
MediaFolderId folder(const char* id) { return MediaFolderId{id}; }
AssetId asset(const char* id) { return AssetId{id}; }

Clip clip(const char* id, const char* of, std::int64_t start, std::int64_t length) {
    Clip c;
    c.id = ClipId{id};
    c.name = id;
    c.source = MediaClipSource{AssetId{of}};
    c.timelineStart = f(start);
    c.duration = f(length);
    c.sourceIn = f(0);
    return c;
}

class MediaLibraryTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = fs::temp_directory_path() / fs::path(u8"cutpro_library_\u00e9_" + stamp());
        fs::create_directories(root_ / "in" / "day 1");
        fs::create_directories(root_ / "in" / "day 2");
        add("a", "in/day 1/clip.mp4", 3000);
        add("b", "in/day 2/clip.mp4", 5000); // The same name as `a`
        add("c", "in/day 1/song.wav", 700);
        Sequence s;
        s.id = SequenceId{"s"};
        s.name = "Main";
        s.frameRate = kRate30;
        for (const auto& [id, type] : {std::pair{"V1", TrackType::Video}, std::pair{"A1", TrackType::Audio}}) {
            Track t;
            t.id = TrackId{id};
            t.name = id;
            t.type = type;
            s.tracks.push_back(t);
        }
        s.tracks[0].magnetic = true;
        s.tracks[0].clips = {clip("va", "a", 0, 50), clip("vb", "b", 50, 50), clip("vb2", "b", 100, 40)};
        s.tracks[1].clips = {clip("sa", "a", 0, 50)};
        s.tracks[0].clips[0].linkGroupId = s.tracks[1].clips[0].linkGroupId = LinkGroupId{"l"};
        Transition t;
        t.id = TransitionId{"t"};
        t.fromClipId = ClipId{"va"};
        t.toClipId = ClipId{"vb"};
        t.duration = f(10);
        s.tracks[0].transitions = {t};
        p.activeSequenceId = s.id;
        p.sequences.emplace(s.id, s);
    }
    void TearDown() override {
        std::error_code ec;
        fs::remove_all(root_, ec);
    }
    static std::u8string stamp() {
        const std::string text = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        return {text.begin(), text.end()};
    }
    fs::path write(const std::string& name, std::size_t bytes, char with = 'x') {
        const fs::path path = (root_ / name).lexically_normal();
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << std::string(bytes, with);
        return path;
    }
    void add(const char* id, const std::string& file, std::size_t bytes) {
        MediaAsset a;
        a.id = AssetId{id};
        a.filePath = write(file, bytes, id[0]);
        a.name = a.filePath.filename().string();
        a.duration = f(300);
        a.video = VideoStreamInfo{};
        a.audio = AudioStreamInfo{};
        p.assets.emplace(a.id, a);
    }
    Track& v1() { return p.sequences.begin()->second.tracks[0]; }
    static std::string read(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }

    fs::path root_;
    Project p;
};

TEST_F(MediaLibraryTest, Folders) {
    ASSERT_TRUE(addMediaFolder(p, {folder("x"), "  Holiday ", {}}));
    ASSERT_TRUE(addMediaFolder(p, {folder("y"), "Beach", folder("x")}));
    EXPECT_EQ(p.mediaFolders[0].name, "Holiday");
    EXPECT_FALSE(addMediaFolder(p, {folder("x"), "Again", {}}));
    EXPECT_FALSE(addMediaFolder(p, {folder("z"), "  ", {}}));
    EXPECT_FALSE(addMediaFolder(p, {folder("z"), "Lost", folder("nowhere")}));
    ASSERT_TRUE(moveToMediaFolder(p, {asset("a"), asset("b")}, {}, folder("y")));
    EXPECT_EQ(mediaFolderPath(p, folder("y")), (std::vector{folder("x"), folder("y")}));
    EXPECT_FALSE(moveToMediaFolder(p, {}, {folder("x")}, folder("y"))); // Into itself
    EXPECT_FALSE(moveToMediaFolder(p, {}, {folder("x")}, folder("x")));

    // Saved and read again
    const auto text = serializeProjectToJson(p);
    ASSERT_TRUE(text);
    const auto again = deserializeProjectFromJson(*text);
    ASSERT_TRUE(again);
    EXPECT_EQ(again.value(), p);

    // A folder that goes leaves its content one level up
    ASSERT_TRUE(dissolveMediaFolder(p, folder("y")));
    EXPECT_EQ(p.assets.at(asset("a")).folderId, folder("x"));
    ASSERT_TRUE(dissolveMediaFolder(p, folder("x")));
    EXPECT_TRUE(p.assets.at(asset("a")).folderId.empty());

    // Eight levels at most, also when a folder with folders moves
    std::string parent;
    for (int i = 0; i < 8; ++i) {
        ASSERT_TRUE(addMediaFolder(p, {folder(("d" + std::to_string(i)).c_str()), "D", MediaFolderId{parent}}));
        parent = "d" + std::to_string(i);
    }
    EXPECT_FALSE(addMediaFolder(p, {folder("d8"), "D", folder("d7")}));
    ASSERT_TRUE(addMediaFolder(p, {folder("e"), "E", {}}));
    ASSERT_TRUE(addMediaFolder(p, {folder("e1"), "E", folder("e")}));
    EXPECT_FALSE(moveToMediaFolder(p, {}, {folder("e")}, folder("d6")));
    ASSERT_TRUE(moveToMediaFolder(p, {}, {folder("e")}, folder("d5")));
}

TEST_F(MediaLibraryTest, BrokenFoldersAreRepaired) {
    p.mediaFolders = {{folder("a"), "A", folder("b")}, {folder("b"), "B", folder("a")}, {folder("c"), "", folder("gone")},
                      {folder("c"), "Twice", {}}, {folder(""), "None", {}}};
    p.assets.at(asset("a")).folderId = folder("gone");
    p.assets.at(asset("b")).folderId = folder("b");
    const auto again = deserializeProjectFromJson(*serializeProjectToJson(p));
    ASSERT_TRUE(again);
    ASSERT_EQ(again->mediaFolders.size(), 3U);
    EXPECT_EQ(again->mediaFolders[2].name, "Folder");
    EXPECT_TRUE(again->mediaFolders[2].parentId.empty());
    EXPECT_TRUE(again->mediaFolders[0].parentId.empty() || again->mediaFolders[1].parentId.empty());
    EXPECT_LE(mediaFolderPath(*again, folder("b")).size(), 2U);
    EXPECT_TRUE(again->assets.at(asset("a")).folderId.empty());
    EXPECT_EQ(again->assets.at(asset("b")).folderId, folder("b"));
}

TEST_F(MediaLibraryTest, FoldersAreUndoneAndDoNotChangeThePicture) {
    CommandStack stack;
    const Project before = p;
    const auto print = [&] {
        const auto snap = SequenceSnapshot::create(p, SequenceId{"s"}, 1);
        return spanFingerprint(*snap.value(), FrameSpan{0, 30}, false);
    };
    const std::string look = print();
    ASSERT_TRUE(stack.execute(std::make_unique<ChangeMediaFoldersCommand>(
                                  [](Project& q) { return addMediaFolder(q, {MediaFolderId{"x"}, "X", {}}); }, "New Folder"), p));
    ASSERT_TRUE(stack.execute(std::make_unique<ChangeMediaFoldersCommand>(
                                  [](Project& q) { return moveToMediaFolder(q, {AssetId{"a"}}, {}, MediaFolderId{"x"}); }, "Move"), p));
    EXPECT_EQ(print(), look);
    p.assets.at(asset("b")).proxy.status = ProxyStatus::Ready; // Comes on its own meanwhile
    ASSERT_TRUE(stack.undo(p));
    ASSERT_TRUE(stack.undo(p));
    EXPECT_EQ(p.assets.at(asset("b")).proxy.status, ProxyStatus::Ready);
    p.assets.at(asset("b")).proxy = {};
    EXPECT_EQ(p, before);
    // Names of folders are private
    ASSERT_TRUE(stack.redo(p));
    ASSERT_TRUE(stack.redo(p));
    const auto package = exportProjectToTemplate(p, TemplateManifest{}, {ClipId{"va"}});
    ASSERT_TRUE(package);
    {
        EXPECT_TRUE(package->templateProject.mediaFolders.empty());
        for (const auto& [_, a] : package->templateProject.assets) EXPECT_TRUE(a.folderId.empty());
    }
}

TEST_F(MediaLibraryTest, RemovesFilesWithTheirClips) {
    MediaAsset edited = p.assets.at(asset("a"));
    edited.id = asset("a2");
    edited.imageEdit = ImageEdit{};
    edited.imageEdit->sourceAssetId = asset("a");
    p.assets.emplace(edited.id, edited);
    EXPECT_EQ(unusedAssets(p), (std::set{asset("a2"), asset("c")}));
    const AssetUse use = findAssetUse(p, {asset("a")});
    EXPECT_EQ(use.clips, 2U);
    EXPECT_EQ(use.editedPictures, 1U);
    EXPECT_NEAR(usedSeconds(p, asset("a")), 50.0 / 30.0, 1e-6);

    CommandStack stack;
    const Project before = p;
    ASSERT_TRUE(stack.execute(std::make_unique<RemoveAssetsCommand>(std::set{asset("a")}), p));
    EXPECT_EQ(p.assets.size(), 2U);
    ASSERT_EQ(v1().clips.size(), 2U);
    EXPECT_EQ(v1().clips[0].timelineStart, f(50)); // Nothing moves, on a magnetic track as well
    EXPECT_TRUE(v1().transitions.empty());
    EXPECT_TRUE(p.sequences.begin()->second.tracks[1].clips.empty());
    ASSERT_TRUE(stack.undo(p));
    EXPECT_EQ(p, before);
    ASSERT_TRUE(stack.redo(p));
    ASSERT_TRUE(stack.undo(p));

    v1().locked = true;
    const Project locked = p;
    EXPECT_FALSE(stack.execute(std::make_unique<RemoveAssetsCommand>(std::set{asset("b")}), p));
    EXPECT_EQ(p, locked);
    EXPECT_TRUE(stack.execute(std::make_unique<RemoveAssetsCommand>(std::set{asset("c")}), p));
}

TEST_F(MediaLibraryTest, RemovingACameraRenumbersTheOthers) {
    p.multicams = {{MulticamId{"m"}, "M", {{asset("a"), "1", f(0)}, {asset("b"), "2", f(0)}, {asset("c"), "3", f(0)}}}};
    v1().clips[1].multicam = MulticamClipRef{MulticamId{"m"}, 1};
    CommandStack stack;
    const Project before = p;
    EXPECT_TRUE(unusedAssets(p).empty());
    ASSERT_TRUE(stack.execute(std::make_unique<RemoveAssetsCommand>(std::set{asset("a")}), p));
    ASSERT_EQ(p.multicams.size(), 1U);
    EXPECT_EQ(v1().clips[0].multicam->angle, 0U);
    ASSERT_TRUE(stack.execute(std::make_unique<RemoveAssetsCommand>(std::set{asset("c")}), p));
    EXPECT_TRUE(p.multicams.empty()); // One camera is no choice
    EXPECT_FALSE(v1().clips[0].multicam.has_value());
    ASSERT_TRUE(stack.undo(p));
    ASSERT_TRUE(stack.undo(p));
    EXPECT_EQ(p, before);
}

TEST_F(MediaLibraryTest, KnowsAndReplacesEveryFile) {
    Clip& c = v1().clips[0];
    c.colorGrade.lut.lutPath = "L/look.cube";
    c.backgroundRemoval.matteCachePath = "M/cut.cpmt";
    c.backgroundRemoval.modelPath = "M/own.onnx";
    c.audioSettings.denoise.modelPath = "M/noise.bin";
    v1().clips[2].source = StickerClipSource{{}, true, "", "S/star.png", 1.0};
    TransitionCatalog::writeLumaMattePath(v1().transitions[0], "T/wipe.png");
    p.assets.at(asset("c")).imageEdit = ImageEdit{};
    p.assets.at(asset("c")).imageEdit->background.picture = "P/sky.png";
    p.sequences.begin()->second.masterBus.denoise.modelPath = "M/noise.bin"; // Named twice, listed once
    const auto files = projectFiles(p);
    EXPECT_EQ(files.size(), 3U + 7U);
    FileMap map;
    for (const ProjectFile& file : files) map.emplace(file.path, fs::path("N") / file.path.filename());
    EXPECT_EQ(replaceProjectFiles(p, map), 11U);
    for (const ProjectFile& file : projectFiles(p)) EXPECT_EQ(file.path.begin()->string(), "N");
    EXPECT_EQ(fs::path(TransitionCatalog::readLumaMattePath(v1().transitions[0])), fs::path("N") / "wipe.png");
}

TEST_F(MediaLibraryTest, RelinksInOneStep) {
    const fs::path moved = write("out/other.mp4", 3000, 'a');
    Clip& c = v1().clips[0];
    c.colorGrade.lut.lutPath = "L/look.cube";
    c.stabilization.sourceFileSizeSnapshot = 3000;
    c.stabilization.sourceLastWriteTicksSnapshot = 5;
    c.reframe.sourceFileSizeSnapshot = 2999; // Of another file
    c.reframe.sourceLastWriteTicksSnapshot = 5;
    p.assets.at(asset("a")).proxy = {"old.mp4", ProxyStatus::Ready, 960, 540};
    p.assets.at(asset("a")).folderId = {};
    FoundMedia found{asset("a"), p.assets.at(asset("a")), 3000, 77};
    found.file.filePath = moved;
    found.file.name = "other.mp4";
    found.file.duration = f(290);
    CommandStack stack;
    const Project before = p;
    ASSERT_TRUE(stack.execute(std::make_unique<RelinkFilesCommand>(std::vector{found}, FileMap{{"L/look.cube", "K/look.cube"}}), p));
    const MediaAsset& now = p.assets.at(asset("a"));
    EXPECT_EQ(now.filePath, moved);
    EXPECT_EQ(now.name, "other.mp4");
    EXPECT_EQ(now.duration, f(290));
    EXPECT_EQ(now.proxy, ProxyInfo{});
    EXPECT_EQ(v1().clips[0].colorGrade.lut.lutPath, fs::path("K/look.cube"));
    EXPECT_EQ(v1().clips[0].stabilization.sourceLastWriteTicksSnapshot, 77);
    EXPECT_EQ(v1().clips[0].reframe.sourceLastWriteTicksSnapshot, 5);
    ASSERT_TRUE(stack.undo(p));
    EXPECT_EQ(p, before);
}

TEST_F(MediaLibraryTest, AProjectThatMovesFindsItsFiles) {
    EXPECT_EQ(pathBelow("C:/A/b/c.mp4", "c:/a/"), fs::path("b/c.mp4"));
    EXPECT_EQ(pathBelow("C:/Ab/c.mp4", "C:/A"), fs::path());
    EXPECT_EQ(pathBelow("D:/c.mp4", "D:/"), fs::path("c.mp4"));
    EXPECT_EQ(pathBelow("C:/A", "C:/A"), fs::path());

    const fs::path file = root_ / "in" / "p.cutpro";
    ASSERT_TRUE(saveProjectToFile(p, file));
    EXPECT_EQ(loadProjectFromFile(file).value(), p);
    fs::rename(root_ / "in", root_ / "elsewhere");
    fs::remove(root_ / "elsewhere/day 2/clip.mp4");
    const auto moved = loadProjectFromFile(root_ / "elsewhere/p.cutpro");
    ASSERT_TRUE(moved);
    EXPECT_EQ(moved->assets.at(asset("a")).filePath, (root_ / "elsewhere/day 1/clip.mp4").lexically_normal());
    EXPECT_EQ(moved->assets.at(asset("b")).filePath, p.assets.at(asset("b")).filePath); // Is not there
    // Templates and the text of a project do not tell where it was saved
    EXPECT_EQ(serializeProjectToJson(p)->find("savedIn"), std::string::npos);
}

TEST_F(MediaLibraryTest, CollectsEverythingInOneFolder) {
    v1().clips[0].colorGrade.lut.lutPath = write("luts/look.cube", 100, 'l');
    v1().clips[1].colorGrade.lut.lutPath = root_ / "luts/gone.cube";
    std::ofstream(write("stickers/star.json", 0)) << R"({"image":"sheet.png","columns":2})";
    write("stickers/sheet.png", 50, 's');
    v1().clips[2].source = StickerClipSource{{}, true, "", (root_ / "stickers/star.json").lexically_normal(), 1.0};
    const auto [size, ticks] = captureMediaFileSignature(p.assets.at(asset("a")).filePath);
    v1().clips[0].stabilization.sourceFileSizeSnapshot = size;
    v1().clips[0].stabilization.sourceLastWriteTicksSnapshot = ticks;
    p.assets.at(asset("a")).proxy = {"small.mp4", ProxyStatus::Ready, 960, 540};

    CollectChoices choices;
    choices.folder = freeFolder(root_, "My: trip?");
    EXPECT_EQ(choices.folder.filename(), fs::path("My_ trip_"));
    choices.name = "My: trip?";
    choices.onlyUsed = true;
    choices.fonts = {write("fonts/nice.ttf", 60, 'f'), root_ / "fonts/gone.ttf"};
    const CollectSize expected = measureCollection(p, choices);
    EXPECT_EQ(expected.files, 6U); // Two videos, the LUT, the sticker with its picture and the font
    EXPECT_EQ(expected.missing.size(), 1U);

    CollectProgress last;
    const Project before = p;
    const auto done = collectProject(p, choices, [&](const CollectProgress& now) {
        EXPECT_GE(now.doneBytes, last.doneBytes);
        last = now;
    }, {});
    ASSERT_TRUE(done) << done.error().message;
    EXPECT_EQ(p, before);
    EXPECT_EQ(last.doneBytes, expected.bytes);
    EXPECT_EQ(done->files, 6U);
    EXPECT_EQ(done->missing, expected.missing);
    EXPECT_EQ(freeFolder(root_, "My: trip?").filename(), fs::path("My_ trip_ 2"));
    EXPECT_FALSE(collectProject(p, choices, {}, {})); // Never into a folder with files

    // Works after the folder has moved, without the originals
    fs::rename(choices.folder, root_ / "usb");
    fs::remove_all(root_ / "in");
    fs::remove_all(root_ / "luts");
    fs::remove_all(root_ / "stickers");
    const auto copy = loadProjectFromFile(root_ / "usb" / done->projectFile.filename());
    ASSERT_TRUE(copy);
    EXPECT_FALSE(copy->assets.contains(asset("c"))); // On no timeline
    EXPECT_EQ(read(copy->assets.at(asset("a")).filePath), std::string(3000, 'a'));
    EXPECT_EQ(read(copy->assets.at(asset("b")).filePath), std::string(5000, 'b'));
    EXPECT_EQ(copy->assets.at(asset("a")).proxy, ProxyInfo{});
    const auto& clips = copy->sequences.begin()->second.tracks[0].clips;
    EXPECT_EQ(read(clips[0].colorGrade.lut.lutPath), std::string(100, 'l'));
    EXPECT_EQ(captureMediaFileSignature(copy->assets.at(asset("a")).filePath).second,
              clips[0].stabilization.sourceLastWriteTicksSnapshot);
    const fs::path star = std::get<StickerClipSource>(clips[2].source).filePath;
    EXPECT_TRUE(fs::exists(star));
    EXPECT_TRUE(fs::exists(star.parent_path() / "sheet.png"));
    EXPECT_TRUE(fs::exists(root_ / "usb/Fonts/nice.ttf"));
}

TEST_F(MediaLibraryTest, StoppedCollectingLeavesNothingBehind) {
    CollectChoices choices;
    choices.folder = root_ / "new" / "copy";
    choices.name = "p";
    std::stop_source stop;
    const auto stopped = collectProject(p, choices, [&](const CollectProgress& now) {
        if (now.file == 2) stop.request_stop();
    }, stop.get_token());
    ASSERT_FALSE(stopped);
    EXPECT_EQ(stopped.error().code, ErrorCode::Cancelled);
    EXPECT_FALSE(fs::exists(root_ / "new"));
    // A folder that was there stays
    fs::create_directories(choices.folder);
    EXPECT_FALSE(collectProject(p, choices, {}, stop.get_token()));
    EXPECT_TRUE(fs::is_empty(choices.folder));
    EXPECT_TRUE(collectProject(p, choices, {}, {}));

    EXPECT_EQ(safeFileName(" con "), "_con");
    EXPECT_EQ(safeFileName("..."), "Project");
    EXPECT_EQ(safeFileName("a/b."), "a_b");
}

} // namespace
} // namespace cutpro::core
