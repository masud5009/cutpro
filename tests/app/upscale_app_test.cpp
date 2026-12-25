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
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return done();
}

TEST(UpscaleAppTest, PreviewFullUpscaleAndUndoableClipReplacement) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = fs::temp_directory_path() / ("cutpro_upscale_app_" + std::to_string(stamp));
    fs::create_directories(root / "app");
    const fs::path videoPath = root / "clip_320.mkv";

    media::test::SyntheticVideoConfig cfg;
    cfg.width = 320;
    cfg.height = 180;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < 15; ++i) {
        specs.push_back({i, 1, 128, 128, 128, false});
    }
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(videoPath, cfg, specs));

    auto ws = std::make_unique<AppWorkspace>(root / "app");
    ws->mediaBin()->importFilePaths({QString::fromStdU16String(videoPath.u16string())});
    ASSERT_TRUE(pumpUntil([&] {
        return ws->mediaBin()->rowCount() == 1 && !ws->mediaBin()->busyImporting();
    }));
    const core::AssetId origAssetId = ws->project()->project().assets.begin()->first;
    ASSERT_TRUE(ws->timeline()->addAssetToTimeline(QString::fromStdString(origAssetId.value()), QString(), 0.0));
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

    UpscaleController* up = ws->upscaler();
    up->openForSelectedClip();
    ASSERT_TRUE(pumpUntil([&] { return up->hasSource(); }));
    EXPECT_FALSE(up->modelAvailable());
    EXPECT_TRUE(up->modelFolder().contains(QStringLiteral("models")));

    up->setScaleFactor(2);
    EXPECT_EQ(up->outputSummary(), QStringLiteral("640 x 360"));

    // Preview produces measured ETA
    ASSERT_TRUE(up->startPreview());
    ASSERT_TRUE(pumpUntil([&] { return !up->busy(); }));
    EXPECT_FALSE(up->statusIsError()) << up->statusText().toStdString();
    EXPECT_FALSE(up->estimateText().isEmpty());

    // Full upscale saves next to original (since project is unsaved)
    ASSERT_TRUE(up->startUpscale());
    ASSERT_TRUE(pumpUntil([&] { return !up->busy(); }));
    EXPECT_FALSE(up->statusIsError()) << up->statusText().toStdString();
    ASSERT_TRUE(up->canReplaceClip());

    // Replace clip source in one undoable step
    ASSERT_TRUE(up->replaceClipWithOutput());
    ASSERT_TRUE(pumpUntil([&] {
        const auto& s = ws->project()->project().sequences.at(ws->project()->activeSequenceId());
        for (const auto& t : s.tracks) {
            if (t.type == core::TrackType::Video && !t.clips.empty()) {
                return std::get<core::MediaClipSource>(t.clips.front().source).assetId != origAssetId;
            }
        }
        return false;
    }));

    // Undo restores original asset ID
    ws->project()->undo();
    const auto& afterUndo = ws->project()->project().sequences.at(ws->project()->activeSequenceId());
    core::AssetId restored;
    for (const auto& t : afterUndo.tracks) {
        if (t.type == core::TrackType::Video && !t.clips.empty()) {
            restored = std::get<core::MediaClipSource>(t.clips.front().source).assetId;
            break;
        }
    }
    EXPECT_EQ(restored, origAssetId);

    ws.reset();
    std::error_code ec;
    fs::remove_all(root, ec);
}

} // namespace
} // namespace cutpro::app
