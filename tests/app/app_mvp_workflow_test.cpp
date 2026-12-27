#include "app_workspace.h"

#include <cutpro/audio/library/sound_library.h>
#include <cutpro/core/model/stock_catalog.h>
#include <cutpro/core/model/video_template_catalog.h>
#include <cutpro/core/serialization/subtitle_io.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/passes/text_rasterizer.h>
#include <cutpro/render/rhi/rhi_context.h>

#include "../ai/tiny_onnx_builder.h"
#include "../media/synthetic_media_builder.h"

#include <QCoreApplication>
#include <QColor>
#include <QImage>
#include <QUrl>
#include <QGuiApplication>
#include <QQuickAsyncImageProvider>
#include <QQuickImageProvider>
#include <QQuickTextureFactory>
#include <QVariantMap>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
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
    EXPECT_FALSE(std::filesystem::is_empty(appDataDir_ / "waveforms"));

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

TEST_F(AppMvpWorkflowTest, TextStickerInspectorGizmoDragCoalescingAndUndoRedoWorkflow) {
    AppWorkspace workspace(appDataDir_);
    auto* tl = workspace.timeline();
    auto* insp = workspace.inspector();
    auto* proj = workspace.project();

    const int initialTracks = tl->trackModel()->rowCount();

    // 1. Add Bangla + English Title clip -> lands on V2 above primary V1
    ASSERT_TRUE(tl->addTextClip(QString::fromUtf8("স্বাগতম CutPro"), 0.0, 3.0));
    EXPECT_TRUE(insp->isTextClip());
    EXPECT_FALSE(insp->isStickerClip());
    EXPECT_TRUE(insp->isVisualClip());
    EXPECT_EQ(insp->textContent(), QString::fromUtf8("স্বাগতম CutPro"));

    // Modify rich text style & animation via InspectorModel
    insp->setFontSize(82.0);
    insp->setBoxEnabled(true);
    insp->setInAnimationType(6); // PopZoom
    insp->setLoopAnimationType(1); // Pulse
    EXPECT_DOUBLE_EQ(insp->fontSize(), 82.0);
    EXPECT_TRUE(insp->boxEnabled());
    EXPECT_EQ(insp->inAnimationType(), 6);
    EXPECT_EQ(insp->loopAnimationType(), 1);

    // 2. Add overlapping Sticker at [0.0, 3.0) -> V2 is occupied at [0, 3s), so V3 is auto-created!
    ASSERT_TRUE(tl->addStickerClip(QStringLiteral("builtin:pulse_ring"), 0.0, 3.0));
    EXPECT_EQ(tl->trackModel()->rowCount(), initialTracks + 1);
    EXPECT_TRUE(insp->isStickerClip());
    insp->setStickerPlaybackRate(2.0);
    EXPECT_DOUBLE_EQ(insp->stickerPlaybackRate(), 2.0);

    // 3. Interactive Viewport Gizmo hit-testing & drag coalescing
    const QVariantMap g0 = insp->computeViewportGizmo(1000.0, 600.0, 12.0);
    ASSERT_TRUE(g0.value(QStringLiteral("visible")).toBool());

    const double anchorVx = g0.value(QStringLiteral("anchorX")).toDouble();
    const double anchorVy = g0.value(QStringLiteral("anchorY")).toDouble();
    const double rotVx = g0.value(QStringLiteral("rotX")).toDouble();
    const double rotVy = g0.value(QStringLiteral("rotY")).toDouble();
    const double tlVx = g0.value(QStringLiteral("tlX")).toDouble();
    const double tlVy = g0.value(QStringLiteral("tlY")).toDouble();

    EXPECT_EQ(insp->hitTestViewportGizmo(anchorVx, anchorVy, 1000.0, 600.0, 12.0), 1); // Body
    EXPECT_EQ(insp->hitTestViewportGizmo(tlVx, tlVy, 1000.0, 600.0, 12.0), 2);         // TopLeft
    EXPECT_EQ(insp->hitTestViewportGizmo(rotVx, rotVy, 1000.0, 600.0, 12.0), 6);       // Rotate

    // Simulate multi-sample gizmo move gesture -> coalesces into ONE undo step!
    insp->beginGizmoInteraction();
    insp->applyGizmoDragMove(0.0, 0.0, anchorVx, anchorVy, anchorVx + 40.0, anchorVy + 20.0, 1000.0, 600.0, 12.0);
    insp->applyGizmoDragMove(0.0, 0.0, anchorVx, anchorVy, anchorVx + 90.0, anchorVy - 35.0, 1000.0, 600.0, 12.0);
    const double movedX = insp->posX();
    const double movedY = insp->posY();
    EXPECT_GT(movedX, 0.05);
    EXPECT_LT(movedY, -0.03);

    proj->undo(); // Single undo reverts entire multi-sample gizmo move!
    EXPECT_NEAR(insp->posX(), 0.0, 1e-4);
    EXPECT_NEAR(insp->posY(), 0.0, 1e-4);

    proj->redo();
    EXPECT_NEAR(insp->posX(), movedX, 1e-4);
    EXPECT_NEAR(insp->posY(), movedY, 1e-4);

    // Undo sticker speed -> Undo gizmo move? Wait: redo put gizmo move at top; undo gizmo move -> undo sticker speed -> undo addSticker (also removes auto-created V3!)
    proj->undo(); // undo gizmo move
    proj->undo(); // undo sticker speed
    proj->undo(); // undo Add Sticker MacroCommand (clip + V3 overlay track)
    EXPECT_EQ(tl->trackModel()->rowCount(), initialTracks);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, SharpenHslSecondaryAndAutoColorInspectorWorkflow) {
    AppWorkspace workspace(appDataDir_);
    auto* tl = workspace.timeline();
    auto* insp = workspace.inspector();
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();

    EXPECT_FALSE(insp->autoColorAvailable());
    EXPECT_FALSE(insp->applyAutoColor());
    EXPECT_FALSE(insp->setHslRangeValue(0, 0, 0.5));

    // An under-exposed still, a still without any detail, and a normal video
    std::filesystem::create_directories(mediaDir_);
    QImage dark(320, 180, QImage::Format_RGB888);
    for (int y = 0; y < 180; ++y) {
        for (int x = 0; x < 320; ++x) {
            const int v = 4 + x * 80 / 319;
            dark.setPixelColor(x, y, QColor(v, v, v));
        }
    }
    const auto darkPath = mediaDir_ / "dark.png";
    ASSERT_TRUE(dark.save(toQString(darkPath)));
    QImage flat(320, 180, QImage::Format_RGB888);
    flat.fill(QColor(90, 90, 90));
    const auto flatPath = mediaDir_ / "flat.png";
    ASSERT_TRUE(flat.save(toQString(flatPath)));
    const auto videoPath = createSyntheticHdAvFixture("video.mkv", 30);
    bin->importFilePaths({toQString(darkPath), toQString(flatPath), toQString(videoPath)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 3 && !bin->busyImporting(); }));
    const auto addClip = [&](const QString& name, double startSec) {
        for (int row = 0; row < bin->rowCount(); ++row) {
            const QModelIndex idx = bin->index(row, 0);
            if (bin->data(idx, MediaBinModel::NameRole).toString().contains(name)) {
                EXPECT_TRUE(tl->addAssetToTimeline(
                    bin->data(idx, MediaBinModel::AssetIdRole).toString(),
                    QStringLiteral("v1"),
                    startSec));
                return tl->selectedClipId();
            }
        }
        ADD_FAILURE() << "Missing asset " << name.toStdString();
        return QString();
    };
    const QString darkClip = addClip(QStringLiteral("dark"), 0.0);
    const QString flatClip = addClip(QStringLiteral("flat"), 20.0);
    const QString videoClip = addClip(QStringLiteral("video"), 40.0);
    tl->selectClip(darkClip);

    // 1. Sharpen: clamped, one undo step per drag
    insp->beginColorGradeDrag();
    for (const double v : {0.2, 0.5, 7.0}) insp->setCgSharpen(v);
    insp->endColorGradeDrag();
    EXPECT_DOUBLE_EQ(insp->cgSharpen(), 1.0);
    EXPECT_TRUE(insp->hasActiveColorGrade());
    proj->undo();
    EXPECT_DOUBLE_EQ(insp->cgSharpen(), 0.0);

    // 2. HSL Secondary: each range and slider is separate
    insp->beginColorGradeDrag();
    for (const double v : {-0.1, -0.4, -0.6}) EXPECT_TRUE(insp->setHslRangeValue(3, 1, v));
    insp->endColorGradeDrag();
    EXPECT_TRUE(insp->setHslRangeValue(5, 0, 0.5));
    EXPECT_FALSE(insp->setHslRangeValue(8, 0, 0.5));
    EXPECT_FALSE(insp->setHslRangeValue(0, 3, 0.5));
    EXPECT_NEAR(insp->hslRangeState(3).value("saturation").toDouble(), -0.6, 1e-5);
    EXPECT_NEAR(insp->hslRangeState(5).value("hue").toDouble(), 0.5, 1e-5);
    EXPECT_TRUE(insp->hslRangeState(0).value("isDefault").toBool());
    EXPECT_TRUE(insp->resetHslRange(5));
    EXPECT_TRUE(insp->hasHslSecondary());
    proj->undo(); // Range reset
    proj->undo(); // Blue hue
    proj->undo(); // Whole green drag
    EXPECT_FALSE(insp->hasHslSecondary());
    proj->redo();
    EXPECT_NEAR(insp->hslRangeState(3).value("saturation").toDouble(), -0.6, 1e-5);

    // 3. Auto Color brightens the dark still in one undo step and keeps the HSL edit
    insp->setColorGradeEnabled(false);
    ASSERT_TRUE(insp->autoColorAvailable());
    ASSERT_TRUE(insp->applyAutoColor());
    EXPECT_TRUE(insp->autoColorBusy());
    EXPECT_FALSE(insp->applyAutoColor()); // One analysis at a time
    ASSERT_TRUE(pumpUntil([&]() { return !insp->autoColorBusy(); }));
    EXPECT_GT(insp->cgExposure(), 0.8) << insp->autoColorStatus().toStdString();
    EXPECT_TRUE(insp->colorGradeEnabled()); // A bypassed grade would hide the result
    EXPECT_TRUE(insp->hasHslSecondary());
    const double exposure = insp->cgExposure();
    proj->undo();
    EXPECT_DOUBLE_EQ(insp->cgExposure(), 0.0);
    EXPECT_FALSE(insp->colorGradeEnabled());
    proj->redo();
    EXPECT_DOUBLE_EQ(insp->cgExposure(), exposure);

    // A second click measures the source again, so nothing changes
    ASSERT_TRUE(insp->applyAutoColor());
    ASSERT_TRUE(pumpUntil([&]() { return !insp->autoColorBusy(); }));
    EXPECT_DOUBLE_EQ(insp->cgExposure(), exposure);
    EXPECT_TRUE(insp->autoColorStatus().contains("Already balanced"));

    // 4. Flat frames are reported and left ungraded; the message belongs to that clip only
    tl->selectClip(flatClip);
    EXPECT_TRUE(insp->autoColorStatus().isEmpty());
    ASSERT_TRUE(insp->applyAutoColor());
    ASSERT_TRUE(pumpUntil([&]() { return !insp->autoColorBusy(); }));
    EXPECT_FALSE(insp->hasActiveColorGrade());
    EXPECT_TRUE(insp->autoColorStatus().contains("too flat"));

    // 5. Selecting another clip mid-analysis still corrects the clip that was asked for
    tl->selectClip(darkClip);
    ASSERT_TRUE(insp->resetColorGrade());
    ASSERT_TRUE(insp->applyAutoColor());
    tl->selectClip(flatClip);
    ASSERT_TRUE(pumpUntil([&]() { return !insp->autoColorBusy(); }));
    EXPECT_FALSE(insp->hasActiveColorGrade());
    tl->selectClip(darkClip);
    EXPECT_NEAR(insp->cgExposure(), exposure, 1e-6);

    // 6. Video clips are measured too, also with the playhead outside the clip
    tl->selectClip(videoClip);
    ASSERT_TRUE(insp->applyAutoColor());
    ASSERT_TRUE(pumpUntil([&]() { return !insp->autoColorBusy(); }));
    EXPECT_TRUE(insp->hasActiveColorGrade()) << insp->autoColorStatus().toStdString();
    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, TransitionSuiteBrowserInspectorPresetsAndUndo) {
    auto workspacePtr = std::make_unique<AppWorkspace>(appDataDir_);
    AppWorkspace& workspace = *workspacePtr;
    auto* tl = workspace.timeline();
    auto* insp = workspace.inspector();
    auto* proj = workspace.project();
    auto* lib = workspace.transitionPresets();
    const auto idle = [&]() { return !lib->busy(); };
    ASSERT_TRUE(pumpUntil(idle));

    // 1. Category chips and search
    EXPECT_EQ(lib->categories().size(), 14); // All + 13 categories
    EXPECT_EQ(lib->transitions().size(), 33);
    lib->setCategoryFilter(QStringLiteral("3D"));
    EXPECT_EQ(lib->transitions().size(), 2);
    lib->setSearchQuery(QStringLiteral("cube"));
    ASSERT_EQ(lib->transitions().size(), 1);
    EXPECT_EQ(lib->transitions()[0].toMap().value(QStringLiteral("id")).toString(),
              QStringLiteral("cube_rotate_3d"));
    lib->setSearchQuery(QStringLiteral("no such thing"));
    EXPECT_TRUE(lib->transitions().isEmpty());
    lib->setSearchQuery(QString());
    lib->setCategoryFilter(QStringLiteral("All"));

    // Nothing selected: applying or saving does nothing
    EXPECT_FALSE(lib->applyTransition(QStringLiteral("spin_cw")));
    EXPECT_FALSE(lib->saveSelectedAsPreset(QStringLiteral("Nope")));
    EXPECT_TRUE(lib->statusIsError());
    lib->clearStatus();

    // 2. One clip on V1; every new type can be applied and undone
    const auto srcPath = createSyntheticHdAvFixture("suite_src.mkv", 60);
    workspace.mediaBin()->importFilePaths({toQString(srcPath)});
    ASSERT_TRUE(pumpUntil([&]() {
        return workspace.mediaBin()->rowCount() == 1 && !workspace.mediaBin()->busyImporting();
    }));
    const QString assetId = workspace.mediaBin()
                                ->data(workspace.mediaBin()->index(0, 0), MediaBinModel::AssetIdRole)
                                .toString();
    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QStringLiteral("v1"), 0.0));
    const QString firstClipId = tl->selectedClipId();
    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QStringLiteral("v1"), 2.0));
    tl->selectClip(firstClipId);
    ASSERT_TRUE(lib->applyTransition(QStringLiteral("cross_dissolve")));
    for (const QVariant& card : lib->transitions()) {
        const QString id = card.toMap().value(QStringLiteral("id")).toString();
        if (id == QStringLiteral("cross_dissolve")) continue;
        ASSERT_TRUE(lib->applyTransition(id)) << id.toStdString();
        EXPECT_EQ(insp->transitionTypeId(), id);
        proj->undo();
        EXPECT_EQ(insp->transitionTypeId(), QStringLiteral("cross_dissolve"));
    }

    // 3. Inspector edits: each drag is one undo step
    ASSERT_TRUE(lib->applyTransition(QStringLiteral("motion_push_blur")));
    EXPECT_TRUE(insp->transitionControls().value(QStringLiteral("direction")).toBool());
    EXPECT_FALSE(insp->transitionControls().value(QStringLiteral("lumaMatte")).toBool());
    const double blur0 = insp->transitionBlurRadius();
    insp->beginTransitionDrag();
    for (int i = 1; i <= 5; ++i) insp->setTransitionBlurRadius(0.03 * i);
    insp->endTransitionDrag();
    insp->beginTransitionDrag();
    for (int i = 1; i <= 5; ++i) insp->setTransitionBlurRadius(0.15 + 0.01 * i);
    insp->endTransitionDrag();
    EXPECT_NEAR(insp->transitionBlurRadius(), 0.20, 1e-4);
    proj->undo();
    EXPECT_NEAR(insp->transitionBlurRadius(), 0.15, 1e-4);
    proj->undo();
    EXPECT_NEAR(insp->transitionBlurRadius(), blur0, 1e-4);
    proj->redo();
    EXPECT_NEAR(insp->transitionBlurRadius(), 0.15, 1e-4);

    insp->setTransitionEasing(QStringLiteral("Bounce"));
    insp->setTransitionEasing(QStringLiteral("not an easing"));
    EXPECT_EQ(insp->transitionEasing(), QStringLiteral("Bounce"));
    insp->setTransitionDirectionAngle(90.0);
    insp->setTransitionTintColor(QStringLiteral("#ff8000")); // Colour first, strength second
    EXPECT_EQ(insp->transitionTintColor(), QStringLiteral("#FF8000"));
    insp->setTransitionTintStrength(0.4);
    EXPECT_EQ(insp->transitionTintColor(), QStringLiteral("#FF8000"));
    EXPECT_NEAR(insp->transitionTintStrength(), 0.4, 1e-3);

    // 4. Save as preset -> Custom category -> apply elsewhere -> single undo
    ASSERT_TRUE(lib->saveSelectedAsPreset(QStringLiteral("  Amber Shove ")));
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_FALSE(lib->statusIsError()) << lib->statusText().toStdString();
    EXPECT_EQ(lib->presetCount(), 1);
    lib->setCategoryFilter(QStringLiteral("Custom"));
    ASSERT_EQ(lib->transitions().size(), 2); // Luma Matte Wipe + the preset
    const QVariantMap card = lib->transitions()[1].toMap();
    EXPECT_EQ(card.value(QStringLiteral("name")).toString(), QStringLiteral("Amber Shove"));
    EXPECT_TRUE(card.value(QStringLiteral("isPreset")).toBool());
    const QString presetId = card.value(QStringLiteral("id")).toString();

    ASSERT_TRUE(lib->applyTransition(QStringLiteral("iris_circle")));
    ASSERT_TRUE(lib->applyTransition(presetId));
    EXPECT_EQ(insp->transitionTypeId(), QStringLiteral("motion_push_blur"));
    EXPECT_EQ(insp->transitionName(), QStringLiteral("Amber Shove"));
    EXPECT_EQ(insp->transitionEasing(), QStringLiteral("Bounce"));
    EXPECT_NEAR(insp->transitionDirectionAngle(), 90.0, 1e-3);
    proj->undo();
    EXPECT_EQ(insp->transitionTypeId(), QStringLiteral("iris_circle"));
    EXPECT_EQ(insp->transitionEasing(), QStringLiteral("Linear"));
    proj->redo();
    EXPECT_EQ(insp->transitionName(), QStringLiteral("Amber Shove"));

    // Same name again gets its own file
    ASSERT_TRUE(lib->saveSelectedAsPreset(QStringLiteral("Amber Shove")));
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_EQ(lib->presetCount(), 2);

    // 5. Luma matte picker: background decode, bad file reported, good file undoable
    ASSERT_TRUE(lib->applyTransition(QStringLiteral("custom_luma_wipe")));
    const auto badMatte = mediaDir_ / "bad.png";
    std::ofstream(badMatte, std::ios::binary) << "nope";
    ASSERT_TRUE(insp->loadTransitionMatteUrl(QUrl::fromLocalFile(toQString(badMatte))));
    ASSERT_TRUE(pumpUntil([&]() { return !insp->transitionMatteError().isEmpty(); }));
    EXPECT_TRUE(insp->transitionMatteName().isEmpty());

    QImage ramp(64, 8, QImage::Format_Grayscale8);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 64; ++x) ramp.scanLine(y)[x] = static_cast<uchar>(x * 4);
    }
    const auto matte = mediaDir_ / "ramp.png";
    ASSERT_TRUE(ramp.save(toQString(matte)));
    ASSERT_TRUE(insp->loadTransitionMatteUrl(QUrl::fromLocalFile(toQString(matte))));
    ASSERT_TRUE(pumpUntil([&]() { return !insp->transitionMatteName().isEmpty(); }));
    EXPECT_EQ(insp->transitionMatteName(), QStringLiteral("ramp.png"));
    EXPECT_TRUE(insp->transitionMatteError().isEmpty());
    proj->undo();
    EXPECT_TRUE(insp->transitionMatteName().isEmpty());
    proj->redo();
    EXPECT_EQ(insp->transitionMatteName(), QStringLiteral("ramp.png"));

    // 6. Export the luma look, then import it as another user would (original image gone)
    const auto shared = tempRoot_ / "shared" / "Ramp Wipe.cptran";
    ASSERT_TRUE(lib->exportSelectedToUrl(QStringLiteral("Ramp Wipe"),
                                         QUrl::fromLocalFile(toQString(shared))));
    ASSERT_TRUE(pumpUntil(idle));
    ASSERT_FALSE(lib->statusIsError()) << lib->statusText().toStdString();
    EXPECT_TRUE(std::filesystem::exists(shared));
    std::filesystem::remove(matte);

    const QString lumaTrId = tl->selectedTransitionId();
    ASSERT_TRUE(lib->applyTransition(QStringLiteral("glitch_rgb")));
    ASSERT_TRUE(lib->importPresetUrl(QUrl::fromLocalFile(toQString(shared)), true));
    ASSERT_TRUE(pumpUntil(idle));
    ASSERT_FALSE(lib->statusIsError()) << lib->statusText().toStdString();
    EXPECT_EQ(lib->presetCount(), 3);
    EXPECT_EQ(tl->selectedTransitionId(), lumaTrId);
    EXPECT_EQ(insp->transitionName(), QStringLiteral("Ramp Wipe"));
    const auto importedMatte =
        std::filesystem::path(insp->transitionMatteUrl().toLocalFile().toStdU16String());
    EXPECT_EQ(importedMatte.parent_path().filename(), "transitions");
    EXPECT_TRUE(std::filesystem::exists(importedMatte));
    proj->undo();
    EXPECT_EQ(insp->transitionTypeId(), QStringLiteral("glitch_rgb"));
    proj->redo();

    // Media Bin import only fills the library; broken files report an error and change nothing
    ASSERT_TRUE(lib->applyTransition(QStringLiteral("spin_cw")));
    ASSERT_TRUE(lib->importPresetUrl(QUrl::fromLocalFile(toQString(badMatte)), true));
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_TRUE(lib->statusIsError());
    EXPECT_EQ(lib->presetCount(), 3);
    EXPECT_EQ(insp->transitionTypeId(), QStringLiteral("spin_cw"));

    // 7. Deleting a preset keeps the matte that timelines may still use, and never reuses its name
    QString rampId;
    for (const QVariant& c : lib->transitions()) {
        if (c.toMap().value(QStringLiteral("name")).toString() == QStringLiteral("Ramp Wipe")) {
            rampId = c.toMap().value(QStringLiteral("id")).toString();
        }
    }
    ASSERT_TRUE(lib->deletePreset(rampId));
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_EQ(lib->presetCount(), 2);
    EXPECT_TRUE(std::filesystem::exists(importedMatte));
    ASSERT_TRUE(lib->importPresetUrl(QUrl::fromLocalFile(toQString(shared))));
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_EQ(lib->presetCount(), 3);
    EXPECT_TRUE(std::filesystem::exists(lib->userPresetsDirectory() / "ramp_wipe_2.cptran"));

    // 8. The library is still there after a restart
    workspacePtr.reset();
    AppWorkspace second(appDataDir_);
    ASSERT_TRUE(pumpUntil([&]() { return !second.transitionPresets()->busy(); }));
    EXPECT_EQ(second.transitionPresets()->presetCount(), 3);
}

