#include "app_workspace.h"

#include <cutpro/export/queue/export_queue_store.h>
#include <cutpro/media/decode/video_decoder.h>
#include <cutpro/media/probe/media_prober.h>

#include "../media/synthetic_media_builder.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QStringList>
#include <QUrl>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] QString toQStr(const fs::path& p) {
    return QString::fromStdU16String(p.u16string());
}

[[nodiscard]] fs::path toPath(const QString& s) {
    return fs::path(s.toStdU16String());
}

bool pumpUntil(const std::function<bool()>& done, int timeoutMs = 45000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

void pumpForMs(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

class ExportQueueAppTest : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<int> sCounter{0};
        root_ = fs::temp_directory_path() /
                ("cutpro_eq_app_" + std::to_string(++sCounter) + "_" +
                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root_ / "app");
        fs::create_directories(root_ / "media");
        fs::create_directories(root_ / "out");
    }

    void TearDown() override {
        QCoreApplication::processEvents();
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    [[nodiscard]] fs::path makeClip(const char* name,
                                    int frames,
                                    std::uint8_t luma = 160,
                                    int width = 640,
                                    int height = 360) const {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = width;
        cfg.height = height;
        cfg.timeBase = AVRational{1, 30};
        cfg.includeStereoAudio = true;
        cfg.totalAudioSamples = frames * 1600;
        std::vector<media::test::SyntheticFrameSpec> list;
        list.reserve(static_cast<std::size_t>(frames));
        for (int i = 0; i < frames; ++i) {
            list.push_back({i, 1, luma, 128, 128, true});
        }
        const fs::path p = root_ / "media" / name;
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(p, cfg, list));
        return p;
    }

    QString importAndAddToTimeline(AppWorkspace& w,
                                   const fs::path& clipPath,
                                   double atSec = 0.0) const {
        const int before = w.mediaBin()->rowCount();
        w.mediaBin()->importFilePaths({toQStr(clipPath)});
        EXPECT_TRUE(pumpUntil([&] {
            return w.mediaBin()->rowCount() == before + 1 && !w.mediaBin()->busyImporting();
        }));
        const QString assetId =
            w.mediaBin()
                ->data(w.mediaBin()->index(before, 0), MediaBinModel::AssetIdRole)
                .toString();
        EXPECT_TRUE(w.timeline()->addAssetToTimeline(assetId, QString(), atSec));
        return assetId;
    }

    [[nodiscard]] static core::MediaAsset probeOut(const fs::path& file) {
        auto info = media::MediaProber::probeFile(file, core::AssetId{"out"});
        EXPECT_TRUE(info.hasValue()) << file.string();
        return info ? info->asset : core::MediaAsset{};
    }

    [[nodiscard]] static double decodeMeanLuma(const fs::path& file) {
        auto dec = media::VideoDecoder::open(
            file, media::VideoDecoderOptions{media::HwAccelMode::ForceSoftware, true});
        EXPECT_TRUE(dec.hasValue());
        if (!dec.hasValue()) return 0.0;
        auto frame = dec.value()->decodeFrameAt(core::RationalTime{2, core::kRate30});
        EXPECT_TRUE(frame.hasValue());
        if (!frame.hasValue()) return 0.0;
        const auto& f = *frame.value();
        double sum = 0.0;
        for (std::uint32_t y = 0; y < f.height; ++y) {
            const std::uint8_t* row = f.planeY.data() + static_cast<std::size_t>(y) * f.strideY;
            for (std::uint32_t x = 0; x < f.width; ++x) {
                sum += static_cast<double>(row[x]);
            }
        }
        return sum / (static_cast<double>(f.width) * static_cast<double>(f.height));
    }

    fs::path root_;
};

