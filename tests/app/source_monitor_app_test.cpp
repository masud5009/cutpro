#include "app_workspace.h"

#include "../media/synthetic_media_builder.h"

#include <QCoreApplication>
#include <QElapsedTimer>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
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
[[nodiscard]] core::RationalTime frames(std::int64_t n) { return core::RationalTime::fromFrames(n, core::kRate30); }

// Two files with picture and sound at 30 fps. The brightness of a frame tells its number.
class SourceMonitorAppTest : public ::testing::Test {
protected:
    static constexpr int kFrames = 60;

    void SetUp() override {
        root_ = fs::temp_directory_path() / ("cutpro_source_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root_ / "app");
        w_ = std::make_unique<AppWorkspace>(root_ / "app");
        first_ = import("first.mkv", 20);
        second_ = import("second.mkv", 120);
    }
    void TearDown() override {
        close();
        std::error_code ec;
        fs::remove_all(root_, ec);
    }
    void close() {
        if (w_) {
            w_->shutdown();
            w_.reset();
            QCoreApplication::processEvents();
        }
    }
    QString import(const char* name, int darkest) {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = 320;
        cfg.height = 180;
        cfg.timeBase = AVRational{1, 30};
        cfg.includeStereoAudio = true;
        cfg.totalAudioSamples = kFrames * 1600;
        std::vector<media::test::SyntheticFrameSpec> list;
        for (int i = 0; i < kFrames; ++i) list.push_back({i, 1, static_cast<std::uint8_t>(darkest + i)});
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(root_ / name, cfg, list));
        const int before = w_->mediaBin()->rowCount();
        w_->mediaBin()->importFilePaths({text(root_ / name)});
        EXPECT_TRUE(pump([&] { return w_->mediaBin()->rowCount() == before + 1 && !w_->mediaBin()->busyImporting(); }));
        for (const auto& [id, a] : w_->project()->project().assets) {
            if (a.filePath.filename() == name) return QString::fromStdString(id.value());
        }
        return {};
    }
    static int brightness(const std::shared_ptr<const render::RenderFrameDescriptor>& d) {
        return d && !d->layers.empty() && d->layers[0].videoFrame ? d->layers[0].videoFrame->planeY.at(0) : -1;
    }
    [[nodiscard]] bool shows(int wanted) {
        return pump([&] { return !w_->playback()->latestDualFrameDescriptor() &&
                                 brightness(w_->playback()->latestFrameDescriptor()) == wanted; }, 5000);
    }
    // "v1:first 0+60" for all clips, the sound as well
    [[nodiscard]] std::string timeline() {
        std::string out;
        for (const core::Track& t : w_->project()->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) {
                out += (out.empty() ? "" : " | ") + t.id.value() + ":" + c.name.substr(0, c.name.find('.')) + " " +
                       std::to_string(c.timelineStart.rescaledTo(core::kRate30).value()) + "+" +
                       std::to_string(c.duration.rescaledTo(core::kRate30).value()) + "<" +
                       std::to_string(c.sourceIn.rescaledTo(core::kRate30).value());
            }
        }
        return out;
    }

    fs::path root_;
    std::unique_ptr<AppWorkspace> w_;
    QString first_;
    QString second_;
};

TEST_F(SourceMonitorAppTest, ShowsAFileWithoutMovingTheTimeline) {
    auto* player = w_->playback();
    auto* source = w_->source();
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(first_, {}, 0.0));
    player->seekSeconds(1.0);
    ASSERT_TRUE(shows(20 + 30));

    ASSERT_TRUE(source->open(second_));
    EXPECT_TRUE(source->isOpen());
    EXPECT_TRUE(player->sourceActive());
    EXPECT_TRUE(source->hasPicture() && source->hasSound());
    EXPECT_NEAR(source->lengthSeconds(), 2.0, 0.05);
    ASSERT_TRUE(shows(120));
    source->seek(10.0 / 30.0);
    ASSERT_TRUE(shows(130));
    player->stepFrames(5);
    ASSERT_TRUE(shows(135));
    player->stepFrames(-1);
    ASSERT_TRUE(shows(134)); // The time stamps of this file are rounded to milliseconds
    player->stepFrames(1);
    EXPECT_EQ(player->viewTimecodeText(), "00:00:00:15");
    EXPECT_EQ(player->timecodeText(), "00:00:01:00");
    EXPECT_NEAR(player->playheadSeconds(), 1.0, 1e-9);
    // Behind the last frame there is no picture
    player->seekToEnd();
    ASSERT_TRUE(shows(120 + kFrames - 1));

    // A click on the timeline goes back to it, and the source keeps its place
    player->seekSeconds(0.5);
    EXPECT_FALSE(player->sourceActive());
    ASSERT_TRUE(shows(35));
    source->seek(0.1);
    ASSERT_TRUE(shows(123));
    ASSERT_TRUE(source->open(first_));
    ASSERT_TRUE(shows(20));
    ASSERT_TRUE(source->open(second_));
    ASSERT_TRUE(shows(123));
    EXPECT_NEAR(player->playheadSeconds(), 0.5, 1e-9);

    source->close();
    EXPECT_FALSE(player->sourceOpen());
    ASSERT_TRUE(shows(35));
    EXPECT_FALSE(source->open("nothing"));
}

