#include "app_workspace.h"

#include "../media/synthetic_media_builder.h"

#include <QCoreApplication>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

bool pump(const std::function<bool()>& done, int timeoutMs = 60000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

[[nodiscard]] QString text(const fs::path& p) { return QString::fromStdU16String(p.u16string()); }

class LowMemoryAppTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = fs::temp_directory_path() / ("cutpro_low_memory_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root_ / "app");
        open();
    }
    void TearDown() override {
        close();
        std::error_code ec;
        fs::remove_all(root_, ec);
    }
    void open() { w_ = std::make_unique<AppWorkspace>(root_ / "app"); }
    void close() {
        if (w_) {
            w_->shutdown();
            w_.reset();
            QCoreApplication::processEvents();
        }
    }
    [[nodiscard]] fs::path clip(const char* name, int w, int h, int frames) const {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = w;
        cfg.height = h;
        cfg.timeBase = AVRational{1, 30};
        std::vector<media::test::SyntheticFrameSpec> list;
        for (int i = 0; i < frames; ++i) list.push_back({i, 1, static_cast<std::uint8_t>(60 + i)});
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(root_ / name, cfg, list));
        return root_ / name;
    }
    void import(const fs::path& file) {
        const int before = w_->mediaBin()->rowCount();
        w_->mediaBin()->importFilePaths({text(file)});
        ASSERT_TRUE(pump([&] { return w_->mediaBin()->rowCount() == before + 1 && !w_->mediaBin()->busyImporting(); }));
    }
    [[nodiscard]] const core::MediaAsset& asset(const char* name) const {
        for (const auto& [_, a] : w_->project()->project().assets) {
            if (a.filePath.filename() == name) return a;
        }
        throw std::runtime_error("no such asset");
    }
    [[nodiscard]] bool hasCopy(const char* name) const { return asset(name).proxy.status == core::ProxyStatus::Ready; }

    fs::path root_;
    std::unique_ptr<AppWorkspace> w_;
};

TEST_F(LowMemoryAppTest, CacheDashboardClearsOnlyRamAndRetainsPausedPicture) {
    import(clip("dashboard.mkv", 320, 180, 90));
    const auto id = QString::fromStdString(asset("dashboard.mkv").id.value());
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(id, QString(), 0.0));
    auto* playback = w_->playback();
    auto* dashboard = w_->performance();
    playback->seekSeconds(0.5);
    ASSERT_TRUE(pump([&] {
        const auto frame = playback->latestFrameDescriptor();
        return playback->cachedFrameBytes() && frame && !frame->layers.empty();
    }, 5000));
    const auto matteCache = w_->bgRemoval()->matteCache();
    auto matte = std::make_shared<ai::AlphaMatteFrame>();
    matte->width = matte->height = matte->strideBytes = 16;
    matte->r8Pixels.resize(256);
    matteCache->putFrameInMemory("dashboard", 0, matte);
    const auto patches = w_->videoTools()->objectRemovalCache();
    auto patch = std::make_shared<ai::ObjectRemovalPatch>();
    patch->refWidth = patch->refHeight = patch->patchW = patch->patchH = 16;
    patch->planeY.resize(256);
    patch->planeUV.resize(128);
    patch->blendAlpha.resize(256);
    const std::vector<std::shared_ptr<const ai::ObjectRemovalPatch>> frames{patch};
    ASSERT_TRUE(patches->mergeAndSaveFrames("dashboard", 16, 16, 100, 10, frames).hasValue());
    ASSERT_TRUE(patches->lookupPatch("dashboard", 100, 10, patch->pts));
    EXPECT_TRUE(dashboard->cacheRows().isEmpty());
    dashboard->watchCaches(true);
    ASSERT_TRUE(pump([&] { return dashboard->cacheRows().size() == 3; }, 3000));
    const auto rows = dashboard->cacheRows();
    const auto used = [](const QVariant& row) { return row.toMap().value(QStringLiteral("used")).toULongLong(); };
    EXPECT_EQ(used(rows[0]), playback->cachedFrameBytes());
    EXPECT_EQ(used(rows[1]), matte->byteSize());
    EXPECT_EQ(used(rows[2]), patch->byteSize());
    const auto paused = playback->latestFrameDescriptor();
    dashboard->clearPreviewCaches();
    EXPECT_TRUE(dashboard->clearing());
    dashboard->clearPreviewCaches();
    ASSERT_TRUE(pump([&] { return !dashboard->clearing(); }, 3000));
    for (const auto& row : dashboard->cacheRows()) {
        EXPECT_EQ(used(row), 0U);
    }
    EXPECT_EQ(paused, playback->latestFrameDescriptor());
    EXPECT_EQ(matteCache->usedMemoryBytes(), 0U);
    EXPECT_EQ(patches->usedMemoryBytes(), 0U);
    EXPECT_TRUE(patches->lookupPatch("dashboard", 100, 10, patch->pts));
    playback->seekSeconds(1.0);
    ASSERT_TRUE(pump([&] { return playback->cachedFrameBytes() > 0; }, 3000));
    playback->play();
    ASSERT_TRUE(playback->isPlaying());
    dashboard->clearPreviewCaches();
    EXPECT_FALSE(dashboard->clearing());
    playback->pause();
    dashboard->watchCaches(false);
}