TEST_F(ExportQueueAppTest, OrderReorderRemovePauseAndContinue) {
    AppWorkspace w(root_ / "app");
    auto* eq = w.exportQueue();
    auto* ex = w.exporter();
    ASSERT_TRUE(pumpUntil([&] { return eq->isLoaded(); }));

    importAndAddToTimeline(w, makeClip("a.mkv", 20, 140));
    ex->openWindow();
    ex->setSelectedPresetId(QStringLiteral("draft_720p"));

    // Pause first so we can assemble, reorder, and remove before starting
    eq->pauseQueue();
    EXPECT_TRUE(eq->isPaused());

    ex->setOutputFilePath(toQStr(root_ / "out" / "first.mp4"));
    ASSERT_TRUE(eq->addCurrentFromExporter());
    ex->setOutputFilePath(toQStr(root_ / "out" / "remove_me.mp4"));
    ASSERT_TRUE(eq->addCurrentFromExporter());
    ex->setOutputFilePath(toQStr(root_ / "out" / "second.mp4"));
    ASSERT_TRUE(eq->addCurrentFromExporter());
    ex->setOutputFilePath(toQStr(root_ / "out" / "promoted.mp4"));
    ASSERT_TRUE(eq->addCurrentFromExporter());

    ASSERT_EQ(eq->totalCount(), 4);
    EXPECT_EQ(eq->waitingCount(), 4);
    EXPECT_FALSE(eq->isWorking());

    // Remove middle entry and move "promoted.mp4" to the very top of the queue
    const QString removeId = eq->items()[1].toMap()[QStringLiteral("id")].toString();
    const QString promotedId = eq->items()[3].toMap()[QStringLiteral("id")].toString();
    ASSERT_TRUE(eq->removeItem(removeId));
    ASSERT_EQ(eq->totalCount(), 3);

    ASSERT_TRUE(eq->moveUp(promotedId));
    ASSERT_TRUE(eq->moveUp(promotedId));
    EXPECT_EQ(eq->items()[0].toMap()[QStringLiteral("fileName")].toString(),
              QStringLiteral("promoted.mp4"));
    EXPECT_EQ(eq->items()[1].toMap()[QStringLiteral("fileName")].toString(),
              QStringLiteral("first.mp4"));
    EXPECT_EQ(eq->items()[2].toMap()[QStringLiteral("fileName")].toString(),
              QStringLiteral("second.mp4"));

    QStringList finishedOrder;
    QObject::connect(eq, &ExportQueueController::entryFinished, &w,
                     [&](const QString&, bool ok, const QString& outPath, const QString&) {
                         if (ok) {
                             finishedOrder.push_back(QFileInfo(outPath).fileName());
                         }
                     });

    eq->continueQueue();
    ASSERT_TRUE(pumpUntil([&] { return eq->completedCount() == 3 && !eq->isWorking(); }));

    ASSERT_EQ(finishedOrder.size(), 3);
    EXPECT_EQ(finishedOrder[0], QStringLiteral("promoted.mp4"));
    EXPECT_EQ(finishedOrder[1], QStringLiteral("first.mp4"));
    EXPECT_EQ(finishedOrder[2], QStringLiteral("second.mp4"));
    EXPECT_FALSE(fs::exists(root_ / "out" / "remove_me.mp4"));

    eq->clearFinished();
    EXPECT_EQ(eq->totalCount(), 0);
    w.shutdown();
}

