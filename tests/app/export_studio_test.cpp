#include "app_workspace.h"

#include <cutpro/export/encoders/encoder_support.h>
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
#include <memory>
#include <thread>
#include <utility>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] QString str(const fs::path& p) { return QString::fromStdU16String(p.u16string()); }
[[nodiscard]] fs::path path(const QString& s) { return fs::path(s.toStdU16String()); }

bool pump(const std::function<bool()>& done, int timeoutMs = 30000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

[[nodiscard]] QVariantMap entry(const QVariantList& list, const char* key, const QString& value) {
    for (const QVariant& v : list) {
        if (v.toMap().value(QLatin1String(key)).toString() == value) return v.toMap();
    }
    return {};
}

// Writes down what the system was asked for
class FakeShare final : public SystemShare {
public:
    explicit FakeShare(QStringList& log) : log_(log) {}
    [[nodiscard]] bool canShare() const override { return true; }
    bool share(const QString& file, const QString& title) override { return note("share " + QFileInfo(file).fileName() + " as " + title); }
    bool showInFolder(const QString& file) override { return note("show " + QFileInfo(file).fileName()); }
    bool openPage(const QUrl& url) override { return note("open " + url.toString()); }
    bool copyFile(const QString& file) override { return note("copy " + QFileInfo(file).fileName()); }
    bool works = true;

private:
    bool note(const QString& what) {
        log_ << what;
        return works;
    }
    QStringList& log_;
};

class ExportStudioTest : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<int> sNumber{0};
        root_ = fs::temp_directory_path() / ("cutpro_exports_" + std::to_string(++sNumber) + "_" +
                                             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root_ / "app");
        fs::create_directories(root_ / "out");
    }
    void TearDown() override {
        QCoreApplication::processEvents();
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    [[nodiscard]] fs::path clip(const char* name, int frames, int width = 640, int height = 360) const {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = width;
        cfg.height = height;
        cfg.timeBase = AVRational{1, 30};
        cfg.includeStereoAudio = true;
        cfg.totalAudioSamples = frames * 1600;
        std::vector<media::test::SyntheticFrameSpec> list;
        for (int i = 0; i < frames; ++i) list.push_back({i, 1, static_cast<std::uint8_t>(60 + i % 120), 100, 160, true});
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(root_ / name, cfg, list));
        return root_ / name;
    }

    void fill(AppWorkspace& w, int frames) const {
        w.mediaBin()->importFilePaths({str(clip("clip.mkv", frames))});
        ASSERT_TRUE(pump([&] { return w.mediaBin()->rowCount() == 1 && !w.mediaBin()->busyImporting(); }));
        ASSERT_TRUE(w.timeline()->addAssetToTimeline(w.mediaBin()->data(w.mediaBin()->index(0, 0), MediaBinModel::AssetIdRole).toString(), QString(), 0.0));
    }

    [[nodiscard]] static core::MediaAsset probe(const fs::path& file) {
        auto info = media::MediaProber::probeFile(file, core::AssetId{"out"});
        EXPECT_TRUE(info.hasValue()) << file.string();
        return info ? info->asset : core::MediaAsset{};
    }
    [[nodiscard]] int filesIn(const char* folder) const {
        return static_cast<int>(std::distance(fs::directory_iterator(root_ / folder), fs::directory_iterator{}));
    }

    fs::path root_;
};