TEST_F(AppMvpWorkflowTest, TextPresetLibraryInsertsAppliesSavesAndSharesPresets) {
    auto workspacePtr = std::make_unique<AppWorkspace>(appDataDir_);
    AppWorkspace& workspace = *workspacePtr;
    auto* lib = workspace.textPresets();
    auto* insp = workspace.inspector();
    auto* proj = workspace.project();
    auto* tl = workspace.timeline();
    const auto idle = [lib]() { return !lib->busy(); };
    ASSERT_TRUE(pumpUntil(idle));

    // 1. Categories, search and preview cards
    EXPECT_EQ(lib->categories().size(), 10); // All + 9
    EXPECT_EQ(lib->presets().size(), 55);
    EXPECT_EQ(lib->captionPresets().size(), 8);
    lib->setCategoryFilter(QStringLiteral("Lower Thirds"));
    EXPECT_EQ(lib->presets().size(), 6);
    lib->setSearchQuery(QStringLiteral("news"));
    ASSERT_EQ(lib->presets().size(), 1);
    const QString newsId = lib->presets()[0].toMap().value(QStringLiteral("id")).toString();
    lib->setSearchQuery(QString());
    lib->setCategoryFilter(QStringLiteral("All"));

    const std::unique_ptr<QQuickImageProvider> images(lib->createImageProvider());
    const auto isBlank = [&images](const QString& id) {
        QSize size;
        const QImage img = images->requestImage(id, &size, QSize(120, 50));
        EXPECT_EQ(img.size(), QSize(120, 50));
        QImage empty(img.size(), img.format());
        empty.fill(Qt::transparent);
        return img == empty;
    };
    for (const QVariant& card : lib->presets()) {
        const QString id = card.toMap().value(QStringLiteral("id")).toString();
        EXPECT_FALSE(isBlank(id)) << id.toStdString();
    }
    EXPECT_TRUE(isBlank(QStringLiteral("no_such_preset")));

    // 2. Nothing selected: applying and saving explain themselves
    EXPECT_FALSE(lib->applyPresetToSelection(newsId));
    EXPECT_TRUE(lib->statusIsError());
    EXPECT_FALSE(lib->saveSelectedAsPreset(QStringLiteral("Nope")));
    lib->clearStatus();

    // 3. Insert, and left edge stays while the wording changes
    ASSERT_TRUE(lib->insertPreset(newsId, 1.0));
    const QString clipId = tl->selectedClipId();
    ASSERT_FALSE(clipId.isEmpty());
    ASSERT_TRUE(insp->isTextClip());
    EXPECT_EQ(insp->textAlignment(), 0);
    EXPECT_TRUE(insp->textDesign().value(QStringLiteral("secondOn")).toBool());
    EXPECT_EQ(insp->textDesign().value(QStringLiteral("accentType")).toInt(), 1);
    const auto leftEdge = [&]() {
        for (const core::Track& t : proj->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) {
                if (c.id == core::ClipId{clipId.toStdString()}) {
                    const auto size = render::sharedTextRasterizer().measureNormalizedSize(
                        std::get<core::TextClipSource>(c.source), 1920, 1080);
                    return c.transform.position.staticValue().x - 0.5f * size.x;
                }
            }
        }
        return 99.0f;
    };
    const float edge = leftEdge();
    insp->setTextContent(QStringLiteral("A much longer headline than before\nLive"));
    EXPECT_NEAR(leftEdge(), edge, 2e-3f);
    insp->setFontSize(90.0);
    EXPECT_NEAR(leftEdge(), edge, 2e-3f);
    proj->undo();
    proj->undo();
    EXPECT_NEAR(leftEdge(), edge, 1e-6f);

    // 4. Design fields: a slider drag is one undo step, bad input changes nothing
    const QVariantMap before = insp->textDesign();
    EXPECT_TRUE(insp->setTextDesign(QStringLiteral("extrudeOn"), true));
    for (int i = 1; i <= 5; ++i) {
        EXPECT_TRUE(insp->setTextDesign(QStringLiteral("extrudeDepth"), 20.0 + i));
    }
    EXPECT_NEAR(insp->textDesign().value(QStringLiteral("extrudeDepth")).toDouble(), 25.0, 1e-4);
    proj->undo();
    EXPECT_TRUE(insp->textDesign().value(QStringLiteral("extrudeOn")).toBool());
    proj->undo();
    EXPECT_EQ(insp->textDesign(), before);
    EXPECT_FALSE(insp->setTextDesign(QStringLiteral("nope"), 1));
    EXPECT_FALSE(insp->setTextDesign(QStringLiteral("extrudeDepth"), QStringLiteral("deep")));
    EXPECT_FALSE(insp->setTextDesign(QStringLiteral("unitType"), 99));
    EXPECT_FALSE(insp->setTextDesign(QStringLiteral("outlineColor"), QStringLiteral("not a color")));
    EXPECT_EQ(insp->textDesign(), before);
    EXPECT_TRUE(insp->setTextDesign(QStringLiteral("unitType"), 6));
    EXPECT_TRUE(insp->setTextDesign(QStringLiteral("unitSeconds"), 2.0));
    EXPECT_NEAR(insp->textDesign().value(QStringLiteral("unitSeconds")).toDouble(), 2.0, 1e-6);

    // 5. Save -> shows up under My Presets -> apply elsewhere keeps the wording
    ASSERT_TRUE(lib->saveSelectedAsPreset(QStringLiteral(" House Style ")));
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_FALSE(lib->statusIsError()) << lib->statusText().toStdString();
    lib->setCategoryFilter(QStringLiteral("My Presets"));
    ASSERT_EQ(lib->presets().size(), 1);
    const QVariantMap card = lib->presets()[0].toMap();
    EXPECT_EQ(card.value(QStringLiteral("name")).toString(), QStringLiteral("House Style"));
    const QString houseId = card.value(QStringLiteral("id")).toString();
    EXPECT_FALSE(isBlank(houseId));
    const QVariantMap house = insp->textDesign();

    ASSERT_TRUE(tl->addTextClip(QStringLiteral("Other words"), 6.0, 2.0));
    const QVariantMap plain = insp->textDesign();
    ASSERT_TRUE(lib->applyPresetToSelection(houseId));
    EXPECT_EQ(insp->textDesign(), house);
    EXPECT_EQ(insp->textContent(), QStringLiteral("Other words"));
    proj->undo();
    EXPECT_EQ(insp->textDesign(), plain);

    // 6. Export, delete, import; a broken file changes nothing
    const auto shared = tempRoot_ / "shared" / "house.cptext";
    ASSERT_TRUE(lib->exportPresetToUrl(houseId, QUrl::fromLocalFile(toQString(shared))));
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_TRUE(std::filesystem::exists(shared));
    EXPECT_FALSE(lib->deletePreset(newsId)); // Built-in
    ASSERT_TRUE(lib->deletePreset(houseId));
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_EQ(lib->customCount(), 0);
    ASSERT_TRUE(lib->importPresetUrl(QUrl::fromLocalFile(toQString(shared))));
    ASSERT_TRUE(lib->importPresetUrl(QUrl::fromLocalFile(toQString(shared))));
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_EQ(lib->customCount(), 2); // Each import gets its own file
    const auto broken = tempRoot_ / "shared" / "broken.cptext";
    std::ofstream(broken, std::ios::binary) << "nope";
    ASSERT_TRUE(lib->importPresetUrl(QUrl::fromLocalFile(toQString(broken))));
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_TRUE(lib->statusIsError());
    EXPECT_EQ(lib->customCount(), 2);

    // 7. The library is still there after a restart
    workspacePtr.reset();
    AppWorkspace second(appDataDir_);
    ASSERT_TRUE(pumpUntil([&]() { return !second.textPresets()->busy(); }));
    EXPECT_EQ(second.textPresets()->customCount(), 2);
}

TEST_F(AppMvpWorkflowTest, CaptionTemplatesRestyleTheWholeTrackAndFollowUndo) {
    AppWorkspace workspace(appDataDir_);
    auto* caps = workspace.captions();
    auto* insp = workspace.inspector();
    auto* proj = workspace.project();

    // Chosen before there are captions: used for the import
    ASSERT_TRUE(caps->applyTemplate(QStringLiteral("caption_boxed")));
    EXPECT_FALSE(caps->applyTemplate(QStringLiteral("title_main"))); // Not a caption look
    caps->setCaptionPlacement(0);
    const auto srt = tempRoot_ / "in.srt";
    std::ofstream(srt, std::ios::binary) << "1\n00:00:00,000 --> 00:00:01,000\nFirst cue\n\n"
                                            "2\n00:00:02,000 --> 00:00:03,000\nSecond cue\n";
    ASSERT_TRUE(caps->importSubtitlesPath(toQString(srt)));
    ASSERT_TRUE(pumpUntil([&]() { return !caps->busy(); }));
    ASSERT_EQ(caps->cueCount(), 2);
    EXPECT_EQ(caps->activeTemplateId(), QStringLiteral("caption_boxed"));
    EXPECT_EQ(caps->captionPlacement(), 0);
    const QString firstId = caps->captionCues()[0].toMap().value(QStringLiteral("clipId")).toString();
    const QString secondId = caps->captionCues()[1].toMap().value(QStringLiteral("clipId")).toString();

    ASSERT_TRUE(caps->applyTemplate(QStringLiteral("caption_word_pop")));
    EXPECT_EQ(caps->activeTemplateId(), QStringLiteral("caption_word_pop"));
    EXPECT_EQ(caps->captionPlacement(), 0); // A look does not move the captions
    workspace.timeline()->selectClip(secondId);
    EXPECT_TRUE(insp->isCaptionCue());
    EXPECT_EQ(insp->textDesign().value(QStringLiteral("unitType")).toInt(), 6);

    // Highlight, size and position keep the rest of the look
    caps->setWordHighlightEnabled(!caps->wordHighlightEnabled());
    caps->setCaptionFontSize(80.0);
    caps->setCaptionPlacement(2);
    EXPECT_EQ(insp->textDesign().value(QStringLiteral("unitType")).toInt(), 6);
    EXPECT_NEAR(insp->fontSize(), 80.0, 1e-4);
    EXPECT_TRUE(caps->activeTemplateId().isEmpty()); // Customized
    for (int i = 0; i < 3; ++i) proj->undo();
    EXPECT_EQ(caps->activeTemplateId(), QStringLiteral("caption_word_pop"));
    EXPECT_EQ(caps->captionPlacement(), 0);
    proj->undo();
    EXPECT_EQ(caps->activeTemplateId(), QStringLiteral("caption_boxed"));

    // Restyle one cue, then copy it to all; rewording a cue in the Inspector updates the cue list
    workspace.timeline()->selectClip(secondId);
    insp->setTextFillColor(QStringLiteral("#00FF00"));
    insp->setTextContent(QStringLiteral("Second cue has more words"));
    const QVariantMap second = caps->captionCues()[1].toMap();
    EXPECT_EQ(second.value(QStringLiteral("text")).toString(), QStringLiteral("Second cue has more words"));
    EXPECT_EQ(second.value(QStringLiteral("wordCount")).toInt(), 5);
    ASSERT_TRUE(caps->applySelectedCueStyleToAll());
    workspace.timeline()->selectClip(firstId);
    EXPECT_EQ(insp->textFillColor(), QStringLiteral("#00FF00"));
    EXPECT_EQ(insp->textContent(), QStringLiteral("First cue"));
    proj->undo();
    EXPECT_NE(insp->textFillColor(), QStringLiteral("#00FF00"));
}

TEST_F(AppMvpWorkflowTest, ImportedFontsAreUsableAndReloadedAtTheNextStart) {
    // A system font renamed in memory, so the family is certain not to be installed
    std::ifstream in(std::filesystem::path("C:/Windows/Fonts/impact.ttf"), std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (bytes.size() < 1000) {
        GTEST_SKIP() << "Impact is not installed";
    }
    const auto rename = [&bytes](const std::string& from, const std::string& to) {
        for (auto at = bytes.find(from); at != std::string::npos; at = bytes.find(from, at + 1)) {
            bytes.replace(at, from.size(), to);
        }
    };
    const auto wide = [](const std::string& s) {
        std::string out;
        for (const char c : s) {
            out.push_back('\0');
            out.push_back(c);
        }
        return out;
    };
    rename(wide("Impact"), wide("Cutapp"));
    rename("Impact", "Cutapp");
    const auto source = tempRoot_ / "My Font.TTF";
    std::ofstream(source, std::ios::binary) << bytes;
    const auto notAFont = tempRoot_ / "fake.ttf";
    std::ofstream(notAFont, std::ios::binary) << "this is not a font";
    const QString family = QStringLiteral("Cutapp");

    const auto storedFonts = [this]() {
        int n = 0;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(appDataDir_ / "fonts", ec)) {
            n += e.is_regular_file() ? 1 : 0;
        }
        return n;
    };
    {
        AppWorkspace workspace(appDataDir_);
        auto* fonts = workspace.fonts();
        const auto idle = [fonts]() { return !fonts->busy(); };
        ASSERT_TRUE(pumpUntil(idle));
        EXPECT_TRUE(fonts->families().contains(QStringLiteral("Segoe UI")));

        ASSERT_TRUE(workspace.timeline()->addTextClip(QStringLiteral("Custom"), 0.0, 2.0));
        workspace.inspector()->setFontFamily(family);
        EXPECT_TRUE(workspace.inspector()->textFontMissing());

        ASSERT_TRUE(fonts->importFontUrls({QUrl::fromLocalFile(toQString(notAFont))}));
        ASSERT_TRUE(pumpUntil(idle));
        EXPECT_TRUE(fonts->statusIsError());
        EXPECT_EQ(storedFonts(), 0);

        ASSERT_TRUE(fonts->importFontUrls({QUrl::fromLocalFile(toQString(source))}));
        ASSERT_TRUE(pumpUntil(idle));
        EXPECT_FALSE(fonts->statusIsError()) << fonts->statusText().toStdString();
        EXPECT_EQ(fonts->families().value(0), family); // Imported fonts come first
        EXPECT_FALSE(workspace.inspector()->textFontMissing());
        ASSERT_TRUE(fonts->importFontUrls({QUrl::fromLocalFile(toQString(source))}));
        ASSERT_TRUE(pumpUntil(idle));
        EXPECT_EQ(storedFonts(), 1); // Same file, stored once
    }
    std::filesystem::remove(source);
    AppWorkspace second(appDataDir_);
    auto* fonts = second.fonts();
    ASSERT_TRUE(pumpUntil([&]() { return !fonts->busy(); }));
    EXPECT_EQ(fonts->customFamilies(), QStringList{family});
    ASSERT_TRUE(fonts->removeFont(family));
    EXPECT_FALSE(fonts->removeFont(QStringLiteral("Segoe UI"))); // Not ours to remove
    ASSERT_TRUE(pumpUntil([&]() { return !fonts->busy(); }));
    EXPECT_TRUE(fonts->customFamilies().isEmpty());
    EXPECT_EQ(storedFonts(), 0);
}

