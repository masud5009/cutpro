#include "app_workspace.h"

#include "../media/synthetic_media_builder.h"

#include <QCoreApplication>
#include <QUrl>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <thread>
#include <vector>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] QString str(const fs::path& p) { return QString::fromStdU16String(p.u16string()); }

bool pump(const std::function<bool()>& done, int timeoutMs = 30000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

[[nodiscard]] QVariantMap entry(const QVariantList& list, const char* key, const QVariant& value) {
    for (const QVariant& v : list) {
        if (v.toMap().value(QLatin1String(key)) == value) return v.toMap();
    }
    return {};
}

// What happens in the room: bursts of noise at uneven times, the same for every microphone
[[nodiscard]] std::vector<std::int16_t> roomSound(double seconds, unsigned seed = 7) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    std::uniform_real_distribution<float> length(0.05f, 0.35f);
    std::vector<std::int16_t> out;
    const auto total = static_cast<std::size_t>(seconds * 48000.0);
    bool loud = false;
    while (out.size() < total) {
        const auto part = static_cast<std::size_t>(length(random) * 48000.0f);
        for (std::size_t i = 0; i < part && out.size() < total; ++i) {
            out.push_back(static_cast<std::int16_t>(noise(random) * (loud ? 9000.0f : 300.0f)));
        }
        loud = !loud;
    }
    return out;
}

void writeWav(const fs::path& file, const std::vector<std::int16_t>& mono) {
    std::ofstream out(file, std::ios::binary);
    const auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    const auto bytes = static_cast<std::uint32_t>(mono.size() * 2U);
    out << "RIFF";
    u32(36U + bytes);
    out << "WAVEfmt ";
    u32(16);
    u16(1);
    u16(1);
    u32(48000);
    u32(96000);
    u16(2);
    u16(16);
    out << "data";
    u32(bytes);
    out.write(reinterpret_cast<const char*>(mono.data()), bytes);
}

class EditingStudioTest : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<int> sNumber{0};
        root_ = fs::temp_directory_path() / ("cutpro_editing_" + std::to_string(++sNumber) + "_" +
                                             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root_ / "app");
    }
    void TearDown() override {
        QCoreApplication::processEvents();
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    [[nodiscard]] fs::path video(const char* name, int frames, bool sound = true) const {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = 320;
        cfg.height = 180;
        cfg.timeBase = AVRational{1, 30};
        cfg.includeStereoAudio = sound;
        cfg.totalAudioSamples = frames * 1600;
        std::vector<media::test::SyntheticFrameSpec> list;
        for (int i = 0; i < frames; ++i) list.push_back({i, 1, static_cast<std::uint8_t>(60 + i % 120), 100, 160, true});
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(root_ / name, cfg, list));
        return root_ / name;
    }

    void import(AppWorkspace& w, const std::vector<fs::path>& files) const {
        const int before = w.mediaBin()->rowCount();
        QStringList paths;
        for (const fs::path& f : files) paths << str(f);
        w.mediaBin()->importFilePaths(paths);
        ASSERT_TRUE(pump([&] {
            return w.mediaBin()->rowCount() == before + static_cast<int>(files.size()) && !w.mediaBin()->busyImporting();
        }));
    }

    [[nodiscard]] static QString assetNamed(AppWorkspace& w, const char* name) {
        for (const auto& [id, a] : w.project()->project().assets) {
            if (a.name.find(name) != std::string::npos) return QString::fromStdString(id.value());
        }
        ADD_FAILURE() << name;
        return {};
    }

    struct Found {
        const core::Track* track = nullptr;
        const core::Clip* clip = nullptr;
    };
    [[nodiscard]] static std::vector<Found> clips(AppWorkspace& w, core::TrackType type) {
        std::vector<Found> out;
        for (const core::Track& t : w.project()->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) {
                if (t.type == type) out.push_back({&t, &c});
            }
        }
        std::sort(out.begin(), out.end(), [](const Found& a, const Found& b) { return a.clip->timelineStart < b.clip->timelineStart; });
        return out;
    }
    [[nodiscard]] static QString idOf(const core::Clip& c) { return QString::fromStdString(c.id.value()); }

    fs::path root_;
};