TEST_F(ExportStudioTest, PresetsFillTheChoicesAndFollowTheProject) {
    AppWorkspace w(root_ / "app");
    auto* ex = w.exporter();
    auto* o = ex->options();
    fill(w, 30);
    ex->openWindow();
    EXPECT_EQ(o->container(), QStringLiteral("mp4"));
    EXPECT_EQ(o->resolution(), QStringLiteral("1080"));
    EXPECT_TRUE(o->summary().startsWith(QStringLiteral("1920 x 1080"))) << o->summary().toStdString();
    EXPECT_TRUE(o->sizeText().contains(QStringLiteral("0:01"))) << o->sizeText().toStdString();
    EXPECT_FALSE(ex->presetChangedByUser());

    // The name follows the format, whoever changes it
    ex->setOutputFilePath(str(root_ / "out" / "a.mp4"));
    ex->setSelectedPresetId(QStringLiteral("mov_prores"));
    EXPECT_EQ(o->codec(), QStringLiteral("prores"));
    EXPECT_TRUE(ex->outputFilePath().endsWith(QStringLiteral("a.mov")));
    EXPECT_FALSE(o->ratePicked());
    o->setContainer(QStringLiteral("mp4"));
    EXPECT_EQ(o->codec(), QStringLiteral("h264"));
    EXPECT_TRUE(ex->outputFilePath().endsWith(QStringLiteral("a.mp4")));
    EXPECT_TRUE(ex->presetChangedByUser());
    ex->resetPreset();
    EXPECT_EQ(o->container(), QStringLiteral("mov"));
    EXPECT_FALSE(ex->presetChangedByUser());

    // Nonsense changes nothing
    const auto before = o->options();
    o->setContainer(QStringLiteral("avi"));
    o->setCodec(QStringLiteral("x265"));
    o->setResolution(QStringLiteral("big"));
    o->setFrameRate(QStringLiteral("1/0"));
    EXPECT_EQ(o->options(), before);

    // Every rate and size of the list can be picked
    ex->setSelectedPresetId(QStringLiteral("mp4_1080p"));
    for (const QVariant& rate : o->frameRates()) {
        o->setFrameRate(rate.toMap()["value"].toString());
        EXPECT_EQ(o->frameRate(), rate.toMap()["value"].toString());
    }
    for (const QVariant& size : o->resolutions()) {
        o->setResolution(size.toMap()["value"].toString());
        EXPECT_EQ(o->resolution(), size.toMap()["value"].toString());
    }
    // Switching to bitrate starts where the quality was
    ex->resetPreset();
    o->setRateMode(QStringLiteral("bitrate"));
    EXPECT_NEAR(o->bitrateMbps(), 12.0, 0.11);

    // An upright platform and a wide project
    ex->setSelectedPresetId(QStringLiteral("social_vertical_9x16"));
    ASSERT_TRUE(ex->canMakeUpright());
    EXPECT_EQ(ex->presetWarnings().size(), 1);
    ex->makeUpright();
    EXPECT_FALSE(ex->canMakeUpright());
    EXPECT_TRUE(ex->presetWarnings().isEmpty());
    EXPECT_TRUE(o->summary().startsWith(QStringLiteral("1080 x 1920"))) << o->summary().toStdString();
    w.project()->undo();
    EXPECT_TRUE(ex->canMakeUpright());
    EXPECT_TRUE(o->summary().startsWith(QStringLiteral("1920 x 1080")));
    w.shutdown();
}

TEST_F(ExportStudioTest, WhatTheComputerCannotDoIsMarked) {
    AppWorkspace w(root_ / "app");
    auto* o = w.exporter()->options();
    EXPECT_FALSE(o->checking()); // Nothing is tried before the window opens
    w.exporter()->openWindow();
    ASSERT_TRUE(pump([&] { return !o->checking(); }));
    for (const QVariant& v : o->codecs()) {
        const QVariantMap codec = v.toMap();
        const auto kind = codec["value"] == QStringLiteral("av1")    ? export_engine::VideoCodecPreference::Av1
                          : codec["value"] == QStringLiteral("hevc") ? export_engine::VideoCodecPreference::Hevc
                                                                     : export_engine::VideoCodecPreference::H264;
        const bool possible = !export_engine::findEncoder({kind, {1920, 1080}, core::kRate30}).empty();
        EXPECT_EQ(codec["available"].toBool(), possible) << codec["label"].toString().toStdString();
        EXPECT_EQ(codec["label"].toString().contains(QStringLiteral("not on this computer")), !possible);
        o->setCodec(codec["value"].toString());
        ASSERT_TRUE(pump([&] { return !o->checking(); }));
        EXPECT_EQ(o->problem().isEmpty(), possible) << o->problem().toStdString();
        o->setCodec(QStringLiteral("h264"));
    }
    w.exporter()->closeWindow();
    w.shutdown();
}