TEST_F(ExportQueueAppTest, FrozenProjectStateIgnoresSubsequentLiveEditsAndAllowsConcurrentEditing) {
    AppWorkspace w(root_ / "app");
    auto* eq = w.exportQueue();
    auto* ex = w.exporter();
    ASSERT_TRUE(pumpUntil([&] { return eq->isLoaded(); }));

    // Build bright project (luma ~ 205)
    importAndAddToTimeline(w, makeClip("bright.mkv", 24, 205));
    ex->openWindow();
    ex->setSelectedPresetId(QStringLiteral("draft_720p"));
    eq->pauseQueue();

    const fs::path frozenOut = root_ / "out" / "frozen_bright.mp4";
    ex->setOutputFilePath(toQStr(frozenOut));
    ASSERT_TRUE(eq->addCurrentFromExporter());

    // Mutate the live project drastically while the entry is still waiting:
    // delete the bright clip and replace it with a very dark clip (luma ~ 30)!
    ASSERT_NE(w.project()->activeSequence(), nullptr);
    ASSERT_FALSE(w.project()->activeSequence()->tracks.empty());
    ASSERT_FALSE(w.project()->activeSequence()->tracks[0].clips.empty());
    const QString clipId = QString::fromStdString(
        w.project()->activeSequence()->tracks[0].clips[0].id.value());
    w.timeline()->selectClip(clipId);
    ASSERT_TRUE(w.timeline()->deleteSelectedClip(false));
    importAndAddToTimeline(w, makeClip("dark.mkv", 24, 30));

    // Also queue the new dark version!
    const fs::path editedOut = root_ / "out" / "edited_dark.mp4";
    ex->setOutputFilePath(toQStr(editedOut));
    ASSERT_TRUE(eq->addCurrentFromExporter());

    // Start queue and perform live undoable timeline edits concurrently while it runs!
    eq->continueQueue();
    EXPECT_FALSE(w.timeline()->insertAdjustmentLayer(0.0, 0.5).isEmpty());
    EXPECT_TRUE(w.project()->canUndo());
    w.project()->undo();

    ASSERT_TRUE(pumpUntil([&] { return eq->completedCount() == 2 && !eq->isWorking(); }));

    // First queued export must have the frozen bright pixels (~205), NOT the later dark edit!
    const double frozenLuma = decodeMeanLuma(frozenOut);
    const double editedLuma = decodeMeanLuma(editedOut);
    EXPECT_GT(frozenLuma, 175.0);
    EXPECT_LT(editedLuma, 80.0);
    EXPECT_GT(frozenLuma - editedLuma, 100.0);
    w.shutdown();
}

TEST_F(ExportQueueAppTest, SeveralPresetsQueuedAtOnceProduce1080pUpright9x16AndAudioOnly) {
    AppWorkspace w(root_ / "app");
    auto* eq = w.exportQueue();
    ASSERT_TRUE(pumpUntil([&] { return eq->isLoaded(); }));

    importAndAddToTimeline(w, makeClip("wide.mkv", 18, 150, 640, 360));
    ASSERT_EQ(w.project()->sequenceWidth(), 1920);
    ASSERT_EQ(w.project()->sequenceHeight(), 1080);

    const QStringList batch{
        QStringLiteral("mp4_1080p"),
        QStringLiteral("social_vertical_9x16"),
        QStringLiteral("audio_m4a"),
    };
    const auto preview = eq->previewPresetBatch(
        batch, toQStr(root_ / "out"), QStringLiteral("MultiShow"), /*adaptUpright=*/true);
    ASSERT_EQ(preview.size(), 3);

    const int added = eq->addPresetBatch(
        batch, toQStr(root_ / "out"), QStringLiteral("MultiShow"),
        /*allowOverwrite=*/false, /*adaptUpright=*/true);
    ASSERT_EQ(added, 3);

    // Live project canvas must still be wide 1920x1080!
    EXPECT_EQ(w.project()->sequenceWidth(), 1920);
    EXPECT_EQ(w.project()->sequenceHeight(), 1080);

    ASSERT_TRUE(pumpUntil([&] { return eq->completedCount() == 3 && !eq->isWorking(); }));

    const auto hdAsset = probeOut(root_ / "out" / "MultiShow_1080p.mp4");
    ASSERT_TRUE(hdAsset.video.has_value() && hdAsset.audio.has_value());
    EXPECT_EQ(hdAsset.video->width, 1920U);
    EXPECT_EQ(hdAsset.video->height, 1080U);

    const auto vertAsset = probeOut(root_ / "out" / "MultiShow_9x16.mp4");
    ASSERT_TRUE(vertAsset.video.has_value() && vertAsset.audio.has_value());
    EXPECT_EQ(vertAsset.video->width, 1080U);
    EXPECT_EQ(vertAsset.video->height, 1920U);

    const auto soundAsset = probeOut(root_ / "out" / "MultiShow_sound.m4a");
    EXPECT_FALSE(soundAsset.video.has_value());
    EXPECT_TRUE(soundAsset.audio.has_value());
    w.shutdown();
}

