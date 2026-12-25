#include "app_workspace.h"

#include <cutpro/core/commands/nesting_commands.h>

#include "../media/synthetic_media_builder.h"

#include <QCoreApplication>
#include <QUrl>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] QString toQStr(const fs::path& p) {
    return QString::fromStdU16String(p.u16string());
}

[[nodiscard]] QUrl toFileUrl(const fs::path& p) {
    return QUrl::fromLocalFile(toQStr(p));
}

bool pumpUntil(const std::function<bool()>& done, int timeoutMs = 25000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

class TimelineExchangeAppTest : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<int> sCounter{0};
        root_ = fs::temp_directory_path() /
                fs::path(u8"cutpro_tlx_বাংলা_" +
                         std::u8string(reinterpret_cast<const char8_t*>(
                             std::to_string(++sCounter).c_str())) +
                         u8"_" +
                         std::u8string(reinterpret_cast<const char8_t*>(
                             std::to_string(
                                 std::chrono::steady_clock::now().time_since_epoch().count())
                                 .c_str())));
        fs::create_directories(root_ / "app");
        fs::create_directories(root_ / u8"মিডিয়া ফোল্ডার");
        fs::create_directories(root_ / "relocated");
        fs::create_directories(root_ / "out");
        w_ = std::make_unique<AppWorkspace>(root_ / "app");
    }

    void TearDown() override {
        if (w_) {
            w_->shutdown();
            w_.reset();
            QCoreApplication::processEvents();
        }
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    [[nodiscard]] fs::path writeCfrClip(const fs::path& relPath,
                                        int frames,
                                        std::uint8_t luma) const {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = 320;
        cfg.height = 180;
        cfg.timeBase = AVRational{1, 30};
        cfg.nominalFps = AVRational{30, 1};
        cfg.includeStereoAudio = true;
        cfg.totalAudioSamples = frames * 1600;
        std::vector<media::test::SyntheticFrameSpec> specs;
        specs.reserve(static_cast<std::size_t>(frames));
        for (int i = 0; i < frames; ++i) {
            specs.push_back({i, 1, luma, 128, 128, false});
        }
        const fs::path full = root_ / relPath;
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(full, cfg, specs));
        return full;
    }

    [[nodiscard]] fs::path writeVfrClip(const fs::path& relPath) const {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = 320;
        cfg.height = 180;
        cfg.timeBase = AVRational{1, 1000};
        cfg.nominalFps = AVRational{30, 1};
        cfg.includeStereoAudio = true;
        cfg.totalAudioSamples = 48000 * 3;
        // Strongly variable inter-frame deltas (20ms, 55ms, 31ms, 74ms...) so MediaProber flags VFR!
        const int deltasMs[] = {20, 55, 31, 74, 25, 60, 35};
        std::vector<media::test::SyntheticFrameSpec> specs;
        std::int64_t pts = 0;
        for (int i = 0; i < 60; ++i) {
            const int d = deltasMs[i % 7];
            specs.push_back({pts, d, 145, 128, 128, false});
            pts += d;
        }
        const fs::path full = root_ / relPath;
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(full, cfg, specs));
        return full;
    }

    QString importMediaFile(const fs::path& filePath) {
        const int before = w_->mediaBin()->rowCount();
        w_->mediaBin()->importFilePaths({toQStr(filePath)});
        EXPECT_TRUE(pumpUntil([&] {
            return w_->mediaBin()->rowCount() == before + 1 && !w_->mediaBin()->busyImporting();
        }));
        for (const auto& [id, a] : w_->project()->project().assets) {
            if (a.filePath == filePath) {
                return QString::fromStdString(id.value());
            }
        }
        return {};
    }

    fs::path root_;
    std::unique_ptr<AppWorkspace> w_;
};