TEST_F(EditingStudioTest, ReplacesAClipAndKeepsItsEdits) {
    AppWorkspace w(root_ / "app");
    import(w, {video("first.mkv", 60), video("second.mkv", 90), video("short.mkv", 30, false)});
    EXPECT_FALSE(w.clipTools()->canReplace());
    ASSERT_TRUE(w.timeline()->addAssetToTimeline(assetNamed(w, "first"), QString(), 0.0));
    const QString id = idOf(*clips(w, core::TrackType::Video).front().clip);
    w.timeline()->selectClip(id);
    ASSERT_TRUE(w.clipTools()->canReplace());
    w.inspector()->applyFilterPreset(w.timeline()->builtInFilterPresets().front().toMap()["id"].toString(), 0.6);
    const core::Clip before = *clips(w, core::TrackType::Video).front().clip;

    const QVariantList choices = w.clipTools()->replacements();
    EXPECT_EQ(choices.size(), 3);
    EXPECT_TRUE(entry(choices, "id", assetNamed(w, "first"))["isCurrent"].toBool());

    ASSERT_TRUE(w.clipTools()->replaceWith(assetNamed(w, "second"), 0.5, false));
    core::Clip after = *clips(w, core::TrackType::Video).front().clip;
    EXPECT_EQ(QString::fromStdString(std::get<core::MediaClipSource>(after.source).assetId.value()), assetNamed(w, "second"));
    EXPECT_EQ(after.id, before.id);
    EXPECT_EQ(after.duration, before.duration);
    EXPECT_NEAR(after.sourceIn.toSecondsDouble(), 0.5, 1e-6);
    EXPECT_TRUE(after.colorGrade == before.colorGrade);
    EXPECT_EQ(w.timeline()->selectedClipId(), id); // Still selected, ready for the next edit
    w.project()->undo();
    EXPECT_EQ(QString::fromStdString(std::get<core::MediaClipSource>(clips(w, core::TrackType::Video).front().clip->source).assetId.value()),
              assetNamed(w, "first"));

    // Media that is too short: shorter clip, or slower
    ASSERT_TRUE(w.clipTools()->replaceWith(assetNamed(w, "short"), 0.0, false));
    EXPECT_NEAR(clips(w, core::TrackType::Video).front().clip->duration.toSecondsDouble(), 1.0, 0.04);
    EXPECT_TRUE(clips(w, core::TrackType::Audio).empty());
    EXPECT_TRUE(w.project()->statusMessage().contains(QStringLiteral("shorter"))) << w.project()->statusMessage().toStdString();
    w.project()->undo();
    ASSERT_TRUE(w.clipTools()->replaceWith(assetNamed(w, "short"), 0.0, true));
    EXPECT_EQ(clips(w, core::TrackType::Video).front().clip->duration, before.duration);
    w.project()->undo();

    // A file from disk comes into the project with the same undo step
    ASSERT_TRUE(w.clipTools()->replaceWithFile(QUrl::fromLocalFile(str(video("disk.mkv", 80))), false));
    ASSERT_TRUE(pump([&] { return w.mediaBin()->rowCount() == 4 && !w.mediaBin()->busyImporting(); }));
    EXPECT_EQ(QString::fromStdString(std::get<core::MediaClipSource>(clips(w, core::TrackType::Video).front().clip->source).assetId.value()),
              assetNamed(w, "disk"));
    w.project()->undo();
    EXPECT_EQ(w.project()->project().assets.size(), 3U);
    w.shutdown();
}