TEST_F(ExportQueueAppTest, CancelActiveAndWaitingEntriesCleansTempFilesAndAllowsRetry) {
    AppWorkspace w(root_ / "app");
    auto* eq = w.exportQueue();
    auto* ex = w.exporter();
    ASSERT_TRUE(pumpUntil([&] { return eq->isLoaded(); }));

    // Slow down throttle + use 90 frames so we deterministically catch Entry 1 mid-encode
    eq->setThrottleSleepMsForTesting(40);
    importAndAddToTimeline(w, makeClip("long.mkv", 90, 140));
    w.playback()->play();

    ex->openWindow();
    ex->setSelectedPresetId(QStringLiteral("draft_720p"));
    ex->setOutputFilePath(toQStr(root_ / "out" / "cancel_active.mp4"));
    ASSERT_TRUE(eq->addCurrentFromExporter());
    ex->setOutputFilePath(toQStr(root_ / "out" / "cancel_waiting.mp4"));
    ASSERT_TRUE(eq->addCurrentFromExporter());

    ASSERT_TRUE(pumpUntil([&] {
        return eq->isWorking() &&
               eq->items()[0].toMap()[QStringLiteral("progress")].toDouble() > 0.01;
    }));
    EXPECT_TRUE(eq->throttledForPlayback());

    // Cancel the waiting item first, then cancel the active item
    const QString activeId = eq->items()[0].toMap()[QStringLiteral("id")].toString();
    const QString waitingId = eq->items()[1].toMap()[QStringLiteral("id")].toString();
    ASSERT_TRUE(eq->cancelItem(waitingId));
    ASSERT_TRUE(eq->cancelItem(activeId));

    w.playback()->pause();
    eq->setThrottleSleepMsForTesting(1);
    ASSERT_TRUE(pumpUntil([&] { return !eq->isWorking(); }));

    EXPECT_EQ(eq->items()[0].toMap()[QStringLiteral("state")].toString(),
              QStringLiteral("cancelled"));
    EXPECT_EQ(eq->items()[1].toMap()[QStringLiteral("state")].toString(),
              QStringLiteral("cancelled"));

    // Output directory must be completely clean (zero half-written or .tmp files!)
    EXPECT_EQ(std::distance(fs::directory_iterator(root_ / "out"), fs::directory_iterator{}), 0);

    // Retry the second item and verify it finishes cleanly
    ASSERT_TRUE(eq->retryItem(waitingId));
    ASSERT_TRUE(pumpUntil([&] { return eq->completedCount() == 1 && !eq->isWorking(); }));
    EXPECT_TRUE(fs::exists(root_ / "out" / "cancel_waiting.mp4"));
    w.shutdown();
}