TEST_F(TimelineExchangeAppTest, ExportAndImportXmlPreservesExistingWorkAndUndoesInOneStep) {
    const fs::path clipA =
        writeCfrClip(fs::path(u8"মিডিয়া ফোল্ডার") / u8"শট ০১ (বাংলা).mkv", 60, 70);
    const fs::path clipB =
        writeCfrClip(fs::path(u8"মিডিয়া ফোল্ডার") / u8"Shot 02 #Final.mkv", 60, 170);

    const QString aidA = importMediaFile(clipA);
    const QString aidB = importMediaFile(clipB);
    ASSERT_FALSE(aidA.isEmpty());
    ASSERT_FALSE(aidB.isEmpty());

    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(aidA, QString(), 0.0));
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(aidB, QString(), 2.0));
    // Add an adjustment layer so pre-export inspection reports an unsupported feature
    ASSERT_FALSE(w_->timeline()->insertAdjustmentLayer(0.5, 1.0).isEmpty());

    const QString origSeqId =
        QString::fromStdString(w_->project()->activeSequence()->id.value());

    auto* ex = w_->timelineExchange();
    ex->prepareExport();
    ex->setExportFormat(0); // FCP7 XML v5
    EXPECT_GT(ex->exportReportCount(), 0) << "Expected Adjustment Layer in pre-export report!";

    const fs::path outXml = root_ / "out" / u8"টাইমলাইন এক্সপোর্ট.xml";
    ex->setExportFileUrl(toFileUrl(outXml));
    ASSERT_TRUE(ex->startExport(/*allowOverwrite=*/false));
    ASSERT_TRUE(pumpUntil([&] { return !ex->isBusy(); }));
    EXPECT_FALSE(ex->statusIsError()) << ex->statusText().toStdString();
    EXPECT_TRUE(fs::exists(outXml));

    // Overwrite conflict guard when `allowOverwrite == false`
    ASSERT_TRUE(ex->startExport(/*allowOverwrite=*/false));
    ASSERT_TRUE(pumpUntil([&] { return !ex->isBusy(); }));
    EXPECT_TRUE(ex->hasExportOverwriteConflict());
    EXPECT_TRUE(ex->statusIsError());

    // Confirming overwrite succeeds cleanly
    ASSERT_TRUE(ex->startExport(/*allowOverwrite=*/true));
    ASSERT_TRUE(pumpUntil([&] { return !ex->isBusy(); }));
    EXPECT_FALSE(ex->hasExportOverwriteConflict());
    EXPECT_FALSE(ex->statusIsError());

    // Mutate the original sequence by adding a third clip so we can prove import never replaces work
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(aidA, QString(), 4.0));
    const std::size_t origSeqCountBeforeImport = w_->project()->project().sequences.size();

    ex->prepareImport();
    ex->setImportFileUrl(toFileUrl(outXml));
    EXPECT_FALSE(ex->isImportEdl());
    ASSERT_TRUE(ex->startImport());
    ASSERT_TRUE(pumpUntil([&] { return !ex->isBusy(); }));
    ASSERT_TRUE(ex->importSucceeded()) << ex->statusText().toStdString();
    EXPECT_EQ(ex->importedMissingCount(), 0);
    EXPECT_FALSE(ex->importedSequenceId().isEmpty());
    EXPECT_NE(ex->importedSequenceId(), origSeqId);

    // Original sequence is untouched AND new sequence is active!
    EXPECT_EQ(w_->project()->project().sequences.size(), origSeqCountBeforeImport + 1U);
    ASSERT_NE(w_->project()->activeSequence(), nullptr);
    EXPECT_EQ(QString::fromStdString(w_->project()->activeSequence()->id.value()),
              ex->importedSequenceId());

    const auto& origSeqAfter =
        w_->project()->project().sequences.at(core::SequenceId{origSeqId.toStdString()});
    std::size_t origMediaClips = 0;
    for (const auto& t : origSeqAfter.tracks) {
        for (const auto& c : t.clips) {
            if (t.type == core::TrackType::Video &&
                std::holds_alternative<core::MediaClipSource>(c.source)) {
                ++origMediaClips;
            }
        }
    }
    EXPECT_EQ(origMediaClips, 3U) << "User's original sequence must remain completely intact!";

    // Single Undo step removes the imported sequence and restores original active sequence!
    ASSERT_TRUE(w_->project()->canUndo());
    w_->project()->undo();
    EXPECT_EQ(w_->project()->project().sequences.size(), origSeqCountBeforeImport);
    EXPECT_EQ(QString::fromStdString(w_->project()->activeSequence()->id.value()), origSeqId);

    // Single Redo step brings the imported sequence right back!
    ASSERT_TRUE(w_->project()->canRedo());
    w_->project()->redo();
    EXPECT_EQ(w_->project()->project().sequences.size(), origSeqCountBeforeImport + 1U);
    EXPECT_EQ(QString::fromStdString(w_->project()->activeSequence()->id.value()),
              ex->importedSequenceId());
}