TEST_F(AppMvpWorkflowTest, TransitionsAndOneClickFiltersControllerInspectorAndUndoRedoWorkflow) {
    AppWorkspace workspace(appDataDir_);
    auto* tl = workspace.timeline();
    auto* insp = workspace.inspector();
    auto* proj = workspace.project();

    // Verify catalogs exposed to QML
    EXPECT_EQ(tl->builtInTransitions().size(), 33);
    EXPECT_EQ(tl->builtInFilterPresets().size(), 33);

    // Import a 2.0s (60-frame) synthetic clip and add two instances to V1
    const auto srcPath = createSyntheticHdAvFixture("trans_filter_src.mkv", 60);
    workspace.mediaBin()->importFilePaths({toQString(srcPath)});
    ASSERT_TRUE(pumpUntil([&]() {
        return workspace.mediaBin()->rowCount() == 1 && !workspace.mediaBin()->busyImporting();
    }));

    const QString assetId = workspace.mediaBin()
                                ->data(workspace.mediaBin()->index(0, 0), MediaBinModel::AssetIdRole)
                                .toString();
    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QStringLiteral("v1"), 0.0));
    const QString firstClipId = tl->selectedClipId();
    ASSERT_FALSE(firstClipId.isEmpty());

    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QStringLiteral("v1"), 2.0));
    const QString secondClipId = tl->selectedClipId();
    ASSERT_FALSE(secondClipId.isEmpty());
    ASSERT_NE(firstClipId, secondClipId);

    // 1. Apply cross-clip transition on untrimmed adjacent clips -> succeeds with handle warning!
    tl->selectClip(firstClipId);
    ASSERT_TRUE(tl->applyTransitionToSelection(QStringLiteral("wipe_left"), 0.5));
    EXPECT_FALSE(tl->selectedTransitionId().isEmpty());
    EXPECT_TRUE(insp->hasTransitionSelection());
    EXPECT_TRUE(insp->transitionIsCrossClip());
    EXPECT_EQ(insp->transitionTypeId(), QStringLiteral("wipe_left"));
    EXPECT_NEAR(insp->transitionDurationSeconds(), 0.5, 0.04);
    EXPECT_TRUE(insp->transitionHasHandleWarning());

    // Verify `TimelineTrackModel::VisibleTransitionsRole` exposes the transition pill to QML
    int v1Row = -1;
    for (int r = 0; r < tl->trackModel()->rowCount(); ++r) {
        if (tl->trackModel()->trackIdAtRow(r) == QStringLiteral("v1")) {
            v1Row = r;
            break;
        }
    }
    ASSERT_GE(v1Row, 0);
    const QVariantList visTransitions =
        tl->trackModel()
            ->data(tl->trackModel()->index(v1Row, 0), TimelineTrackModel::VisibleTransitionsRole)
            .toList();
    ASSERT_EQ(visTransitions.size(), 1);
    EXPECT_EQ(visTransitions[0].toMap().value(QStringLiteral("typeId")).toString(),
              QStringLiteral("wipe_left"));

    // 2. Edit transition via InspectorModel (type, coalesced duration slider, alignment, softness)
    insp->setTransitionTypeId(QStringLiteral("cross_dissolve"));
    EXPECT_EQ(insp->transitionTypeId(), QStringLiteral("cross_dissolve"));

    insp->setTransitionDurationSeconds(0.6);
    insp->setTransitionDurationSeconds(0.8); // coalesces with previous duration edit!
    EXPECT_NEAR(insp->transitionDurationSeconds(), 0.8, 0.04);

    insp->setTransitionSoftness(0.18);
    EXPECT_NEAR(insp->transitionSoftness(), 0.18, 1e-3);

    proj->undo(); // undo softness -> restores cross_dissolve default softness (0.0)
    EXPECT_NEAR(insp->transitionSoftness(), 0.0, 1e-3);
    proj->undo(); // single undo reverts coalesced 0.5 -> 0.6 -> 0.8 duration drag!
    EXPECT_NEAR(insp->transitionDurationSeconds(), 0.5, 0.04);
    proj->redo();
    EXPECT_NEAR(insp->transitionDurationSeconds(), 0.8, 0.04);

    // 3. Select first clip and apply / adjust / clear 1-Click Filter
    tl->selectClip(firstClipId);
    EXPECT_FALSE(insp->hasTransitionSelection());
    EXPECT_FALSE(insp->hasActiveFilter());

    ASSERT_TRUE(insp->applyFilterPreset(QStringLiteral("teal_orange"), 0.85));
    EXPECT_TRUE(insp->hasActiveFilter());
    EXPECT_EQ(insp->activeFilterId(), QStringLiteral("teal_orange"));
    EXPECT_TRUE(insp->filterEnabled());
    EXPECT_NEAR(insp->filterIntensity(), 0.85, 1e-3);

    // Verify `VisibleClipsRole` reports `hasFilter == true` for timeline clip badge
    const QVariantList visClips =
        tl->trackModel()
            ->data(tl->trackModel()->index(v1Row, 0), TimelineTrackModel::VisibleClipsRole)
            .toList();
    ASSERT_GE(visClips.size(), 2);
    EXPECT_TRUE(visClips[0].toMap().value(QStringLiteral("hasFilter")).toBool());

    // Coalesced intensity slider drag -> single undo step
    insp->setFilterIntensity(0.55);
    insp->setFilterIntensity(0.35);
    EXPECT_NEAR(insp->filterIntensity(), 0.35, 1e-3);

    proj->undo(); // single undo restores 0.85!
    EXPECT_NEAR(insp->filterIntensity(), 0.85, 1e-3);

    ASSERT_TRUE(insp->clearFilter());
    EXPECT_FALSE(insp->hasActiveFilter());
    proj->undo(); // undo clearFilter -> filter is back!
    EXPECT_TRUE(insp->hasActiveFilter());
    EXPECT_EQ(insp->activeFilterId(), QStringLiteral("teal_orange"));

    // 4. Select transition and remove it -> Undo restores it!
    const QString trId = visTransitions[0].toMap().value(QStringLiteral("transitionId")).toString();
    tl->selectTransition(trId);
    ASSERT_TRUE(insp->hasTransitionSelection());
    ASSERT_TRUE(insp->removeTransition());
    EXPECT_FALSE(insp->hasTransitionSelection());

    proj->undo(); // undo removeTransition
    tl->selectTransition(trId);
    EXPECT_TRUE(insp->hasTransitionSelection());

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, SpeedControlReverseAndOneClickFreezeFrameWorkflowAndUndoRedo) {
    AppWorkspace workspace(appDataDir_);
    auto* tl = workspace.timeline();
    auto* insp = workspace.inspector();
    auto* pb = workspace.playback();
    auto* proj = workspace.project();

    // Empty timeline -> cannot freeze
    EXPECT_FALSE(tl->canFreezeAtPlayhead());

    // Import 2.0s (60-frame) HD A/V fixture and place linked clip onto V1 + A1
    const auto srcPath = createSyntheticHdAvFixture("speed_freeze_app.mkv", 60);
    workspace.mediaBin()->importFilePaths({toQString(srcPath)});
    ASSERT_TRUE(pumpUntil([&]() {
        return workspace.mediaBin()->rowCount() == 1 && !workspace.mediaBin()->busyImporting();
    }));

    const QString assetId = workspace.mediaBin()
                                ->data(workspace.mediaBin()->index(0, 0), MediaBinModel::AssetIdRole)
                                .toString();
    ASSERT_TRUE(tl->addAssetToTimeline(assetId));
    const QString clipId = tl->selectedClipId();
    ASSERT_FALSE(clipId.isEmpty());

    int v1Row = -1;
    int a1Row = -1;
    for (int r = 0; r < tl->trackModel()->rowCount(); ++r) {
        const QString tid = tl->trackModel()->trackIdAtRow(r);
        if (tid == QStringLiteral("v1")) v1Row = r;
        if (tid == QStringLiteral("a1")) a1Row = r;
    }
    ASSERT_GE(v1Row, 0);
    ASSERT_GE(a1Row, 0);

    EXPECT_TRUE(insp->hasSpeedControls());
    EXPECT_FALSE(insp->isFreezeClip());
    EXPECT_DOUBLE_EQ(insp->clipSpeed(), 1.0);
    EXPECT_TRUE(insp->preservePitch());
    EXPECT_FALSE(insp->clipReversed());

    // 1. Apply 2.0x speed preset -> timeline duration halves (2.0s -> 1.0s) & badge shows "2x"
    ASSERT_TRUE(insp->applySpeedPreset(2.0));
    EXPECT_DOUBLE_EQ(insp->clipSpeed(), 2.0);
    EXPECT_NEAR(insp->clipDurationSeconds(), 1.0, 0.04);
    EXPECT_NEAR(insp->sourceSpanSeconds(), 2.0, 0.04);

    {
        const QVariantList visV1 =
            tl->trackModel()
                ->data(tl->trackModel()->index(v1Row, 0), TimelineTrackModel::VisibleClipsRole)
                .toList();
        ASSERT_EQ(visV1.size(), 1);
        EXPECT_TRUE(visV1[0].toMap().value(QStringLiteral("hasCustomSpeed")).toBool());
        EXPECT_EQ(visV1[0].toMap().value(QStringLiteral("speedLabel")).toString(),
                  QStringLiteral("2x"));
    }

    // Coalesced slider drag (`0.5x` -> `0.25x`) coalesces into 1 undo step!
    insp->setClipSpeed(0.5);
    insp->setClipSpeed(0.25);
    EXPECT_DOUBLE_EQ(insp->clipSpeed(), 0.25);
    EXPECT_NEAR(insp->clipDurationSeconds(), 8.0, 0.08);
    proj->undo(); // single undo reverts coalesced 0.5 -> 0.25 drag back to 2.0x!
    EXPECT_DOUBLE_EQ(insp->clipSpeed(), 2.0);
    proj->undo(); // undo 2.0x preset -> back to 1.0x (2.0s)
    EXPECT_DOUBLE_EQ(insp->clipSpeed(), 1.0);
    EXPECT_NEAR(insp->clipDurationSeconds(), 2.0, 0.04);

    // 2. Toggle Preserve Pitch & Reverse -> verify `isReversed` badge and Undo
    insp->setPreservePitch(false);
    EXPECT_FALSE(insp->preservePitch());
    insp->setClipReversed(true);
    EXPECT_TRUE(insp->clipReversed());
    {
        const QVariantList visV1 =
            tl->trackModel()
                ->data(tl->trackModel()->index(v1Row, 0), TimelineTrackModel::VisibleClipsRole)
                .toList();
        ASSERT_EQ(visV1.size(), 1);
        EXPECT_TRUE(visV1[0].toMap().value(QStringLiteral("isReversed")).toBool());
    }
    proj->undo(); // undo reverse
    proj->undo(); // undo preservePitch
    EXPECT_FALSE(insp->clipReversed());
    EXPECT_TRUE(insp->preservePitch());

    // 3. Seek playhead to 1.0s (interior of 2.0s clip) & click 1-Click Freeze Frame (`3.0s` hold)!
    pb->seekSeconds(1.0);
    EXPECT_TRUE(tl->canFreezeAtPlayhead());
    ASSERT_TRUE(tl->insertFreezeFrameAtPlayhead(3.0));

    // Newly created Freeze Frame clip is automatically selected!
    EXPECT_TRUE(insp->isFreezeClip());
    EXPECT_FALSE(insp->hasSpeedControls());
    EXPECT_NEAR(insp->clipDurationSeconds(), 3.0, 0.04);

    // V1 has 3 clips (`[0..1s)`, freeze `[1..4s)`, `[4..5s)`); A1 has 2 clips with `[1..4s)` silent gap!
    {
        const QVariantList visV1 =
            tl->trackModel()
                ->data(tl->trackModel()->index(v1Row, 0), TimelineTrackModel::VisibleClipsRole)
                .toList();
        const QVariantList visA1 =
            tl->trackModel()
                ->data(tl->trackModel()->index(a1Row, 0), TimelineTrackModel::VisibleClipsRole)
                .toList();
        ASSERT_EQ(visV1.size(), 3);
        EXPECT_TRUE(visV1[1].toMap().value(QStringLiteral("isFreezeFrame")).toBool());
        ASSERT_EQ(visA1.size(), 2);
        EXPECT_NEAR(visA1[0].toMap().value(QStringLiteral("durationSec")).toDouble(), 1.0, 0.05);
        EXPECT_NEAR(visA1[1].toMap().value(QStringLiteral("startSec")).toDouble(), 4.0, 0.05);
    }

    // Playhead outside all clips (e.g. seek to 5.0s end) -> `canFreezeAtPlayhead` is false!
    pb->seekSeconds(5.0);
    EXPECT_FALSE(tl->canFreezeAtPlayhead());

    // Single Undo (`Ctrl+Z`) restores the original 1-clip 2.0s linked A/V timeline!
    proj->undo();
    EXPECT_EQ(tl->trackModel()
                  ->data(tl->trackModel()->index(v1Row, 0), TimelineTrackModel::ClipCountRole)
                  .toInt(),
              1);
    EXPECT_EQ(tl->trackModel()
                  ->data(tl->trackModel()->index(a1Row, 0), TimelineTrackModel::ClipCountRole)
                  .toInt(),
              1);
    EXPECT_NEAR(tl->totalDurationSeconds(), 2.0, 0.05);

    // Redo restores the 3-clip freeze timeline!
    proj->redo();
    EXPECT_EQ(tl->trackModel()
                  ->data(tl->trackModel()->index(v1Row, 0), TimelineTrackModel::ClipCountRole)
                  .toInt(),
              3);
    EXPECT_NEAR(tl->totalDurationSeconds(), 5.0, 0.05);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, TemplateBrowserInstantiationSlotSwapUndoRedoAndSaveAsTemplate) {
    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();
    auto* tl = workspace.timeline();
    auto* tpls = workspace.templates();

    // 1. Built-in templates discovered out of the box
    ASSERT_GE(tpls->availableTemplates().size(), 3);
    ASSERT_TRUE(tpls->applyTemplate(QStringLiteral("youtube_intro_16x9")));

    EXPECT_FALSE(proj->isDirty());
    EXPECT_TRUE(tpls->activeProjectHasPlaceholders());
    EXPECT_EQ(tpls->totalSlotCount(), 2);
    EXPECT_EQ(tpls->filledSlotCount(), 0);
    EXPECT_EQ(tpls->unfilledSlotCount(), 2);
    // Synthetic placeholder assets stay hidden from Media Bin!
    EXPECT_EQ(bin->rowCount(), 0);

    // Find V1 row in `TimelineTrackModel` and verify `SLOT` badge roles (`isUnfilledPlaceholder == true`)
    int v1Row = -1;
    for (int r = 0; r < tl->trackModel()->rowCount(); ++r) {
        if (tl->trackModel()->trackIdAtRow(r) == QStringLiteral("v1")) {
            v1Row = r;
            break;
        }
    }
    ASSERT_GE(v1Row, 0);
    {
        const QVariantList visV1 =
            tl->trackModel()
                ->data(tl->trackModel()->index(v1Row, 0), TimelineTrackModel::VisibleClipsRole)
                .toList();
        ASSERT_EQ(visV1.size(), 2);
        EXPECT_TRUE(visV1[0].toMap().value(QStringLiteral("isPlaceholderSlot")).toBool());
        EXPECT_TRUE(visV1[0].toMap().value(QStringLiteral("isUnfilledPlaceholder")).toBool());
        EXPECT_TRUE(visV1[1].toMap().value(QStringLiteral("isUnfilledPlaceholder")).toBool());
    }

    // 2. Import a 4.5s (135 frames) synthetic A/V clip into Media Bin
    const auto mediaFile = createSyntheticHdAvFixture("template_swap_source.mkv", 135);
    bin->importFilePaths({toQString(mediaFile)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 1 && !bin->busyImporting(); }));
    const QString importedAssetId =
        bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_FALSE(importedAssetId.isEmpty());

    // 3. Swap Slot 1 via 1-click `replacePlaceholderSlot` (`TrimToSlot` = 0)
    //    and Swap Slot 2 via timeline drop target `replacePlaceholderByClipId` (`FitSpeedToSlot` = 1)!
    ASSERT_TRUE(tpls->replacePlaceholderSlot(QStringLiteral("slot_intro_a"), importedAssetId, 0));
    EXPECT_EQ(tpls->filledSlotCount(), 1);
    EXPECT_EQ(tpls->unfilledSlotCount(), 1);

    ASSERT_TRUE(tpls->replacePlaceholderByClipId(QStringLiteral("v_yt_2"), importedAssetId, 1));
    EXPECT_EQ(tpls->filledSlotCount(), 2);
    EXPECT_EQ(tpls->unfilledSlotCount(), 0);

    {
        const QVariantList visV1 =
            tl->trackModel()
                ->data(tl->trackModel()->index(v1Row, 0), TimelineTrackModel::VisibleClipsRole)
                .toList();
        ASSERT_EQ(visV1.size(), 2);
        EXPECT_FALSE(visV1[0].toMap().value(QStringLiteral("isUnfilledPlaceholder")).toBool());
        EXPECT_FALSE(visV1[1].toMap().value(QStringLiteral("isUnfilledPlaceholder")).toBool());
        // `FitSpeedToSlot` fitted 4.5s source into 3.0s slot -> `1.5x` speed!
        EXPECT_NEAR(visV1[1].toMap().value(QStringLiteral("speedRate")).toDouble(), 1.5, 0.05);
    }

    // 4. Undo both swaps -> restores unfilled `SLOT` badges cleanly; Redo re-applies!
    proj->undo();
    proj->undo();
    EXPECT_EQ(tpls->filledSlotCount(), 0);
    EXPECT_EQ(tpls->unfilledSlotCount(), 2);

    proj->redo();
    proj->redo();
    EXPECT_EQ(tpls->filledSlotCount(), 2);

    // 5. Export current edited project as a custom `.cptpl` template & re-apply it!
    const auto exportedTplPath = tempRoot_ / "my_studio_promo.cptpl";
    ASSERT_TRUE(tpls->saveCurrentAsTemplate(
        QStringLiteral("My Studio Promo"),
        QStringLiteral("Promo"),
        QStringLiteral("Custom exported template"),
        {QStringLiteral("v_yt_1"), QStringLiteral("v_yt_2")},
        toQString(exportedTplPath)));
    EXPECT_TRUE(std::filesystem::exists(exportedTplPath));

    bool foundCustom = false;
    for (const QVariant& item : tpls->availableTemplates()) {
        if (item.toMap().value(QStringLiteral("templateId")).toString() ==
            QStringLiteral("my_studio_promo")) {
            foundCustom = true;
            break;
        }
    }
    EXPECT_TRUE(foundCustom);

    ASSERT_TRUE(tpls->applyTemplate(QStringLiteral("my_studio_promo")));
    EXPECT_FALSE(proj->isDirty());
    EXPECT_EQ(tpls->totalSlotCount(), 2);
    EXPECT_EQ(tpls->unfilledSlotCount(), 2);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, CaptionControllerSrtVttWorkflowInlineEditSeekUndoRedoAndMockWhisperCancel) {
    struct AppMockWhisperBackend final : public ai::ITranscriptionBackend {
        bool blockUntilCancelled = false;
        std::atomic<bool> inFlight{false};

        core::Result<std::vector<ai::RawWhisperToken>> transcribe(
            const std::filesystem::path&,
            std::span<const float>,
            const ai::TranscriptionOptions&,
            ai::EphemeralModelManager& mgr,
            ai::TranscriptionProgressFn onProgress,
            std::stop_token stopToken) override {
            struct Handle { int tag = 1; };
            auto lease = mgr.acquireCustomModel<Handle>(
                32ULL * 1024ULL * 1024ULL,
                []() -> core::Result<Handle*> { return new Handle{}; },
                [](Handle* p) noexcept { delete p; });
            if (!lease) {
                return core::Err(lease.error().code, lease.error().message);
            }
            if (onProgress) onProgress(0.5);

            if (blockUntilCancelled) {
                inFlight.store(true, std::memory_order_release);
                const auto deadline =
                    std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while (!stopToken.stop_requested() &&
                       std::chrono::steady_clock::now() < deadline) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                if (stopToken.stop_requested()) {
                    return core::Err(core::ErrorCode::Cancelled, "Cancelled");
                }
            }

            return std::vector<ai::RawWhisperToken>{
                ai::RawWhisperToken{" Auto", 0, 450, 0.99f, true},
                ai::RawWhisperToken{" generated", 450, 950, 0.98f, false},
                ai::RawWhisperToken{" বাংলা", 1500, 1950, 0.97f, false},
            };
        }
    };

    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();
    auto* tl = workspace.timeline();
    auto* pb = workspace.playback();
    auto* caps = workspace.captions();

    proj->newProject(QStringLiteral("Captions Workflow"));
    EXPECT_EQ(caps->cueCount(), 0);
    EXPECT_FALSE(caps->modelCurrentlyLoaded());
    EXPECT_DOUBLE_EQ(caps->loadedModelMegabytes(), 0.0);

    // 1. Write & import a 2-cue `.srt` file (including Bangla UTF-8)
    const auto srtInPath = tempRoot_ / "input_captions.srt";
    ASSERT_TRUE(core::SubtitleIo::saveSubtitleFile(
                    {
                        core::TimedCaptionCue{
                            core::RationalTime{500, core::Rational{1000, 1}},
                            core::RationalTime{1000, core::Rational{1000, 1}},
                            "Opening subtitle",
                        },
                        core::TimedCaptionCue{
                            core::RationalTime{2000, core::Rational{1000, 1}},
                            core::RationalTime{1200, core::Rational{1000, 1}},
                            reinterpret_cast<const char*>(u8"বাংলা সাবটাইটেল"),
                        },
                    },
                    srtInPath)
                    .hasValue());

    ASSERT_TRUE(caps->importSubtitlesPath(toQString(srtInPath)));
    ASSERT_TRUE(pumpUntil([&]() { return !caps->busy(); }));
    ASSERT_EQ(caps->cueCount(), 2);

    const QString firstClipId =
        caps->captionCues()[0].toMap().value(QStringLiteral("clipId")).toString();
    const QString secondClipId =
        caps->captionCues()[1].toMap().value(QStringLiteral("clipId")).toString();

    // 2. Click-to-seek (`seekToCue`), inline cue edit (`updateCueText`), delete, Undo/Redo, and `.srt`/`.vtt` export
    caps->seekToCue(secondClipId);
    EXPECT_NEAR(pb->playheadSeconds(), 2.0, 0.05);
    EXPECT_EQ(tl->selectedClipId(), secondClipId);

    ASSERT_TRUE(caps->updateCueText(firstClipId, QStringLiteral("Edited First Caption")));
    EXPECT_EQ(caps->captionCues()[0].toMap().value(QStringLiteral("text")).toString(),
              QStringLiteral("Edited First Caption"));

    const auto exportedSrt = tempRoot_ / "exported.srt";
    const auto exportedVtt = tempRoot_ / "exported.vtt";
    ASSERT_TRUE(caps->exportSubtitlesPath(toQString(exportedSrt)));
    ASSERT_TRUE(caps->exportSubtitlesPath(toQString(exportedVtt)));
    ASSERT_TRUE(pumpUntil([&]() { return !caps->busy(); }));
    EXPECT_EQ(core::SubtitleIo::loadSubtitleFile(exportedSrt).value()[0].text,
              "Edited First Caption");
    EXPECT_EQ(core::SubtitleIo::loadSubtitleFile(exportedVtt).value().size(), 2u);

    ASSERT_TRUE(caps->deleteCue(secondClipId));
    EXPECT_EQ(caps->cueCount(), 1);
    proj->undo(); // restores deleted cue!
    EXPECT_EQ(caps->cueCount(), 2);

    // 3. Async Auto Captions generation with mock `whisper.cpp` backend + ephemeral RAM check
    const auto avFile = createSyntheticHdAvFixture("speech_source.mkv", 60); // 2.0s
    bin->importFilePaths({toQString(avFile)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 1 && !bin->busyImporting(); }));
    const QString aid = bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_TRUE(tl->addAssetToTimeline(aid, QString(), 0.0));

    auto mockBackend = std::make_shared<AppMockWhisperBackend>();
    caps->setTranscriptionBackendForTesting(mockBackend);
    caps->setSelectedLanguage(QStringLiteral("bn"));

    ASSERT_TRUE(caps->startAutoCaptions());
    ASSERT_TRUE(pumpUntil([&]() { return !caps->isTranscribing(); }));

    EXPECT_EQ(caps->cueCount(), 2);
    EXPECT_EQ(caps->captionCues()[0].toMap().value(QStringLiteral("text")).toString(),
              QStringLiteral("Auto generated"));
    EXPECT_FALSE(caps->modelCurrentlyLoaded());
    EXPECT_DOUBLE_EQ(caps->loadedModelMegabytes(), 0.0);
    EXPECT_EQ(caps->modelManager().totalLoadsCompleted(),
              caps->modelManager().totalUnloadsCompleted());

    // 4. Mid-job `cancelAutoCaptions()` responsiveness & zero leaked AI RAM
    mockBackend->blockUntilCancelled = true;
    ASSERT_TRUE(caps->startAutoCaptions());
    ASSERT_TRUE(pumpUntil([&]() { return mockBackend->inFlight.load(); }));
    caps->cancelAutoCaptions();
    ASSERT_TRUE(pumpUntil([&]() { return !caps->isTranscribing(); }));
    EXPECT_FALSE(caps->modelCurrentlyLoaded());
    EXPECT_DOUBLE_EQ(caps->loadedModelMegabytes(), 0.0);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest,
       BackgroundRemovalControllerGeneratesMatteTracksIdleRamAndDetectsTrimStaleness) {
    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();
    auto* tl = workspace.timeline();
    auto* bg = workspace.bgRemoval();

    proj->newProject(QStringLiteral("AI Cutout Workflow"));
    EXPECT_FALSE(bg->canRemoveBackground());
    EXPECT_FALSE(bg->modelCurrentlyLoaded());
    EXPECT_DOUBLE_EQ(bg->loadedModelMegabytes(), 0.0);

    // 1. Import a 60-frame (2.0s) video clip and trim its right edge to 1.0s (`[0..30f)`)
    const auto avFile = createSyntheticHdAvFixture("portrait_clip.mkv", 60);
    bin->importFilePaths({toQString(avFile)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 1 && !bin->busyImporting(); }));
    const QString aid = bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_TRUE(tl->addAssetToTimeline(aid, QString(), 0.0));

    const QString videoClipId = tl->selectedClipId();
    ASSERT_FALSE(videoClipId.isEmpty());
    EXPECT_TRUE(bg->canRemoveBackground());
    ASSERT_TRUE(tl->trimClip(videoClipId, false, -1.0)); // clip is now 1.0s (`[0, 1.0s)`), with 1.0s tail handle!

    // 2. Verify GPL/non-commercial filename guard in controller before providing permissive `.onnx`
    bg->setCustomModelFilePath(toQString(tempRoot_ / "rvm_mobilenetv3.onnx"));
    EXPECT_FALSE(bg->selectedModelAvailable());
    EXPECT_FALSE(bg->generateMatteForSelectedClip());

    const auto validOnnx = tempRoot_ / "modnet_custom_apache2.onnx";
    ASSERT_TRUE(ai::test::writeTinyLumaConvOnnxModel(validOnnx));
    bg->setCustomModelFilePath(toQString(validOnnx));
    EXPECT_TRUE(bg->selectedModelAvailable());

    // 3. Run real async ONNX Runtime matte generation (`DirectML` -> `CPU` auto)!
    ASSERT_TRUE(bg->generateMatteForSelectedClip());
    ASSERT_TRUE(pumpUntil([&]() { return !bg->isGenerating(); }));

    EXPECT_TRUE(bg->clipBgEnabled());
    EXPECT_TRUE(bg->clipHasMatteCache());
    EXPECT_TRUE(bg->clipHasValidMatte());
    EXPECT_FALSE(bg->clipMatteStale());
    EXPECT_FALSE(bg->modelCurrentlyLoaded());
    EXPECT_DOUBLE_EQ(bg->loadedModelMegabytes(), 0.0);
    EXPECT_EQ(bg->modelManager().totalLoadsCompleted(),
              bg->modelManager().totalUnloadsCompleted());

    // Check TimelineTrackModel `BG` pill roles (`hasBgRemoval == true, bgMatteStale == false`)
    auto readVideoClipMap = [&]() -> QVariantMap {
        auto* tm = tl->trackModel();
        for (int r = 0; r < tm->rowCount(); ++r) {
            const QVariantList clips =
                tm->data(tm->index(r, 0), TimelineTrackModel::VisibleClipsRole).toList();
            for (const QVariant& cv : clips) {
                const QVariantMap m = cv.toMap();
                if (m.value(QStringLiteral("clipId")).toString() == videoClipId) {
                    return m;
                }
            }
        }
        return {};
    };
    const QVariantMap readyBadgeMap = readVideoClipMap();
    EXPECT_TRUE(readyBadgeMap.value(QStringLiteral("hasBgRemoval")).toBool());
    EXPECT_FALSE(readyBadgeMap.value(QStringLiteral("bgMatteStale")).toBool());

    // 4. Adjust feather / edgeExpand / invert and verify Undo/Redo
    bg->setClipFeather(0.32);
    bg->setClipEdgeExpand(-0.20);
    bg->setClipInvert(true);
    EXPECT_NEAR(bg->clipFeather(), 0.32, 1e-3);
    EXPECT_NEAR(bg->clipEdgeExpand(), -0.20, 1e-3);
    EXPECT_TRUE(bg->clipInvert());
    proj->undo(); // reverts invert
    EXPECT_FALSE(bg->clipInvert());

    // 5. Extend clip Out edge by +0.5s (`[0, 1.5s)`) beyond cached `[0, 1.0s)` span -> marks matte STALE!
    ASSERT_TRUE(tl->trimClip(videoClipId, false, +0.5));
    EXPECT_TRUE(bg->clipMatteStale());
    EXPECT_FALSE(bg->clipHasValidMatte());
    const QVariantMap staleBadgeMap = readVideoClipMap();
    EXPECT_TRUE(staleBadgeMap.value(QStringLiteral("hasBgRemoval")).toBool());
    EXPECT_TRUE(staleBadgeMap.value(QStringLiteral("bgMatteStale")).toBool());

    // Undo trim restores exact `[0, 1.0s)` span -> matte becomes VALID again immediately!
    proj->undo();
    EXPECT_FALSE(bg->clipMatteStale());
    EXPECT_TRUE(bg->clipHasValidMatte());

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest,
       PrecisionTrimToolsGestureCoalescingDualUpMonitorAndSplitEditJLCutBadges) {
    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();
    auto* tl = workspace.timeline();
    auto* pb = workspace.playback();

    proj->newProject(QStringLiteral("Precision Trim Suite"));
    tl->setSnappingEnabled(false);

    // 1. Verify tool mode switching (`V`/`B`/`N`/`Y`/`U`)
    EXPECT_EQ(tl->activeToolMode(), 0);
    EXPECT_EQ(tl->activeToolName(), QStringLiteral("Select"));
    tl->setActiveToolMode(1);
    EXPECT_EQ(tl->activeToolName(), QStringLiteral("Ripple"));
    tl->setActiveToolMode(2);
    EXPECT_EQ(tl->activeToolName(), QStringLiteral("Roll"));
    tl->setActiveToolMode(3);
    EXPECT_EQ(tl->activeToolName(), QStringLiteral("Slip"));
    tl->setActiveToolMode(4);
    EXPECT_EQ(tl->activeToolName(), QStringLiteral("Slide"));
    tl->setActiveToolMode(0);

    // 2. Import a 60-frame (2.0s) A/V clip, place it at `0.0s`, and split at `1.0s` (`30f`) ->
    //    produces two touching linked A/V clips `[0..1.0s)` (`30f` tail handle) and `[1.0..2.0s)` (`30f` head handle)!
    const auto avFile = createSyntheticHdAvFixture("trim_source_av.mkv", 60);
    bin->importFilePaths({toQString(avFile)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 1 && !bin->busyImporting(); }));
    const QString aid = bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_TRUE(tl->addAssetToTimeline(aid, QString(), 0.0));
    ASSERT_TRUE(tl->splitAtTime(1.0));

    auto* tm = tl->trackModel();
    int vTrackRow = -1;
    QString vLeftId;
    QString vRightId;
    QString aLeftId;
    for (int r = 0; r < tm->rowCount(); ++r) {
        const bool isVid = tm->data(tm->index(r, 0), TimelineTrackModel::IsVideoTrackRole).toBool();
        const QVariantList clips =
            tm->data(tm->index(r, 0), TimelineTrackModel::VisibleClipsRole).toList();
        if (isVid && clips.size() == 2) {
            vTrackRow = r;
            vLeftId = clips[0].toMap().value(QStringLiteral("clipId")).toString();
            vRightId = clips[1].toMap().value(QStringLiteral("clipId")).toString();
        } else if (!isVid && clips.size() == 2) {
            aLeftId = clips[0].toMap().value(QStringLiteral("clipId")).toString();
        }
    }
    ASSERT_GE(vTrackRow, 0);
    ASSERT_FALSE(vLeftId.isEmpty());
    ASSERT_FALSE(vRightId.isEmpty());
    ASSERT_FALSE(aLeftId.isEmpty());

    // 3. Live Roll Gesture (`toolMode = 2`) with multiple updates -> populates Dual-Up Trim Monitor
    //    off-thread, coalesces into 1 Undo step, and clears Dual-Up Monitor on `endTrimGesture()`!
    EXPECT_FALSE(pb->isTrimMonitorActive());
    ASSERT_TRUE(tl->beginTrimGesture(vLeftId, /*isInEdge=*/false, /*Roll=*/2, /*altModifier=*/false));
    EXPECT_TRUE(tl->isTrimGestureActive());
    EXPECT_TRUE(pb->isTrimMonitorActive());
    EXPECT_EQ(pb->trimToolBadge(), QStringLiteral("ROLL"));
    EXPECT_EQ(pb->trimLeftLabel(), QStringLiteral("OUT"));
    EXPECT_EQ(pb->trimRightLabel(), QStringLiteral("IN"));

    ASSERT_TRUE(tl->updateTrimGesture(+0.10)); // +3f
    ASSERT_TRUE(tl->updateTrimGesture(+0.20)); // +6f cumulative!
    EXPECT_TRUE(pb->trimDeltaText().startsWith(QStringLiteral("+6f")));
    ASSERT_TRUE(pumpUntil([&]() { return pb->latestDualFrameDescriptor() != nullptr; }));
    EXPECT_DOUBLE_EQ(tl->totalDurationSeconds(), 2.0); // Total duration invariant!

    tl->endTrimGesture();
    EXPECT_FALSE(tl->isTrimGestureActive());
    EXPECT_FALSE(pb->isTrimMonitorActive());
    EXPECT_EQ(pb->latestDualFrameDescriptor(), nullptr);

    // Single `undo()` reverts BOTH Roll gesture steps back to `1.0s` cut!
    proj->undo();
    {
        const QVariantList vClips =
            tm->data(tm->index(vTrackRow, 0), TimelineTrackModel::VisibleClipsRole).toList();
        ASSERT_EQ(vClips.size(), 2);
        EXPECT_NEAR(vClips[1].toMap().value(QStringLiteral("startSec")).toDouble(), 1.0, 1e-4);
    }

    // 4. `Alt` + Roll on Audio (`altModifier = true`) creates a `-10f` J-Cut & exposes `J -10f` badge!
    ASSERT_TRUE(tl->beginTrimGesture(aLeftId, /*isInEdge=*/false, /*Roll=*/2, /*altModifier=*/true));
    ASSERT_TRUE(tl->updateTrimGesture(-10.0 / 30.0));
    tl->endTrimGesture();

    const QVariantList vClipsAfterJ =
        tm->data(tm->index(vTrackRow, 0), TimelineTrackModel::VisibleClipsRole).toList();
    ASSERT_EQ(vClipsAfterJ.size(), 2);
    const QVariantMap rightClipMap = vClipsAfterJ[1].toMap();
    EXPECT_TRUE(rightClipMap.value(QStringLiteral("hasSplitOffset")).toBool());
    EXPECT_EQ(rightClipMap.value(QStringLiteral("splitEditBadgeText")).toString(),
              QStringLiteral("J -10f"));

    // Undo J-cut restores aligned linked cut (`hasSplitOffset == false`)
    proj->undo();
    const QVariantList vClipsRestored =
        tm->data(tm->index(vTrackRow, 0), TimelineTrackModel::VisibleClipsRole).toList();
    ASSERT_EQ(vClipsRestored.size(), 2);
    EXPECT_FALSE(vClipsRestored[1].toMap().value(QStringLiteral("hasSplitOffset")).toBool());

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest,
       KeyframeGraphModelBezierCurveEditorInspectorDiamondsAndTimelineMarkers) {
    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* tl = workspace.timeline();
    auto* pb = workspace.playback();
    auto* insp = workspace.inspector();
    auto* kg = workspace.keyframeGraph();

    proj->newProject(QStringLiteral("Bezier Keyframe Suite"));

    // 1. Add a 3.0s Title clip (`[0.0 .. 3.0s)`) on overlay track and verify static initial state
    ASSERT_TRUE(tl->addTextClip(QStringLiteral("Animated Hero Title"), 0.0, 3.0));
    const QString clipId = tl->selectedClipId();
    ASSERT_FALSE(clipId.isEmpty());
    EXPECT_TRUE(kg->hasTargetClip());
    EXPECT_NEAR(kg->clipDurationSeconds(), 3.0, 1e-4);

    // Channel 0 = Opacity
    kg->setActiveChannelId(0);
    EXPECT_FALSE(insp->isChannelAnimated(0));
    EXPECT_FALSE(insp->isChannelAtKeyframe(0));
    EXPECT_FALSE(kg->isChannelAnimated());

    // 2. Toggle first keyframe at `0.0s` (`1.0`), then seek to `1.0s` & `2.0s` and adjust slider
    //    (verifying auto-keyframe insertion without wiping existing keyframes!)
    pb->seekSeconds(0.0);
    ASSERT_TRUE(insp->toggleChannelKeyframe(0));
    EXPECT_TRUE(insp->isChannelAnimated(0));
    EXPECT_TRUE(insp->isChannelAtKeyframe(0));

    pb->seekSeconds(0.5);
    EXPECT_FALSE(insp->isChannelAtKeyframe(0));
    EXPECT_TRUE(insp->hasPrevChannelKeyframe(0));
    EXPECT_FALSE(insp->hasNextChannelKeyframe(0));

    pb->seekSeconds(1.0);
    insp->setOpacity(0.20); // Auto-inserts 2nd keyframe at `1.0s`!
    EXPECT_TRUE(insp->isChannelAtKeyframe(0));
    EXPECT_EQ(kg->keyframeCount(), 2);

    pb->seekSeconds(2.0);
    insp->setOpacity(0.90); // Auto-inserts 3rd keyframe at `2.0s`!
    EXPECT_TRUE(insp->isChannelAtKeyframe(0));
    EXPECT_EQ(kg->keyframeCount(), 3);

    // 3. Prev / Next keyframe navigation via `InspectorModel` and `TimelineTrackModel` diamond markers
    ASSERT_TRUE(insp->seekPrevChannelKeyframe(0));
    EXPECT_NEAR(pb->playheadSeconds(), 1.0, 1e-3);
    EXPECT_TRUE(insp->isChannelAtKeyframe(0));
    ASSERT_TRUE(insp->seekPrevChannelKeyframe(0));
    EXPECT_NEAR(pb->playheadSeconds(), 0.0, 1e-3);
    ASSERT_TRUE(insp->seekNextChannelKeyframe(0));
    EXPECT_NEAR(pb->playheadSeconds(), 1.0, 1e-3);

    // Verify `TimelineTrackModel` exposes `hasKeyframes` and `keyframeTimesSec = [0.0, 1.0, 2.0]`
    auto* tm = tl->trackModel();
    QVariantMap foundClipMap;
    for (int r = 0; r < tm->rowCount(); ++r) {
        const QVariantList vis =
            tm->data(tm->index(r, 0), TimelineTrackModel::VisibleClipsRole).toList();
        for (const QVariant& v : vis) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("clipId")).toString() == clipId) {
                foundClipMap = m;
                break;
            }
        }
    }
    EXPECT_TRUE(foundClipMap.value(QStringLiteral("hasKeyframes")).toBool());
    const QVariantList kfTimes = foundClipMap.value(QStringLiteral("keyframeTimesSec")).toList();
    ASSERT_EQ(kfTimes.size(), 3);
    EXPECT_NEAR(kfTimes[0].toDouble(), 0.0, 1e-3);
    EXPECT_NEAR(kfTimes[1].toDouble(), 1.0, 1e-3);
    EXPECT_NEAR(kfTimes[2].toDouble(), 2.0, 1e-3);

    // Clicking a timeline diamond focuses & seeks directly to `2.0s`
    kg->focusClipKeyframe(clipId, 2.0);
    EXPECT_NEAR(pb->playheadSeconds(), 2.0, 1e-3);
    EXPECT_TRUE(kg->isKeyframeSelected(2));

    // 4. Value & Speed Graph polylines + `EaseInOut` preset (`4`)
    kg->selectAllKeyframes();
    EXPECT_EQ(kg->selectedCount(), 3);
    ASSERT_TRUE(kg->applyEasingPreset(4)); // EaseInOut
    EXPECT_GT(kg->valueSamples().size(), 100);
    EXPECT_GT(kg->speedSamples().size(), 100);
    kg->setGraphMode(1); // Speed Graph
    pb->seekSeconds(0.5);
    EXPECT_LT(kg->currentEvaluatedSpeed(), -0.5); // Falling `1.0 -> 0.2` has negative speed peak!
    kg->setGraphMode(0); // Back to Value Graph

    // 5. Multi-select proportional time-scale (`0.5x` -> `[0.0, 0.5, 1.0]`, then Undo back to `[0.0, 1.0, 2.0]`)
    ASSERT_TRUE(kg->scaleSelectedKeyframes(0.0, 0.5, false));
    {
        const QVariantList nodes = kg->keyframeNodes();
        ASSERT_EQ(nodes.size(), 3);
        EXPECT_NEAR(nodes[1].toMap().value(QStringLiteral("timeSec")).toDouble(), 0.5, 1e-3);
        EXPECT_NEAR(nodes[2].toMap().value(QStringLiteral("timeSec")).toDouble(), 1.0, 1e-3);
    }
    proj->undo();
    {
        const QVariantList nodes = kg->keyframeNodes();
        ASSERT_EQ(nodes.size(), 3);
        EXPECT_NEAR(nodes[1].toMap().value(QStringLiteral("timeSec")).toDouble(), 1.0, 1e-3);
        EXPECT_NEAR(nodes[2].toMap().value(QStringLiteral("timeSec")).toDouble(), 2.0, 1e-3);
    }

    // 6. Bezier handle drag coalescing: `Aligned` locks collinear opposite angle vs `Broken` decouples!
    kg->selectKeyframe(1, false);
    ASSERT_TRUE(kg->setSelectedTangentMode(1)); // Aligned
    kg->beginInteractiveDrag();
    ASSERT_TRUE(kg->setTangentHandle(1, /*isOutHandle=*/true, 0.20, 0.15, true));
    ASSERT_TRUE(kg->setTangentHandle(1, /*isOutHandle=*/true, 0.30, 0.40, true));
    kg->endInteractiveDrag();
    {
        const QVariantMap n1 = kg->keyframeNodes()[1].toMap();
        const double inX = n1.value(QStringLiteral("inTangentX")).toDouble();
        const double inY = n1.value(QStringLiteral("inTangentY")).toDouble();
        const double outX = n1.value(QStringLiteral("outTangentX")).toDouble();
        const double outY = n1.value(QStringLiteral("outTangentY")).toDouble();
        EXPECT_NEAR(outX, 0.30, 1e-4);
        EXPECT_NEAR(outY, 0.40, 1e-4);
        // Collinear opposite direction (`inX * outY - inY * outX == 0`, `inY < 0`)
        EXPECT_LT(inY, -0.05);
        EXPECT_NEAR(inX * outY - inY * outX, 0.0, 1e-4);
    }
    // Single `undo()` reverts both merged `setTangentHandle` drag steps!
    proj->undo();

    ASSERT_TRUE(kg->setSelectedTangentMode(2)); // Broken
    const QVariantMap beforeBrokenDrag = kg->keyframeNodes()[1].toMap();
    const double savedInX = beforeBrokenDrag.value(QStringLiteral("inTangentX")).toDouble();
    const double savedInY = beforeBrokenDrag.value(QStringLiteral("inTangentY")).toDouble();

    kg->beginInteractiveDrag();
    ASSERT_TRUE(kg->setTangentHandle(1, /*isOutHandle=*/true, 0.35, -0.25, true));
    kg->endInteractiveDrag();
    {
        const QVariantMap n1 = kg->keyframeNodes()[1].toMap();
        EXPECT_NEAR(n1.value(QStringLiteral("inTangentX")).toDouble(), savedInX, 1e-5);
        EXPECT_NEAR(n1.value(QStringLiteral("inTangentY")).toDouble(), savedInY, 1e-5);
        EXPECT_NEAR(n1.value(QStringLiteral("outTangentX")).toDouble(), 0.35, 1e-4);
        EXPECT_NEAR(n1.value(QStringLiteral("outTangentY")).toDouble(), -0.25, 1e-4);
    }
    proj->undo();
    proj->redo();
    {
        const QVariantMap n1 = kg->keyframeNodes()[1].toMap();
        EXPECT_NEAR(n1.value(QStringLiteral("outTangentY")).toDouble(), -0.25, 1e-4);
    }

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, InteractiveSpeedRampPresetsNodeDragCoalescingLinkedSyncAndUndoRedo) {
    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();
    auto* tl = workspace.timeline();
    auto* tracks = tl->trackModel();
    auto* insp = workspace.inspector();
    auto* pb = workspace.playback();

    proj->newProject(QStringLiteral("Speed Ramp UI Workflow"));

    // Import a 3.0s (90 frames @ 30fps) synthetic HD A/V fixture and drop linked V1 + A1 onto timeline
    const auto avPath = createSyntheticHdAvFixture("speed_ramp_ui_clip.mkv", 90);
    bin->importFilePaths({toQString(avPath)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 1 && !bin->busyImporting(); }));

    const QString assetId = bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QString(), 0.0));

    const QString videoClipId = tl->selectedClipId();
    ASSERT_FALSE(videoClipId.isEmpty());
    EXPECT_TRUE(insp->hasSpeedControls());
    EXPECT_EQ(insp->speedMode(), 0); // Constant
    EXPECT_FALSE(insp->isSpeedRamp());
    EXPECT_NEAR(insp->sourceSpanSeconds(), 3.0, 1e-2);
    EXPECT_NEAR(insp->clipDurationSeconds(), 3.0, 1e-2);
    EXPECT_EQ(insp->speedRampPresets().size(), 7);

    auto findFirstClipMapForKind = [&](bool wantVideoTrack) -> QVariantMap {
        for (int r = 0; r < tracks->rowCount(); ++r) {
            const QModelIndex idx = tracks->index(r, 0);
            if (tracks->data(idx, TimelineTrackModel::IsVideoTrackRole).toBool() != wantVideoTrack) {
                continue;
            }
            const QVariantList vis = tracks->data(idx, TimelineTrackModel::VisibleClipsRole).toList();
            if (!vis.isEmpty()) {
                return vis.first().toMap();
            }
        }
        return {};
    };

    // 1. Apply `hero` Speed Ramp preset -> switches to SpeedRampCurve, sets `RAMP` badge, syncs V1 & A1!
    ASSERT_TRUE(insp->applySpeedRampPreset(QStringLiteral("hero")));
    EXPECT_EQ(insp->speedMode(), 1);
    EXPECT_TRUE(insp->isSpeedRamp());
    EXPECT_GE(insp->speedRampNodes().size(), 4);
    EXPECT_GT(insp->speedRampSamples().size(), 60);

    const double heroDurationSec = insp->clipDurationSeconds();
    EXPECT_NEAR(insp->sourceSpanSeconds(), 3.0, 1e-2); // Consumed source span stays locked at 3.0s!
    EXPECT_GT(heroDurationSec, 2.5);                   // Hero (2.8x -> 0.35x -> 2.8x, avg ~1.085x) -> ~2.767s!
    EXPECT_LT(heroDurationSec, 2.95);

    const QVariantMap vClipAfterHero = findFirstClipMapForKind(/*wantVideoTrack=*/true);
    const QVariantMap aClipAfterHero = findFirstClipMapForKind(/*wantVideoTrack=*/false);
    ASSERT_FALSE(vClipAfterHero.isEmpty());
    ASSERT_FALSE(aClipAfterHero.isEmpty());
    EXPECT_TRUE(vClipAfterHero.value(QStringLiteral("isSpeedRamp")).toBool());
    EXPECT_TRUE(aClipAfterHero.value(QStringLiteral("isSpeedRamp")).toBool());
    EXPECT_NEAR(vClipAfterHero.value(QStringLiteral("durationSec")).toDouble(),
                aClipAfterHero.value(QStringLiteral("durationSec")).toDouble(),
                1e-5);

    // Seeking to normalized `u = 0.50` inside `hero` reads `~0.35x` instantaneous slow-mo speed!
    insp->seekClipNormalizedU(0.50);
    EXPECT_NEAR(pb->playheadSeconds(), heroDurationSec * 0.50, 1e-2);
    EXPECT_NEAR(insp->instantaneousSpeed(), 0.35, 0.05);

    // 2. Apply `bullet` preset (`1.5x -> 0.25x -> 1.5x` -> stretches 3.0s clip to ~3.43s),
    //    then interactively drag middle node (`index = 1`) from `0.25x` up to `4.0x`!
    ASSERT_TRUE(insp->applySpeedRampPreset(QStringLiteral("bullet")));
    const double bulletDurationSec = insp->clipDurationSeconds();
    EXPECT_GT(bulletDurationSec, 3.3);

    insp->beginSpeedRampDrag();
    ASSERT_TRUE(insp->updateSpeedRampNode(1, 0.48, 1.80, /*coalesce=*/true));
    ASSERT_TRUE(insp->updateSpeedRampNode(1, 0.50, 3.20, /*coalesce=*/true));
    ASSERT_TRUE(insp->updateSpeedRampNode(1, 0.52, 4.00, /*coalesce=*/true));
    insp->endSpeedRampDrag();

    const double draggedFastDurationSec = insp->clipDurationSeconds();
    EXPECT_LT(draggedFastDurationSec, 2.0); // Dragging valley up to 4.0x dynamically shortens clip!
    EXPECT_NEAR(findFirstClipMapForKind(true).value(QStringLiteral("durationSec")).toDouble(),
                findFirstClipMapForKind(false).value(QStringLiteral("durationSec")).toDouble(),
                1e-5);

    // Single `undo()` reverts ALL 3 coalesced node-drag updates back to `bullet` in 1 step!
    proj->undo();
    EXPECT_NEAR(insp->clipDurationSeconds(), bulletDurationSec, 1e-3);
    proj->redo();
    EXPECT_NEAR(insp->clipDurationSeconds(), draggedFastDurationSec, 1e-3);

    // 3. Add interior node, toggle Linear/Smooth, remove interior node
    const int countBeforeAdd = static_cast<int>(insp->speedRampNodes().size());
    ASSERT_TRUE(insp->addSpeedRampNode(0.25, 0.60));
    EXPECT_EQ(static_cast<int>(insp->speedRampNodes().size()), countBeforeAdd + 1);
    ASSERT_TRUE(insp->setSpeedRampNodeSmooth(1, false));
    ASSERT_TRUE(insp->setSpeedRampNodeSmooth(1, true));
    ASSERT_TRUE(insp->removeSpeedRampNode(1));
    EXPECT_EQ(static_cast<int>(insp->speedRampNodes().size()), countBeforeAdd);

    // 4. Switch back to Constant `1.0x` (`resetSpeedRampToConstant`) + Undo/Redo round-trip!
    ASSERT_TRUE(insp->resetSpeedRampToConstant(1.0));
    EXPECT_EQ(insp->speedMode(), 0);
    EXPECT_FALSE(insp->isSpeedRamp());
    EXPECT_FALSE(findFirstClipMapForKind(true).value(QStringLiteral("isSpeedRamp")).toBool());
    EXPECT_NEAR(insp->clipDurationSeconds(), 3.0, 1e-2);

    proj->undo();
    EXPECT_TRUE(insp->isSpeedRamp());
    EXPECT_TRUE(findFirstClipMapForKind(true).value(QStringLiteral("isSpeedRamp")).toBool());

    proj->redo();
    EXPECT_FALSE(insp->isSpeedRamp());
    EXPECT_NEAR(insp->clipDurationSeconds(), 3.0, 1e-2);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest,
       ColorGradingInspectorWheelsCurvesCubeLutBypassUndoAndScopesIdleVsLiveWorkflow) {
    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();
    auto* tl = workspace.timeline();
    auto* tracks = tl->trackModel();
    auto* insp = workspace.inspector();
    auto* pb = workspace.playback();
    auto* scopes = workspace.scopes();

    proj->newProject(QStringLiteral("Color Grading & Scopes Project"));

    // Import synthetic clip & add to timeline while Scopes panel is HIDDEN (`panelVisible == false`)
    EXPECT_FALSE(scopes->panelVisible());
    EXPECT_EQ(scopes->evaluatedFramesCount(), 0ULL);

    const auto avPath = createSyntheticHdAvFixture("color_grade_clip.mkv", 30);
    bin->importFilePaths({toQString(avPath)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 1 && !bin->busyImporting(); }));

    const QString assetId = bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QString(), 0.0));
    ASSERT_TRUE(pumpUntil([&]() { return pb->latestFrameDescriptor() != nullptr; }));

    // Scopes MUST remain 100% idle (`0` evaluated frames) when hidden even after preview frames render!
    QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
    EXPECT_EQ(scopes->evaluatedFramesCount(), 0ULL);
    EXPECT_EQ(scopes->latestScopeData(), nullptr);

    auto findFirstVideoClipMap = [&]() -> QVariantMap {
        for (int r = 0; r < tracks->rowCount(); ++r) {
            const QModelIndex idx = tracks->index(r, 0);
            if (!tracks->data(idx, TimelineTrackModel::IsVideoTrackRole).toBool()) continue;
            const QVariantList vis = tracks->data(idx, TimelineTrackModel::VisibleClipsRole).toList();
            if (!vis.isEmpty()) return vis.first().toMap();
        }
        return {};
    };

    EXPECT_TRUE(insp->hasColorGradeControls());
    EXPECT_TRUE(insp->colorGradeEnabled());
    EXPECT_FALSE(insp->hasActiveColorGrade());
    EXPECT_FALSE(findFirstVideoClipMap().value(QStringLiteral("hasColorGrade")).toBool());

    // 1. Coalesced 2D Color Wheel drag (`Lift` wheel `0`) -> 1 Undo step + `COL` timeline badge!
    insp->beginColorGradeDrag();
    ASSERT_TRUE(insp->setColorWheelDisc(0, -0.20, 0.15, true));
    ASSERT_TRUE(insp->setColorWheelDisc(0, -0.45, 0.35, true));
    ASSERT_TRUE(insp->setColorWheelDisc(0, -0.60, 0.40, true));
    insp->endColorGradeDrag();

    EXPECT_TRUE(insp->hasActiveColorGrade());
    EXPECT_TRUE(findFirstVideoClipMap().value(QStringLiteral("hasColorGrade")).toBool());
    EXPECT_FALSE(findFirstVideoClipMap().value(QStringLiteral("hasLut")).toBool());
    {
        const QVariantMap w0 = insp->colorWheelState(0);
        EXPECT_NEAR(w0.value(QStringLiteral("x")).toDouble(), -0.60, 1e-3);
        EXPECT_NEAR(w0.value(QStringLiteral("y")).toDouble(), 0.40, 1e-3);
    }

    // Single Undo reverts all 3 coalesced wheel drag steps!
    proj->undo();
    EXPECT_FALSE(insp->hasActiveColorGrade());
    proj->redo();
    EXPECT_TRUE(insp->hasActiveColorGrade());

    // 2. Basic Exposure + Custom Curve knot edit
    insp->beginColorGradeDrag();
    insp->setCgExposure(0.65);
    insp->endColorGradeDrag();
    EXPECT_NEAR(insp->cgExposure(), 0.65, 1e-4);

    insp->setActiveColorCurve(1); // Red curve
    ASSERT_TRUE(insp->addColorCurvePoint(0.50, 0.72));
    EXPECT_EQ(insp->colorCurvePoints().size(), 3);

    // 3. Invalid `.cube` file surfaces `cgLutErrorText` cleanly; valid `.cube` sets `LUT` badge!
    const auto badCubePath = tempRoot_ / "corrupt.cube";
    {
        std::ofstream ofs(badCubePath, std::ios::binary);
        ofs << "TITLE \"Broken\"\n0 0 0\n";
    }
    EXPECT_FALSE(insp->loadCubeLutFile(toQString(badCubePath)));
    EXPECT_FALSE(insp->cgLutErrorText().isEmpty());
    EXPECT_FALSE(insp->cgLutEnabled());

    const auto goodCubePath = tempRoot_ / "teal_push_2x2x2.cube";
    {
        std::ofstream ofs(goodCubePath, std::ios::binary);
        ofs << "TITLE \"TealPush\"\nLUT_3D_SIZE 2\n"
            << "0.0 0.05 0.10\n0.9 0.05 0.10\n0.0 0.95 0.10\n0.95 0.95 0.10\n"
            << "0.0 0.05 0.95\n0.9 0.05 0.95\n0.0 0.95 0.95\n1.0 1.0 0.85\n";
    }
    ASSERT_TRUE(insp->loadCubeLutFile(toQString(goodCubePath)));
    EXPECT_TRUE(insp->cgLutErrorText().isEmpty());
    EXPECT_TRUE(insp->cgLutEnabled());
    EXPECT_EQ(insp->cgLutFileName(), QStringLiteral("teal_push_2x2x2.cube"));
    EXPECT_TRUE(findFirstVideoClipMap().value(QStringLiteral("hasLut")).toBool());

    // 4. Open Real-Time Scopes Panel -> immediately evaluates `320x180` downsampled scopes!
    scopes->setPanelVisible(true);
    ASSERT_TRUE(pumpUntil([&]() {
        return scopes->evaluatedFramesCount() >= 1ULL && scopes->latestScopeData() != nullptr;
    }));
    const auto gradedScopes = scopes->latestScopeData();
    ASSERT_NE(gradedScopes, nullptr);
    EXPECT_EQ(gradedScopes->analyzedWidth, 320U);
    EXPECT_EQ(gradedScopes->analyzedHeight, 180U);
    EXPECT_GT(scopes->waveformTrace().size(), 0);
    EXPECT_EQ(scopes->histLuma().size(), 128);
    EXPECT_EQ(scopes->smpteTargets().size(), 6);

    // 5. Toggle A/B Bypass (`colorGradeEnabled = false`) -> updates live scopes & hides active badge!
    const std::uint64_t evalBeforeBypass = scopes->evaluatedFramesCount();
    insp->setColorGradeEnabled(false);
    EXPECT_FALSE(insp->colorGradeEnabled());
    EXPECT_TRUE(insp->hasActiveColorGrade()); // Stored grade preserved during A/B Bypass!
    EXPECT_FALSE(findFirstVideoClipMap().value(QStringLiteral("hasColorGrade")).toBool());
    ASSERT_TRUE(pumpUntil([&]() { return scopes->evaluatedFramesCount() > evalBeforeBypass; }));

    // Re-enable & Reset Grade + Undo/Redo round-trip
    insp->setColorGradeEnabled(true);
    ASSERT_TRUE(insp->resetColorGrade());
    EXPECT_FALSE(insp->hasActiveColorGrade());
    proj->undo();
    EXPECT_TRUE(insp->hasActiveColorGrade());
    EXPECT_TRUE(insp->cgLutEnabled());

    scopes->setPanelVisible(false);
    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest,
       NestedSequencesTabsAdjustmentLayerBlendModesRefGuardAndUndoRedoWorkflow) {
    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();
    auto* tl = workspace.timeline();
    auto* tracks = tl->trackModel();
    auto* insp = workspace.inspector();

    proj->newProject(QStringLiteral("Nesting Adj & Blend Project"));
    const QString mainSeqId = proj->activeSequenceIdString();
    EXPECT_EQ(proj->sequenceTabs().size(), 1);

    const auto avPath = createSyntheticHdAvFixture("nest_clip_src.mkv", 30);
    bin->importFilePaths({toQString(avPath)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 1 && !bin->busyImporting(); }));

    const QString assetId = bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QString(), 0.0));
    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QString(), 1.0));

    auto collectVideoClipMaps = [&]() -> QList<QVariantMap> {
        QList<QVariantMap> out;
        for (int r = 0; r < tracks->rowCount(); ++r) {
            const QModelIndex idx = tracks->index(r, 0);
            if (!tracks->data(idx, TimelineTrackModel::IsVideoTrackRole).toBool()) continue;
            const QVariantList vis = tracks->data(idx, TimelineTrackModel::VisibleClipsRole).toList();
            for (const QVariant& v : vis) out.push_back(v.toMap());
        }
        return out;
    };

    const QList<QVariantMap> initialClips = collectVideoClipMaps();
    ASSERT_EQ(initialClips.size(), 2);
    const QString c1Id = initialClips[0].value(QStringLiteral("clipId")).toString();
    const QString c2Id = initialClips[1].value(QStringLiteral("clipId")).toString();

    // 1. Multi-select both clips (`selectClips` / `toggleClipSelection`) and `nestSelectedClips`!
    tl->selectClip(c1Id);
    tl->toggleClipSelection(c2Id);
    EXPECT_EQ(tl->selectedClipCount(), 2);

    const QString nestedSeqId = tl->nestSelectedClips(QStringLiteral("Intro Compound"));
    ASSERT_FALSE(nestedSeqId.isEmpty());
    EXPECT_EQ(proj->activeSequenceIdString(), mainSeqId);
    EXPECT_EQ(proj->sequenceTabs().size(), 2);

    EXPECT_TRUE(insp->isNestedClip());
    EXPECT_EQ(insp->nestedSequenceId(), nestedSeqId);

    const QList<QVariantMap> afterNestClips = collectVideoClipMaps();
    ASSERT_EQ(afterNestClips.size(), 1);
    const QString nestClipId = afterNestClips[0].value(QStringLiteral("clipId")).toString();
    EXPECT_TRUE(afterNestClips[0].value(QStringLiteral("isNestedSequence")).toBool());
    EXPECT_EQ(afterNestClips[0].value(QStringLiteral("clipKind")).toString(),
              QStringLiteral("nested"));

    // 2. Open child sequence tab from `NEST` clip (double-click workflow) & test safe close + delete guard
    ASSERT_TRUE(tl->openNestedClipSequence(nestClipId));
    EXPECT_EQ(proj->activeSequenceIdString(), nestedSeqId);
    EXPECT_EQ(collectVideoClipMaps().size(), 2); // Original 2 clips inside child sequence!

    // Deleting a referenced child sequence MUST be blocked (`false`)!
    EXPECT_FALSE(proj->deleteSequence(nestedSeqId));

    // Closing the child sequence tab hides the tab safely WITHOUT deleting the sequence!
    ASSERT_TRUE(proj->closeSequenceTab(nestedSeqId));
    EXPECT_EQ(proj->sequenceTabs().size(), 1);
    EXPECT_EQ(proj->activeSequenceIdString(), mainSeqId);
    EXPECT_EQ(proj->allSequences().size(), 2);

    // 3. Insert Adjustment Layer above V1 + set Filter & `BlendMode::Overlay` via `InspectorModel`!
    const QString adjClipId = tl->insertAdjustmentLayer(0.0, 2.0);
    ASSERT_FALSE(adjClipId.isEmpty());
    EXPECT_TRUE(insp->isAdjustmentClip());
    EXPECT_TRUE(insp->hasVideoControls());
    EXPECT_TRUE(insp->hasColorGradeControls());
    EXPECT_EQ(insp->blendModes().size(), 26);

    ASSERT_TRUE(insp->applyFilterPreset(QStringLiteral("noir_bw"), 0.85));
    insp->setBlendMode(static_cast<int>(core::BlendMode::Overlay));
    EXPECT_EQ(insp->blendMode(), static_cast<int>(core::BlendMode::Overlay));
    EXPECT_EQ(insp->blendModeName(), QStringLiteral("Overlay"));

    bool sawAdjWithOverlayBadge = false;
    for (const QVariantMap& cm : collectVideoClipMaps()) {
        if (cm.value(QStringLiteral("clipId")).toString() == adjClipId) {
            EXPECT_TRUE(cm.value(QStringLiteral("isAdjustmentLayer")).toBool());
            EXPECT_TRUE(cm.value(QStringLiteral("hasCustomBlendMode")).toBool());
            EXPECT_EQ(cm.value(QStringLiteral("blendModeBadge")).toString(),
                      QStringLiteral("OVERLAY"));
            sawAdjWithOverlayBadge = true;
        }
    }
    EXPECT_TRUE(sawAdjWithOverlayBadge);

    // 4. Undo/Redo round-trip across BlendMode -> Filter -> Adjustment Layer -> Nest!
    proj->undo(); // Undo BlendMode::Overlay -> Normal
    EXPECT_EQ(insp->blendMode(), static_cast<int>(core::BlendMode::Normal));
    proj->undo(); // Undo Filter
    proj->undo(); // Undo InsertAdjustmentLayer
    EXPECT_EQ(collectVideoClipMaps().size(), 1);
    proj->undo(); // Undo NestClipsIntoSequenceCommand -> restores original 2 clips & prunes child seq!
    EXPECT_EQ(collectVideoClipMaps().size(), 2);
    EXPECT_EQ(proj->allSequences().size(), 1);

    proj->redo(); // Redo NestClipsIntoSequenceCommand
    EXPECT_EQ(collectVideoClipMaps().size(), 1);
    EXPECT_EQ(proj->allSequences().size(), 2);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest,
       MasksPenBezierPropertiesMotionTrackerMaskAndAttachedStickerUndoRedoWorkflow) {
    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();
    auto* tl = workspace.timeline();
    auto* tracks = tl->trackModel();
    auto* pb = workspace.playback();
    auto* masks = workspace.masks();

    proj->newProject(QStringLiteral("Masks & Motion Tracking Project"));

    // Generate a 20-frame (`320x180` @ `30fps`) lossless FFV1 video with a crisp textured target
    // translating horizontally from `cx = 96` (`u = 0.30`) at `f = 0` to `cx = 210` (`u = 0.65625`) at `f = 19`
    media::test::SyntheticVideoConfig cfg;
    cfg.width = 320;
    cfg.height = 180;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    cfg.customLumaGenerator = [](std::size_t idx, int w, int h, std::uint8_t* planeY, int strideY) {
        const float cx = 96.0f + 6.0f * static_cast<float>(idx);
        const float cy = 90.0f;
        for (int y = 0; y < h; ++y) {
            std::uint8_t* row = planeY + y * strideY;
            for (int x = 0; x < w; ++x) {
                float lum = 38.0f + 10.0f * (static_cast<float>(x) / static_cast<float>(w));
                const float u = static_cast<float>(x) - cx;
                const float v = static_cast<float>(y) - cy;
                if (std::max(std::abs(u), std::abs(v)) <= 24.0f) {
                    lum = 128.0f + 44.0f * std::sin(u * 0.45f) * std::cos(v * 0.45f) +
                          24.0f * std::sin(u * 0.25f + v * 0.33f) +
                          ((u > 0.0f && v < 0.0f) ? 20.0f : -12.0f);
                }
                row[x] = static_cast<std::uint8_t>(std::clamp(std::lround(lum), 16L, 235L));
            }
        }
    };
    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < 20; ++i) {
        specs.push_back({i, 1, 42, 128, 128, false});
    }
    const auto trackedMkv = tempRoot_ / "app_tracked_feature.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(trackedMkv, cfg, specs));

    bin->importFilePaths({toQString(trackedMkv)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 1 && !bin->busyImporting(); }));

    const QString assetId = bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QString(), 0.0));

    // Also place a Sticker overlay clip on `V2` overlapping `[0 .. 0.66s)` so we can attach motion tracking to it!
    const auto stickerPng = tempRoot_ / "badge_sticker.png";
    {
        QImage img(64, 64, QImage::Format_RGBA8888);
        img.fill(QColor(250, 204, 21, 255));
        ASSERT_TRUE(img.save(toQString(stickerPng)));
    }
    ASSERT_TRUE(tl->addStickerClip(toQString(stickerPng), 0.0, 0.65));
    const QString stickerClipId = tl->selectedClipId();
    ASSERT_FALSE(stickerClipId.isEmpty());

    // Find and select the `V1` media clip
    QString v1ClipId;
    auto findClipMapById = [&](const QString& targetId) -> QVariantMap {
        for (int r = 0; r < tracks->rowCount(); ++r) {
            const QModelIndex idx = tracks->index(r, 0);
            const QVariantList vis = tracks->data(idx, TimelineTrackModel::VisibleClipsRole).toList();
            for (const QVariant& v : vis) {
                const QVariantMap m = v.toMap();
                if (m.value(QStringLiteral("clipId")).toString() == targetId) return m;
            }
        }
        return {};
    };
    for (int r = 0; r < tracks->rowCount(); ++r) {
        const QModelIndex idx = tracks->index(r, 0);
        if (!tracks->data(idx, TimelineTrackModel::IsVideoTrackRole).toBool()) continue;
        const QVariantList vis = tracks->data(idx, TimelineTrackModel::VisibleClipsRole).toList();
        for (const QVariant& v : vis) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("clipKind")).toString() == QStringLiteral("media")) {
                v1ClipId = m.value(QStringLiteral("clipId")).toString();
            }
        }
    }
    ASSERT_FALSE(v1ClipId.isEmpty());
    tl->selectClip(v1ClipId);
    pb->seekSeconds(0.0);

    EXPECT_TRUE(masks->canMaskSelectedClip());
    EXPECT_TRUE(masks->canTrackSelectedClip());
    EXPECT_FALSE(findClipMapById(v1ClipId).value(QStringLiteral("hasMasks")).toBool());

    // 1. Add Rect Mask & edit feather / expansion / invert / combineMode -> `MSK` badge lights up!
    ASSERT_FALSE(masks->addRectMask().isEmpty());
    EXPECT_EQ(masks->maskCount(), 1);
    EXPECT_TRUE(findClipMapById(v1ClipId).value(QStringLiteral("hasMasks")).toBool());

    masks->beginViewportDrag();
    masks->setMaskFeather(28.0);
    masks->setMaskFeather(36.0);
    masks->endViewportDrag();
    masks->setMaskExpansion(-12.0);
    masks->setMaskInverted(true);
    masks->setMaskCombineMode(static_cast<int>(core::MaskCombineMode::Subtract));
    EXPECT_NEAR(masks->maskFeather(), 36.0, 1e-4);
    EXPECT_NEAR(masks->maskExpansion(), -12.0, 1e-4);
    EXPECT_TRUE(masks->maskInverted());
    EXPECT_EQ(masks->maskCombineMode(), static_cast<int>(core::MaskCombineMode::Subtract));

    // 2. Pen Bezier Mask interactive viewport authoring (`startPenBezierMask` + 4 points + click start vertex to close!)
    ASSERT_FALSE(masks->startPenBezierMask().isEmpty());
    EXPECT_TRUE(masks->isPenToolActive());
    EXPECT_EQ(masks->maskCount(), 2);

    // Viewport `640x384` with `margin = 12`: `16:9` canvas fits cleanly inside `[20..620, 23..361]`
    ASSERT_TRUE(masks->penAddOrCloseVertex(160.0, 130.0, 172.0, 130.0, 640.0, 384.0, 12.0));
    ASSERT_TRUE(masks->penAddOrCloseVertex(260.0, 130.0, 260.0, 142.0, 640.0, 384.0, 12.0));
    ASSERT_TRUE(masks->penAddOrCloseVertex(260.0, 230.0, 248.0, 230.0, 640.0, 384.0, 12.0));
    ASSERT_TRUE(masks->penAddOrCloseVertex(160.0, 230.0, 160.0, 218.0, 640.0, 384.0, 12.0));
    EXPECT_FALSE(masks->maskClosed());
    // Click on start vertex `(160, 130)` -> closes Bezier path & switches to `MaskEditMode`!
    ASSERT_TRUE(masks->penAddOrCloseVertex(161.0, 131.0, 161.0, 131.0, 640.0, 384.0, 12.0));
    EXPECT_TRUE(masks->maskClosed());
    EXPECT_FALSE(masks->isPenToolActive());

    // 3. Track Forward targeting the selected Bezier Mask!
    masks->setTrackerRoiNorm((96.0 - 26.0) / 320.0, (90.0 - 26.0) / 180.0, 52.0 / 320.0, 52.0 / 180.0);
    masks->setTrackerTargetMode(0); // Selected Mask
    masks->setTrackerMotionMode(0); // Position
    const int undoBeforeMaskTrack = proj->canUndo() ? 1 : 0;
    (void)undoBeforeMaskTrack;

    ASSERT_TRUE(masks->startTrackForward());
    ASSERT_TRUE(pumpUntil([&]() { return !masks->isTracking(); }, 8000));
    EXPECT_TRUE(masks->isMaskChannelAnimated(0)); // Path keyframes generated!
    EXPECT_GT(masks->lastConfidence(), 0.70);

    // Single-step `Ctrl+Z` undoes the entire multi-frame tracking run cleanly; `Ctrl+Y` restores it!
    proj->undo();
    EXPECT_FALSE(masks->isMaskChannelAnimated(0));
    proj->redo();
    EXPECT_TRUE(masks->isMaskChannelAnimated(0));

    // 4. Track Forward targeting the attached `V2` Sticker clip (`trackerTargetMode = 1`)!
    pb->seekSeconds(0.0);
    masks->setTrackerRoiNorm((96.0 - 26.0) / 320.0, (90.0 - 26.0) / 180.0, 52.0 / 320.0, 52.0 / 180.0);
    masks->setTrackerTargetMode(1); // Attach Clip
    masks->setAttachedClipId(stickerClipId);
    ASSERT_TRUE(masks->startTrackForward());
    ASSERT_TRUE(pumpUntil([&]() { return !masks->isTracking(); }, 8000));

    // Select Sticker clip -> verify tracked `PositionX` keyframes moved it right (`+114 / 320 = +0.35625` canvas units)!
    tl->selectClip(stickerClipId);
    pb->seekSeconds(19.0 / 30.0);
    EXPECT_NEAR(workspace.inspector()->posX(), 114.0 / 320.0, 0.015);
    EXPECT_TRUE(findClipMapById(stickerClipId).value(QStringLiteral("hasKeyframes")).toBool());

    // Single-step `Ctrl+Z` reverts attached Sticker clip's tracked keyframes cleanly!
    proj->undo();
    EXPECT_NEAR(workspace.inspector()->posX(), 0.0, 1e-4);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest,
       AudioMixerControllerStripsEqPresetsLiveMetersIdleTimerAndUndoRedoWorkflow) {
    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();
    auto* tl = workspace.timeline();
    auto* pb = workspace.playback();
    auto* mixer = workspace.audioMixer();

    proj->newProject(QStringLiteral("Pro Audio Mixer Project"));
    EXPECT_FALSE(mixer->panelVisible());

    const auto avPath = createSyntheticHdAvFixture("mixer_tone_clip.mkv", 36);
    bin->importFilePaths({toQString(avPath)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 1 && !bin->busyImporting(); }));

    const QString assetId = bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QString(), 0.0));

    // Open Mixer panel -> exposes Audio track `A1` + `MASTER`
    mixer->togglePanel();
    EXPECT_TRUE(mixer->panelVisible());

    const QVariantList stripList = mixer->strips();
    ASSERT_GE(stripList.size(), 2);
    const QString a1BusId = stripList.first().toMap().value(QStringLiteral("busId")).toString();
    const QString masterId = stripList.last().toMap().value(QStringLiteral("busId")).toString();
    EXPECT_FALSE(a1BusId.isEmpty());
    EXPECT_EQ(masterId, AudioMixerController::masterBusIdString());

    // 1. Select `A1`, coalesce an interactive EQ node drag (`beginStripDrag` .. `endStripDrag`)
    mixer->selectBus(a1BusId);
    EXPECT_FALSE(mixer->isMasterSelected());
    EXPECT_EQ(mixer->eqBands().size(), 5);
    EXPECT_EQ(mixer->eqCurveSamples().size(), 96);

    mixer->beginStripDrag();
    ASSERT_TRUE(mixer->setEqBandFreqGain(2, 1200.0, 3.0));
    ASSERT_TRUE(mixer->setEqBandFreqGain(2, 2400.0, 6.5));
    mixer->endStripDrag();
    EXPECT_NEAR(mixer->bandFreqHz(), 2400.0, 1e-3);
    EXPECT_NEAR(mixer->bandGainDb(), 6.5, 1e-3);

    // Single `undo()` reverts the entire coalesced EQ drag back to `0.0 dB`!
    proj->undo();
    EXPECT_NEAR(mixer->bandGainDb(), 0.0, 1e-3);
    proj->redo();
    EXPECT_NEAR(mixer->bandGainDb(), 6.5, 1e-3);

    // 2. Apply `"voice_clarity"` preset on `A1`, enable Spectral Denoise, and configure Master Limiter
    ASSERT_TRUE(mixer->applyPreset(QStringLiteral("voice_clarity")));
    EXPECT_TRUE(mixer->compEnabled());
    EXPECT_TRUE(mixer->limiterEnabled());

    mixer->setDenoiseMode(static_cast<int>(core::NoiseReductionMode::Spectral));
    mixer->setDenoiseStrength(0.60);
    EXPECT_EQ(mixer->denoiseMode(), static_cast<int>(core::NoiseReductionMode::Spectral));
    EXPECT_EQ(mixer->denoiseModelFileName(), QStringLiteral("Built-in Spectral Noise Reduction"));
    EXPECT_NEAR(mixer->denoiseStrength(), 0.60, 1e-4);

    mixer->selectBus(masterId);
    EXPECT_TRUE(mixer->isMasterSelected());
    ASSERT_TRUE(mixer->applyPreset(QStringLiteral("broadcast_14_lufs")));
    mixer->setLimiterCeilingDb(-1.5);
    EXPECT_NEAR(mixer->limiterCeilingDb(), -1.5, 1e-4);

    // 3. Wait for background `AudioPrefetchWorker` to mix frames through DSP & poll live meters!
    pb->seekSeconds(0.0);
    ASSERT_TRUE(pumpUntil([&]() {
        mixer->refreshMetersNow();
        return mixer->masterPeakLeftDb() > -60.0;
    }, 4000));
    EXPECT_GT(mixer->masterRmsLeftDb(), -60.0);
    EXPECT_GT(mixer->masterMomentaryLufs(), -60.0);

    // Undo Master ceiling + preset cleanly
    proj->undo(); // Undo limiterCeilingDb(-1.5) -> back to preset's -1.0 dB
    EXPECT_NEAR(mixer->limiterCeilingDb(), -1.0, 1e-4);
    proj->undo(); // Undo Master broadcast_14_lufs preset
    EXPECT_FALSE(mixer->compEnabled());

    mixer->setPanelVisible(false);
    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest,
       PrecisionCanvasFlipClipboardDuplicateGroupAndCoverExportEndToEndWorkflow) {
    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();
    auto* tl = workspace.timeline();
    auto* insp = workspace.inspector();
    auto* pb = workspace.playback();
    auto* exp = workspace.exporter();

    proj->newProject(QStringLiteral("Canvas & Precision Workflow"));
    const auto avPath = createSyntheticHdAvFixture("precision_canvas_clip.mkv", 30);
    bin->importFilePaths({toQString(avPath)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 1 && !bin->busyImporting(); }));

    const QString assetId = bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QString(), 0.0));
    const QString clip1Id = tl->selectedClipId();
    ASSERT_FALSE(clip1Id.isEmpty());

    // 1. Flip Horizontal & Vertical via `InspectorModel` + Undo/Redo
    EXPECT_FALSE(insp->flipHorizontal());
    EXPECT_FALSE(insp->flipVertical());
    insp->toggleFlipHorizontal();
    insp->toggleFlipVertical();
    EXPECT_TRUE(insp->flipHorizontal());
    EXPECT_TRUE(insp->flipVertical());
    proj->undo();
    EXPECT_FALSE(insp->flipVertical());
    EXPECT_TRUE(insp->flipHorizontal());

    // 2. Duplicate (`Ctrl+D`) & Copy/Paste (`Ctrl+C` / `Ctrl+V`)
    ASSERT_TRUE(tl->duplicateSelectedClips());
    EXPECT_NEAR(tl->totalDurationSeconds(), 2.0, 0.05);
    const QStringList dupSel = tl->selectedClipIds();
    ASSERT_GE(dupSel.size(), 1);

    tl->selectClip(clip1Id);
    ASSERT_TRUE(tl->copySelectedClips());
    EXPECT_TRUE(tl->hasClipboard());
    pb->seekSeconds(2.0);
    ASSERT_TRUE(tl->pasteClipsAtPlayhead());
    EXPECT_NEAR(tl->totalDurationSeconds(), 3.0, 0.05);

    // 3. Multi-Clip Group (`Ctrl+G`) & Ungroup (`Ctrl+Shift+G`)
    QString secondVideoClipId;
    for (const QString& qid : dupSel) {
        if (qid.startsWith(QStringLiteral("clip_paste"))) {
            secondVideoClipId = qid;
            break;
        }
    }
    ASSERT_FALSE(secondVideoClipId.isEmpty());
    tl->selectClips({clip1Id, secondVideoClipId});
    EXPECT_TRUE(tl->canGroupSelection());
    ASSERT_TRUE(tl->groupSelectedClips());
    EXPECT_TRUE(tl->canUngroupSelection());
    ASSERT_TRUE(tl->ungroupSelectedClips());
    proj->undo(); // Re-groups via single Undo!
    EXPECT_TRUE(tl->canUngroupSelection());

    // 4. Canvas Aspect Switcher (`9:16 Vertical`), Custom W×H, Blur Backdrop & Cover Export!
    ASSERT_TRUE(proj->applyCanvasPreset(QStringLiteral("9x16_1080p")));
    EXPECT_EQ(proj->sequenceWidth(), 1080);
    EXPECT_EQ(proj->sequenceHeight(), 1920);
    EXPECT_EQ(proj->sequenceAspectLabel(), QStringLiteral("9:16"));
    EXPECT_NEAR(pb->sequenceAspectRatio(), 1080.0 / 1920.0, 1e-4);

    proj->setCanvasBackgroundMode(1); // BlurBackdrop
    proj->beginCanvasSettingsDrag();
    proj->setCanvasBlurStrength(0.45);
    proj->setCanvasBlurStrength(0.80);
    proj->endCanvasSettingsDrag();
    EXPECT_NEAR(proj->canvasBlurStrength(), 0.80, 1e-4);

    pb->seekSeconds(0.5);
    ASSERT_TRUE(exp->setCoverFrameAtPlayhead());
    EXPECT_TRUE(proj->hasCoverFrame());
    EXPECT_NEAR(proj->coverFrameSeconds(), 0.5, 0.05);

    const auto coverPngPath = appDataDir_ / "studio_cover_9x16.png";
    ASSERT_TRUE(exp->exportCoverImage(toQString(coverPngPath)));
    ASSERT_TRUE(std::filesystem::exists(coverPngPath));

    const QImage savedCover(toQString(coverPngPath));
    ASSERT_FALSE(savedCover.isNull());
    EXPECT_EQ(savedCover.width(), 1080);
    EXPECT_EQ(savedCover.height(), 1920);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest,
       VfxChromaKeyEyedropperMotionBlurSceneSplitStabilizeAndOpticalFlowWorkflow) {
    AppWorkspace workspace(appDataDir_);
    auto* proj = workspace.project();
    auto* bin = workspace.mediaBin();
    auto* tl = workspace.timeline();
    auto* insp = workspace.inspector();
    auto* pb = workspace.playback();
    auto* vfx = workspace.vfx();

    proj->newProject(QStringLiteral("Pro VFX & Stabilization Studio"));

    // Build a 3-scene synthetic MKV (`36` frames @ `30 fps`):
    //   - Frames `0..11`:  Pure vivid green screen (`Y=148, Cb=44, Cr=24`)
    //   - Frames `12..23`: Bright textured scene (`cut 1` at `0.40s`)
    //   - Frames `24..35`: Dark bottom-lit scene (`cut 2` at `0.80s`)
    const auto vfxMkvPath = appDataDir_ / "vfx_multiscene_green.mkv";
    {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = 240;
        cfg.height = 136;
        cfg.timeBase = AVRational{1, 30};
        cfg.nominalFps = AVRational{30, 1};
        cfg.customLumaGenerator = [](std::size_t idx, int w, int h, std::uint8_t* planeY, int strideY) {
            for (int y = 0; y < h; ++y) {
                std::uint8_t* row = planeY + y * strideY;
                for (int x = 0; x < w; ++x) {
                    if (idx < 12U) {
                        row[x] = 148U;
                    } else if (idx < 24U) {
                        const bool chk = (((x / 16) + (y / 16)) % 2) == 0;
                        row[x] = chk ? 228U : 165U;
                    } else {
                        const int shift = (idx % 2U == 0U) ? 4 : -4;
                        const bool box = std::abs(x - (w / 2 + shift)) < 28 &&
                                         std::abs(y - (h / 2 - shift)) < 22;
                        row[x] = box ? 215U : 30U;
                    }
                }
            }
        };
        std::vector<media::test::SyntheticFrameSpec> specs;
        for (int i = 0; i < 36; ++i) {
            if (i < 12) {
                specs.push_back({i, 1, 148, 44, 24, false}); // Vivid studio green!
            } else {
                specs.push_back({i, 1, 128, 128, 128, false});
            }
        }
        ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(vfxMkvPath, cfg, specs));
    }

    bin->importFilePaths({toQString(vfxMkvPath)});
    ASSERT_TRUE(pumpUntil([&]() { return bin->rowCount() == 1 && !bin->busyImporting(); }));

    const QString assetId = bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_TRUE(tl->addAssetToTimeline(assetId, QString(), 0.0));
    const QString clipId = tl->selectedClipId();
    ASSERT_FALSE(clipId.isEmpty());
    pb->seekSeconds(0.05); // Inside Scene 1 (green screen)

    // 1. Viewport Chroma Key Eyedropper + Inspector Chroma Key controls
    vfx->setEyedropperActive(true);
    EXPECT_TRUE(vfx->eyedropperActive());
    ASSERT_TRUE(vfx->pickChromaKeyFromViewport(200.0, 110.0, 400.0, 220.0, 12.0))
        << vfx->vfxStatusText().toStdString();
    EXPECT_FALSE(vfx->eyedropperActive());
    EXPECT_TRUE(insp->chromaKeyEnabled());

    const QColor pickedKey(insp->chromaKeyColor());
    ASSERT_TRUE(pickedKey.isValid());
    EXPECT_GT(pickedKey.green(), pickedKey.red() + 100);
    EXPECT_GT(pickedKey.green(), pickedKey.blue() + 100);

    insp->setChromaKeySimilarity(0.32);
    insp->setChromaKeySpill(0.75);
    EXPECT_NEAR(insp->chromaKeySimilarity(), 0.32, 1e-4);
    EXPECT_NEAR(insp->chromaKeySpill(), 0.75, 1e-4);

    // 2. Motion Blur & Smooth Slow-Motion Optical Flow controls
    insp->setMotionBlurEnabled(true);
    insp->setMotionBlurShutterAngle(270.0);
    insp->setMotionBlurSamples(12);
    EXPECT_TRUE(insp->motionBlurEnabled());
    EXPECT_NEAR(insp->motionBlurShutterAngle(), 270.0, 1e-4);
    EXPECT_EQ(insp->motionBlurSamples(), 12);

    insp->setFrameBlendMode(static_cast<int>(core::FrameBlendMode::OpticalFlow));
    EXPECT_EQ(insp->frameBlendMode(), static_cast<int>(core::FrameBlendMode::OpticalFlow));

    // 3. Off-thread Auto Scene Cut Detection + single-step `Ctrl+Z` undo!
    vfx->setSceneThreshold(0.28);
    ASSERT_TRUE(vfx->detectAndSplitScenesOnSelectedClip());
    ASSERT_TRUE(pumpUntil([&]() { return !vfx->isDetectingScenes(); }, 6000));
    EXPECT_EQ(vfx->lastDetectedCutCount(), 2);
    EXPECT_EQ(proj->activeSequence()->tracks[0].clips.size(), 3U);

    // Single `Ctrl+Z` restores the unsplit clip cleanly!
    proj->undo();
    EXPECT_EQ(proj->activeSequence()->tracks[0].clips.size(), 1U);
    tl->selectClip(clipId);

    // 4. Off-thread Video Stabilization + coalesced Smoothness slider drag!
    ASSERT_TRUE(vfx->analyzeAndStabilizeSelectedClip());
    ASSERT_TRUE(pumpUntil([&]() { return !vfx->isStabilizing(); }, 8000));
    EXPECT_TRUE(vfx->clipHasStabilizationData());
    EXPECT_TRUE(vfx->clipStabilized());

    vfx->beginStabilizationDrag();
    vfx->setStabilizationSmoothness(0.40);
    vfx->setStabilizationSmoothness(0.85);
    vfx->endStabilizationDrag();
    EXPECT_NEAR(vfx->stabilizationSmoothness(), 0.85, 1e-4);

    proj->undo(); // Single undo reverts the coalesced Smoothness drag!
    EXPECT_NEAR(vfx->stabilizationSmoothness(), 0.50, 1e-4);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, VideoFxControllerFiltersCatalogStacksReordersCoalescesAndUndoesCleanly) {
    AppWorkspace workspace(appDataDir_);

    auto* proj = workspace.project();
    auto* tl = workspace.timeline();
    auto* vfx = workspace.vfx();

    // 1. Catalog category & keyword search filtering across all 30 procedural Video FX
    EXPECT_EQ(vfx->videoFxCategories().size(), 10);
    EXPECT_EQ(vfx->filteredVideoFx().size(), 30);

    vfx->setVideoFxCategoryFilter(QStringLiteral("Trending"));
    const QVariantList trending = vfx->filteredVideoFx();
    EXPECT_GE(trending.size(), 10);
    EXPECT_LT(trending.size(), 30);
    for (const QVariant& v : trending) {
        EXPECT_TRUE(v.toMap().value(QStringLiteral("isTrending")).toBool());
    }

    vfx->setVideoFxCategoryFilter(QStringLiteral("Glitch"));
    EXPECT_EQ(vfx->filteredVideoFx().size(), 5);

    vfx->setVideoFxCategoryFilter(QStringLiteral("Cinematic"));
    EXPECT_EQ(vfx->filteredVideoFx().size(), 2);

    vfx->setVideoFxCategoryFilter(QStringLiteral("Particles"));
    EXPECT_EQ(vfx->filteredVideoFx().size(), 6);

    vfx->setVideoFxCategoryFilter(QStringLiteral("All"));
    vfx->setVideoFxSearchQuery(QStringLiteral("inferno"));
    ASSERT_EQ(vfx->filteredVideoFx().size(), 1);
    EXPECT_EQ(vfx->filteredVideoFx().first().toMap().value(QStringLiteral("id")).toString(),
              QStringLiteral("fire_flames"));

    vfx->setVideoFxSearchQuery(QStringLiteral("anamorphic"));
    ASSERT_EQ(vfx->filteredVideoFx().size(), 1);
    EXPECT_EQ(vfx->filteredVideoFx().first().toMap().value(QStringLiteral("id")).toString(),
              QStringLiteral("anamorphic_flare"));

    vfx->setVideoFxSearchQuery(QString());
    EXPECT_EQ(vfx->filteredVideoFx().size(), 30);

    // 2. Add visual clip (Adjustment Layer) & stack 3 Video FX
    EXPECT_FALSE(vfx->canApplyVideoFx());
    ASSERT_FALSE(tl->insertAdjustmentLayer(3.0).isEmpty());
    EXPECT_FALSE(tl->selectedClipId().isEmpty());
    EXPECT_TRUE(vfx->hasSelectedVisualClip());
    EXPECT_TRUE(vfx->canApplyVideoFx());

    const QString idVhs = vfx->addVideoFx(QStringLiteral("vhs_tape"));
    const QString idRgb = vfx->addVideoFx(QStringLiteral("rgb_split"));
    const QString idLeak = vfx->addVideoFx(QStringLiteral("light_leak"));
    ASSERT_FALSE(idVhs.isEmpty());
    ASSERT_FALSE(idRgb.isEmpty());
    ASSERT_FALSE(idLeak.isEmpty());
    EXPECT_EQ(vfx->activeClipVideoFxCount(), 3);

    // Verify TimelineTrackModel exposes `videoFxCount` and `videoFxSummary` for hover tooltip
    {
        auto* trackModel = tl->trackModel();
        bool checkedClip = false;
        for (int row = 0; row < trackModel->rowCount(); ++row) {
            const QModelIndex idx = trackModel->index(row, 0);
            const QVariantList clips =
                trackModel->data(idx, TimelineTrackModel::VisibleClipsRole).toList();
            for (const QVariant& cv : clips) {
                const QVariantMap cm = cv.toMap();
                if (cm.value(QStringLiteral("clipId")).toString() == tl->selectedClipId()) {
                    EXPECT_EQ(cm.value(QStringLiteral("videoFxCount")).toInt(), 3);
                    EXPECT_EQ(cm.value(QStringLiteral("videoFxSummary")).toString(),
                              QStringLiteral("VHS Tape, RGB Split, Warm Light Leak"));
                    checkedClip = true;
                }
            }
        }
        EXPECT_TRUE(checkedClip);
    }

    // 3. Reorder (`light_leak` up twice to index 0), toggle bypass, & coalesced slider drag
    ASSERT_TRUE(vfx->moveVideoFxUp(idLeak));
    ASSERT_TRUE(vfx->moveVideoFxUp(idLeak));
    {
        const QVariantList st = vfx->activeClipVideoFxStack();
        ASSERT_EQ(st.size(), 3);
        EXPECT_EQ(st[0].toMap().value(QStringLiteral("fxId")).toString(),
                  QStringLiteral("light_leak"));
        EXPECT_EQ(st[1].toMap().value(QStringLiteral("fxId")).toString(),
                  QStringLiteral("vhs_tape"));
        EXPECT_EQ(st[2].toMap().value(QStringLiteral("fxId")).toString(),
                  QStringLiteral("rgb_split"));
    }

    // Coalesced Intensity drag on `rgb_split` = 1 Ctrl+Z step!
    vfx->beginVideoFxDrag();
    ASSERT_TRUE(vfx->setVideoFxIntensity(idRgb, 0.25));
    ASSERT_TRUE(vfx->setVideoFxIntensity(idRgb, 0.55));
    ASSERT_TRUE(vfx->setVideoFxIntensity(idRgb, 0.90));
    vfx->endVideoFxDrag();
    EXPECT_NEAR(
        vfx->activeClipVideoFxStack()[2].toMap().value(QStringLiteral("intensity")).toDouble(),
        0.90,
        1e-4);

    proj->undo(); // Reverts all 3 drag updates in one step!
    EXPECT_NEAR(
        vfx->activeClipVideoFxStack()[2].toMap().value(QStringLiteral("intensity")).toDouble(),
        0.65,
        1e-4);

    // Toggle bypass & Remove + Undo/Redo round-trip
    ASSERT_TRUE(vfx->setVideoFxEnabled(idVhs, false));
    EXPECT_FALSE(vfx->activeClipVideoFxStack()[1].toMap().value(QStringLiteral("enabled")).toBool());

    ASSERT_TRUE(vfx->removeVideoFx(idVhs));
    EXPECT_EQ(vfx->activeClipVideoFxCount(), 2);

    proj->undo(); // Restores `vhs_tape`
    EXPECT_EQ(vfx->activeClipVideoFxCount(), 3);
    proj->redo(); // Re-removes `vhs_tape`
    EXPECT_EQ(vfx->activeClipVideoFxCount(), 2);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest,
       UniversalClipAnimation3DPerspectiveMotionPathAndStickersWorkflow) {
    AppWorkspace workspace(appDataDir_);

    auto* proj = workspace.project();
    auto* tl = workspace.timeline();
    auto* insp = workspace.inspector();
    auto* pb = workspace.playback();

    // 1. Expanded Stickers & Elements browser filtering by category and words
    EXPECT_GE(tl->builtInStickers().size(), 80);
    EXPECT_EQ(tl->queryBuiltInStickers(QStringLiteral("All")).size(), tl->builtInStickers().size());
    EXPECT_EQ(tl->queryBuiltInStickers(QStringLiteral("Animated")).size(), 20);
    qsizetype inCategories = 0;
    for (const char* category : {"Social", "Love", "Celebration", "Business", "Fun", "Elements"}) {
        const auto count = tl->queryBuiltInStickers(QString::fromLatin1(category)).size();
        EXPECT_GE(count, 5) << category;
        inCategories += count;
    }
    EXPECT_EQ(inCategories, tl->builtInStickers().size());
    for (const QVariant& sticker : tl->builtInStickers()) { // Each one has a drawing for its card
        EXPECT_FALSE(sticker.toMap().value(QStringLiteral("svgUrl")).toString().isEmpty())
            << sticker.toMap().value(QStringLiteral("id")).toString().toStdString();
    }
    EXPECT_EQ(tl->queryBuiltInStickers(QStringLiteral("All"), QStringLiteral("wedding gold")).size(), 2);
    EXPECT_TRUE(tl->queryBuiltInStickers(QStringLiteral("All"), QStringLiteral("zebra")).isEmpty());

    // 2. Import synthetic video clip & verify universal In/Out/Combo animations + 3D perspective
    const auto videoPath = createSyntheticHdAvFixture("anim_3d_workflow.mkv", 60);
    workspace.mediaBin()->importFilePaths({toQString(videoPath)});
    ASSERT_TRUE(pumpUntil([&]() {
        return workspace.mediaBin()->rowCount() == 1 && !workspace.mediaBin()->busyImporting();
    }));
    const QString aid =
        workspace.mediaBin()->data(workspace.mediaBin()->index(0, 0), MediaBinModel::AssetIdRole).toString();
    ASSERT_FALSE(aid.isEmpty());
    ASSERT_TRUE(tl->addAssetToTimeline(aid, QString(), 0.0));
    ASSERT_TRUE(insp->isVisualClip());
    EXPECT_FALSE(insp->isTextClip());

    // Non-text visual clip exposes 18 In/Out presets (Typewriter filtered out) & 14 Combo presets
    EXPECT_EQ(insp->inOutAnimationPresets().size(), 18);
    EXPECT_EQ(insp->comboAnimationPresets().size(), 14);

    insp->setInAnimationType(10);  // `BounceIn`
    insp->setOutAnimationType(9);  // `ZoomOut`
    insp->setLoopAnimationType(5); // `CameraSway`
    EXPECT_EQ(insp->inAnimationType(), 10);
    EXPECT_EQ(insp->outAnimationType(), 9);
    EXPECT_EQ(insp->loopAnimationType(), 5);
    EXPECT_TRUE(insp->hasActiveClipAnimation());

    // Coalesced animation intensity slider drag = 1 Ctrl+Z step!
    insp->beginAnimDrag();
    insp->setInAnimationIntensity(0.40);
    insp->setInAnimationIntensity(0.65);
    insp->setInAnimationIntensity(0.80);
    insp->endAnimDrag();
    EXPECT_NEAR(insp->inAnimationIntensity(), 0.80, 1e-4);
    proj->undo();
    EXPECT_NEAR(insp->inAnimationIntensity(), 1.0, 1e-4);

    // 3D Camera & Perspective quick preset + tilt sliders
    ASSERT_TRUE(insp->applyQuick3DPreset(QStringLiteral("zoom_3d_in")));
    EXPECT_EQ(insp->loopAnimationType(), 12);
    insp->beginAnimDrag();
    insp->setRotateXDegrees(15.0);
    insp->setRotateXDegrees(24.0);
    insp->endAnimDrag();
    insp->setRotateYDegrees(-18.0);
    insp->setPerspectiveStrength(1.35);
    insp->setZDepthOffset(-0.20);
    EXPECT_TRUE(insp->has3DPerspective());
    EXPECT_NEAR(insp->rotateXDegrees(), 24.0, 1e-4);
    EXPECT_NEAR(insp->rotateYDegrees(), -18.0, 1e-4);
    EXPECT_NEAR(insp->perspectiveStrength(), 1.35, 1e-4);
    EXPECT_NEAR(insp->zDepthOffset(), -0.20, 1e-4);

    // 3. Custom Curved Spatial Motion Path on Viewport (`addMotionPathWaypointAtPlayhead` + coalesced drag!)
    pb->seekSeconds(0.0);
    ASSERT_TRUE(insp->addMotionPathWaypointAtPlayhead());
    EXPECT_EQ(insp->motionPathWaypointCount(), 1);
    EXPECT_FALSE(insp->hasMotionPath());

    pb->seekSeconds(1.0);
    insp->setPosX(0.15);
    insp->setPosY(-0.10);
    EXPECT_EQ(insp->motionPathWaypointCount(), 2);
    EXPECT_TRUE(insp->hasMotionPath());
    insp->setShowMotionPath(true);
    EXPECT_TRUE(insp->showMotionPath());

    const QVariantMap pathBefore = insp->computeViewportMotionPath(800.0, 450.0, 16.0);
    ASSERT_TRUE(pathBefore.value(QStringLiteral("visible")).toBool());
    const QVariantList wpsBefore = pathBefore.value(QStringLiteral("waypoints")).toList();
    ASSERT_EQ(wpsBefore.size(), 2);
    EXPECT_GE(pathBefore.value(QStringLiteral("curvePoints")).toList().size(), 16);

    const double wp1Vx = wpsBefore[1].toMap().value(QStringLiteral("x")).toDouble();
    const double wp1Vy = wpsBefore[1].toMap().value(QStringLiteral("y")).toDouble();
    EXPECT_EQ(insp->hitTestMotionPathWaypoint(wp1Vx, wp1Vy, 800.0, 450.0, 16.0), 1);

    // Drag waypoint 1 across 3 viewport coordinates -> coalesced into 1 Ctrl+Z step!
    insp->beginGizmoInteraction();
    ASSERT_TRUE(insp->dragMotionPathWaypoint(1, wp1Vx + 30.0, wp1Vy + 20.0, 800.0, 450.0, 16.0));
    ASSERT_TRUE(insp->dragMotionPathWaypoint(1, wp1Vx + 65.0, wp1Vy + 40.0, 800.0, 450.0, 16.0));
    ASSERT_TRUE(insp->dragMotionPathWaypoint(1, wp1Vx + 96.0, wp1Vy + 54.0, 800.0, 450.0, 16.0));

    EXPECT_GT(insp->posX(), 0.24);
    EXPECT_GT(insp->posY(), 0.01);

    // Single Ctrl+Z reverts the entire 3-step waypoint drag back to `(0.15, -0.10)`!
    proj->undo();
    EXPECT_NEAR(insp->posX(), 0.15, 1e-4);
    EXPECT_NEAR(insp->posY(), -0.10, 1e-4);

    workspace.shutdown();
}