TEST_F(SourceMonitorAppTest, SideBySide) {
    auto* player = w_->playback();
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(first_, {}, 0.0));
    player->seekSeconds(1.0);
    ASSERT_TRUE(w_->source()->open(second_));
    player->setSideBySide(true);
    const auto halves = [&](int left, int right) {
        return pump([&] {
            const auto d = player->latestDualFrameDescriptor();
            return d && brightness(d->leftFrame) == left && brightness(d->rightFrame) == right;
        }, 5000);
    };
    ASSERT_TRUE(halves(120, 50));
    w_->source()->seek(0.5);
    ASSERT_TRUE(halves(135, 50));
    // The half that does not play follows the project
    ASSERT_TRUE(w_->source()->overwrite());
    EXPECT_TRUE(player->sourceActive());
    ASSERT_TRUE(pump([&] { return brightness(player->latestDualFrameDescriptor()->rightFrame) == -1; }, 5000)); // Behind the end
    w_->project()->undo();
    player->seekSeconds(0.2);
    ASSERT_TRUE(halves(135, 26));
    player->setSideBySide(false);
    ASSERT_TRUE(shows(26));
}

TEST_F(SourceMonitorAppTest, MarksInsertAndOverwrite) {
    auto* source = w_->source();
    auto* player = w_->playback();
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(first_, {}, 0.0));
    ASSERT_EQ(timeline(), "v1:first 0+60<0 | a1:first 0+60<0");
    player->seekSeconds(1.0);
    ASSERT_TRUE(source->open(second_));
    source->seek(10.0 / 30.0);
    source->markIn();
    source->seek(19.0 / 30.0);
    source->markOut(); // The frame that is shown still belongs to the part
    EXPECT_TRUE(source->hasIn() && source->hasOut());
    EXPECT_EQ(source->markedText(), "00:00:00:10");
    source->goToIn();
    ASSERT_TRUE(shows(130));
    source->goToOut();
    ASSERT_TRUE(shows(139));

    ASSERT_TRUE(source->insert());
    EXPECT_EQ(timeline(), "v1:first 0+30<0 | v1:second 30+10<10 | v1:first 40+30<30 | "
                          "a1:first 0+30<0 | a1:second 30+10<10 | a1:first 40+30<30");
    EXPECT_NEAR(player->playheadSeconds(), 40.0 / 30.0, 1e-9); // Ready for the next one
    EXPECT_TRUE(player->sourceActive());
    ASSERT_TRUE(source->overwrite());
    EXPECT_EQ(timeline(), "v1:first 0+30<0 | v1:second 30+10<10 | v1:second 40+10<10 | v1:first 50+20<40 | "
                          "a1:first 0+30<0 | a1:second 30+10<10 | a1:second 40+10<10 | a1:first 50+20<40");
    w_->project()->undo();
    w_->project()->undo();
    EXPECT_EQ(timeline(), "v1:first 0+60<0 | a1:first 0+60<0");
    w_->project()->undo(); // The out mark
    EXPECT_FALSE(source->hasOut());
    EXPECT_TRUE(source->hasIn());

    // The marks are saved, and new clips do not get the ids of saved ones
    w_->project()->redo();
    ASSERT_TRUE(w_->project()->saveProjectAsPath(text(root_ / "p.cutpro")));
    close();
    w_ = std::make_unique<AppWorkspace>(root_ / "app");
    ASSERT_TRUE(w_->project()->openProjectPath(text(root_ / "p.cutpro")));
    w_->mediaBin()->setSelectedAssetId(second_);
    ASSERT_TRUE(w_->source()->insert()); // Without opening it
    EXPECT_FALSE(w_->source()->isOpen());
    EXPECT_EQ(timeline(), "v1:second 0+10<10 | v1:first 10+60<0 | a1:second 0+10<10 | a1:first 10+60<0");
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(first_, {}, -1.0));
}