TEST_F(LowMemoryAppTest, CacheDashboardTracksLimitsAndBlocksClearingDuringRendering) {
    auto* dashboard = w_->performance();
    dashboard->setReaderForTesting([] { return core::MemoryReading{8ULL << 30U, 4ULL << 30U, 512ULL << 20U}; });
    dashboard->checkMemory(0);
    EXPECT_EQ(dashboard->usedBytes(), 512.0 * 1024 * 1024);
    EXPECT_GT(dashboard->ceilingBytes(), dashboard->usedBytes());
    const double budget = dashboard->textureBudget();
    dashboard->watchCaches(true);
    ASSERT_TRUE(pump([&] { return dashboard->cacheRows().size() == 3; }, 3000));
    const auto limit = [dashboard] {
        return dashboard->cacheRows().front().toMap().value(QStringLiteral("limit")).toULongLong();
    };
    const auto normal = limit();
    EXPECT_EQ(normal, w_->playback()->frameCacheLimit());
    dashboard->setMakingRoom(true);
    EXPECT_TRUE(dashboard->makingRoom());
    EXPECT_LT(dashboard->textureBudget(), budget);
    dashboard->clearPreviewCaches();
    EXPECT_FALSE(dashboard->clearing());
    dashboard->checkMemory(1);
    ASSERT_TRUE(pump([&] { return limit() < normal; }, 3000));
    EXPECT_EQ(limit(), w_->playback()->frameCacheLimit());
    dashboard->setMakingRoom(false);
    dashboard->checkMemory(2);
    ASSERT_TRUE(pump([&] { return limit() == normal; }, 3000));
    dashboard->watchCaches(false);
}

