#include "app_workspace.h"

#include <cutpro/core/model/color_preset.h>

#include <QCoreApplication>
#include <QImage>
#include <QQuickAsyncImageProvider>
#include <QUrl>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

bool pump(const std::function<bool()>& done) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (std::chrono::steady_clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

[[nodiscard]] QUrl url(const fs::path& p) {
    return QUrl::fromLocalFile(QString::fromStdU16String(p.u16string()));
}

// Two pictures on the main track
class ColorPresetAppTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = fs::temp_directory_path() /
                ("cutpro_color_app_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root_);
        QImage image(64, 36, QImage::Format_RGB32);
        image.fill(QColor(120, 100, 80));
        const QString file = QString::fromStdU16String((root_ / "a.png").u16string());
        ASSERT_TRUE(image.save(file));
        start();
        w_->mediaBin()->importFilePaths({file});
        ASSERT_TRUE(pump([&] { return w_->mediaBin()->rowCount() == 1 && !w_->mediaBin()->busyImporting(); }));
        const QString asset = QString::fromStdString(w_->project()->project().assets.begin()->first.value());
        ASSERT_TRUE(w_->timeline()->addAssetToTimeline(asset, QString(), 0.0));
        first_ = w_->timeline()->selectedClipId();
        ASSERT_TRUE(w_->timeline()->addAssetToTimeline(asset, QString(), 20.0));
        second_ = w_->timeline()->selectedClipId();
        ASSERT_NE(first_, second_);
        w_->timeline()->selectClip(first_);
    }
    void TearDown() override {
        w_.reset();
        std::error_code ec;
        fs::remove_all(root_, ec);
    }
    void start() {
        w_ = std::make_unique<AppWorkspace>(root_ / "app");
        ASSERT_TRUE(finished());
    }
    [[nodiscard]] ColorPresetController& lib() const { return *w_->colorPresets(); }
    [[nodiscard]] bool finished() const {
        return pump([&] { return !lib().busy(); });
    }
    [[nodiscard]] const core::ColorGrade& grade(const QString& id) const {
        for (const core::Track& t : w_->project()->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) {
                if (QString::fromStdString(c.id.value()) == id) return c.colorGrade;
            }
        }
        throw std::runtime_error("no such clip");
    }
    [[nodiscard]] QString customId(int index) const {
        return lib().customPresets().at(index).toMap().value(QStringLiteral("id")).toString();
    }
    [[nodiscard]] fs::path makeLut(const char* name) const {
        std::ofstream out(root_ / name);
        out << "LUT_3D_SIZE 2\n";
        for (int i = 0; i < 8; ++i) out << (1 - (i & 1)) << ' ' << ((i >> 1) & 1) << ' ' << ((i >> 2) & 1) << '\n';
        return root_ / name;
    }

    fs::path root_;
    std::unique_ptr<AppWorkspace> w_;
    QString first_;
    QString second_;
};

TEST_F(ColorPresetAppTest, CardsHaveAPictureAsSoonAsTheyAreListed) {
    const std::unique_ptr<QQuickImageProvider> provider(w_->library()->createImageProvider());
    auto& images = static_cast<QQuickAsyncImageProvider&>(*provider);
    std::unique_ptr<QQuickImageResponse> response;
    bool done = false;
    const auto request = [&](const QString& id) {
        response.reset(images.requestImageResponse(QStringLiteral("still/color/") + QString::fromLatin1(QUrl::toPercentEncoding(id)) + QStringLiteral("?1"), {}));
        QObject::connect(response.get(), &QQuickImageResponse::finished, &lib(), [&done] { done = true; }, Qt::QueuedConnection);
    };
    // The cards ask from inside the last signal; the list must be in place by then
    bool listed = false;
    QObject::connect(&lib(), &ColorPresetController::previewsChanged, &lib(), [&] { listed = lib().customPresets().size() == 1; });
    QObject::connect(&lib(), &ColorPresetController::presetsChanged, &lib(), [&] {
        EXPECT_TRUE(listed);
        request(customId(0));
    });
    w_->inspector()->setCgExposure(0.5);
    ASSERT_TRUE(lib().saveSelected(QStringLiteral("Mine")));
    ASSERT_TRUE(pump([&] { return done; }));
    EXPECT_TRUE(response->errorString().isEmpty());
}