TEST_F(TimelineExchangeAppTest, MissingMediaOnImportFlowsThroughProjectFilesRelinking) {
    // Write the real media file in `relocated/`, while the XML points to `missing_dir/CamA_01.mkv`
    const fs::path realRelocated = writeCfrClip(fs::path("relocated") / "CamA_01.mkv", 45, 120);
    const fs::path missingPath = root_ / "missing_dir" / "CamA_01.mkv";
    ASSERT_FALSE(fs::exists(missingPath));
    ASSERT_TRUE(fs::exists(realRelocated));

    const std::string missingUrl = core::pathToFileUrl(missingPath);
    const std::string xmlText =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<xmeml version=\"5\">\n"
        "  <sequence>\n"
        "    <name>Offline Edit</name>\n"
        "    <rate><timebase>30</timebase><ntsc>FALSE</ntsc></rate>\n"
        "    <media>\n"
        "      <video>\n"
        "        <format><samplecharacteristics><width>1920</width><height>1080</height></samplecharacteristics></format>\n"
        "        <track>\n"
        "          <clipitem id=\"ci-miss\">\n"
        "            <name>CamA_01.mkv</name>\n"
        "            <start>0</start><end>45</end><in>0</in><out>45</out>\n"
        "            <file id=\"f-miss\">\n"
        "              <name>CamA_01.mkv</name>\n"
        "              <pathurl>" + missingUrl + "</pathurl>\n"
        "            </file>\n"
        "          </clipitem>\n"
        "        </track>\n"
        "      </video>\n"
        "    </media>\n"
        "  </sequence>\n"
        "</xmeml>\n";

    const fs::path xmlPath = root_ / "out" / "offline.xml";
    {
        std::ofstream ofs(xmlPath, std::ios::binary);
        ofs << xmlText;
    }

    auto* ex = w_->timelineExchange();
    ex->prepareImport();
    ex->setImportFileUrl(toFileUrl(xmlPath));
    ASSERT_TRUE(ex->startImport());
    ASSERT_TRUE(pumpUntil([&] { return !ex->isBusy(); }));
    ASSERT_TRUE(ex->importSucceeded()) << ex->statusText().toStdString();
    EXPECT_EQ(ex->importedMissingCount(), 1);

    // Missing-files controller immediately sees the offline asset
    ASSERT_TRUE(pumpUntil([&] { return w_->files()->missingCount() == 1; }, 8000));

    // Relink using the existing `ProjectFilesController::searchFolder` workflow!
    w_->files()->searchFolder(toFileUrl(root_ / "relocated"));
    ASSERT_TRUE(pumpUntil([&] { return !w_->files()->searching(); }, 10000));
    ASSERT_TRUE(pumpUntil([&] { return w_->files()->missingCount() == 0; }, 8000));

    // Confirm the imported clip's asset now resolves to `realRelocated`!
    const core::Sequence* impSeq = w_->project()->activeSequence();
    ASSERT_NE(impSeq, nullptr);
    ASSERT_FALSE(impSeq->tracks.empty());
    ASSERT_FALSE(impSeq->tracks[0].clips.empty());
    const auto* mSrc = std::get_if<core::MediaClipSource>(&impSeq->tracks[0].clips[0].source);
    ASSERT_NE(mSrc, nullptr);
    const auto& relinkedAsset = w_->project()->project().assets.at(mSrc->assetId);
    EXPECT_EQ(relinkedAsset.filePath.lexically_normal(), realRelocated.lexically_normal());
}

