#include "app_workspace.h"

#include "../media/synthetic_media_builder.h"

#include <QCoreApplication>

#include <gtest/gtest.h>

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

bool pump(const std::function<bool()>& done, int timeoutMs = 20000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

[[nodiscard]] QString text(const fs::path& p) { return QString::fromStdU16String(p.u16string()); }
[[nodiscard]] QUrl url(const fs::path& p) { return QUrl::fromLocalFile(text(p)); }

class ProjectFilesAppTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = fs::temp_directory_path() / fs::path(u8"cutpro_files_\u00fc_");
        root_ += std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        fs::create_directories(root_ / "app");
        fs::create_directories(root_ / "in" / "sub");
        open();
    }
    void TearDown() override {
        close();
        std::error_code ec;
        fs::remove_all(root_, ec);
    }
    void open(const char* appData = "app") { w_ = std::make_unique<AppWorkspace>(root_ / appData); }
    void close() {
        if (w_) {
            w_->shutdown();
            w_.reset();
            QCoreApplication::processEvents();
        }
    }
    // The brightness of the picture tells the files apart
    fs::path film(const fs::path& name, int brightness, int frames = 30, int width = 320) const {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = width;
        cfg.height = 180;
        cfg.timeBase = AVRational{1, 30};
        cfg.includeStereoAudio = true;
        cfg.totalAudioSamples = frames * 1600;
        std::vector<media::test::SyntheticFrameSpec> list;
        for (int i = 0; i < frames; ++i) list.push_back({i, 1, static_cast<std::uint8_t>(brightness)});
        fs::create_directories((root_ / name).parent_path());
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(root_ / name, cfg, list));
        return root_ / name;
    }
    QString import(const fs::path& file) {
        const int before = w_->mediaBin()->rowCount();
        w_->mediaBin()->importFilePaths({text(file)});
        EXPECT_TRUE(pump([&] { return w_->mediaBin()->rowCount() == before + 1 && !w_->mediaBin()->busyImporting(); }));
        for (const auto& [id, a] : w_->project()->project().assets) {
            if (a.filePath == file) return QString::fromStdString(id.value());
        }
        return {};
    }
    [[nodiscard]] const core::MediaAsset& asset(const QString& id) const {
        return w_->project()->project().assets.at(core::AssetId{id.toStdString()});
    }
    [[nodiscard]] QStringList rows() const {
        QStringList out;
        for (int i = 0; i < w_->mediaBrowser()->rowCount(); ++i) {
            const QModelIndex at = w_->mediaBrowser()->index(i, 0);
            const bool folder = w_->mediaBrowser()->data(at, MediaBrowserModel::IsFolderRole).toBool();
            out.push_back((folder ? QStringLiteral("[%1]") : QStringLiteral("%1")).arg(w_->mediaBrowser()->data(at, MediaBinModel::NameRole).toString()));
        }
        return out;
    }
    [[nodiscard]] bool shows(int wanted) {
        return pump([&] {
            const auto d = w_->playback()->latestFrameDescriptor();
            return (d && !d->layers.empty() && d->layers[0].videoFrame ? d->layers[0].videoFrame->planeY.at(0) : -1) == wanted;
        }, 6000);
    }
    [[nodiscard]] bool missing(int wanted) {
        w_->files()->check();
        return pump([&] { return w_->files()->missingCount() == wanted; }, 6000);
    }
    [[nodiscard]] bool searched() {
        return pump([&] { return !w_->files()->searching(); });
    }

    fs::path root_;
    std::unique_ptr<AppWorkspace> w_;
};

