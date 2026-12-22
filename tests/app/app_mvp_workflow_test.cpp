#include "app_workspace.h"

#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/rhi/rhi_context.h>

#include "../media/synthetic_media_builder.h"

#include <QCoreApplication>
#include <QVariantMap>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::app {
namespace {

[[nodiscard]] QString toQString(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

bool pumpUntil(const std::function<bool()>& predicate, int timeoutMs = 15000) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 15);
        if (predicate()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return predicate();
}

class AppMvpWorkflowTest : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<std::uint64_t> sSeq{1};
        const auto tag = std::to_string(sSeq.fetch_add(1)) + "_" +
                         std::to_string(
                             std::chrono::steady_clock::now().time_since_epoch().count());
        tempRoot_ = std::filesystem::temp_directory_path() / ("cutpro_step19_app_tests_" + tag);
        appDataDir_ = tempRoot_ / "appdata";
        mediaDir_ = tempRoot_ / "media";
        std::filesystem::create_directories(appDataDir_);
        std::filesystem::create_directories(mediaDir_);
    }

    void TearDown() override {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
        std::error_code ec;
        std::filesystem::remove_all(tempRoot_, ec);
    }

    std::filesystem::path createSyntheticHdAvFixture(const std::string& filename,
                                                     int numFrames = 30) {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = 1280;
        cfg.height = 720;
        cfg.timeBase = AVRational{1, 30};
        cfg.nominalFps = AVRational{30, 1};
        cfg.includeStereoAudio = true;
        cfg.audioSampleRate = 48000;
        cfg.totalAudioSamples = (numFrames * 48000) / 30;

        std::vector<media::test::SyntheticFrameSpec> frames;
        frames.reserve(static_cast<std::size_t>(numFrames));
        for (int i = 0; i < numFrames; ++i) {
            media::test::SyntheticFrameSpec f;
            f.ptsTicks = i;
            f.durationTicks = 1;
            f.y = static_cast<std::uint8_t>(60 + (i * 4) % 140);
            f.u = 100;
            f.v = 160;
            f.quadrantPattern = true;
            frames.push_back(f);
        }

        const auto outPath = mediaDir_ / filename;
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(outPath, cfg, frames));
        return outPath;
    }

    std::filesystem::path tempRoot_;
    std::filesystem::path appDataDir_;
    std::filesystem::path mediaDir_;
};