// ---- Audio suite ------------------------------------------------------------------------------

const core::Track* trackNamed(AppWorkspace& workspace, std::string_view name) {
    for (const core::Track& t : workspace.project()->activeSequence()->tracks) {
        if (t.name == name) {
            return &t;
        }
    }
    return nullptr;
}

QString firstClipOf(AppWorkspace& workspace, core::TrackType type) {
    for (const core::Track& t : workspace.project()->activeSequence()->tracks) {
        if (t.type == type && !t.clips.empty()) {
            return QString::fromStdString(t.clips.front().id.value());
        }
    }
    return {};
}

bool waitForAudioJob(AppWorkspace& workspace) {
    return pumpUntil([&workspace] {
        return !workspace.audioStudio()->busy() && !workspace.mediaBin()->busyImporting();
    }, 60000);
}

TEST_F(AppMvpWorkflowTest, AudioLibraryAddsMusicAndEffectsAsSingleUndoSteps) {
    AppWorkspace workspace(appDataDir_);
    auto* studio = workspace.audioStudio();

    EXPECT_EQ(studio->libraryItems().size(), 20);
    studio->setSearchQuery(QStringLiteral("no such song"));
    EXPECT_TRUE(studio->libraryItems().isEmpty());
    studio->setSearchQuery({});
    studio->setLibraryCategory(QStringLiteral("Calm"));
    EXPECT_GT(studio->libraryItems().size(), 0);
    EXPECT_LT(studio->libraryItems().size(), 20);
    studio->setShowEffects(true);
    EXPECT_EQ(studio->libraryCategory(), QStringLiteral("All"));
    EXPECT_EQ(studio->libraryItems().size(), 40);

    const core::Project empty = workspace.project()->project();
    ASSERT_TRUE(studio->useAsBackground(QStringLiteral("music_after_dark")));
    ASSERT_TRUE(waitForAudioJob(workspace));
    ASSERT_FALSE(studio->statusIsError()) << studio->statusText().toStdString();
    const core::Track* music = trackNamed(workspace, core::kMusicTrackName);
    ASSERT_NE(music, nullptr);
    ASSERT_EQ(music->clips.size(), 1U);
    EXPECT_TRUE(music->channelStrip.ducking.enabled);
    EXPECT_TRUE(studio->timelineHasBeats());
    EXPECT_FALSE(studio->creditsText().isEmpty());
    ASSERT_EQ(studio->projectAudio().size(), 1);
    EXPECT_GT(studio->projectAudio().front().toMap().value(QStringLiteral("bpm")).toDouble(), 60.0);
    workspace.project()->undo(); // Media and clip together
    EXPECT_EQ(workspace.project()->project().assets, empty.assets);
    EXPECT_EQ(workspace.project()->project().sequences, empty.sequences);
    workspace.project()->redo();

    // The same effect twice is one media item with two clips
    for (const double at : {1.0, 3.0}) {
        ASSERT_TRUE(studio->insertSound(QStringLiteral("sfx_whoosh_fast"), at));
        ASSERT_TRUE(waitForAudioJob(workspace));
        ASSERT_FALSE(studio->statusIsError()) << studio->statusText().toStdString();
    }
    const core::Track* effects = trackNamed(workspace, core::kSoundEffectsTrackName);
    ASSERT_NE(effects, nullptr);
    ASSERT_EQ(effects->clips.size(), 2U);
    EXPECT_NEAR(effects->clips[1].timelineStart.toSecondsDouble(), 3.0, 0.02);
    EXPECT_EQ(workspace.project()->project().assets.size(), 2U);

    // Beats and credits are saved with the project
    const QString file = toQString(tempRoot_ / "audio.cutpro");
    ASSERT_TRUE(workspace.project()->saveProjectAsPath(file));
    const auto assets = workspace.project()->project().assets;
    ASSERT_TRUE(workspace.project()->openProjectPath(file));
    for (const auto& [id, asset] : assets) {
        EXPECT_EQ(workspace.project()->project().assets.at(id).beats, asset.beats);
        EXPECT_EQ(workspace.project()->project().assets.at(id).licenseNote, asset.licenseNote);
    }
    EXPECT_FALSE(studio->insertSound(QStringLiteral("missing")));
    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, ClipAudioToolsEditDetachNormalizeMergeAndSave) {
    AppWorkspace workspace(appDataDir_);
    auto* studio = workspace.audioStudio();
    auto* timeline = workspace.timeline();
    workspace.mediaBin()->importFilePaths({toQString(createSyntheticHdAvFixture("talk.mkv", 60))});
    ASSERT_TRUE(waitForAudioJob(workspace));
    ASSERT_TRUE(timeline->addAssetToTimeline(workspace.mediaBin()->firstAssetId()));

    // The sound of a linked video is edited on its audio clip
    timeline->selectClip(firstClipOf(workspace, core::TrackType::Video));
    ASSERT_TRUE(studio->soundIsOnLinkedClip());
    EXPECT_FALSE(studio->hasSoundClip());
    ASSERT_TRUE(studio->selectLinkedAudio());
    ASSERT_TRUE(studio->hasSoundClip());

    // Every control reaches the clip, and one slider drag is one undo step
    const core::Project plain = workspace.project()->project();
    for (const auto& [key, value] : std::vector<std::pair<const char*, QVariant>>{
             {"stem", 1}, {"stemStrength", 0.5}, {"denoiseOn", true}, {"denoiseStrength", 0.75},
             {"enhanceOn", true}, {"enhanceAmount", 0.25}, {"character", 5}, {"pitch", -3.0},
             {"voiceMix", 0.5}, {"bass", 2.0}, {"mid", -2.0}, {"treble", 4.0}}) {
        EXPECT_TRUE(studio->setVoice(QLatin1String(key), value)) << key;
        EXPECT_EQ(studio->voice().value(QLatin1String(key)).toDouble(), value.toDouble()) << key;
        workspace.project()->undo();
        EXPECT_EQ(workspace.project()->project().sequences, plain.sequences) << key;
    }
    EXPECT_FALSE(studio->setVoice(QStringLiteral("unknown"), 1));
    studio->beginVoiceDrag();
    for (const double v : {1.0, 2.0, 3.0}) {
        ASSERT_TRUE(studio->setVoice(QStringLiteral("bass"), v));
    }
    workspace.project()->undo();
    EXPECT_EQ(workspace.project()->project().sequences, plain.sequences);

    // Normalizing twice changes nothing: the measurement ignores the gain already applied
    ASSERT_TRUE(studio->normalizeSelected(-23.0));
    ASSERT_TRUE(waitForAudioJob(workspace));
    ASSERT_FALSE(studio->statusIsError()) << studio->statusText().toStdString();
    EXPECT_TRUE(studio->voice().value(QStringLiteral("normalized")).toBool());
    const QString loudness = studio->loudnessText();
    ASSERT_TRUE(studio->normalizeSelected(-23.0));
    ASSERT_TRUE(waitForAudioJob(workspace));
    EXPECT_EQ(studio->loudnessText(), loudness);
    EXPECT_TRUE(studio->clearNormalization());
    EXPECT_TRUE(studio->loudnessText().isEmpty());

    ASSERT_TRUE(studio->canDetach());
    ASSERT_TRUE(studio->detachSelectedAudio());
    timeline->selectClip(firstClipOf(workspace, core::TrackType::Video));
    EXPECT_FALSE(studio->soundIsOnLinkedClip());
    EXPECT_FALSE(studio->canDetach());

    // Merge the sound with an effect
    ASSERT_TRUE(studio->insertSound(QStringLiteral("sfx_whoosh_fast"), 0.5));
    ASSERT_TRUE(waitForAudioJob(workspace));
    QStringList sounds;
    for (const core::Track& t : workspace.project()->activeSequence()->tracks) {
        for (const core::Clip& c : t.clips) {
            if (t.type == core::TrackType::Audio) {
                sounds.push_back(QString::fromStdString(c.id.value()));
            }
        }
    }
    ASSERT_EQ(sounds.size(), 2);
    timeline->selectClips(sounds);
    ASSERT_EQ(studio->mergeableCount(), 2);
    const core::Project separate = workspace.project()->project();
    ASSERT_TRUE(studio->mergeSelectedAudio());
    ASSERT_TRUE(waitForAudioJob(workspace));
    ASSERT_FALSE(studio->statusIsError()) << studio->statusText().toStdString();
    timeline->selectClip(firstClipOf(workspace, core::TrackType::Audio));
    EXPECT_EQ(studio->mergeableCount(), 1);
    EXPECT_EQ(workspace.project()->project().assets.size(), separate.assets.size() + 1U);

    // Saving gives a playable file of the clip's length; silence has no beat to find
    const std::filesystem::path wav = tempRoot_ / "saved.wav";
    ASSERT_TRUE(studio->saveSelectedSound(QUrl::fromLocalFile(toQString(wav))));
    ASSERT_TRUE(waitForAudioJob(workspace));
    const auto saved = media::MediaProber::probeFile(wav);
    ASSERT_TRUE(saved.hasValue()) << saved.error().message;
    EXPECT_NEAR(saved->asset.duration.toSecondsDouble(), 2.0, 0.05);

    workspace.project()->undo();
    EXPECT_EQ(workspace.project()->project().sequences, separate.sequences);
    EXPECT_EQ(workspace.project()->project().assets.size(), separate.assets.size());

    // Only the sound of a video as its own media
    ASSERT_TRUE(studio->importSoundOf(QUrl::fromLocalFile(toQString(mediaDir_ / "talk.mkv"))));
    ASSERT_TRUE(waitForAudioJob(workspace));
    EXPECT_FALSE(studio->statusIsError()) << studio->statusText().toStdString();
    EXPECT_EQ(workspace.project()->project().assets.size(), separate.assets.size() + 1U);
    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, BeatsCutAndFitClips) {
    AppWorkspace workspace(appDataDir_);
    auto* studio = workspace.audioStudio();
    auto* timeline = workspace.timeline();
    workspace.mediaBin()->importFilePaths({toQString(createSyntheticHdAvFixture("shot.mkv", 90))});
    ASSERT_TRUE(waitForAudioJob(workspace));
    ASSERT_TRUE(timeline->addAssetToTimeline(workspace.mediaBin()->firstAssetId()));
    ASSERT_TRUE(studio->insertSound(QStringLiteral("music_after_dark"), 0.0));
    ASSERT_TRUE(waitForAudioJob(workspace));

    const core::Track* music = trackNamed(workspace, core::kMusicTrackName);
    ASSERT_NE(music, nullptr);
    timeline->selectClip(QString::fromStdString(music->clips.front().id.value()));
    EXPECT_NEAR(studio->beatBpm(), 140.0, 0.01);
    ASSERT_TRUE(studio->clearBeats());
    EXPECT_EQ(studio->beatCount(), 0);
    ASSERT_TRUE(studio->findBeats());
    ASSERT_TRUE(waitForAudioJob(workspace));
    ASSERT_FALSE(studio->statusIsError()) << studio->statusText().toStdString();
    EXPECT_NEAR(studio->beatBpm(), 140.0, 2.0);
    EXPECT_FALSE(studio->tapBeat()) << "Taps only count during playback";

    timeline->selectClip(firstClipOf(workspace, core::TrackType::Video));
    const core::Project uncut = workspace.project()->project();
    ASSERT_TRUE(studio->cutAtBeats(2)) << studio->statusText().toStdString(); // 3 s, a cut each 0.857 s
    std::vector<core::Clip> pieces;
    QStringList ids;
    for (const core::Track& t : workspace.project()->activeSequence()->tracks) {
        if (t.type == core::TrackType::Video && !t.clips.empty()) {
            pieces = t.clips;
        }
    }
    ASSERT_EQ(pieces.size(), 4U);
    EXPECT_NEAR(pieces[1].timelineStart.toSecondsDouble(), 0.857, 0.04);
    workspace.project()->undo();
    EXPECT_EQ(workspace.project()->project().sequences, uncut.sequences);

    timeline->selectClip(firstClipOf(workspace, core::TrackType::Video));
    ASSERT_TRUE(studio->fitClipsToBeats(4)) << studio->statusText().toStdString();
    const auto loc = core::findClipInSequence(
        *workspace.project()->activeSequence(),
        core::ClipId{firstClipOf(workspace, core::TrackType::Video).toStdString()});
    ASSERT_TRUE(loc.has_value());
    const core::Clip& fitted =
        workspace.project()->activeSequence()->tracks[loc->trackIndex].clips[loc->clipIndex];
    EXPECT_NEAR(fitted.duration.toSecondsDouble(), 1.714, 0.04);
    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, VoiceoverRecordingLandsAtThePlayhead) {
    AppWorkspace workspace(appDataDir_);
    auto* studio = workspace.audioStudio();
    studio->setPlayWhileRecording(false);
    workspace.mediaBin()->importFilePaths({toQString(createSyntheticHdAvFixture("base.mkv", 60))});
    ASSERT_TRUE(waitForAudioJob(workspace));
    ASSERT_TRUE(workspace.timeline()->addAssetToTimeline(workspace.mediaBin()->firstAssetId()));
    workspace.playback()->seekSeconds(1.0);

    audio::VoiceRecorder* recorder = nullptr;
    std::filesystem::path takeFile;
    studio->setRecorderStart([&](audio::VoiceRecorder& r, const std::filesystem::path& file, const std::string&) {
        recorder = &r;
        takeFile = file;
        return r.startWithoutDevice(file);
    });
    const auto record = [&] {
        EXPECT_TRUE(studio->startRecording());
        EXPECT_FALSE(studio->startRecording()) << "One take at a time";
        EXPECT_TRUE(pumpUntil([&] { return studio->recordState() == 2; }));
        std::vector<float> block(960U * 2U, 0.25f);
        for (int i = 0; i < 25; ++i) { // 0.5 s
            recorder->captureCallback(block.data(), 960U);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        EXPECT_NEAR(studio->recordSeconds(), 0.5, 1e-6);
        EXPECT_TRUE(pumpUntil([&] { return studio->recordLevel() > 0.2; }));
    };
    const auto idle = [&] { return studio->recordState() == 0; };

    record();
    studio->stopRecording();
    ASSERT_TRUE(pumpUntil(idle));
    ASSERT_TRUE(waitForAudioJob(workspace));
    ASSERT_FALSE(studio->statusIsError()) << studio->statusText().toStdString();
    const core::Track* voice = trackNamed(workspace, core::kVoiceoverTrackName);
    ASSERT_NE(voice, nullptr);
    ASSERT_EQ(voice->clips.size(), 1U);
    EXPECT_NEAR(voice->clips[0].timelineStart.toSecondsDouble(), 1.0, 0.04);
    EXPECT_NEAR(voice->clips[0].duration.toSecondsDouble(), 0.5, 0.04);

    // A discarded take leaves neither a file nor a clip
    record();
    studio->cancelRecording();
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_FALSE(std::filesystem::exists(takeFile));
    EXPECT_EQ(trackNamed(workspace, core::kVoiceoverTrackName)->clips.size(), 1U);

    // No microphone: a message, and the recorder is ready again
    studio->setRecorderStart([](audio::VoiceRecorder&, const std::filesystem::path&, const std::string&) {
        return core::Result<void>(core::Err(core::ErrorCode::IoError, "No microphone found"));
    });
    ASSERT_TRUE(studio->startRecording());
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_TRUE(studio->statusIsError());
    EXPECT_EQ(studio->statusText(), QStringLiteral("No microphone found"));
    workspace.shutdown();
}

// ---- Captions, transcript, translation and speech ---------------------------------------------

// Hears the same words whatever the sound is, and remembers how it was asked.
struct ScriptedRecognizer final : ai::ITranscriptionBackend {
    std::vector<ai::RawWhisperToken> tokens;
    ai::TranscriptionOptions lastOptions;
    std::size_t lastSampleCount = 0;

    core::Result<std::vector<ai::RawWhisperToken>> transcribe(const std::filesystem::path&,
                                                              std::span<const float> samples,
                                                              const ai::TranscriptionOptions& options,
                                                              ai::EphemeralModelManager&,
                                                              ai::TranscriptionProgressFn,
                                                              std::stop_token) override {
        lastOptions = options;
        lastSampleCount = samples.size();
        return tokens;
    }
};

struct UpperCaseTranslator final : ai::ITextTranslator {
    core::Result<std::vector<std::string>> translate(const ai::TranslationModel&,
                                                     const std::string& target,
                                                     const std::vector<std::string>& texts,
                                                     ai::EphemeralModelManager&,
                                                     std::function<void(double)>,
                                                     std::stop_token) override {
        std::vector<std::string> out;
        for (const std::string& t : texts) {
            out.push_back(target + QString::fromStdString(t).toUpper().toStdString());
        }
        return out;
    }
};

// Half a second per word, with word times
struct ToneSynthesizer final : ai::ISpeechSynthesizer {
    std::atomic<bool> hold{false};
    core::Result<std::vector<ai::SpeechVoice>> voices() override {
        return std::vector<ai::SpeechVoice>{{"v1", "Anna", "en-US", true}, {"v2", "Boris", "de-DE", false}};
    }
    core::Result<ai::SynthesizedSpeech> speak(std::string_view text, const ai::SpeechOptions& options) override {
        while (hold.load()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        ai::SynthesizedSpeech out;
        out.sampleRate = 16000;
        const auto words = QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size())).split(QLatin1Char(' '));
        const auto wordMs = static_cast<std::int64_t>(500.0 / options.rate);
        for (qsizetype i = 0; i < words.size(); ++i) {
            out.words.push_back(core::TimedWord{words[i].toStdString(), core::RationalTime{i * wordMs, core::Rational{1000, 1}},
                                                core::RationalTime{wordMs, core::Rational{1000, 1}}});
        }
        out.mono.assign(static_cast<std::size_t>(words.size() * wordMs * 16), 0.2f);
        return out;
    }
};