TEST_F(EditingStudioTest, PastesTheChosenAttributesToAllSelectedClips) {
    AppWorkspace w(root_ / "app");
    import(w, {video("a.mkv", 30, false)});
    for (int i = 0; i < 3; ++i) ASSERT_TRUE(w.timeline()->addAssetToTimeline(assetNamed(w, "a.mkv"), QString(), i * 1.0));
    ASSERT_EQ(clips(w, core::TrackType::Video).size(), 3U);
    const auto nth = [&](int i) { return clips(w, core::TrackType::Video)[static_cast<std::size_t>(i)].clip; };

    EXPECT_FALSE(w.clipTools()->canPasteAttributes());
    w.timeline()->selectClip(idOf(*nth(0)));
    w.inspector()->applyFilterPreset(w.timeline()->builtInFilterPresets().front().toMap()["id"].toString(), 0.6);
    ASSERT_TRUE(w.clipTools()->copyAttributes());
    ASSERT_TRUE(w.clipTools()->canPasteAttributes());

    int changedBits = 0;
    int otherBits = 0;
    for (const QVariant& v : w.clipTools()->attributeChoices()) {
        (v.toMap()["isChanged"].toBool() ? changedBits : otherBits) += v.toMap()["bit"].toInt();
    }
    EXPECT_NE(changedBits, 0);
    EXPECT_NE(otherBits, 0);

    w.timeline()->selectClips({idOf(*nth(1)), idOf(*nth(2))});
    EXPECT_FALSE(w.clipTools()->pasteAttributes(0));
    const core::Clip untouched = *nth(1);
    ASSERT_TRUE(w.clipTools()->pasteAttributes(changedBits));
    for (int i = 1; i < 3; ++i) {
        ASSERT_EQ(nth(i)->effects.size(), nth(0)->effects.size());
        EXPECT_FALSE(nth(i)->effects.empty());
        for (std::size_t e = 0; e < nth(0)->effects.size(); ++e) {
            core::EffectInstance same = nth(i)->effects[e];
            same.id = nth(0)->effects[e].id; // Every clip has its own
            EXPECT_TRUE(same == nth(0)->effects[e]);
        }
        EXPECT_TRUE(nth(i)->colorGrade == nth(0)->colorGrade);
    }
    EXPECT_TRUE(w.project()->statusMessage().contains(QStringLiteral("2 clips")));
    w.project()->undo(); // One step for both
    EXPECT_TRUE(nth(1)->effects == untouched.effects && nth(1)->colorGrade == untouched.colorGrade);
    EXPECT_TRUE(nth(2)->effects == untouched.effects && nth(2)->colorGrade == untouched.colorGrade);
    w.project()->newProject();
    EXPECT_FALSE(w.clipTools()->canPasteAttributes());
    w.shutdown();
}