TEST_F(ProjectFilesAppTest, SortsFilesIntoFolders) {
    auto* b = w_->mediaBrowser();
    const QString a = import(film("in/b10.mkv", 40, 60));
    import(film("in/b9.mkv", 50));
    const QString folder = b->createFolder("Holiday");
    ASSERT_FALSE(folder.isEmpty());
    EXPECT_EQ(rows(), (QStringList{"[Holiday]", "b10.mkv", "b9.mkv"}));
    b->setSorting(MediaBrowserModel::ByName);
    EXPECT_EQ(rows(), (QStringList{"[Holiday]", "b9.mkv", "b10.mkv"}));
    b->setSorting(MediaBrowserModel::ByLength);
    EXPECT_EQ(rows(), (QStringList{"[Holiday]", "b10.mkv", "b9.mkv"}));

    ASSERT_TRUE(b->dropOnFolder(a, folder));
    EXPECT_EQ(rows(), (QStringList{"[Holiday]", "b9.mkv"}));
    EXPECT_EQ(b->data(b->index(0, 0), MediaBrowserModel::ItemCountRole).toInt(), 1);
    b->openFolder(folder);
    EXPECT_EQ(rows(), QStringList{"b10.mkv"});
    EXPECT_EQ(b->path().size(), 2);
    // Imports go into the open folder
    import(film("in/new.mkv", 60));
    EXPECT_EQ(rows().size(), 2);
    // The search looks everywhere
    b->setQuery("9");
    EXPECT_EQ(rows(), QStringList{"b9.mkv"});
    b->setQuery("holi");
    EXPECT_EQ(rows(), QStringList{"[Holiday]"});
    b->setQuery("");

    // Several at once, with Shift and Ctrl
    b->openFolder("");
    b->select(b->data(b->index(0, 0), MediaBrowserModel::KeyRole).toString());
    b->select(b->data(b->index(1, 0), MediaBrowserModel::KeyRole).toString(), false, true);
    EXPECT_EQ(b->selectionCount(), 2);
    EXPECT_EQ(b->selectedFiles(), 1);
    b->select(b->data(b->index(0, 0), MediaBrowserModel::KeyRole).toString(), true);
    EXPECT_EQ(b->selectionCount(), 1);
    ASSERT_FALSE(b->createFolder("Rest", true).isEmpty());
    EXPECT_EQ(rows(), (QStringList{"[Holiday]", "[Rest]"}));
    EXPECT_FALSE(b->renameFolder(folder, "   "));
    ASSERT_TRUE(b->renameFolder(folder, "Beach"));
    EXPECT_EQ(rows(), (QStringList{"[Beach]", "[Rest]"}));

    // The open folder goes away with undo
    b->openFolder(folder);
    while (w_->project()->canUndo()) w_->project()->undo();
    EXPECT_TRUE(b->folderId().isEmpty());
    while (w_->project()->canRedo()) w_->project()->redo();
    ASSERT_TRUE(b->removeFolder(folder));
    EXPECT_EQ(rows().size(), 3); // Its two files are at the top again
}

TEST_F(ProjectFilesAppTest, RemovesFilesWithTheirClips) {
    auto* b = w_->mediaBrowser();
    const QString used = import(film("in/used.mkv", 40));
    import(film("in/spare.mkv", 50));
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(used, {}, 0.0));
    ASSERT_TRUE(w_->source()->open(used));
    EXPECT_EQ(b->unusedNames(), QStringList{"spare.mkv"});
    ASSERT_TRUE(b->removeUnused());
    EXPECT_FALSE(b->removeUnused());
    b->select("file:" + used);
    EXPECT_EQ(b->removalOfSelection().value("clips").toInt(), 2); // Picture and sound
    ASSERT_TRUE(b->removeSelection());
    EXPECT_EQ(w_->mediaBin()->rowCount(), 0);
    EXPECT_FALSE(w_->source()->isOpen());
    EXPECT_TRUE(fs::exists(root_ / "in/used.mkv"));
    w_->project()->undo();
    w_->project()->undo();
    EXPECT_EQ(w_->mediaBin()->rowCount(), 2);
    EXPECT_FALSE(w_->mediaBin()->thumbnailUrlForAsset(used.toStdString()).isEmpty());
    w_->source()->close();
    EXPECT_TRUE(shows(40));
}

TEST_F(ProjectFilesAppTest, SmallPicturesComeBackWithTheProject) {
    const QString a = import(film("in/a.mkv", 40));
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(a, {}, 0.0));
    ASSERT_TRUE(w_->project()->saveProjectAsPath(text(root_ / "in/p.cutpro")));
    const auto complete = [&] {
        return !w_->mediaBin()->thumbnailUrlForAsset(a.toStdString()).isEmpty() &&
               !w_->mediaBin()->waveformPeaksForAsset(a.toStdString()).isEmpty();
    };
    close();
    open();
    ASSERT_TRUE(w_->project()->openProjectPath(text(root_ / "in/p.cutpro")));
    EXPECT_FALSE(complete());
    EXPECT_TRUE(pump(complete));
    // Also without what was made before, but not while something plays
    close();
    open("other");
    w_->mediaBin()->setPlaybackActive(true);
    ASSERT_TRUE(w_->project()->openProjectPath(text(root_ / "in/p.cutpro")));
    EXPECT_FALSE(pump(complete, 400));
    w_->mediaBin()->setPlaybackActive(false);
    EXPECT_TRUE(pump(complete));
}

