#include "app_workspace.h"

#include "../media/synthetic_media_builder.h"

#include <QCoreApplication>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] bool pumpUntil(const std::function<bool()>& done, int timeoutMs = 60000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    return done();
}

TEST(RelightAppTest, ControlsKeyframesUndoSaveAndReopen) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = fs::temp_directory_path() / ("cutpro_relight_app_" + std::to_string(stamp));
    fs::create_directories(root / "app");
    const fs::path videoPath = root / "scene.mkv";

    media::test::SyntheticVideoConfig cfg;
    cfg.width = 320;
    cfg.height = 180;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < 60; ++i) {
        specs.push_back({i, 1, 128, 128, 128, false});
    }
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(videoPath, cfg, specs));

    auto ws = std::make_unique<AppWorkspace>(root / "app");
    ws->mediaBin()->importFilePaths({QString::fromStdU16String(videoPath.u16string())});
    ASSERT_TRUE(pumpUntil([&] {
        return ws->mediaBin()->rowCount() == 1 && !ws->mediaBin()->busyImporting();
    }));
    const QString assetId = QString::fromStdString(ws->project()->project().assets.begin()->first.value());
    ASSERT_TRUE(ws->timeline()->addAssetToTimeline(assetId, QString(), 0.0));
    const auto& seq = ws->project()->project().sequences.at(ws->project()->activeSequenceId());
    QString clipId;
    for (const auto& t : seq.tracks) {
        if (t.type == core::TrackType::Video && !t.clips.empty()) {
            clipId = QString::fromStdString(t.clips.front().id.value());
            break;
        }
    }
    ASSERT_FALSE(clipId.isEmpty());
    ws->timeline()->selectClip(clipId);

    VideoToolsController* tools = ws->videoTools();
    ASSERT_TRUE(tools->isVideo());
    EXPECT_FALSE(tools->relightEnabled());
    EXPECT_TRUE(tools->relightIsIdentity());

    // Turn on and set initial keyframe at t = 0
    tools->setRelightEnabled(true);
    EXPECT_TRUE(tools->relightEnabled());
    ws->playback()->seekSeconds(0.0);
    tools->beginAdjust();
    tools->setRelightStrength(0.30);
    tools->setRelightPosition(0.20, 0.25);
    ASSERT_TRUE(tools->toggleRelightStrengthKeyframe());
    ASSERT_TRUE(tools->toggleRelightPositionKeyframe());
    EXPECT_TRUE(tools->relightHasStrengthKeyframes());
    EXPECT_TRUE(tools->relightHasPositionKeyframes());

    // Move playhead to t = 1.0s and animate
    ws->playback()->seekSeconds(1.0);
    tools->beginAdjust();
    tools->setRelightStrength(0.90);
    tools->setRelightPosition(0.80, 0.65);

    // Midpoint at t = 0.5s evaluates halfway cleanly
    ws->playback()->seekSeconds(0.5);
    EXPECT_NEAR(tools->relightStrength(), 0.60, 0.05);
    EXPECT_NEAR(tools->relightPosX(), 0.50, 0.05);

    // Color, before/after toggle & Undo/Redo
    tools->setRelightColor(QStringLiteral("#CBE0FF"));
    tools->setRelightEnabled(false);
    EXPECT_FALSE(tools->relightEnabled());
    ws->project()->undo();
    EXPECT_TRUE(tools->relightEnabled());
    ws->project()->redo();
    EXPECT_FALSE(tools->relightEnabled());

    // Save & reopen preserves animated relight
    const fs::path projPath = root / "relight_test.cutpro";
    ASSERT_TRUE(ws->project()->saveProjectAsPath(QString::fromStdU16String(projPath.u16string())));
    ASSERT_TRUE(ws->project()->openProjectPath(QString::fromStdU16String(projPath.u16string())));
    const auto& loadedSeq = ws->project()->project().sequences.at(ws->project()->activeSequenceId());
    const core::Clip* loaded = nullptr;
    for (const auto& t : loadedSeq.tracks) {
        if (t.type == core::TrackType::Video && !t.clips.empty()) {
            loaded = &t.clips.front();
            break;
        }
    }
    ASSERT_NE(loaded, nullptr);
    EXPECT_FALSE(loaded->relight.enabled);
    EXPECT_EQ(loaded->relight.strength.keyframeCount(), 2U);
    EXPECT_EQ(loaded->relight.position.keyframeCount(), 2U);

    ws.reset();
    std::error_code ec;
    fs::remove_all(root, ec);
}

} // namespace
} // namespace cutpro::app