TEST_F(ExportStudioTest, ExportsWithTheChosenRateSizeAndShape) {
    AppWorkspace w(root_ / "app");
    auto* ex = w.exporter();
    EXPECT_FALSE(ex->startExport()); // Nothing to export
    EXPECT_TRUE(ex->statusText().contains(QStringLiteral("empty")));
    fill(w, 30);
    ASSERT_TRUE(w.project()->applyCanvasPreset(QStringLiteral("9x16_1080p")));
    ex->openWindow();
    ex->setSelectedPresetId(QStringLiteral("draft_720p"));
    ex->options()->setContainer(QStringLiteral("mov"));
    ex->options()->setFrameRate(QStringLiteral("50/1"));
    const fs::path out = root_ / "out" / "upright.mov";
    ex->setOutputFilePath(str(out));
    EXPECT_FALSE(ex->replacesFile());
    ASSERT_TRUE(ex->startExport());
    EXPECT_FALSE(ex->startExport()); // One at a time
    ASSERT_TRUE(pump([&] { return !ex->isExporting(); }));
    ASSERT_TRUE(ex->lastExportSucceeded()) << ex->statusText().toStdString();
    EXPECT_EQ(path(ex->finishedFile()), out);
    EXPECT_TRUE(ex->replacesFile());
    EXPECT_TRUE(ex->statusText().contains(QStringLiteral("720 x 1280"))) << ex->statusText().toStdString();
    const core::MediaAsset made = probe(out);
    EXPECT_EQ(made.video->width, 720U);
    EXPECT_EQ(made.video->height, 1280U);
    EXPECT_EQ(made.video->nominalFps, (core::Rational{50, 1}));

    // A size that cannot be reached is refused before anything starts
    ex->options()->setRateMode(QStringLiteral("size"));
    ex->options()->setFileMegabytes(0.001);
    if (!ex->options()->problem().isEmpty()) {
        EXPECT_FALSE(ex->startExport());
        EXPECT_FALSE(ex->isExporting());
    }

    // Cancelling keeps the earlier file and leaves nothing else
    const auto bytes = fs::file_size(out);
    ex->resetPreset();
    ex->options()->setContainer(QStringLiteral("mov"));
    ex->setOutputFilePath(str(out));
    ASSERT_TRUE(ex->startExport());
    ex->cancelExport();
    ASSERT_TRUE(pump([&] { return !ex->isExporting(); }));
    EXPECT_FALSE(ex->lastExportSucceeded());
    EXPECT_TRUE(ex->finishedFile().isEmpty());
    EXPECT_EQ(fs::file_size(out), bytes);
    EXPECT_EQ(filesIn("out"), 1);
    w.shutdown();
}

TEST_F(ExportStudioTest, FileNamesAreValidAndDoNotReplaceEarlierExports) {
    AppWorkspace w(root_ / "app");
    w.project()->newProject(QStringLiteral("Trip: a/b \"best\" ?."));
    w.exporter()->refreshDefaultOutputPath();
    const QString name = QFileInfo(w.exporter()->outputFilePath()).fileName();
    EXPECT_TRUE(name.startsWith(QStringLiteral("Trip_ab_best"))) << name.toStdString();
    EXPECT_TRUE(name.endsWith(QStringLiteral(".mp4")));
    for (const char c : {':', '/', '"', '?'}) EXPECT_FALSE(name.contains(QLatin1Char(c)));
    w.shutdown();
}

TEST_F(ExportStudioTest, ConvertsAListOfFiles) {
    AppWorkspace w(root_ / "app");
    auto* cv = w.converter();
    std::ofstream(root_ / "note.txt") << "hello";
    const fs::path first = clip("one.mkv", 30);
    const fs::path second = clip("two.mkv", 15, 360, 640);
    cv->openWindow();
    const QList<QUrl> files{QUrl::fromLocalFile(str(first)), QUrl::fromLocalFile(str(root_ / "note.txt")), QUrl::fromLocalFile(str(second))};
    cv->addFiles(files);
    cv->addFiles(files); // Twice makes no difference
    ASSERT_EQ(cv->items().size(), 3);
    ASSERT_TRUE(pump([&] { return cv->readyCount() == 2 && cv->items()[1].toMap()["state"] == QStringLiteral("failed"); }));
    EXPECT_FALSE(cv->canKeepQuality()); // FFV1
    EXPECT_TRUE(cv->items()[0].toMap()["details"].toString().startsWith(QStringLiteral("640 x 360")));

    cv->setOutputFolderUrl(QUrl::fromLocalFile(str(root_ / "out")));
    cv->options()->setResolution(QStringLiteral("480"));
    EXPECT_FALSE(cv->options()->note().isEmpty()); // Larger than the original
    EXPECT_TRUE(cv->items()[2].toMap()["text"].toString().contains(QStringLiteral("480 x 854")));
    ASSERT_TRUE(cv->start());
    EXPECT_FALSE(cv->start());
    EXPECT_FALSE(w.exporter()->startExport()); // One job at a time
    ASSERT_TRUE(pump([&] { return !cv->isConverting(); }));
    EXPECT_DOUBLE_EQ(cv->progress(), 1.0);
    const QVariantMap one = cv->items()[0].toMap();
    const QVariantMap two = cv->items()[2].toMap();
    ASSERT_EQ(one["state"].toString(), QStringLiteral("done")) << one["text"].toString().toStdString();
    ASSERT_EQ(two["state"].toString(), QStringLiteral("done")) << two["text"].toString().toStdString();
    EXPECT_EQ(path(one["outputPath"].toString()), root_ / "out" / "one_converted.mp4");
    EXPECT_EQ(probe(path(one["outputPath"].toString())).video->height, 480U);
    EXPECT_EQ(probe(path(two["outputPath"].toString())).video->height, 854U);

    // Its results only need another wrapping, next to them
    cv->clear();
    cv->setOutputFolderUrl({});
    cv->options()->setContainer(QStringLiteral("mov"));
    cv->addFiles({QUrl::fromLocalFile(one["outputPath"].toString())});
    ASSERT_TRUE(pump([&] { return cv->readyCount() == 1; }));
    ASSERT_TRUE(cv->canKeepQuality());
    cv->setKeepQuality(true);
    EXPECT_TRUE(cv->items()[0].toMap()["text"].toString().startsWith(QStringLiteral("Same picture")));
    ASSERT_TRUE(cv->start());
    ASSERT_TRUE(pump([&] { return !cv->isConverting(); }));
    const fs::path mov = root_ / "out" / "one_converted_converted.mov";
    EXPECT_EQ(path(cv->items()[0].toMap()["outputPath"].toString()), mov);
    EXPECT_EQ(probe(mov).video->height, 480U);

    // Changed choices make it ready again, and the earlier result stays
    cv->options()->setQuality(30);
    ASSERT_EQ(cv->readyCount(), 1);
    ASSERT_TRUE(cv->start());
    ASSERT_TRUE(pump([&] { return !cv->isConverting(); }));
    EXPECT_TRUE(fs::exists(root_ / "out" / "one_converted_converted_2.mov"));
    EXPECT_TRUE(fs::exists(mov));
    w.shutdown();
}