TEST_F(EditingStudioTest, MarkersAreEditedSnappedToAndSaved) {
    AppWorkspace w(root_ / "app");
    auto* m = w.markers();
    const QString first = m->add(1.0);
    ASSERT_FALSE(first.isEmpty());
    EXPECT_EQ(m->add(1.0), first); // One per frame
    const QString second = m->add(3.0);
    ASSERT_EQ(m->count(), 2);

    ASSERT_TRUE(m->edit(first, QStringLiteral(" Chorus "), QStringLiteral("Cut here"), 4));
    EXPECT_EQ(entry(m->markers(), "id", first)["name"].toString(), QStringLiteral("Chorus"));
    EXPECT_EQ(entry(m->markers(), "id", first)["color"].toString(), m->colors().at(4));
    EXPECT_EQ(m->nextColor(), 4);
    const QString undoText = w.project()->undoDescription();
    ASSERT_TRUE(m->edit(first, QStringLiteral("Chorus"), QStringLiteral("Cut here"), 4)); // No change, no undo step
    EXPECT_EQ(w.project()->undoDescription(), undoText);

    w.playback()->seekSeconds(0.0);
    ASSERT_TRUE(m->goToNext());
    EXPECT_NEAR(w.playback()->playheadSeconds(), 1.0, 1e-3);
    ASSERT_TRUE(m->goToNext());
    EXPECT_NEAR(w.playback()->playheadSeconds(), 3.0, 1e-3);
    EXPECT_FALSE(m->goToNext());
    ASSERT_TRUE(m->goToPrevious());
    EXPECT_NEAR(w.playback()->playheadSeconds(), 1.0, 1e-3);

    // Clips snap to them
    w.playback()->seekSeconds(20.0);
    w.timeline()->setPixelsPerSecond(100.0);
    EXPECT_NEAR(w.timeline()->previewSnapSeconds(3.06, QString(), 10.0), 3.0, 1e-6);

    ASSERT_TRUE(m->move(second, 2.0));
    EXPECT_NEAR(entry(m->markers(), "id", second)["seconds"].toDouble(), 2.0, 1e-6);
    w.project()->undo();
    EXPECT_NEAR(entry(m->markers(), "id", second)["seconds"].toDouble(), 3.0, 1e-6);

    const QString file = str(root_ / "markers.cutpro");
    ASSERT_TRUE(w.project()->saveProjectAsPath(file));
    ASSERT_TRUE(m->remove(first));
    ASSERT_TRUE(m->removeAll());
    EXPECT_EQ(m->count(), 0);
    ASSERT_TRUE(w.project()->openProjectPath(file));
    ASSERT_EQ(m->count(), 2);
    EXPECT_EQ(m->markers().front().toMap()["note"].toString(), QStringLiteral("Cut here"));
    w.shutdown();
}