QVariant cueField(AppWorkspace& workspace, int row, const char* key) {
    return workspace.captions()->captionCues().value(row).toMap().value(QString::fromLatin1(key));
}

bool waitForCaptionJob(AppWorkspace& workspace) {
    return pumpUntil([&workspace] { return !workspace.captions()->busy() && !workspace.captions()->isTranscribing(); });
}

void writeText(const std::filesystem::path& file, const std::string& text) {
    std::ofstream(file, std::ios::binary) << text;
}

TEST_F(AppMvpWorkflowTest, CaptionsCanBeTypedRetimedAndHighlighted) {
    AppWorkspace workspace(appDataDir_);
    auto* caps = workspace.captions();
    auto* proj = workspace.project();
    auto* pb = workspace.playback();

    EXPECT_FALSE(caps->addCaption(QStringLiteral("  ")));
    ASSERT_TRUE(caps->addCaption(QStringLiteral("The new camera is here")));
    ASSERT_TRUE(caps->addCaption(QStringLiteral("Buy the camera today")));
    ASSERT_EQ(caps->cueCount(), 2);
    EXPECT_NEAR(pb->playheadSeconds(), 1.5, 0.05); // At the caption that was just added
    const QString first = cueField(workspace, 0, "clipId").toString();
    const QString second = cueField(workspace, 1, "clipId").toString();
    EXPECT_EQ(workspace.timeline()->selectedClipId(), second);

    ASSERT_TRUE(caps->updateCueTiming(second, 0.2, 9.0)); // Cannot run over the first one
    EXPECT_GE(cueField(workspace, 1, "startSec").toDouble(), cueField(workspace, 0, "endSec").toDouble() - 1e-6);
    ASSERT_TRUE(caps->shiftCaptions(1.0, false));
    EXPECT_NEAR(cueField(workspace, 0, "startSec").toDouble(), 1.0, 1e-6);
    pb->seekSeconds(2.0);
    ASSERT_TRUE(caps->moveFirstCueToPlayhead());
    EXPECT_NEAR(cueField(workspace, 0, "startSec").toDouble(), 2.0, 0.04);
    proj->undo();
    proj->undo();
    EXPECT_NEAR(cueField(workspace, 0, "startSec").toDouble(), 0.0, 1e-6);

    // Keywords follow the text and can be restyled
    ASSERT_TRUE(caps->setKeywords(QStringLiteral("camera, today")));
    EXPECT_EQ(caps->keywords(), QStringLiteral("camera, today"));
    caps->setKeywordColorHex(QStringLiteral("#38BDF8"));
    EXPECT_EQ(caps->keywordColorHex(), QStringLiteral("#38BDF8"));
    const QVariantList words = caps->cueWords(second);
    ASSERT_EQ(words.size(), 4);
    EXPECT_TRUE(words[2].toMap().value(QStringLiteral("emphasized")).toBool());
    const int globalIndex = words[0].toMap().value(QStringLiteral("index")).toInt();
    EXPECT_EQ(globalIndex, 5);
    ASSERT_TRUE(caps->setWordsHighlighted(globalIndex, globalIndex, true));
    EXPECT_EQ(caps->keywords(), QStringLiteral("camera, buy, today"));
    EXPECT_TRUE(caps->suggestedKeywords().contains(QStringLiteral("camera")));

    ASSERT_TRUE(caps->splitCueAtWord(globalIndex + 2));
    EXPECT_EQ(cueField(workspace, 1, "text").toString(), QStringLiteral("Buy the"));
    ASSERT_TRUE(caps->mergeCueWithNext(second));
    EXPECT_EQ(cueField(workspace, 1, "text").toString(), QStringLiteral("Buy the camera today"));
    ASSERT_TRUE(caps->regroup(1));
    EXPECT_EQ(caps->cueCount(), 9);
    proj->undo();
    EXPECT_EQ(caps->cueCount(), 2);
    ASSERT_TRUE(caps->setWordTiming(0, 0.0, 0.1));
    EXPECT_FALSE(caps->setWordTiming(99, 0.0, 0.1));
    EXPECT_FALSE(caps->mergeCueWithNext(second)); // Nothing after it

    // An edit elsewhere leaves the list, and with it the open text field, alone
    int rebuilt = 0;
    QObject::connect(caps, &CaptionController::cuesChanged, caps, [&rebuilt] { ++rebuilt; });
    ASSERT_TRUE(workspace.timeline()->toggleTrackMute(
        QString::fromStdString(workspace.project()->activeSequence()->tracks.back().id.value())));
    EXPECT_EQ(rebuilt, 0);
    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, DeletingTranscriptWordsCutsTheVideo) {
    AppWorkspace workspace(appDataDir_);
    auto* caps = workspace.captions();
    auto* bin = workspace.mediaBin();
    const auto file = createSyntheticHdAvFixture("talk.mkv", 150); // 5 s
    bin->importFilePaths({toQString(file)});
    ASSERT_TRUE(pumpUntil([&] { return bin->rowCount() == 1 && !bin->busyImporting(); }));
    ASSERT_TRUE(workspace.timeline()->addAssetToTimeline(
        bin->data(bin->index(0, 0), MediaBinModel::AssetIdRole).toString(), QString(), 0.0));

    auto recognizer = std::make_shared<ScriptedRecognizer>();
    caps->setTranscriptionBackendForTesting(recognizer);
    recognizer->tokens = {{" So", 0, 400, 1.0f, true}, {" um", 400, 1000}, {" hello", 1000, 1500}, {" world", 1500, 2000},
                          {" [Music]", 2000, 3500},    {" Goodbye", 4000, 4600}};
    ASSERT_TRUE(caps->startAutoCaptions());
    ASSERT_TRUE(waitForCaptionJob(workspace));
    ASSERT_EQ(caps->cueCount(), 2);
    EXPECT_EQ(caps->fillerCount(), 1);
    EXPECT_EQ(caps->pauseCount(1.0), 1);
    const double before = workspace.project()->snapshotPublisher().acquire()->totalDuration().toSecondsDouble();

    ASSERT_TRUE(caps->deleteFillers());
    EXPECT_EQ(cueField(workspace, 0, "text").toString(), QStringLiteral("So hello world"));
    ASSERT_TRUE(caps->deletePauses(1.0));
    ASSERT_TRUE(caps->deleteWords(0, 0));
    EXPECT_EQ(cueField(workspace, 0, "text").toString(), QStringLiteral("hello world"));
    EXPECT_NEAR(workspace.project()->snapshotPublisher().acquire()->totalDuration().toSecondsDouble(), before - 0.6 - 1.7 - 0.4, 0.1);
    EXPECT_FALSE(caps->deleteWords(50, 60));
    for (int i = 0; i < 3; ++i) workspace.project()->undo();
    EXPECT_NEAR(workspace.project()->snapshotPublisher().acquire()->totalDuration().toSecondsDouble(), before, 1e-6);

    // Own wording, times from the recognition
    writeText(tempRoot_ / "own.srt", "1\n00:00:03,000 --> 00:00:04,000\nHello, World!\n\n"
                                     "2\n00:00:04,100 --> 00:00:04,900\nGoodbye...\n");
    ASSERT_TRUE(caps->importSubtitlesPath(toQString(tempRoot_ / "own.srt")));
    ASSERT_TRUE(waitForCaptionJob(workspace));
    ASSERT_TRUE(caps->syncToSpeech());
    ASSERT_TRUE(waitForCaptionJob(workspace));
    EXPECT_EQ(cueField(workspace, 0, "text").toString(), QStringLiteral("Hello, World!"));
    EXPECT_NEAR(cueField(workspace, 0, "startSec").toDouble(), 1.0, 0.05);

    // Whisper's own translation
    recognizer->tokens = {{" Hi", 1000, 1500, 1.0f, true}, {" planet", 1500, 2000}, {" Bye", 4000, 4600}};
    ASSERT_TRUE(caps->translateSpeechToEnglish());
    ASSERT_TRUE(waitForCaptionJob(workspace));
    EXPECT_TRUE(recognizer->lastOptions.translateToEnglish);
    EXPECT_EQ(cueField(workspace, 0, "translation").toString(), QStringLiteral("Hi planet"));

    // Lyrics of one clip, with the wording pasted in. Other captions stay
    recognizer->tokens = {{" shine", 0, 500, 1.0f, true}, {" on", 500, 900}, {" bright", 1200, 1800}, {" star", 1800, 2400}};
    EXPECT_FALSE(caps->startLyrics(QString()) && workspace.timeline()->selectedClipId().isEmpty());
    ASSERT_TRUE(waitForCaptionJob(workspace));
    workspace.timeline()->selectClip(firstClipOf(workspace, core::TrackType::Video));
    ASSERT_TRUE(caps->startLyrics(QStringLiteral("[Verse]\nShine on,\nbright star")));
    ASSERT_TRUE(waitForCaptionJob(workspace));
    ASSERT_EQ(caps->cueCount(), 2) << workspace.project()->statusMessage().toStdString();
    EXPECT_EQ(cueField(workspace, 0, "text").toString(), QStringLiteral("Shine on,"));
    EXPECT_NEAR(cueField(workspace, 1, "startSec").toDouble(), 1.2, 0.05);
    EXPECT_NEAR(static_cast<double>(recognizer->lastSampleCount), 5.0 * 16000, 3200.0);

    // A result that arrives after another project was opened is dropped
    ASSERT_TRUE(caps->startAutoCaptions());
    workspace.project()->newProject(QStringLiteral("Other"));
    ASSERT_TRUE(waitForCaptionJob(workspace));
    EXPECT_EQ(caps->cueCount(), 0);
    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, CaptionsAreTranslatedShownAndExportedInTwoLanguages) {
    AppWorkspace workspace(appDataDir_);
    auto* caps = workspace.captions();
    writeText(tempRoot_ / "in.srt", "1\n00:00:00,000 --> 00:00:01,000\nGood morning.\n\n"
                                    "2\n00:00:02,000 --> 00:00:03,000\nLet us start.\n");
    ASSERT_TRUE(caps->importSubtitlesPath(toQString(tempRoot_ / "in.srt")));
    ASSERT_TRUE(waitForCaptionJob(workspace));
    EXPECT_FALSE(caps->translateCaptions()); // No model yet

    const auto model = appDataDir_ / "models" / "translation" / "opus-mt-en-xx";
    std::filesystem::create_directories(model);
    for (const char* name : {"encoder_model.onnx", "decoder_model.onnx", "source.spm"}) writeText(model / name, "x");
    writeText(model / "vocab.json", R"({"</s>":0,"<unk>":1,"<pad>":2,">>de<<":3,">>es<<":4})");
    std::filesystem::create_directories(appDataDir_ / "models" / "translation" / "empty");
    caps->refreshTranslationModels();
    ASSERT_TRUE(pumpUntil([&] { return caps->translationModels().size() == 2; }));
    EXPECT_EQ(caps->translationModelId(), QStringLiteral("opus-mt-en-xx"));
    caps->setTranslationTarget(QStringLiteral("es"));
    caps->setTranslatorForTesting(std::make_shared<UpperCaseTranslator>());
    ASSERT_TRUE(caps->translateCaptions());
    ASSERT_TRUE(waitForCaptionJob(workspace));
    EXPECT_EQ(cueField(workspace, 0, "translation").toString(), QStringLiteral("esGOOD MORNING."));
    EXPECT_TRUE(caps->hasTranslations());

    ASSERT_TRUE(caps->setCueTranslation(cueField(workspace, 0, "clipId").toString(), QStringLiteral("Buenos dias")));
    caps->setCaptionLanguages(2);
    EXPECT_EQ(caps->captionLanguages(), 2);
    ASSERT_TRUE(caps->applyTemplate(QStringLiteral("caption_boxed"))); // Keeps text and languages
    EXPECT_EQ(caps->captionLanguages(), 2);
    EXPECT_EQ(cueField(workspace, 0, "translation").toString(), QStringLiteral("Buenos dias"));

    caps->setExportLanguages(2);
    ASSERT_TRUE(caps->exportSubtitlesPath(toQString(tempRoot_ / "out.srt")));
    ASSERT_TRUE(waitForCaptionJob(workspace));
    const auto written = core::SubtitleIo::loadSubtitleFile(tempRoot_ / "out.srt");
    ASSERT_TRUE(written.hasValue());
    EXPECT_EQ(written.value()[0].text, "Buenos dias");

    // The translation from a file replaces the one there was
    writeText(tempRoot_ / "fr.srt", "1\n00:00:00,100 --> 00:00:01,000\nBonjour\n\n2\n00:00:02,000 --> 00:00:03,000\nOn y va\n");
    ASSERT_TRUE(caps->importTranslationUrl(QUrl::fromLocalFile(toQString(tempRoot_ / "fr.srt"))));
    ASSERT_TRUE(waitForCaptionJob(workspace));
    EXPECT_EQ(cueField(workspace, 1, "translation").toString(), QStringLiteral("On y va"));

    // Saved with the project
    ASSERT_TRUE(workspace.project()->saveProjectAsPath(toQString(tempRoot_ / "two.cutpro")));
    workspace.project()->newProject(QStringLiteral("Empty"));
    EXPECT_EQ(caps->cueCount(), 0);
    ASSERT_TRUE(workspace.project()->openProjectPath(toQString(tempRoot_ / "two.cutpro")));
    EXPECT_EQ(cueField(workspace, 1, "translation").toString(), QStringLiteral("On y va"));
    EXPECT_EQ(caps->captionLanguages(), 2);
    ASSERT_TRUE(caps->clearTranslations());
    EXPECT_FALSE(caps->hasTranslations());

    EXPECT_TRUE(caps->importSubtitlesPath(toQString(tempRoot_ / "missing.srt")));
    ASSERT_TRUE(waitForCaptionJob(workspace));
    EXPECT_TRUE(workspace.project()->statusMessage().startsWith(QStringLiteral("Subtitle import failed")));
    EXPECT_EQ(caps->cueCount(), 2);
    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, SpeechIsAddedWithCaptionsAsOneUndoStep) {
    AppWorkspace workspace(appDataDir_);
    auto* speech = workspace.speech();
    auto* caps = workspace.captions();
    auto voice = std::make_shared<ToneSynthesizer>();
    speech->setSynthesizerForTesting(voice);
    const auto idle = [&] { return !speech->busy(); };

    speech->refreshVoices();
    ASSERT_TRUE(pumpUntil([&] { return speech->voices().size() == 2; }));
    EXPECT_EQ(speech->voiceId(), QStringLiteral("v1"));
    EXPECT_EQ(speech->voices()[1].toMap().value(QStringLiteral("name")).toString(), QStringLiteral("Boris (German, male)"));

    EXPECT_FALSE(speech->speakText(QStringLiteral(" ")));
    EXPECT_FALSE(speech->speakCaptions()); // None yet
    workspace.playback()->seekSeconds(1.0);
    ASSERT_TRUE(speech->speakText(QStringLiteral("Hello and welcome. This is a longer second sentence with words.")));
    ASSERT_TRUE(pumpUntil(idle));
    ASSERT_FALSE(speech->statusIsError()) << speech->statusText().toStdString();
    const core::Track* track = trackNamed(workspace, core::kVoiceoverTrackName);
    ASSERT_NE(track, nullptr);
    ASSERT_EQ(track->clips.size(), 1U);
    EXPECT_NEAR(track->clips[0].timelineStart.toSecondsDouble(), 1.0, 0.04);
    EXPECT_NEAR(track->clips[0].duration.toSecondsDouble(), 5.6, 0.1);
    ASSERT_EQ(caps->cueCount(), 3); // The second sentence is too long for one caption
    EXPECT_EQ(cueField(workspace, 0, "text").toString(), QStringLiteral("Hello and welcome."));
    EXPECT_NEAR(cueField(workspace, 1, "startSec").toDouble(), 2.58, 0.05);
    workspace.project()->undo(); // The clip and its captions go together
    EXPECT_EQ(caps->cueCount(), 0);
    workspace.project()->redo();
    EXPECT_EQ(caps->cueCount(), 3);

    ASSERT_TRUE(speech->speakCaptions());
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_FALSE(speech->statusIsError()) << speech->statusText().toStdString();
    speech->setReadTranslation(true);
    EXPECT_FALSE(speech->speakCaptions());
    EXPECT_TRUE(speech->statusIsError());

    // Cancelled: no clip and no file
    const auto files = [&] {
        return std::distance(std::filesystem::directory_iterator(appDataDir_ / "speech"), std::filesystem::directory_iterator{});
    };
    const auto before = files();
    voice->hold = true;
    ASSERT_TRUE(speech->speakText(QStringLiteral("Never mind. Really.")));
    EXPECT_FALSE(speech->speakText(QStringLiteral("Busy")));
    speech->cancel();
    voice->hold = false;
    ASSERT_TRUE(pumpUntil(idle));
    EXPECT_EQ(files(), before);
    EXPECT_EQ(speech->statusText(), QStringLiteral("Cancelled"));
    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, TemplateBrowserFindsFillsAndScoresTemplates) {
    AppWorkspace workspace(appDataDir_);
    auto* tpls = workspace.templates();
    auto* bin = workspace.mediaBin();

    // Every shelf has something on it and "All" holds everything once
    ASSERT_EQ(tpls->categories().size(), 12);
    qsizetype onShelves = 0;
    for (const QString& category : tpls->categories().mid(1, 10)) {
        const auto count = tpls->queryTemplates(category, {}).size();
        EXPECT_GE(count, 4) << category.toStdString();
        onShelves += count;
    }
    EXPECT_EQ(onShelves, tpls->availableTemplates().size());
    EXPECT_EQ(tpls->queryTemplates(QStringLiteral("All"), {}).size(), tpls->availableTemplates().size());
    EXPECT_TRUE(tpls->queryTemplates(QStringLiteral("My Templates"), {}).isEmpty());
    EXPECT_GE(tpls->queryTemplates(QStringLiteral("All"), QStringLiteral("wedding invitation")).size(), 2);
    EXPECT_TRUE(tpls->queryTemplates(QStringLiteral("Birthday"), QStringLiteral("glitch")).isEmpty());

    for (const core::VideoTemplateInfo& info : core::videoTemplates()) { // The cuts are timed to the music
        const audio::SoundLibraryItem* music = audio::findSoundLibraryItem(info.musicId);
        ASSERT_NE(music, nullptr) << info.id;
        EXPECT_EQ(music->kind, audio::SoundKind::Music);
        EXPECT_DOUBLE_EQ(music->bpm, info.bpm) << info.id;
    }

    ASSERT_TRUE(tpls->applyTemplate(QStringLiteral("reels_travel_diary")));
    ASSERT_EQ(tpls->totalSlotCount(), 6);
    EXPECT_EQ(tpls->musicId(), QStringLiteral("music_island_time"));
    EXPECT_FALSE(tpls->fillEmptySlots()); // No media yet

    // Four photos of another shape go into the first four places as one step
    QStringList photos;
    for (int i = 0; i < 4; ++i) {
        QImage photo(300, 200, QImage::Format_RGB32);
        photo.fill(QColor(40 + 50 * i, 90, 160));
        photos << toQString(mediaDir_ / ("photo_" + std::to_string(i) + ".png"));
        ASSERT_TRUE(photo.save(photos.back()));
    }
    bin->importFilePaths(photos);
    ASSERT_TRUE(pumpUntil([&]() { return bin->assetIds().size() >= 4 && !bin->busyImporting(); }));
    ASSERT_TRUE(tpls->fillEmptySlots());
    EXPECT_EQ(tpls->filledSlotCount(), 4);
    EXPECT_FALSE(tpls->fillEmptySlots()); // Each photo is used once
    const core::Clip* first = nullptr;
    for (const core::Track& t : workspace.project()->activeSequence()->tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id.value() == "shot_1") first = &c;
        }
    }
    ASSERT_NE(first, nullptr);
    // 3:2 on 9:16: the fitted photo is 1080 x 720 and has to cover 1920
    EXPECT_NEAR(first->transform.scale.evaluate(core::RationalTime{0, core::kRate30}).x, 1920.0f / 720.0f, 0.01f);
    workspace.project()->undo();
    EXPECT_EQ(tpls->filledSlotCount(), 0);
    workspace.project()->redo();

    // The rest gets sample pictures; the photos stay
    ASSERT_TRUE(workspace.library()->fillTemplateWithSamples());
    ASSERT_TRUE(pumpUntil([&]() { return !workspace.library()->busy(); }, 60000));
    EXPECT_EQ(tpls->unfilledSlotCount(), 0) << workspace.library()->statusText().toStdString();
    workspace.project()->undo();
    EXPECT_EQ(tpls->filledSlotCount(), 4);

    // The music follows the template and is offered only while it is missing
    ASSERT_TRUE(workspace.audioStudio()->useAsBackground(tpls->musicId()));
    ASSERT_TRUE(pumpUntil([&]() { return tpls->musicId().isEmpty(); }, 60000));

    // A saved one lands on its shelf and among the user's own, with its music
    ASSERT_TRUE(tpls->saveCurrentAsTemplate(QStringLiteral("Our Trip"), QStringLiteral("Slideshow"), {}, {QStringLiteral("shot_1")}));
    const QVariantList own = tpls->queryTemplates(QStringLiteral("My Templates"), {});
    ASSERT_EQ(own.size(), 1);
    EXPECT_EQ(own.front().toMap().value(QStringLiteral("musicId")).toString(), QStringLiteral("music_island_time"));
    EXPECT_EQ(tpls->queryTemplates(QStringLiteral("Slideshow"), QStringLiteral("our trip")).size(), 1);
}