TEST_F(TimelineExchangeAppTest, EdlExportAndBackgroundImportProbesRealVfrMedia) {
    const fs::path vfrFile = writeVfrClip(fs::path(u8"মিডিয়া ফোল্ডার") / "phone_vfr.mkv");

    // Create an active 29.97 fps (`30000/1001`) sequence and import the VFR clip
    {
        core::Sequence seq2997;
        seq2997.id = core::SequenceId{"seq_2997_vfr"};
        seq2997.name = "Broadcast 29.97";
        seq2997.width = 1920;
        seq2997.height = 1080;
        seq2997.frameRate = core::kRate29_97;
        core::Track vTrack;
        vTrack.id = core::TrackId{"v1_2997"};
        vTrack.name = "V1";
        vTrack.type = core::TrackType::Video;
        core::Track aTrack;
        aTrack.id = core::TrackId{"a1_2997"};
        aTrack.name = "A1";
        aTrack.type = core::TrackType::Audio;
        seq2997.tracks = {vTrack, aTrack};
        ASSERT_TRUE(w_->project()->executeCommand(
            std::make_unique<core::CreateSequenceCommand>(std::move(seq2997), /*makeActive=*/true)));
    }
    const QString vfrId = importMediaFile(vfrFile);
    ASSERT_FALSE(vfrId.isEmpty());
    const auto& initialAsset =
        w_->project()->project().assets.at(core::AssetId{vfrId.toStdString()});
    ASSERT_TRUE(initialAsset.video.has_value());
    EXPECT_TRUE(initialAsset.video->isVfr);

    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(vfrId, QString(), 0.0));

    auto* ex = w_->timelineExchange();
    ex->prepareExport();
    ex->setExportFormat(1); // CMX 3600 EDL
    ex->setExportDropFrame(true);
    EXPECT_TRUE(ex->canChooseDropFrame());

    const fs::path outEdl = root_ / "out" / "vfr_cut.edl";
    ex->setExportFileUrl(toFileUrl(outEdl));
    ASSERT_TRUE(ex->startExport(/*allowOverwrite=*/true));
    ASSERT_TRUE(pumpUntil([&] { return !ex->isBusy(); }));
    EXPECT_FALSE(ex->statusIsError()) << ex->statusText().toStdString();
    ASSERT_TRUE(fs::exists(outEdl));

    // Open a clean second workspace so `phone_vfr.mkv` must be probed fresh by the import worker
    AppWorkspace w2(root_ / "app2");
    auto* ex2 = w2.timelineExchange();
    ex2->prepareImport();
    ex2->setImportFileUrl(toFileUrl(outEdl));
    EXPECT_TRUE(ex2->isImportEdl());
    ex2->setEdlFrameRate(QStringLiteral("29.97"));
    ex2->setEdlResolution(QStringLiteral("1920x1080"));

    ASSERT_TRUE(ex2->startImport());
    ASSERT_TRUE(pumpUntil([&] { return !ex2->isBusy(); }));
    ASSERT_TRUE(ex2->importSucceeded()) << ex2->statusText().toStdString();
    EXPECT_EQ(ex2->importedMissingCount(), 0);
    // Background `MediaProber` must detect `isVfr == true` and add the VFR Media report entry!
    EXPECT_GE(ex2->importReportCount(), 1);

    const core::Sequence* gotSeq = w2.project()->activeSequence();
    ASSERT_NE(gotSeq, nullptr);
    EXPECT_EQ(gotSeq->frameRate, core::kRate29_97);
    ASSERT_FALSE(gotSeq->tracks.empty());
    ASSERT_EQ(gotSeq->tracks[0].clips.size(), 1U);
    EXPECT_EQ(gotSeq->tracks[0].clips[0].timelineStart, (core::RationalTime{0, core::kRate29_97}));

    w2.shutdown();
}

} // namespace
} // namespace cutpro::app