TEST_F(EditingStudioTest, MulticamStartsFromTheTimelineAndCutsBetweenCameras) {
    AppWorkspace w(root_ / "app");
    auto* cam = w.multicam();
    import(w, {video("left.mkv", 120), video("right.mkv", 120), video("wide.mkv", 60, false)});
    ASSERT_TRUE(w.timeline()->addAssetToTimeline(assetNamed(w, "left"), QString(), 1.0));
    ASSERT_TRUE(w.timeline()->addAssetToTimeline(assetNamed(w, "right"), QString(), 6.0));
    QStringList ids;
    for (const Found& f : clips(w, core::TrackType::Video)) ids << idOf(*f.clip);
    ASSERT_EQ(ids.size(), 2);
    w.timeline()->selectClips(ids);

    cam->prepare();
    EXPECT_EQ(cam->chosenCameras(), 2);
    EXPECT_TRUE(cam->canUseTimeline());
    EXPECT_TRUE(cam->replacesClips());
    cam->choose(assetNamed(w, "wide"), true);
    EXPECT_FALSE(cam->canUseTimeline()); // It is not on the timeline
    cam->setSyncMode(2);
    EXPECT_EQ(cam->syncMode(), 0);
    cam->setSyncMode(1);
    EXPECT_EQ(cam->soundSourceId(), assetNamed(w, "left"));
    ASSERT_TRUE(cam->create());

    auto shown = clips(w, core::TrackType::Video);
    ASSERT_EQ(shown.size(), 1U);
    EXPECT_NEAR(shown.front().clip->timelineStart.toSecondsDouble(), 1.0, 1e-6);
    EXPECT_TRUE(cam->viewOpen());
    ASSERT_EQ(cam->cameras().size(), 3);
    EXPECT_TRUE(cam->cameras()[0].toMap()["isCurrent"].toBool());

    // Both pictures arrive: all cameras and the program
    ASSERT_TRUE(pump([&] {
        const auto dual = w.playback()->latestDualFrameDescriptor();
        return dual && dual->leftFrame && dual->rightFrame && dual->leftFrame->layers.size() == 3;
    }));

    w.playback()->seekSeconds(2.0);
    ASSERT_TRUE(cam->cutTo(2));
    shown = clips(w, core::TrackType::Video);
    ASSERT_EQ(shown.size(), 2U);
    EXPECT_NEAR(shown[1].clip->timelineStart.toSecondsDouble(), 2.0, 1e-6);
    EXPECT_NEAR(shown[1].clip->sourceIn.toSecondsDouble(), 1.0, 1e-6); // The same moment
    EXPECT_TRUE(cam->cameras()[1].toMap()["isCurrent"].toBool());
    EXPECT_EQ(clips(w, core::TrackType::Audio).size(), 2U);
    EXPECT_TRUE(cam->cutTo(2)); // Already there, nothing changes
    EXPECT_EQ(clips(w, core::TrackType::Video).size(), 2U);
    EXPECT_FALSE(cam->cutTo(7));

    // The third camera stopped after two seconds
    w.playback()->seekSeconds(4.0);
    EXPECT_FALSE(cam->cameras()[2].toMap()["covered"].toBool());
    EXPECT_FALSE(cam->cutTo(3));
    w.playback()->seekSeconds(1.5);
    ASSERT_TRUE(cam->changeTo(3)); // The whole first piece
    EXPECT_EQ(clips(w, core::TrackType::Video).size(), 2U);
    EXPECT_TRUE(cam->cameras()[2].toMap()["isCurrent"].toBool());

    // Moving a camera changes what its pieces show
    w.playback()->seekSeconds(2.5);
    ASSERT_TRUE(cam->nudge(2, -2));
    EXPECT_NEAR(clips(w, core::TrackType::Video)[1].clip->sourceIn.toSecondsDouble(), 1.0 + 2.0 / 30.0, 1e-6);
    EXPECT_NEAR(clips(w, core::TrackType::Video)[1].clip->duration.toSecondsDouble(), 3.0 - 2.0 / 30.0, 1e-6); // The recording ends there

    const QString file = str(root_ / "cam.cutpro");
    ASSERT_TRUE(w.project()->saveProjectAsPath(file));
    ASSERT_TRUE(w.project()->openProjectPath(file));
    EXPECT_TRUE(cam->hasMulticam());
    EXPECT_FALSE(cam->viewOpen());
    cam->setViewOpen(true);
    w.playback()->seekSeconds(2.5);
    EXPECT_EQ(cam->cameras().size(), 3);
    EXPECT_TRUE(cam->isOnClip());

    // Playing shows moving pictures, also with all cameras to decode
    w.playback()->play();
    std::shared_ptr<const render::DualRenderFrameDescriptor> last;
    int frames = 0;
    ASSERT_TRUE(pump([&] {
        const auto now = w.playback()->latestDualFrameDescriptor();
        if (now && now != last) {
            last = now;
            ++frames;
        }
        return frames >= 5;
    }));
    w.playback()->pause();
    cam->setViewOpen(false);
    ASSERT_TRUE(pump([&] { return w.playback()->latestDualFrameDescriptor() == nullptr; }));
    w.shutdown();
}