TEST_F(ExportQueueAppTest, FailureInMiddleFromMissingMediaOrDiskSpaceDoesNotStopOthers) {
    AppWorkspace w(root_ / "app");
    auto* eq = w.exportQueue();
    auto* ex = w.exporter();
    ASSERT_TRUE(pumpUntil([&] { return eq->isLoaded(); }));

    eq->pauseQueue();
    ex->openWindow();
    ex->setSelectedPresetId(QStringLiteral("draft_720p"));

    // Entry 1: valid media
    const fs::path goodFile = makeClip("good.mkv", 15, 170);
    importAndAddToTimeline(w, goodFile);
    ex->setOutputFilePath(toQStr(root_ / "out" / "one_ok.mp4"));
    ASSERT_TRUE(eq->addCurrentFromExporter());

    // Entry 2: media file that will go missing before the queue runs
    w.project()->newProject(QStringLiteral("Missing Media Project"));
    const fs::path doomedFile = makeClip("doomed.mkv", 15, 120);
    importAndAddToTimeline(w, doomedFile);
    ex->setOutputFilePath(toQStr(root_ / "out" / "two_missing.mp4"));
    ASSERT_TRUE(eq->addCurrentFromExporter());

    // Entry 3: valid media again
    w.project()->newProject(QStringLiteral("Third Good Project"));
    importAndAddToTimeline(w, goodFile);
    ex->setOutputFilePath(toQStr(root_ / "out" / "three_ok.mp4"));
    ASSERT_TRUE(eq->addCurrentFromExporter());

    // Remove doomed.mkv from disk before starting the queue
    w.playback()->closeUnusedFiles(std::chrono::milliseconds(0));
    std::error_code rmEc;
    fs::remove(doomedFile, rmEc);
    ASSERT_FALSE(fs::exists(doomedFile));

    eq->continueQueue();
    ASSERT_TRUE(pumpUntil([&] {
        return !eq->isWorking() && eq->waitingCount() == 0;
    }));

    EXPECT_EQ(eq->completedCount(), 2);
    EXPECT_EQ(eq->failedCount(), 1);
    EXPECT_TRUE(fs::exists(root_ / "out" / "one_ok.mp4"));
    EXPECT_FALSE(fs::exists(root_ / "out" / "two_missing.mp4"));
    EXPECT_TRUE(fs::exists(root_ / "out" / "three_ok.mp4"));

    const QVariantMap failedItem = eq->items()[1].toMap();
    EXPECT_EQ(failedItem[QStringLiteral("state")].toString(), QStringLiteral("failed"));
    EXPECT_TRUE(failedItem[QStringLiteral("errorText")].toString().contains(
        QStringLiteral("Missing media file")));
    w.shutdown();
}

TEST_F(ExportQueueAppTest, NameConflictsAndExplicitOverwriteChoice) {
    AppWorkspace w(root_ / "app");
    auto* eq = w.exportQueue();
    auto* ex = w.exporter();
    ASSERT_TRUE(pumpUntil([&] { return eq->isLoaded(); }));

    importAndAddToTimeline(w, makeClip("clip.mkv", 15, 150));
    ex->openWindow();
    ex->setSelectedPresetId(QStringLiteral("draft_720p"));
    eq->pauseQueue();

    // 1. Two entries must never write to the same file
    ex->setOutputFilePath(toQStr(root_ / "out" / "SameName.mp4"));
    ASSERT_TRUE(eq->addCurrentFromExporter());
#ifdef _WIN32
    ex->setOutputFilePath(toQStr(root_ / "out" / "samename.mp4"));
#else
    ex->setOutputFilePath(toQStr(root_ / "out" / "SameName.mp4"));
#endif
    EXPECT_FALSE(eq->addCurrentFromExporter());
    EXPECT_TRUE(eq->messageIsError());
    EXPECT_EQ(eq->totalCount(), 1);

    // Direct export to a path reserved in the queue is also refused
    EXPECT_FALSE(ex->startExport());

    // 2. Existing file on disk is never overwritten without user's choice
    const fs::path existingOnDisk = root_ / "out" / "existing.mp4";
    {
        std::ofstream f(existingOnDisk, std::ios::binary);
        f << "keep_me_safe";
    }
    ex->setOutputFilePath(toQStr(existingOnDisk));
    EXPECT_FALSE(eq->addCurrentFromExporter(/*allowOverwrite=*/false));
    EXPECT_TRUE(eq->hasOverwriteConflict());
    EXPECT_EQ(eq->totalCount(), 1);
    EXPECT_EQ(fs::file_size(existingOnDisk), 12U);

    // Explicit user choice `allowOverwrite = true` allows replacing it
    ASSERT_TRUE(eq->addCurrentFromExporter(/*allowOverwrite=*/true));
    EXPECT_FALSE(eq->hasOverwriteConflict());
    EXPECT_EQ(eq->totalCount(), 2);

    eq->continueQueue();
    ASSERT_TRUE(pumpUntil([&] { return eq->completedCount() == 2 && !eq->isWorking(); }));
    EXPECT_GT(fs::file_size(existingOnDisk), 100U);
    w.shutdown();
}