TEST_F(AppMvpWorkflowTest, StockLibraryAddsPicturesVideosAndOverlays) {
    AppWorkspace workspace(appDataDir_);
    auto* library = workspace.library();
    auto* project = workspace.project();

    EXPECT_GE(library->stockItems().size(), 30);
    library->setStockSearch(QStringLiteral("snow"));
    EXPECT_GE(library->stockItems().size(), 1);
    library->setShowPictures(true);
    library->setStockSearch({});
    EXPECT_GE(library->stockItems().size(), 30);
    library->setStockCategory(QStringLiteral("Patterns"));
    for (const QVariant& item : library->stockItems()) {
        EXPECT_EQ(item.toMap().value(QStringLiteral("category")).toString(), QStringLiteral("Patterns"));
    }
    EXPECT_FALSE(library->addStock(QStringLiteral("no_such_item"), true));

    const auto clips = [&]() {
        std::vector<const core::Clip*> all;
        for (const core::Track& t : project->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) all.push_back(&c);
        }
        return all;
    };
    ASSERT_TRUE(library->addStock(QStringLiteral("img_white_marble"), true));
    ASSERT_TRUE(pumpUntil([&]() { return clips().size() == 1; }, 60000)) << library->statusText().toStdString();
    EXPECT_EQ(project->project().assets.size(), 1U);
    EXPECT_EQ(project->project().assets.begin()->second.licenseNote, std::string(core::kStockLicense));

    // Only into the media: the file is there already, so nothing is imported twice
    ASSERT_TRUE(library->addStock(QStringLiteral("img_white_marble"), false));
    ASSERT_TRUE(pumpUntil([&]() { return !library->busy(); }));
    EXPECT_EQ(project->project().assets.size(), 1U);
    EXPECT_EQ(clips().size(), 1U);

    // An overlay covers the picture from the track above and is blended in
    ASSERT_TRUE(library->addStock(QStringLiteral("ovl_bokeh"), true));
    ASSERT_TRUE(pumpUntil([&]() { return clips().size() == 2; }, 120000)) << library->statusText().toStdString();
    const core::Clip* overlay = nullptr;
    std::size_t pictureTrack = 0;
    std::size_t overlayTrack = 0;
    const auto& tracks = project->activeSequence()->tracks;
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        for (const core::Clip& c : tracks[i].clips) {
            if (c.blendMode == core::BlendMode::Screen) {
                overlay = &c;
                overlayTrack = i;
            } else {
                pictureTrack = i;
            }
        }
    }
    ASSERT_NE(overlay, nullptr);
    EXPECT_GT(overlayTrack, pictureTrack);
    EXPECT_EQ(overlay->timelineStart.value(), 0);
    project->undo();
    EXPECT_EQ(clips().size(), 1U);

    // Stopping leaves the project and the folder alone
    ASSERT_TRUE(library->addStock(QStringLiteral("vid_blue_ocean"), true));
    ASSERT_TRUE(pumpUntil([&]() { return library->progress() > 0.0; }, 30000));
    library->cancel();
    ASSERT_TRUE(pumpUntil([&]() { return !library->busy(); }));
    EXPECT_EQ(clips().size(), 1U);
    EXPECT_FALSE(std::filesystem::exists(appDataDir_ / "stock_library" / "vid_blue_ocean_landscape.mp4"));
}