TEST_F(LowMemoryAppTest, FastPreviewOnlyBypassesLiveEffectsAndIsRemembered) {
    import(clip("fast.mkv", 320, 180, 150));
    const auto id = QString::fromStdString(asset("fast.mkv").id.value());
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(id, QString(), 0.0));
    ASSERT_TRUE(pump([&] { return w_->videoTools()->isVideo(); }, 3000));
    w_->videoTools()->setRelightEnabled(true);
    w_->videoTools()->setRelightStrength(0.6);
    auto* playback = w_->playback();
    const auto hasLighting = [&](bool expected) {
        const auto frame = playback->latestFrameDescriptor();
        return frame && frame->layers.size() == 1 && frame->layers.front().videoFrame &&
               frame->layers.front().relight.has_value() == expected;
    };
    ASSERT_EQ(playback->qualityChoice(), 0);
    playback->setQualityChoice(4);
    EXPECT_TRUE(playback->autoQuality());
    ASSERT_TRUE(pump([&] { return hasLighting(true); }, 3000));
    playback->play();
    ASSERT_TRUE(pump([&] { return playback->isPlaying() && hasLighting(false); }, 3000));
    EXPECT_TRUE(w_->videoTools()->relightEnabled());
    playback->setQualityChoice(0);
    ASSERT_TRUE(pump([&] { return playback->isPlaying() && hasLighting(true); }, 3000));
    playback->setQualityChoice(4);
    ASSERT_TRUE(pump([&] { return playback->isPlaying() && hasLighting(false); }, 3000));
    playback->pause();
    ASSERT_TRUE(pump([&] { return hasLighting(true); }, 3000));
    close();
    open();
    ASSERT_TRUE(pump([&] { return w_->playback()->qualityChoice() == 4; }, 3000));
    w_->playback()->setQualityChoice(2);
    EXPECT_EQ(w_->playback()->qualityChoice(), 2);
    w_->playback()->setQualityChoice(0);
    EXPECT_EQ(w_->playback()->qualityChoice(), 0);
}

TEST_F(LowMemoryAppTest, IdlePreviewReleasesFramesAndResumesOnSeek) {
    import(clip("idle.mkv", 640, 360, 60));
    const auto id = QString::fromStdString(asset("idle.mkv").id.value());
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(id, QString(), 0.0));
    auto* playback = w_->playback();
    playback->seekSeconds(0.5);
    ASSERT_TRUE(pump([&] { return playback->cachedFrameCount() > 0 && playback->latestFrameDescriptor(); }));
    pump([] { return false; }, 500);
    const auto paused = playback->latestFrameDescriptor();
    ASSERT_TRUE(paused);
    ASSERT_GT(playback->cachedFrameCount(), 0U);
    ASSERT_TRUE(pump([&] { return playback->cachedFrameCount() == 0; }, 40000));
    EXPECT_EQ(playback->latestFrameDescriptor(), paused);
    playback->seekSeconds(1.0);
    EXPECT_TRUE(pump([&] {
        return playback->cachedFrameCount() > 0 && playback->latestFrameDescriptor() != paused;
    }, 5000));
}

TEST_F(LowMemoryAppTest, HeavyClipsGetASmallCopyByThemselves) {
    EXPECT_EQ(w_->mediaBin()->proxyMode(), 1);
    import(clip("large.mkv", 2560, 1440, 6));
    import(clip("light.mkv", 640, 360, 6));
    ASSERT_TRUE(pump([&] { return hasCopy("large.mkv"); }));
    EXPECT_EQ(asset("large.mkv").proxy.height, 540U);
    EXPECT_EQ(asset("light.mkv").proxy.status, core::ProxyStatus::None);

    // A project whose copy is gone gets a new one when it is opened
    const fs::path copy = asset("large.mkv").proxy.proxyPath;
    ASSERT_TRUE(w_->project()->saveProjectAsPath(text(root_ / "p.cutpro")));
    close();
    ASSERT_TRUE(fs::remove(copy));
    open();
    ASSERT_TRUE(w_->project()->openProjectPath(text(root_ / "p.cutpro")));
    ASSERT_TRUE(pump([&] { return hasCopy("large.mkv") && fs::exists(asset("large.mkv").proxy.proxyPath); }));
}

TEST_F(LowMemoryAppTest, TheChoicesAreRemembered) {
    ASSERT_TRUE(pump([&] { return w_->playback()->qualityChoice() == 0; }));
    pump([] { return false; }, 200); // Until the file was read
    w_->mediaBin()->setProxyMode(0);
    w_->playback()->setQualityChoice(2);
    EXPECT_EQ(w_->playback()->previewScale(), render::PreviewScale::Half);
    EXPECT_FALSE(w_->playback()->autoQuality());
    close();
    open();
    ASSERT_TRUE(pump([&] { return w_->playback()->qualityChoice() == 2; }, 5000));
    EXPECT_EQ(w_->mediaBin()->proxyMode(), 0);
    import(clip("large.mkv", 2560, 1440, 3));
    pump([] { return false; }, 300);
    EXPECT_EQ(asset("large.mkv").proxy.status, core::ProxyStatus::None);
}