TEST_F(ExportQueueAppTest, SurvivesRestartNeverAutoStartsAndMarksInterruptedEntry) {
    const fs::path clipPath = makeClip("persist.mkv", 90, 165);
    const fs::path out1 = root_ / "out" / "interrupted_job.mp4";
    const fs::path out2 = root_ / "out" / "waiting_job.mp4";

    {
        AppWorkspace w1(root_ / "app");
        auto* eq1 = w1.exportQueue();
        auto* ex1 = w1.exporter();
        ASSERT_TRUE(pumpUntil([&] { return eq1->isLoaded(); }));

        eq1->setThrottleSleepMsForTesting(50);
        importAndAddToTimeline(w1, clipPath);
        w1.playback()->play();

        ex1->openWindow();
        ex1->setSelectedPresetId(QStringLiteral("draft_720p"));
        ex1->setOutputFilePath(toQStr(out1));
        ASSERT_TRUE(eq1->addCurrentFromExporter());
        ex1->setOutputFilePath(toQStr(out2));
        ASSERT_TRUE(eq1->addCurrentFromExporter());

        // Wait until first entry is actively Working, then close the workspace mid-export!
        ASSERT_TRUE(pumpUntil([&] { return eq1->isWorking(); }));
        eq1->interruptForAppClose();
        w1.shutdown();
    }

    EXPECT_FALSE(fs::exists(out1));
    EXPECT_FALSE(fs::exists(out2));

    // Relaunch with the same appDataRoot
    {
        AppWorkspace w2(root_ / "app");
        auto* eq2 = w2.exportQueue();
        ASSERT_TRUE(pumpUntil([&] { return eq2->isLoaded(); }));

        ASSERT_EQ(eq2->totalCount(), 2);
        EXPECT_TRUE(eq2->hasSavedQueuePrompt());
        EXPECT_TRUE(eq2->isPaused());
        EXPECT_EQ(eq2->interruptedCount(), 1);
        EXPECT_EQ(eq2->waitingCount(), 1);
        EXPECT_EQ(eq2->items()[0].toMap()[QStringLiteral("state")].toString(),
                  QStringLiteral("interrupted"));
        EXPECT_EQ(eq2->items()[1].toMap()[QStringLiteral("state")].toString(),
                  QStringLiteral("waiting"));

        // Pump events for 200 ms: it MUST NEVER start by itself without confirmation!
        pumpForMs(200);
        EXPECT_FALSE(eq2->isWorking());
        EXPECT_EQ(eq2->completedCount(), 0);

        // User confirms Retry Interrupted & Continue
        eq2->retryInterruptedAndContinue();
        ASSERT_TRUE(pumpUntil([&] { return eq2->completedCount() == 2 && !eq2->isWorking(); }));
        EXPECT_TRUE(fs::exists(out1));
        EXPECT_TRUE(fs::exists(out2));
        w2.shutdown();
    }
}

TEST_F(ExportQueueAppTest, DamagedQueueFileOnStartupShowsNoticeAndRecoversCleanly) {
    {
        std::ofstream corrupt(root_ / "app" / "export_queue.json",
                              std::ios::binary | std::ios::trunc);
        corrupt << "{{corrupted_not_valid_json!!";
    }

    AppWorkspace w(root_ / "app");
    auto* eq = w.exportQueue();
    ASSERT_TRUE(pumpUntil([&] { return eq->isLoaded(); }));

    EXPECT_FALSE(eq->damagedQueueNotice().isEmpty());
    EXPECT_EQ(eq->totalCount(), 0);
    EXPECT_FALSE(eq->hasSavedQueuePrompt());

    eq->dismissDamagedNotice();
    EXPECT_TRUE(eq->damagedQueueNotice().isEmpty());

    // Queue remains fully usable after recovering from damaged file
    importAndAddToTimeline(w, makeClip("fresh.mkv", 15, 150));
    w.exporter()->openWindow();
    w.exporter()->setSelectedPresetId(QStringLiteral("draft_720p"));
    w.exporter()->setOutputFilePath(toQStr(root_ / "out" / "recovered.mp4"));
    ASSERT_TRUE(eq->addCurrentFromExporter());
    ASSERT_TRUE(pumpUntil([&] { return eq->completedCount() == 1 && !eq->isWorking(); }));
    EXPECT_TRUE(fs::exists(root_ / "out" / "recovered.mp4"));
    w.shutdown();
}