TEST_F(SourceMonitorAppTest, TargetTracks) {
    auto* t = w_->timeline();
    auto* source = w_->source();
    EXPECT_EQ(t->targetVideoTrackId(), "v1");
    EXPECT_EQ(t->targetAudioTrackId(), "a1");
    w_->mediaBin()->setSelectedAssetId(first_);
    t->toggleTrackTarget("v2");
    ASSERT_TRUE(source->insert());
    EXPECT_EQ(timeline(), "v2:first 0+60<0 | a1:first 0+60<0");
    t->toggleTrackTarget("v2"); // Off: the sound only
    EXPECT_EQ(t->targetVideoTrackId(), "");
    ASSERT_TRUE(source->overwrite());
    EXPECT_EQ(timeline(), "v2:first 0+60<0 | a1:first 0+60<0 | a1:first 60+60<0");
    t->toggleTrackTarget("a1");
    EXPECT_FALSE(source->insert());
    EXPECT_TRUE(w_->project()->statusMessage().contains("target"));

    // A track that was chosen and then locked is not replaced silently
    t->toggleTrackTarget("v1");
    ASSERT_TRUE(t->toggleTrackLock("v1"));
    EXPECT_EQ(t->targetVideoTrackId(), "v1");
    EXPECT_FALSE(source->insert());
    EXPECT_TRUE(w_->project()->statusMessage().contains("locked"));
}

TEST_F(SourceMonitorAppTest, FasterAndBackwards) {
    auto* player = w_->playback();
    ASSERT_TRUE(w_->source()->open(second_));
    player->shuttle(1);
    EXPECT_TRUE(player->isPlaying());
    EXPECT_EQ(player->playbackRate(), 1);
    player->shuttle(1);
    EXPECT_EQ(player->playbackRate(), 2);
    player->shuttle(-1);
    EXPECT_EQ(player->playbackRate(), -1);
    for (int i = 0; i < 5; ++i) player->shuttle(-1);
    EXPECT_EQ(player->playbackRate(), -8);
    player->shuttle(0);
    EXPECT_FALSE(player->isPlaying());
    EXPECT_EQ(player->playbackRate(), 1);

    // Twice as fast: two seconds in one. It stops on the last frame.
    player->seekToStart();
    QElapsedTimer time;
    time.start();
    player->shuttle(1);
    player->shuttle(1);
    ASSERT_TRUE(pump([&] { return !player->isPlaying(); }, 5000));
    EXPECT_GT(time.elapsed(), 700);
    EXPECT_LT(time.elapsed(), 1800);
    ASSERT_TRUE(shows(120 + kFrames - 1));
    // Backwards the pictures come in the other order, and it stops at the start
    int seen = 1000;
    int pictures = 0;
    bool inOrder = true;
    const auto watch = QObject::connect(player, &PlaybackController::frameReady, player, [&] {
        const int now = brightness(player->latestFrameDescriptor());
        inOrder = inOrder && now <= seen;
        pictures += now != seen ? 1 : 0;
        seen = now;
    });
    player->shuttle(-1);
    ASSERT_TRUE(pump([&] { return !player->isPlaying(); }, 6000));
    QObject::disconnect(watch);
    EXPECT_TRUE(inOrder);
    EXPECT_GT(pictures, 20);
    ASSERT_TRUE(shows(120));
    player->shuttle(-1);
    EXPECT_FALSE(player->isPlaying());
    EXPECT_NEAR(player->playheadSeconds(), 0.0, 1e-9);
}

TEST_F(SourceMonitorAppTest, ClosesWithItsFile) {
    auto* source = w_->source();
    ASSERT_TRUE(source->open(second_));
    w_->project()->undo(); // Its import
    EXPECT_FALSE(source->isOpen());
    EXPECT_FALSE(w_->playback()->sourceOpen());
    ASSERT_TRUE(source->open(first_));
    w_->playback()->play();
    w_->project()->newProject("Other");
    EXPECT_FALSE(source->isOpen());
    EXPECT_FALSE(w_->playback()->isPlaying());
    EXPECT_FALSE(source->insert());
}

} // namespace
} // namespace cutpro::app