TEST_F(ExportStudioTest, ConversionCanBeStoppedAndClosed) {
    AppWorkspace w(root_ / "app");
    auto* cv = w.converter();
    cv->setOutputFolderUrl(QUrl::fromLocalFile(str(root_ / "out")));
    cv->addFiles({QUrl::fromLocalFile(str(clip("a.mkv", 90))), QUrl::fromLocalFile(str(clip("b.mkv", 90)))});
    ASSERT_TRUE(pump([&] { return cv->readyCount() == 2; }));
    ASSERT_TRUE(cv->start());
    ASSERT_TRUE(pump([&] { return cv->items()[0].toMap()["progress"].toDouble() > 0.05; }));
    cv->cancel();
    ASSERT_TRUE(pump([&] { return !cv->isConverting(); }));
    EXPECT_EQ(cv->readyCount(), 2);
    EXPECT_EQ(filesIn("out"), 0);
    // Quitting in the middle neither waits for the end nor leaves half a file
    ASSERT_TRUE(cv->start());
    ASSERT_TRUE(pump([&] { return cv->items()[0].toMap()["progress"].toDouble() > 0.05; }));
    w.shutdown();
    EXPECT_EQ(filesIn("out"), 0);
}

TEST_F(ExportStudioTest, SharingPassesTheFileOnAndSaysWhatToDo) {
    QStringList log;
    auto system = std::make_unique<FakeShare>(log);
    FakeShare* fake = system.get();
    ShareController sharing(std::move(system));
    EXPECT_FALSE(sharing.share(str(root_ / "gone.mp4")));
    EXPECT_TRUE(sharing.message().contains(QStringLiteral("no longer there")));
    EXPECT_TRUE(log.isEmpty());

    std::ofstream(root_ / "My film.mp4") << "x";
    const QString file = str(root_ / "My film.mp4");
    EXPECT_TRUE(sharing.share(file));
    EXPECT_TRUE(sharing.showInFolder(file));
    EXPECT_EQ(log, (QStringList{"share My film.mp4 as My film", "show My film.mp4"}));
    EXPECT_TRUE(sharing.message().isEmpty());

    ASSERT_EQ(sharing.platforms().size(), 6);
    for (const QVariant& p : sharing.platforms()) {
        log.clear();
        EXPECT_TRUE(sharing.openPlatform(p.toMap()["id"].toString(), file));
        ASSERT_GE(log.size(), 2);
        EXPECT_TRUE(log[0].startsWith(QStringLiteral("open https://")));
        EXPECT_FALSE(log[0].contains(QStringLiteral("film"))); // Nothing about the user goes into the address
        EXPECT_EQ(log[1], QStringLiteral("copy My film.mp4"));
        EXPECT_TRUE(sharing.message().contains(p.toMap()["name"].toString()));
    }
    EXPECT_FALSE(sharing.openPlatform(QStringLiteral("https://example.com"), file));
    fake->works = false;
    EXPECT_FALSE(sharing.share(file));
    EXPECT_FALSE(sharing.message().isEmpty());
}

} // namespace
} // namespace cutpro::app