TEST_F(LowMemoryAppTest, GivesMemoryBackWhenTheComputerRunsShort) {
    const std::size_t before = w_->playback()->gpuTextureBudgetBytes();
    const auto matte = w_->bgRemoval()->matteCache()->maxMemoryBytes();
    core::MemoryReading reading{16ULL << 30U, 8ULL << 30U, 700ULL << 20U};
    w_->performance()->setReaderForTesting([&reading] { return reading; });
    int told = 0;
    QObject::connect(w_->playback(), &PlaybackController::memoryLimitsChanged, w_->playback(), [&told] { ++told; });

    w_->performance()->checkMemory(0.0);
    EXPECT_EQ(w_->performance()->memoryLevel(), 0);
    reading.availableBytes = 300ULL << 20U;
    w_->performance()->checkMemory(2.0);
    EXPECT_EQ(w_->performance()->memoryLevel(), 2);
    EXPECT_LT(w_->playback()->gpuTextureBudgetBytes(), before);
    EXPECT_LT(w_->bgRemoval()->matteCache()->maxMemoryBytes(), matte);
    EXPECT_TRUE(w_->performance()->memoryText().contains(QStringLiteral("short")));
    EXPECT_EQ(told, 1);

    reading.availableBytes = 8ULL << 30U;
    for (double t = 4.0; t < 40.0; t += 2.0) w_->performance()->checkMemory(t);
    EXPECT_EQ(w_->performance()->memoryLevel(), 0);
    EXPECT_EQ(w_->playback()->gpuTextureBudgetBytes(), before);
    EXPECT_EQ(w_->bgRemoval()->matteCache()->maxMemoryBytes(), matte);
}

TEST_F(LowMemoryAppTest, PlaybackFinishesAFrameBeforeItBeginsTheNext) {
    // Drawing takes longer than a tick of the clock here, in a debug build
    import(clip("large.mkv", 2560, 1440, 60));
    w_->mediaBin()->cancelProxy(QString::fromStdString(asset("large.mkv").id.value()));
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(QString::fromStdString(asset("large.mkv").id.value()), QString(), 0.0));
    std::set<std::int64_t> shown;
    QObject::connect(w_->playback(), &PlaybackController::frameReady, w_->playback(), [&] {
        const auto frame = w_->playback()->latestFrameDescriptor();
        if (w_->playback()->isPlaying() && frame && !frame->layers.empty() && frame->layers[0].videoFrame) {
            shown.insert(frame->layers[0].videoFrame->pts.toFrameIndex(core::kRate30, core::RoundingMode::Nearest));
        }
    });
    w_->playback()->play();
    pump([&] { return !w_->playback()->isPlaying(); }, 1800);
    w_->playback()->pause();
    EXPECT_GE(shown.size(), 8U);
}