TEST_F(AppMvpWorkflowTest, AsyncMediaImportPopulatesBinMetadataWaveformsAndProxy) {
    AppWorkspace workspace(appDataDir_);
    workspace.project()->newProject(QStringLiteral("Import Workflow Project"));

    const auto clipPath = createSyntheticHdAvFixture("sample_hd_av.mkv", 30);
    workspace.mediaBin()->importFilePaths({toQString(clipPath)});

    ASSERT_TRUE(pumpUntil([&]() {
        return workspace.mediaBin()->rowCount() == 1 && !workspace.mediaBin()->busyImporting();
    }));

    const QModelIndex idx = workspace.mediaBin()->index(0, 0);
    const QString assetId =
        workspace.mediaBin()->data(idx, MediaBinModel::AssetIdRole).toString();
    const QString resText =
        workspace.mediaBin()->data(idx, MediaBinModel::ResolutionTextRole).toString();
    const double durSec =
        workspace.mediaBin()->data(idx, MediaBinModel::DurationSecondsRole).toDouble();
    const QString thumbUrl =
        workspace.mediaBin()->data(idx, MediaBinModel::ThumbnailUrlRole).toString();
    const QVariantList peaks =
        workspace.mediaBin()->data(idx, MediaBinModel::WaveformPeaksRole).toList();

    EXPECT_FALSE(assetId.isEmpty());
    EXPECT_TRUE(resText.startsWith(QStringLiteral("1280x720")));
    EXPECT_NEAR(durSec, 1.0, 0.08);
    EXPECT_FALSE(thumbUrl.isEmpty());
    EXPECT_GT(peaks.size(), 16);
    EXPECT_TRUE(std::filesystem::exists(appDataDir_ / "waveforms" /
                                        (assetId.toStdString() + ".pkf")));

    // Trigger manual background proxy generation and verify completion to Ready (3)
    workspace.mediaBin()->generateProxy(assetId);
    ASSERT_TRUE(pumpUntil([&]() {
        return workspace.mediaBin()->data(idx, MediaBinModel::ProxyStatusCodeRole).toInt() == 3;
    }));

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, TimelineAddSplitTrimMoveVirtualizeAndUndoRedo) {
    AppWorkspace workspace(appDataDir_);
    const auto clipPath = createSyntheticHdAvFixture("timeline_edit.mkv", 60); // 2.0 sec
    workspace.mediaBin()->importFilePaths({toQString(clipPath)});
    ASSERT_TRUE(pumpUntil([&]() {
        return workspace.mediaBin()->rowCount() == 1 && !workspace.mediaBin()->busyImporting();
    }));

    const QString assetId = workspace.mediaBin()
                                ->data(workspace.mediaBin()->index(0, 0), MediaBinModel::AssetIdRole)
                                .toString();

    // 1. Add linked A/V clip to timeline
    ASSERT_TRUE(workspace.timeline()->addAssetToTimeline(assetId));
    EXPECT_NEAR(workspace.timeline()->totalDurationSeconds(), 2.0, 0.05);

    auto countClipsOnTrack = [&](const QString& tid) -> int {
        auto* tm = workspace.timeline()->trackModel();
        for (int r = 0; r < tm->rowCount(); ++r) {
            const QModelIndex rowIdx = tm->index(r, 0);
            if (tm->data(rowIdx, TimelineTrackModel::TrackIdRole).toString() == tid) {
                return tm->data(rowIdx, TimelineTrackModel::ClipCountRole).toInt();
            }
        }
        return -1;
    };

    EXPECT_EQ(countClipsOnTrack(QStringLiteral("v1")), 1);
    EXPECT_EQ(countClipsOnTrack(QStringLiteral("a1")), 1);

    // 2. Seek to 1.0s and Split at Playhead -> splits both linked V1 and A1 clips!
    workspace.playback()->seekSeconds(1.0);
    ASSERT_TRUE(workspace.timeline()->splitAtPlayhead());
    EXPECT_EQ(countClipsOnTrack(QStringLiteral("v1")), 2);
    EXPECT_EQ(countClipsOnTrack(QStringLiteral("a1")), 2);

    const QString rightHalfId = workspace.timeline()->selectedClipId();
    ASSERT_FALSE(rightHalfId.isEmpty());

    // 3. Trim Out by -0.2s and Move right to 1.3s
    ASSERT_TRUE(workspace.timeline()->trimClip(rightHalfId, false, -0.2));
    ASSERT_TRUE(workspace.timeline()->moveClip(rightHalfId, QStringLiteral("v1"), 1.3));
    EXPECT_NEAR(workspace.timeline()->totalDurationSeconds(), 2.1, 0.08);

    // Verify viewport virtualization hides unselected clips when scrolled far away (e.g. 120s..140s)
    workspace.timeline()->clearSelection();
    workspace.timeline()->setPixelsPerSecond(100.0);
    workspace.timeline()->updateViewportWindow(12000.0, 800.0); // [120s .. 128s]
    {
        auto* tm = workspace.timeline()->trackModel();
        for (int r = 0; r < tm->rowCount(); ++r) {
            const QModelIndex rowIdx = tm->index(r, 0);
            if (tm->data(rowIdx, TimelineTrackModel::TrackIdRole).toString() == QStringLiteral("v1")) {
                EXPECT_EQ(tm->data(rowIdx, TimelineTrackModel::VisibleClipsRole).toList().size(), 0);
            }
        }
    }
    workspace.timeline()->updateViewportWindow(0.0, 1200.0); // Back to [0s .. 12s]
    {
        auto* tm = workspace.timeline()->trackModel();
        for (int r = 0; r < tm->rowCount(); ++r) {
            const QModelIndex rowIdx = tm->index(r, 0);
            if (tm->data(rowIdx, TimelineTrackModel::TrackIdRole).toString() == QStringLiteral("v1")) {
                EXPECT_EQ(tm->data(rowIdx, TimelineTrackModel::VisibleClipsRole).toList().size(), 2);
            }
        }
    }

    // 4. Undo Move -> Undo Trim -> Undo Split -> Redo Split
    workspace.project()->undo(); // undo move
    workspace.project()->undo(); // undo trim
    workspace.project()->undo(); // undo split
    EXPECT_EQ(countClipsOnTrack(QStringLiteral("v1")), 1);
    EXPECT_EQ(countClipsOnTrack(QStringLiteral("a1")), 1);

    const auto snapAfterUndo = workspace.project()->snapshotPublisher().acquire();
    ASSERT_NE(snapAfterUndo, nullptr);
    EXPECT_NEAR(snapAfterUndo->totalDuration().toSecondsDouble(), 2.0, 0.05);

    workspace.project()->redo(); // redo split
    EXPECT_EQ(countClipsOnTrack(QStringLiteral("v1")), 2);
    EXPECT_EQ(countClipsOnTrack(QStringLiteral("a1")), 2);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, InspectorEditsCoalesceSliderDragsAndRoundTripUndoRedo) {
    AppWorkspace workspace(appDataDir_);
    const auto clipPath = createSyntheticHdAvFixture("inspector_clip.mkv", 30);
    workspace.mediaBin()->importFilePaths({toQString(clipPath)});
    ASSERT_TRUE(pumpUntil([&]() {
        return workspace.mediaBin()->rowCount() == 1 && !workspace.mediaBin()->busyImporting();
    }));

    const QString assetId = workspace.mediaBin()
                                ->data(workspace.mediaBin()->index(0, 0), MediaBinModel::AssetIdRole)
                                .toString();
    ASSERT_TRUE(workspace.timeline()->addAssetToTimeline(assetId));
    ASSERT_TRUE(workspace.inspector()->hasSelection());

    // Simulate continuous slider drag on Position X -> coalesces into 1 Undo step!
    workspace.inspector()->setPosX(0.15);
    workspace.inspector()->setPosX(0.35);
    workspace.inspector()->setPosX(0.55);
    EXPECT_NEAR(workspace.inspector()->posX(), 0.55, 1e-4);

    workspace.project()->undo();
    EXPECT_NEAR(workspace.inspector()->posX(), 0.0, 1e-4);
    workspace.project()->redo();
    EXPECT_NEAR(workspace.inspector()->posX(), 0.55, 1e-4);

    // Edit Opacity and Audio Gain dB
    workspace.inspector()->setOpacity(0.60);
    workspace.inspector()->setGainDb(-6.0);
    EXPECT_NEAR(workspace.inspector()->opacity(), 0.60, 1e-4);
    EXPECT_NEAR(workspace.inspector()->gainDb(), -6.0, 1e-4);

    workspace.project()->undo(); // undo gain
    EXPECT_NEAR(workspace.inspector()->gainDb(), 0.0, 1e-4);
    workspace.project()->undo(); // undo opacity
    EXPECT_NEAR(workspace.inspector()->opacity(), 1.0, 1e-4);
    workspace.project()->redo(); // redo opacity
    EXPECT_NEAR(workspace.inspector()->opacity(), 0.60, 1e-4);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, PlaybackControllerStateTransitionsPreviewScaleAndMasterClock) {
    AppWorkspace workspace(appDataDir_);
    const auto clipPath = createSyntheticHdAvFixture("playback_clip.mkv", 45); // 1.5s
    workspace.mediaBin()->importFilePaths({toQString(clipPath)});
    ASSERT_TRUE(pumpUntil([&]() {
        return workspace.mediaBin()->rowCount() == 1 && !workspace.mediaBin()->busyImporting();
    }));

    const QString assetId = workspace.mediaBin()
                                ->data(workspace.mediaBin()->index(0, 0), MediaBinModel::AssetIdRole)
                                .toString();
    ASSERT_TRUE(workspace.timeline()->addAssetToTimeline(assetId));

    auto* pb = workspace.playback();
    pb->setPreviewScaleIndex(1); // Half (960x540 during playback, Full 1920x1080 on pause)
    pb->setSharpenOnPause(true);
    EXPECT_EQ(pb->previewScale(), render::PreviewScale::Half);
    EXPECT_EQ(pb->effectivePreviewScale(), render::PreviewScale::Full);

    // Wait for initial paused Full-res frame decode
    ASSERT_TRUE(pumpUntil([&]() {
        const auto d = pb->latestFrameDescriptor();
        return d != nullptr && !d->layers.empty() && d->targetWidth == 1920;
    }));

    // Start playback -> clock advances & preview renders at 1/2 scale (960x540)
    pb->play();
    EXPECT_TRUE(pb->isPlaying());
    EXPECT_EQ(pb->effectivePreviewScale(), render::PreviewScale::Half);

    ASSERT_TRUE(pumpUntil([&]() {
        const auto d = pb->latestFrameDescriptor();
        return pb->masterClock().currentSample() > 0 && d != nullptr && d->targetWidth == 960;
    }));

    pb->pause();
    EXPECT_FALSE(pb->isPlaying());
    EXPECT_EQ(pb->effectivePreviewScale(), render::PreviewScale::Full);

    // Seek & single-frame step verification
    pb->seekSeconds(0.5);
    EXPECT_NEAR(pb->playheadSeconds(), 0.5, 0.02);

    pb->stepFrames(3); // +3 frames at 30 fps = +0.10s -> 0.60s
    EXPECT_NEAR(pb->playheadSeconds(), 0.6, 0.02);

    pb->stepFrames(-2); // -2 frames -> ~0.5333s
    EXPECT_NEAR(pb->playheadSeconds(), 16.0 / 30.0, 0.02);

    pb->setProxiesEnabled(false);
    EXPECT_FALSE(pb->proxiesEnabled());
    pb->setProxiesEnabled(true);
    EXPECT_TRUE(pb->proxiesEnabled());

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, ExportControllerAsyncMp4ExportProducesValidProbedOutput) {
    AppWorkspace workspace(appDataDir_);
    const auto clipPath = createSyntheticHdAvFixture("export_src.mkv", 24); // 0.8s
    workspace.mediaBin()->importFilePaths({toQString(clipPath)});
    ASSERT_TRUE(pumpUntil([&]() {
        return workspace.mediaBin()->rowCount() == 1 && !workspace.mediaBin()->busyImporting();
    }));

    const QString assetId = workspace.mediaBin()
                                ->data(workspace.mediaBin()->index(0, 0), MediaBinModel::AssetIdRole)
                                .toString();
    ASSERT_TRUE(workspace.timeline()->addAssetToTimeline(assetId));

    const auto outMp4 = tempRoot_ / "exported_mvp_720p.mp4";
    workspace.exporter()->setSelectedPresetId(QStringLiteral("draft_720p"));
    workspace.exporter()->setOutputFilePath(toQString(outMp4));

    ASSERT_TRUE(workspace.exporter()->startExport());
    ASSERT_TRUE(pumpUntil([&]() { return !workspace.exporter()->isExporting(); }, 30000));

    EXPECT_TRUE(workspace.exporter()->lastExportSucceeded())
        << workspace.exporter()->statusText().toStdString();
    EXPECT_DOUBLE_EQ(workspace.exporter()->progress(), 1.0);
    ASSERT_TRUE(std::filesystem::exists(outMp4));

    const auto probed = media::MediaProber::probeFile(outMp4);
    ASSERT_TRUE(probed.hasValue()) << probed.error().message;
    ASSERT_TRUE(probed->asset.video.has_value());
    EXPECT_EQ(probed->asset.video->width, 1280U);
    EXPECT_EQ(probed->asset.video->height, 720U);
    EXPECT_TRUE(probed->asset.audio.has_value());

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, AutosaveWriteCrashRecoveryDetectionAndCleanRemovalOnSave) {
    const auto clipPath = createSyntheticHdAvFixture("autosave_clip.mkv", 15);

    // Session 1: Create dirty project & write off-thread atomic autosave, then close without saving
    {
        AppWorkspace ws1(appDataDir_);
        ws1.project()->setProjectName(QStringLiteral("Crash Recovery Session"));
        ws1.mediaBin()->importFilePaths({toQString(clipPath)});
        ASSERT_TRUE(pumpUntil([&]() {
            return ws1.mediaBin()->rowCount() == 1 && !ws1.mediaBin()->busyImporting();
        }));
        ASSERT_TRUE(ws1.project()->isDirty());

        ws1.project()->triggerAutosave(/*waitForCompletion=*/true);
        EXPECT_TRUE(std::filesystem::exists(ws1.project()->autosaveFilePath()));
        ws1.shutdown();
    }

    // Session 2: Relaunch against same appDataDir -> detects recovery journal, recovers, then saves
    {
        AppWorkspace ws2(appDataDir_);
        EXPECT_TRUE(ws2.project()->hasRecoveryAvailable());

        ASSERT_TRUE(ws2.project()->recoverFromAutosave());
        EXPECT_EQ(ws2.project()->projectName(), QStringLiteral("Crash Recovery Session"));
        EXPECT_EQ(ws2.mediaBin()->rowCount(), 1);

        const auto savedProjectFile = tempRoot_ / "recovered_saved.cutpro";
        ASSERT_TRUE(ws2.project()->saveProjectAsPath(toQString(savedProjectFile)));
        EXPECT_FALSE(ws2.project()->isDirty());
        EXPECT_TRUE(std::filesystem::exists(savedProjectFile));
        EXPECT_FALSE(std::filesystem::exists(ws2.project()->autosaveFilePath()));
        EXPECT_FALSE(ws2.project()->hasRecoveryAvailable());

        ws2.shutdown();
    }
}

} // namespace
} // namespace cutpro::app

int main(int argc, char** argv) {
    cutpro::render::ensureRenderShadersRegistered();
    QCoreApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