TEST_F(ColorPresetAppTest, ApplyingIsOneUndoStepForAllSelectedClips) {
    ASSERT_GE(lib().builtInPresets().size(), 6);
    const QString id = QStringLiteral("teal_and_orange");
    const core::ColorGrade look = core::ColorPresetCatalog::find("teal_and_orange")->grade;

    ASSERT_TRUE(lib().apply(id));
    EXPECT_EQ(grade(first_), look);
    EXPECT_EQ(grade(second_), core::ColorGrade{});
    EXPECT_EQ(lib().activePresetId(), id);
    w_->project()->undo();
    EXPECT_EQ(grade(first_), core::ColorGrade{});
    EXPECT_TRUE(lib().activePresetId().isEmpty());

    w_->timeline()->selectClip(first_);
    w_->timeline()->toggleClipSelection(second_);
    ASSERT_EQ(w_->timeline()->selectedClipIds().size(), 2);
    ASSERT_TRUE(lib().apply(id));
    EXPECT_EQ(grade(first_), look);
    EXPECT_EQ(grade(second_), look);
    ASSERT_TRUE(lib().apply(id)); // Nothing left to change, so no second undo step
    w_->project()->undo();
    EXPECT_EQ(grade(first_), core::ColorGrade{});
    EXPECT_EQ(grade(second_), core::ColorGrade{});

    // The mark goes away as soon as the look is changed by hand
    w_->timeline()->selectClip(first_);
    ASSERT_TRUE(lib().apply(id));
    w_->inspector()->setCgExposure(1.0);
    EXPECT_TRUE(lib().activePresetId().isEmpty());

    EXPECT_FALSE(lib().apply(QStringLiteral("nothing")));
    w_->timeline()->clearSelection();
    EXPECT_FALSE(lib().apply(id));
    EXPECT_TRUE(lib().statusIsError());
}

TEST_F(ColorPresetAppTest, SaveShareImportAndDelete) {
    EXPECT_FALSE(lib().saveSelected(QStringLiteral("Empty"))); // Nothing changed yet
    EXPECT_TRUE(lib().statusIsError());

    const fs::path lut = makeLut("client.cube");
    w_->inspector()->setCgExposure(0.4);
    ASSERT_TRUE(w_->inspector()->loadCubeLutUrl(url(lut)));
    EXPECT_FALSE(lib().saveSelected(QStringLiteral("  ")));
    ASSERT_TRUE(lib().saveSelected(QStringLiteral("Client")));
    ASSERT_TRUE(finished());
    EXPECT_FALSE(lib().statusIsError()) << lib().statusText().toStdString();
    ASSERT_EQ(lib().customPresets().size(), 1);
    fs::remove(lut); // The preset has its own copy

    w_->timeline()->selectClip(second_);
    ASSERT_TRUE(lib().apply(customId(0)));
    EXPECT_FLOAT_EQ(grade(second_).basic.exposure, 0.4f);
    const fs::path kept = grade(second_).lut.lutPath;
    EXPECT_EQ(kept.parent_path(), lib().userPresetsDirectory());
    EXPECT_TRUE(fs::exists(kept));
    EXPECT_EQ(lib().activePresetId(), customId(0));

    // Export writes the pair; importing it gives a second preset
    const fs::path shared = root_ / "shared" / "look.cpcolor";
    ASSERT_TRUE(lib().exportToUrl(customId(0), url(shared)));
    ASSERT_TRUE(finished());
    EXPECT_TRUE(fs::exists(shared));
    EXPECT_TRUE(fs::exists(root_ / "shared" / "look.lut.cube"));
    EXPECT_TRUE(lib().statusText().contains(QStringLiteral("look.lut.cube")));
    ASSERT_TRUE(lib().importUrl(url(shared)));
    ASSERT_TRUE(finished());
    EXPECT_FALSE(lib().statusIsError()) << lib().statusText().toStdString();
    EXPECT_EQ(lib().customPresets().size(), 2);

    // A broken LUT or a file of another kind changes nothing
    std::ofstream(root_ / "shared" / "look.lut.cube") << "nonsense";
    ASSERT_TRUE(lib().importUrl(url(shared)));
    ASSERT_TRUE(finished());
    EXPECT_TRUE(lib().statusIsError());
    ASSERT_TRUE(lib().importUrl(url(root_ / "a.png")));
    ASSERT_TRUE(finished());
    EXPECT_TRUE(lib().statusIsError());
    EXPECT_EQ(lib().customPresets().size(), 2);

    // Without the LUT the rest still arrives, and the user is told
    fs::remove(root_ / "shared" / "look.lut.cube");
    ASSERT_TRUE(lib().importUrl(url(shared)));
    ASSERT_TRUE(finished());
    EXPECT_TRUE(lib().statusIsError());
    EXPECT_EQ(lib().customPresets().size(), 3);

    // Deleting keeps the LUT that a clip still uses, and nothing takes over its name
    const QString first = QStringLiteral("custom:color_client");
    ASSERT_TRUE(lib().remove(first));
    ASSERT_TRUE(finished());
    EXPECT_EQ(lib().customPresets().size(), 2);
    EXPECT_TRUE(fs::exists(kept));
    ASSERT_TRUE(lib().saveSelected(QStringLiteral("Client")));
    ASSERT_TRUE(finished());
    EXPECT_FALSE(fs::exists(lib().userPresetsDirectory() / "color_client.cpcolor"));
    EXPECT_EQ(lib().customPresets().size(), 3);
    EXPECT_FALSE(lib().remove(QStringLiteral("clean_boost"))); // Built in

    w_.reset();
    start(); // Still there after a restart
    EXPECT_EQ(lib().customPresets().size(), 3);
}

} // namespace
} // namespace cutpro::app