TEST_F(ProjectFilesAppTest, FindsMovedFilesInAFolder) {
    const QString c = import(film("in/a.mkv", 40));
    const QString d = import(film("in/sub/b.mkv", 90));
    ASSERT_TRUE(missing(0));
    // Another file with the same name lies in the way
    film("new/wrong/a.mkv", 200, 12);
    fs::create_directories(root_ / "new/right/sub");
    ASSERT_TRUE(w_->project()->saveProjectAsPath(text(root_ / "p.cutpro")));
    close(); // The decoders hold on to the files
    fs::rename(root_ / "in/a.mkv", root_ / "new/right/a.mkv");
    fs::rename(root_ / "in/sub/b.mkv", root_ / "new/right/sub/b.mkv");
    open();
    ASSERT_TRUE(w_->project()->openProjectPath(text(root_ / "p.cutpro")));
    ASSERT_TRUE(pump([&] { return w_->files()->missingCount() == 2; }));
    EXPECT_TRUE(w_->mediaBin()->isMissing(core::AssetId{c.toStdString()}));
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(c, {}, 0.0));

    w_->files()->searchFolder(url(root_ / "app"));
    ASSERT_TRUE(searched());
    EXPECT_TRUE(w_->files()->messageIsError());
    w_->files()->searchFolder(url(root_ / "new/wrong"));
    ASSERT_TRUE(searched());
    EXPECT_TRUE(w_->files()->message().contains("different")) << w_->files()->message().toStdString();
    EXPECT_EQ(asset(c).filePath, root_ / "in/a.mkv");

    w_->files()->searchFolder(url(root_ / "new"));
    ASSERT_TRUE(searched());
    EXPECT_EQ(w_->files()->message(), "All files are found");
    EXPECT_EQ(asset(c).filePath, root_ / "new/right/a.mkv");
    EXPECT_EQ(asset(d).filePath, root_ / "new/right/sub/b.mkv");
    EXPECT_TRUE(pump([&] { return w_->files()->missingCount() == 0; }));
    EXPECT_FALSE(w_->mediaBin()->isMissing(core::AssetId{c.toStdString()}));
    EXPECT_TRUE(shows(40));
    EXPECT_TRUE(pump([&] { return !w_->mediaBin()->thumbnailUrlForAsset(c.toStdString()).isEmpty(); }));
    w_->project()->undo();
    EXPECT_TRUE(pump([&] { return w_->files()->missingCount() == 2; }));
}

TEST_F(ProjectFilesAppTest, AChosenFileBringsTheOthers) {
    const QString a = import(film("in/a.mkv", 40));
    const QString b = import(film("in/sub/b.mkv", 90));
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(a, {}, 0.0)); // All 30 frames
    ASSERT_TRUE(w_->project()->saveProjectAsPath(text(root_ / "p.cutpro")));
    close();
    fs::rename(root_ / "in", root_ / "disk");
    const fs::path shorter = film("short.mkv", 10, 12);
    const fs::path larger = film("disk/a_large.mkv", 70, 45, 640);
    open();
    ASSERT_TRUE(w_->project()->openProjectPath(text(root_ / "p.cutpro")));
    ASSERT_TRUE(pump([&] { return w_->files()->missingCount() == 2; }));
    const QString old = text(root_ / "in/a.mkv");

    w_->files()->chooseFile(old, url(shorter));
    ASSERT_TRUE(searched());
    EXPECT_TRUE(w_->files()->message().contains("too short")) << w_->files()->message().toStdString();
    w_->files()->chooseFile(old, url(root_ / "p.cutpro"));
    ASSERT_TRUE(searched());
    EXPECT_TRUE(w_->files()->messageIsError());
    EXPECT_EQ(asset(a).filePath, root_ / "in/a.mkv");

    // A better version of the file may be used on purpose
    w_->files()->chooseFile(old, url(larger));
    ASSERT_TRUE(searched());
    EXPECT_FALSE(w_->files()->messageIsError());
    EXPECT_EQ(asset(a).filePath, larger);
    EXPECT_EQ(asset(a).video->width, 640U);
    EXPECT_EQ(asset(b).filePath, root_ / "disk/sub/b.mkv");
    EXPECT_TRUE(shows(70));
}