TEST_F(AppMvpWorkflowTest, LibraryPreviewPicturesAreDrawnInTheBackground) {
    AppWorkspace workspace(appDataDir_);
    std::unique_ptr<QQuickImageProvider> owner(workspace.library()->createImageProvider());
    auto* provider = dynamic_cast<QQuickAsyncImageProvider*>(owner.get());
    ASSERT_NE(provider, nullptr);
    const auto draw = [&](const QString& path) {
        std::unique_ptr<QQuickImageResponse> response(provider->requestImageResponse(path, {}));
        std::atomic<bool> finished = false;
        QObject::connect(response.get(), &QQuickImageResponse::finished, response.get(), [&] { finished = true; }, Qt::DirectConnection);
        EXPECT_TRUE(pumpUntil([&]() { return finished.load(); }, 30000)) << path.toStdString();
        const std::unique_ptr<QQuickTextureFactory> texture(response->textureFactory());
        return texture != nullptr ? texture->image() : QImage();
    };
    const QImage plain = draw(QStringLiteral("still/filter/teal_orange?0"));
    EXPECT_EQ(plain.size(), QSize(256, 144));
    EXPECT_NE(plain, draw(QStringLiteral("still/filter/noir_bw?0")));
    EXPECT_EQ(draw(QStringLiteral("still/template/reels_beat_cuts?0")).size(), QSize(160, 284));
    EXPECT_EQ(draw(QStringLiteral("still/template/reels_opener_9x16?0")).size(), QSize(160, 284)); // From a file
    EXPECT_EQ(draw(QStringLiteral("motion/transition/iris_circle?0")).size(), QSize(256, 144 * LibraryPreviews::kMotionFrames));
    EXPECT_TRUE(draw(QStringLiteral("still/effect/none_such?0")).isNull());

    // Requests that wait, or come late, are still answered when the app closes
    std::unique_ptr<QQuickImageResponse> waiting(provider->requestImageResponse(QStringLiteral("motion/stock/vid_confetti?0"), {}));
    std::atomic<bool> answered = false;
    QObject::connect(waiting.get(), &QQuickImageResponse::finished, waiting.get(), [&] { answered = true; }, Qt::DirectConnection);
    workspace.shutdown();
    EXPECT_TRUE(answered.load());
}