TEST_F(EditingStudioTest, MulticamLinesUpBySound) {
    AppWorkspace w(root_ / "app");
    auto* cam = w.multicam();
    // Two microphones that hear the same room; the second starts 2.4 seconds later
    const auto room = roomSound(14.0);
    writeWav(root_ / "mic1.wav", {room.begin(), room.begin() + 48000 * 11});
    writeWav(root_ / "mic2.wav", {room.begin() + 48000 * 24 / 10, room.end()});
    writeWav(root_ / "other.wav", roomSound(11.0, 99));
    import(w, {video("silent1.mkv", 60, false), video("silent2.mkv", 60, false)});
    import(w, {root_ / "mic1.wav", root_ / "mic2.wav", root_ / "other.wav"});

    // Nothing in common: nothing happens to the project
    cam->prepare();
    cam->choose(assetNamed(w, "silent1"), true);
    EXPECT_FALSE(cam->canCreate());
    cam->choose(assetNamed(w, "silent2"), true);
    ASSERT_TRUE(cam->canCreate());
    ASSERT_TRUE(cam->create());
    EXPECT_FALSE(cam->canCreate());
    ASSERT_TRUE(pump([&] { return !cam->busy(); }));
    EXPECT_TRUE(cam->statusIsError());
    EXPECT_FALSE(cam->hasMulticam());

    // The recorders match, the silent cameras are named
    for (const char* name : {"mic1", "mic2"}) cam->choose(assetNamed(w, name), true);
    EXPECT_EQ(cam->soundSourceId(), assetNamed(w, "mic1")); // Recorders before cameras
    ASSERT_TRUE(cam->create());
    ASSERT_TRUE(pump([&] { return !cam->busy(); }));
    ASSERT_TRUE(cam->hasMulticam()) << cam->statusText().toStdString();
    EXPECT_TRUE(cam->statusText().contains(QStringLiteral("silent1")));
    double starts[2] = {-1.0, -1.0};
    for (const core::MulticamAngle& a : w.project()->project().multicams.front().angles) {
        if (a.name.find("mic1") != std::string::npos) starts[0] = a.syncStart.toSecondsDouble();
        if (a.name.find("mic2") != std::string::npos) starts[1] = a.syncStart.toSecondsDouble();
    }
    EXPECT_NEAR(starts[1] - starts[0], 2.4, 0.015);

    // One undo step takes it all away, and the camera view with it
    w.project()->undo();
    EXPECT_FALSE(cam->hasMulticam());
    EXPECT_FALSE(cam->viewOpen());

    // A stopped search changes nothing
    cam->prepare();
    for (const char* name : {"silent1", "silent2", "mic1", "mic2"}) cam->choose(assetNamed(w, name), true);
    ASSERT_TRUE(cam->create());
    cam->cancel();
    ASSERT_TRUE(pump([&] { return !cam->busy(); }));
    EXPECT_FALSE(cam->hasMulticam());
    w.shutdown();
}

TEST_F(EditingStudioTest, ShortcutsAreChangedAndRemembered) {
    {
        AppWorkspace w(root_ / "app");
        auto* s = w.shortcuts();
        ASSERT_FALSE(s->assign(QStringLiteral("edit.split"), QStringLiteral("X"), false)); // The file is read first
        ASSERT_TRUE(pump([&] { return s->assign(QStringLiteral("edit.split"), QStringLiteral("X"), false); }));
        EXPECT_EQ(s->keysOf(QStringLiteral("edit.split")), QStringList{QStringLiteral("X")});
        EXPECT_EQ(s->labels()[QStringLiteral("edit.split")].toString(), QStringLiteral("X"));

        // Every action has its own keys from the start
        QStringList all;
        for (const QVariant& v : s->actions()) all += v.toMap()["keys"].toStringList();
        QStringList unique = all;
        unique.removeDuplicates();
        EXPECT_EQ(all, unique);
        for (const QString& keys : all) EXPECT_FALSE(keys.isEmpty());

        // Keys belong to one action
        EXPECT_EQ(s->usedBy(QStringLiteral("M"), QStringLiteral("edit.split")), QStringLiteral("Add a marker at the playhead"));
        ASSERT_TRUE(s->assign(QStringLiteral("edit.split"), QStringLiteral("M"), true));
        EXPECT_TRUE(s->keysOf(QStringLiteral("marker.add")).isEmpty());
        EXPECT_EQ(s->keysOf(QStringLiteral("edit.split")), (QStringList{QStringLiteral("X"), QStringLiteral("M")}));
        ASSERT_TRUE(s->removeKeys(QStringLiteral("play.end"), QStringLiteral("End")));
        EXPECT_EQ(s->changedCount(), 3);

        // Key presses
        EXPECT_EQ(s->keysFromPress(Qt::Key_K, int(Qt::ControlModifier | Qt::ShiftModifier)), QStringLiteral("Ctrl+Shift+K"));
        EXPECT_EQ(s->keysFromPress(Qt::Key_Exclam, int(Qt::ShiftModifier)), QStringLiteral("!"));
        EXPECT_EQ(s->keysFromPress(Qt::Key_5, int(Qt::KeypadModifier)), QStringLiteral("5"));
        EXPECT_EQ(s->keysFromPress(Qt::Key_F5, int(Qt::ShiftModifier)), QStringLiteral("Shift+F5"));
        for (const int key : {int(Qt::Key_Shift), int(Qt::Key_Control), int(Qt::Key_Escape), int(Qt::Key_Return), 0}) {
            EXPECT_TRUE(s->keysFromPress(key, 0).isEmpty());
        }
        EXPECT_FALSE(s->assign(QStringLiteral("no.such.action"), QStringLiteral("X"), false));
        EXPECT_FALSE(s->assign(QStringLiteral("edit.split"), QString(), false));

        EXPECT_EQ(s->rows(QStringLiteral("marker")).size(), 4); // Its group and three actions
        w.shutdown();
    }
    AppWorkspace w(root_ / "app");
    auto* s = w.shortcuts();
    ASSERT_TRUE(pump([&] { return s->changedCount() == 3; }));
    EXPECT_EQ(s->keysOf(QStringLiteral("edit.split")), (QStringList{QStringLiteral("X"), QStringLiteral("M")}));
    EXPECT_TRUE(s->keysOf(QStringLiteral("play.end")).isEmpty());
    ASSERT_TRUE(s->reset(QStringLiteral("marker.add"))); // Takes "M" back
    EXPECT_EQ(s->keysOf(QStringLiteral("edit.split")), QStringList{QStringLiteral("X")});
    s->resetAll();
    EXPECT_EQ(s->changedCount(), 0);
    EXPECT_EQ(s->keysOf(QStringLiteral("play.end")), QStringList{QStringLiteral("End")});
    w.shutdown();
}

