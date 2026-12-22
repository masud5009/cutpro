#include "app_workspace.h"

#include <cutpro/core/serialization/subtitle_io.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/rhi/rhi_context.h>

#include "../ai/tiny_onnx_builder.h"
#include "../media/synthetic_media_builder.h"

#include <QCoreApplication>
#include <QGuiApplication>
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

TEST_F(AppMvpWorkflowTest, TransitionsAndOneClickFiltersControllerInspectorAndUndoRedoWorkflow) {
    AppWorkspace workspace(appDataDir_);
    auto* tl = workspace.timeline();
    auto* insp = workspace.inspector();
    auto* proj = workspace.project();

    // Verify catalogs exposed to QML
    EXPECT_EQ(tl->builtInTransitions().size(), 11);
    EXPECT_EQ(tl->builtInFilterPresets().size(), 12);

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

} // namespace
} // namespace cutpro::app

int main(int argc, char** argv) {
    cutpro::render::ensureRenderShadersRegistered();
    QGuiApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