TEST_F(AppMvpWorkflowTest, AnimationPresetClicksPreviewRangeAndRestorePlayhead) {
    AppWorkspace workspace(appDataDir_);
    auto* tl = workspace.timeline();
    auto* insp = workspace.inspector();
    auto* proj = workspace.project();
    auto* pb = workspace.playback();

    ASSERT_TRUE(tl->addTextClip(QStringLiteral("Preview Title"), 1.0, 1.0));
    const QString clipId = tl->selectedClipId();
    ASSERT_FALSE(clipId.isEmpty());
    // A tail clip keeps the sequence longer than the previewed clip so playback never
    // stops at the sequence end while an animation preview is running.
    ASSERT_TRUE(tl->addTextClip(QStringLiteral("Tail"), 3.0, 1.0));
    ASSERT_FALSE(tl->selectedClipId().isEmpty());
    tl->selectClip(clipId);
    ASSERT_EQ(tl->selectedClipId(), clipId);
    EXPECT_TRUE(insp->isTextClip());

    constexpr double kSavedSeconds = 0.4;
    const auto runPreview = [&](const std::function<void()>& trigger, double expectedStart,
                                double maxSeconds) {
        pb->seekSeconds(kSavedSeconds);
        EXPECT_FALSE(pb->isPlaying());
        double firstPlayhead = -1.0;
        const QMetaObject::Connection conn =
            QObject::connect(pb, &PlaybackController::playheadChanged, pb, [&]() {
                if (firstPlayhead < 0.0) {
                    firstPlayhead = pb->playheadSeconds();
                }
            });
        trigger();
        QObject::disconnect(conn);
        EXPECT_NEAR(firstPlayhead, expectedStart, 0.001);
        EXPECT_TRUE(pb->isAnimationPreviewActive());
        EXPECT_TRUE(pb->isPlaying());
        EXPECT_GE(pb->playheadSeconds(), expectedStart - 0.01);
        EXPECT_LE(pb->playheadSeconds(), expectedStart + 0.25);
        bool sawProgress = false;
        const bool finished = pumpUntil(
            [&]() {
                const double now = pb->playheadSeconds();
                if (now > expectedStart + 0.03 && now <= expectedStart + maxSeconds + 0.25) {
                    sawProgress = true;
                }
                return !pb->isPlaying() && !pb->isAnimationPreviewActive();
            },
            6000);
        EXPECT_TRUE(finished);
        EXPECT_TRUE(sawProgress);
        EXPECT_FALSE(pb->isPlaying());
        EXPECT_NEAR(pb->playheadSeconds(), kSavedSeconds, 0.04);
    };

    insp->setInAnimationDuration(0.2);
    insp->setOutAnimationDuration(0.2);
    insp->setLoopAnimationDuration(0.15);
    EXPECT_TRUE(insp->setTextDesign(QStringLiteral("unitSeconds"), 0.2));

    // In preset: starts at the clip start and plays the entrance duration.
    runPreview([&]() { insp->setInAnimationType(1); }, 1.0, 0.2);

    // Clicking the already-active preset previews again without adding an undo step.
    runPreview([&]() { insp->setInAnimationType(1); }, 1.0, 0.2);
    proj->undo();
    EXPECT_EQ(insp->inAnimationType(), 0);

    // Out preset: starts one out duration before the clip end.
    runPreview([&]() { insp->setOutAnimationType(1); }, 1.8, 0.2);

    // Choosing None does not preview.
    pb->seekSeconds(kSavedSeconds);
    insp->setOutAnimationType(0);
    EXPECT_FALSE(pb->isAnimationPreviewActive());
    EXPECT_FALSE(pb->isPlaying());
    EXPECT_NEAR(pb->playheadSeconds(), kSavedSeconds, 0.02);

    // Combo preset: plays one cycle from the clip start.
    runPreview([&]() { insp->setLoopAnimationType(1); }, 1.0, 0.15);
    pb->seekSeconds(kSavedSeconds);
    insp->setLoopAnimationType(0);
    EXPECT_FALSE(pb->isAnimationPreviewActive());
    EXPECT_FALSE(pb->isPlaying());
    EXPECT_NEAR(pb->playheadSeconds(), kSavedSeconds, 0.02);

    // Text unit animation: plays the reveal from the clip start.
    runPreview([&]() { insp->setTextDesign(QStringLiteral("unitType"), 3); }, 1.0, 0.2);
    pb->seekSeconds(kSavedSeconds);
    insp->setTextDesign(QStringLiteral("unitType"), 0);
    EXPECT_FALSE(pb->isAnimationPreviewActive());
    EXPECT_FALSE(pb->isPlaying());
    EXPECT_NEAR(pb->playheadSeconds(), kSavedSeconds, 0.02);

    // 3D quick presets: entrance, spin cycle, and whole-clip zoom presets.
    runPreview([&]() { insp->applyQuick3DPreset(QStringLiteral("flip_3d")); }, 1.0, 0.2);
    runPreview([&]() { insp->applyQuick3DPreset(QStringLiteral("spin_3d")); }, 1.0, 0.15);
    runPreview([&]() { insp->applyQuick3DPreset(QStringLiteral("zoom_3d_in")); }, 1.0, 1.0);
    runPreview([&]() { insp->applyQuick3DPreset(QStringLiteral("zoom_3d_out")); }, 1.0, 1.0);

    workspace.shutdown();
}

TEST_F(AppMvpWorkflowTest, AnimationPreviewStopsOnUserActionAndRestoresPlayingState) {
    AppWorkspace workspace(appDataDir_);
    auto* tl = workspace.timeline();
    auto* insp = workspace.inspector();
    auto* pb = workspace.playback();

    ASSERT_TRUE(tl->addTextClip(QStringLiteral("Long Preview"), 0.0, 3.0));
    const QString clipId = tl->selectedClipId();
    ASSERT_FALSE(clipId.isEmpty());
    ASSERT_TRUE(tl->addTextClip(QStringLiteral("Other"), 3.0, 1.0));
    const QString otherId = tl->selectedClipId();
    ASSERT_FALSE(otherId.isEmpty());
    tl->selectClip(clipId);
    ASSERT_EQ(tl->selectedClipId(), clipId);

    insp->setInAnimationDuration(2.0);
    constexpr double kSavedSeconds = 0.5;

    // Pausing during a preview cancels it and restores the saved playhead.
    pb->seekSeconds(kSavedSeconds);
    insp->setInAnimationType(1);
    ASSERT_TRUE(pb->isAnimationPreviewActive());
    ASSERT_TRUE(pb->isPlaying());
    pb->pause();
    EXPECT_FALSE(pb->isAnimationPreviewActive());
    EXPECT_FALSE(pb->isPlaying());
    EXPECT_NEAR(pb->playheadSeconds(), kSavedSeconds, 0.03);

    // An explicit timeline seek cancels the preview and stays at the new position.
    pb->seekSeconds(kSavedSeconds);
    insp->setInAnimationType(1);
    ASSERT_TRUE(pb->isAnimationPreviewActive());
    ASSERT_TRUE(pb->isPlaying());
    pb->seekSeconds(1.25);
    EXPECT_FALSE(pb->isAnimationPreviewActive());
    EXPECT_FALSE(pb->isPlaying());
    EXPECT_NEAR(pb->playheadSeconds(), 1.25, 0.03);

    // Changing the selected clip cancels the preview and restores the saved playhead.
    pb->seekSeconds(kSavedSeconds);
    insp->setInAnimationType(1);
    ASSERT_TRUE(pb->isAnimationPreviewActive());
    tl->selectClip(otherId);
    EXPECT_FALSE(pb->isAnimationPreviewActive());
    EXPECT_FALSE(pb->isPlaying());
    EXPECT_NEAR(pb->playheadSeconds(), kSavedSeconds, 0.03);
    tl->selectClip(clipId);
    ASSERT_EQ(tl->selectedClipId(), clipId);

    // Pressing play cancels the preview and plays from the saved spot.
    pb->seekSeconds(kSavedSeconds);
    insp->setInAnimationType(1);
    ASSERT_TRUE(pb->isAnimationPreviewActive());
    pb->play();
    EXPECT_FALSE(pb->isAnimationPreviewActive());
    EXPECT_TRUE(pb->isPlaying());
    EXPECT_GE(pb->playheadSeconds(), kSavedSeconds - 0.02);
    EXPECT_LT(pb->playheadSeconds(), kSavedSeconds + 0.5);
    pb->pause();
    EXPECT_FALSE(pb->isPlaying());

    // Playback that was already running resumes from its saved spot once the preview ends.
    insp->setInAnimationDuration(0.2);
    pb->seekSeconds(kSavedSeconds);
    pb->play();
    ASSERT_TRUE(pb->isPlaying());
    const double beforePreview = pb->playheadSeconds();
    insp->setInAnimationType(2);
    ASSERT_TRUE(pb->isAnimationPreviewActive());
    EXPECT_NEAR(pb->playheadSeconds(), 0.0, 0.03);
    ASSERT_TRUE(pumpUntil([&]() { return !pb->isAnimationPreviewActive(); }, 4000));
    EXPECT_TRUE(pb->isPlaying());
    EXPECT_GE(pb->playheadSeconds(), beforePreview - 0.05);
    EXPECT_LT(pb->playheadSeconds(), beforePreview + 0.6);
    pb->pause();
    EXPECT_FALSE(pb->isPlaying());

    workspace.shutdown();
}

} // namespace
} // namespace cutpro::app

int main(int argc, char** argv) {
    cutpro::render::ensureRenderShadersRegistered();
    QGuiApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