TEST_F(LowMemoryAppTest, RendersAPartPlaysItAndForgetsItWhenTheClipChanges) {
    import(clip("light.mkv", 640, 360, 45));
    const QString id = QString::fromStdString(asset("light.mkv").id.value());
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(id, QString(), 0.0));
    const core::Clip& first = w_->project()->activeSequence()->tracks.front().clips.empty()
                                  ? w_->project()->activeSequence()->tracks.back().clips.front()
                                  : w_->project()->activeSequence()->tracks.front().clips.front();
    const QString clipId = QString::fromStdString(first.id.value());
    w_->timeline()->selectClip(clipId);

    PreviewRenderController* renders = w_->renders();
    const auto done = [&] {
        const QVariantList parts = renders->parts();
        return parts.size() == 1 && parts[0].toMap().value(QStringLiteral("done")).toBool();
    };
    renders->renderSelection();
    EXPECT_TRUE(renders->rendering());
    ASSERT_TRUE(pump([&] { return !renders->rendering() && done(); }));
    EXPECT_NEAR(renders->parts()[0].toMap().value(QStringLiteral("end")).toDouble(), 1.5, 1e-6);
    EXPECT_TRUE(renders->hasRenders());

    // Playing shows the file, a still picture the clips
    const auto fromFile = [&] {
        const auto frame = w_->playback()->latestFrameDescriptor();
        return frame && frame->layers.size() == 1 && frame->layers[0].fitMode == render::SpatialFitMode::Stretch;
    };
    w_->playback()->seekSeconds(0.0);
    w_->playback()->play();
    ASSERT_TRUE(pump([&] { return fromFile(); }, 1400));
    w_->playback()->pause();
    EXPECT_TRUE(pump([&] { return !fromFile(); }, 5000));

    // Another look: the file does not count. Undone: it does again.
    w_->inspector()->setOpacity(0.5);
    ASSERT_TRUE(pump([&] { return renders->parts().empty(); }, 5000));
    w_->playback()->seekSeconds(0.0);
    w_->playback()->play();
    pump([] { return false; }, 300);
    EXPECT_FALSE(fromFile());
    w_->playback()->pause();
    w_->project()->undo();
    ASSERT_TRUE(pump(done, 5000));

    renders->deleteRenders();
    ASSERT_TRUE(pump([&] { return renders->parts().empty() && !renders->hasRenders(); }, 5000));
    EXPECT_TRUE(fs::is_empty(root_ / "app" / "renders"));
}

TEST_F(LowMemoryAppTest, ARenderingOfSmallCopiesCountsOnlyWhileTheyAreInUse) {
    import(clip("large.mkv", 2560, 1440, 15));
    ASSERT_TRUE(pump([&] { return hasCopy("large.mkv"); }));
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(QString::fromStdString(asset("large.mkv").id.value()), QString(), 0.0));
    PreviewRenderController* renders = w_->renders();
    const auto done = [&] {
        const QVariantList parts = renders->parts();
        return parts.size() == 1 && parts[0].toMap().value(QStringLiteral("done")).toBool();
    };
    w_->playback()->setProxiesEnabled(true);
    renders->renderSelection();
    ASSERT_TRUE(pump([&] { return !renders->rendering() && done(); }));
    w_->playback()->setProxiesEnabled(false);
    ASSERT_TRUE(pump([&] { return !done(); }, 5000));

    // One of the originals counts in both cases
    renders->renderSelection();
    ASSERT_TRUE(pump([&] { return !renders->rendering() && done(); }));
    w_->playback()->setProxiesEnabled(true);
    pump([] { return false; }, 600);
    EXPECT_TRUE(done());
}

TEST_F(LowMemoryAppTest, RenderingWaitsForPlaybackAndCanBeStopped) {
    import(clip("light.mkv", 640, 360, 120));
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(QString::fromStdString(asset("light.mkv").id.value()), QString(), 0.0));
    ASSERT_TRUE(pump([&] { return w_->timeline()->selectedClipCount() > 0; }, 1000));
    PreviewRenderController* renders = w_->renders();
    renders->renderSelection();
    ASSERT_TRUE(renders->rendering());
    w_->playback()->play();
    EXPECT_TRUE(renders->statusText().contains(QStringLiteral("waits")));
    pump([] { return false; }, 400);
    EXPECT_TRUE(renders->rendering());
    EXPECT_FALSE(renders->hasRenders());
    w_->playback()->pause();
    ASSERT_TRUE(pump([&] { return !renders->rendering() && renders->hasRenders(); })); // It went on by itself

    renders->deleteRenders();
    ASSERT_TRUE(pump([&] { return !renders->hasRenders(); }, 5000));
    renders->renderSelection();
    renders->stop();
    EXPECT_FALSE(renders->rendering());
    pump([] { return false; }, 1500);
    EXPECT_FALSE(renders->hasRenders());
}

} // namespace
} // namespace cutpro::app