TEST_F(ExportQueueAppTest, LowMemoryWaitsOriginalsBypassProxiesAndCompletionSoundOption) {
    AppWorkspace w(root_ / "app");
    auto* eq = w.exportQueue();
    auto* ex = w.exporter();
    auto* perf = w.performance();
    ASSERT_TRUE(pumpUntil([&] { return eq->isLoaded(); }));

    const fs::path origHd = makeClip("orig_hd.mkv", 15, 205, 1280, 720);
    const fs::path darkProxy = makeClip("dark_proxy.mkv", 15, 30, 320, 180);
    const QString assetIdStr = importAndAddToTimeline(w, origHd);

    // Attach ready dark proxy and enable proxy playback
    core::ProxyInfo proxyInfo;
    proxyInfo.status = core::ProxyStatus::Ready;
    proxyInfo.proxyPath = darkProxy;
    proxyInfo.width = 320;
    proxyInfo.height = 180;
    ASSERT_TRUE(w.project()->updateAssetProxyInfo(
        core::AssetId{assetIdStr.toStdString()}, proxyInfo));
    w.playback()->setProxiesEnabled(true);

    // Simulate low memory (Critical) BEFORE adding to queue -> next entry must wait!
    std::atomic<bool> lowMem{true};
    perf->setReaderForTesting([&]() {
        core::MemoryReading r;
        r.totalBytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
        if (lowMem.load()) {
            r.availableBytes = 200ULL * 1024ULL * 1024ULL; // Critical low available RAM
            r.ownBytes = 1450ULL * 1024ULL * 1024ULL;
        } else {
            r.availableBytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;
            r.ownBytes = 400ULL * 1024ULL * 1024ULL;
        }
        return r;
    });
    const double baseSec = std::chrono::duration<double>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count();
    perf->checkMemory(baseSec + 1.0);
    ASSERT_GE(perf->memoryLevel(), 1);

    eq->setAfterFinishAction(1); // Play a short sound when finished
    EXPECT_EQ(eq->completionSoundCount(), 0);

    ex->openWindow();
    ex->setSelectedPresetId(QStringLiteral("mp4_1080p"));
    ex->options()->setResolution(QStringLiteral("0")); // Same as sequence
    w.project()->setCustomCanvasSize(1280, 720);
    const fs::path outPath = root_ / "out" / "orig_not_proxy.mp4";
    ex->setOutputFilePath(toQStr(outPath));
    ASSERT_TRUE(eq->addCurrentFromExporter());

    // While memory is low, the entry waits and does NOT start encoding!
    pumpForMs(150);
    EXPECT_TRUE(eq->waitingForMemory());
    EXPECT_FALSE(eq->isWorking());
    EXPECT_EQ(eq->completedCount(), 0);

    // Memory recovers -> governor steps down through cooldown readings, then queue starts automatically!
    lowMem.store(false);
    for (double dt = 4.0; dt <= 48.0; dt += 2.0) {
        perf->checkMemory(baseSec + dt);
    }
    ASSERT_EQ(perf->memoryLevel(), 0);

    ASSERT_TRUE(pumpUntil([&] { return eq->completedCount() == 1 && !eq->isWorking(); }));
    EXPECT_FALSE(eq->waitingForMemory());
    EXPECT_EQ(eq->completionSoundCount(), 1);

    // Verify exported file used 1280x720 bright original (~205), NOT 320x180 dark proxy (~30)!
    const auto made = probeOut(outPath);
    ASSERT_TRUE(made.video.has_value());
    EXPECT_EQ(made.video->width, 1280U);
    EXPECT_EQ(made.video->height, 720U);
    EXPECT_GT(decodeMeanLuma(outPath), 175.0);
    w.shutdown();
}

} // namespace
} // namespace cutpro::app