TEST_F(ProjectFilesAppTest, CollectsAProjectThatWorksElsewhere) {
    const QString a = import(film("in/a.mkv", 40));
    import(film("in/spare.mkv", 90));
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(a, {}, 0.0));
    ASSERT_TRUE(w_->project()->saveProjectAsPath(text(root_ / "Trip.cutpro")));
    auto* f = w_->files();
    f->openCollect();
    ASSERT_TRUE(pump([&] { return f->collectSummary().startsWith("2 files, "); }));
    f->setOnlyUsed(true);
    ASSERT_TRUE(pump([&] { return f->collectSummary().startsWith("1 file, "); }));
    fs::create_directories(root_ / "out");
    ASSERT_TRUE(f->collect(url(root_ / "out")));
    EXPECT_FALSE(f->collect(url(root_ / "out"))); // One at a time
    ASSERT_TRUE(pump([&] { return !f->collecting(); }));
    EXPECT_FALSE(f->collectFailed()) << f->collectMessage().toStdString();
    EXPECT_EQ(fs::path(f->collectedFile().toStdU16String()), root_ / "out/Trip/Trip.cutpro");
    EXPECT_EQ(asset(a).filePath, root_ / "in/a.mkv");
    EXPECT_FALSE(w_->project()->isDirty());
    // A place that does not work leaves the project alone and says why
    std::ofstream(root_ / "file") << "x";
    ASSERT_TRUE(f->collect(url(root_ / "file")));
    ASSERT_TRUE(pump([&] { return !f->collecting(); }));
    EXPECT_TRUE(f->collectFailed());

    close();
    fs::rename(root_ / "out/Trip", root_ / "usb");
    fs::remove_all(root_ / "in");
    open("other");
    ASSERT_TRUE(w_->project()->openProjectPath(text(root_ / "usb/Trip.cutpro")));
    EXPECT_EQ(asset(a).filePath, root_ / "usb/Media/a.mkv");
    EXPECT_TRUE(missing(0));
    EXPECT_TRUE(shows(40));
}

TEST_F(ProjectFilesAppTest, BacksUpDraftOnlyAndFullBundleToCloudBackupsSubfolder) {
    const QString a = import(film("in/a.mkv", 42));
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(a, {}, 0.0));
    const fs::path origPath = root_ / "Original.cutpro";
    ASSERT_TRUE(w_->project()->saveProjectAsPath(text(origPath)));
    w_->project()->setProjectName(QStringLiteral("Edited Draft"));
    ASSERT_TRUE(w_->timeline()->addTextClip(QStringLiteral("Draft Title"), 0.0, 2.0));
    ASSERT_TRUE(w_->project()->isDirty());

    auto* f = w_->files();
    const fs::path cloudDir = root_ / "cloud_sync";
    fs::create_directories(cloudDir);

    // 1. Draft-only backup leaves current file path & dirty state untouched.
    ASSERT_TRUE(f->backupDraftToPath(text(cloudDir), false));
    ASSERT_TRUE(pump([&] { return !f->collecting(); }));
    EXPECT_FALSE(f->collectFailed()) << f->collectMessage().toStdString();
    const fs::path firstDraft(f->collectedFile().toStdU16String());
    EXPECT_TRUE(fs::is_regular_file(firstDraft));
    EXPECT_EQ(firstDraft.parent_path(), cloudDir / "CutPro Backups");
    EXPECT_EQ(fs::path(w_->project()->currentFilePath().toStdU16String()), origPath);
    EXPECT_TRUE(w_->project()->isDirty());

    // 2. Second draft backup does not overwrite the first backup file.
    ASSERT_TRUE(f->backupDraftToPath(text(cloudDir), false));
    ASSERT_TRUE(pump([&] { return !f->collecting(); }));
    EXPECT_FALSE(f->collectFailed()) << f->collectMessage().toStdString();
    const fs::path secondDraft(f->collectedFile().toStdU16String());
    EXPECT_TRUE(fs::is_regular_file(secondDraft));
    EXPECT_NE(firstDraft, secondDraft);

    // 3. Full backup copies project + media into CutPro Backups/<name>.
    ASSERT_TRUE(f->backupDraftToPath(text(cloudDir), true));
    ASSERT_TRUE(pump([&] { return !f->collecting(); }));
    EXPECT_FALSE(f->collectFailed()) << f->collectMessage().toStdString();
    const fs::path fullProj(f->collectedFile().toStdU16String());
    EXPECT_TRUE(fs::is_regular_file(fullProj));
    EXPECT_EQ(fullProj.parent_path().parent_path(), cloudDir / "CutPro Backups");
    EXPECT_TRUE(fs::is_regular_file(fullProj.parent_path() / "Media" / "a.mkv"));

    // 4. Draft backup file opens cleanly in a fresh workspace.
    close();
    open("verify");
    ASSERT_TRUE(w_->project()->openProjectPath(text(firstDraft)));
    EXPECT_EQ(w_->project()->projectName(), QStringLiteral("Edited Draft"));

    // 5. Off-thread cloud folder scan finishes cleanly and stays bounded.
    w_->files()->scanCloudFolders();
    ASSERT_TRUE(pump([&] { return !w_->files()->scanningCloudFolders(); }));
    EXPECT_LE(w_->files()->cloudFolders().size(), 16);
}

} // namespace
} // namespace cutpro::app