TEST_F(EditingStudioTest, FavoritesAreRemembered) {
    {
        AppWorkspace w(root_ / "app");
        auto* f = w.favorites();
        const QVariantList stickers = w.timeline()->queryBuiltInStickers(QStringLiteral("All"));
        ASSERT_GE(stickers.size(), 3);
        const QString third = stickers[2].toMap()["id"].toString();
        ASSERT_TRUE(pump([&] { return f->toggle(QStringLiteral("sticker"), third); }));
        ASSERT_TRUE(f->toggle(QStringLiteral("sound"), QStringLiteral("whoosh")));
        ASSERT_TRUE(f->toggle(QStringLiteral("effect"), QStringLiteral("glow")));
        ASSERT_TRUE(f->toggle(QStringLiteral("effect"), QStringLiteral("glow"))); // Off again
        EXPECT_FALSE(f->toggle(QStringLiteral("font"), QStringLiteral("x")));
        const QVariantList picked = f->pick(QStringLiteral("sticker"), stickers);
        ASSERT_EQ(picked.size(), 1);
        EXPECT_EQ(picked.front(), stickers[2]);
        w.shutdown();
    }
    {
        AppWorkspace w(root_ / "app");
        ASSERT_TRUE(pump([&] { return w.favorites()->has(QStringLiteral("sound"), QStringLiteral("whoosh")); }));
        EXPECT_EQ(w.favorites()->ids(QStringLiteral("sticker")).size(), 1);
        EXPECT_TRUE(w.favorites()->ids(QStringLiteral("effect")).isEmpty());
        w.shutdown();
    }
    // A broken file means no favorites, not a broken app
    std::ofstream(root_ / "app" / "favorites.json") << "{ not json";
    AppWorkspace w(root_ / "app");
    ASSERT_TRUE(pump([&] { return w.favorites()->revision() > 0; }));
    EXPECT_TRUE(w.favorites()->ids(QStringLiteral("sound")).isEmpty());
    w.shutdown();
}

} // namespace
} // namespace cutpro::app
