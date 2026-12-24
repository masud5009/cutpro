#include "app_workspace.h"

#include <cutpro/core/model/design_catalog.h>

#include "../ai/tiny_onnx_builder.h"

#include <QCoreApplication>
#include <QImage>
#include <QPainter>
#include <QUrl>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <thread>

namespace cutpro::app {
namespace {

constexpr double kView = 800.0; // Viewport width and height in pixels
constexpr double kMargin = 10.0;

[[nodiscard]] QString str(const std::filesystem::path& p) {
    return QString::fromStdU16String(p.u16string());
}

bool pump(const std::function<bool()>& done, int timeoutMs = 20000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

class OneFace final : public ai::IFaceFinder {
public:
    explicit OneFace(ai::PictureRect box) : box_(box) {}
    core::Result<std::vector<ai::PictureRect>> find(const ai::Picture&) override { return std::vector{box_}; }

private:
    ai::PictureRect box_;
};

class ImageStudioTest : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<int> sNumber{0};
        root_ = std::filesystem::temp_directory_path() /
                ("cutpro_images_" + std::to_string(++sNumber) + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root_ / "app");
    }
    void TearDown() override {
        QCoreApplication::processEvents();
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
    }

    // An orange disc on a blue wall with a green dot in the corner
    [[nodiscard]] QUrl photo(const char* name, int w = 480, int h = 320) const {
        QImage image(w, h, QImage::Format_RGB888);
        image.fill(QColor(50, 90, 170));
        QPainter p(&image);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(235, 140, 40));
        p.drawEllipse(QPointF(w * 0.5, h * 0.5), h * 0.3, h * 0.3);
        p.setBrush(QColor(20, 220, 60));
        p.drawEllipse(QPointF(w * 0.1, h * 0.15), h * 0.05, h * 0.05);
        p.end();
        const auto file = root_ / name;
        EXPECT_TRUE(image.save(str(file)));
        return QUrl::fromLocalFile(str(file));
    }

    [[nodiscard]] static bool settle(AppWorkspace& w) {
        return pump([&] { return !w.images()->busy() && !w.mediaBin()->busyImporting(); });
    }

    [[nodiscard]] static const core::MediaAsset& shown(AppWorkspace& w) {
        for (const core::Track& t : w.project()->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) {
                if (QString::fromStdString(c.id.value()) == w.timeline()->selectedClipId()) {
                    return w.project()->project().assets.at(std::get<core::MediaClipSource>(c.source).assetId);
                }
            }
        }
        static const core::MediaAsset none;
        return none;
    }

    [[nodiscard]] static QImage image(const core::MediaAsset& a) { return QImage(str(a.filePath)).convertToFormat(QImage::Format_ARGB32); }

    void open(AppWorkspace& w, const QUrl& file) {
        w.images()->openPicture(file);
        ASSERT_TRUE(settle(w));
        ASSERT_TRUE(w.images()->hasPicture()) << w.images()->statusText().toStdString();
    }

    // Paints from one place of the picture to another, given as fractions
    static void paintStroke(AppWorkspace& w, double x0, double y0, double x1, double y1) {
        const auto* seq = w.project()->activeSequence();
        const double aspect = static_cast<double>(seq->width) / seq->height;
        const double room = kView - 2 * kMargin;
        const double cw = aspect >= 1.0 ? room : room * aspect;
        const double ch = cw / aspect;
        const auto px = [&](double u) { return (kView - cw) / 2 + u * cw; };
        const auto py = [&](double v) { return (kView - ch) / 2 + v * ch; };
        ASSERT_TRUE(w.images()->strokeBegin(px(x0), py(y0), kView, kView, kMargin));
        for (int i = 1; i <= 10; ++i) w.images()->strokeMove(px(x0 + (x1 - x0) * i / 10), py(y0 + (y1 - y0) * i / 10), kView, kView, kMargin);
        w.images()->strokeEnd();
    }

    std::filesystem::path root_;
};

TEST_F(ImageStudioTest, EditsArePartOfTheProjectAndCanBeUndone) {
    AppWorkspace w(root_ / "app");
    auto* images = w.images();
    EXPECT_FALSE(images->setAmount(QStringLiteral("denoise"), 0.5)); // Nothing is selected
    const std::size_t sequences = w.project()->project().sequences.size();
    open(w, photo("a.png"));
    EXPECT_EQ(w.project()->sequenceWidth(), 480);
    EXPECT_EQ(w.project()->sequenceHeight(), 320);
    EXPECT_EQ(images->sizeText(), QStringLiteral("480 x 320"));
    const core::AssetId original = shown(w).id;

    // One drag of a slider is one step, however many results it gave
    images->beginAdjust();
    EXPECT_FALSE(images->setAmount(QStringLiteral("nonsense"), 0.5));
    for (const double v : {0.2, 0.5, 0.9}) {
        ASSERT_TRUE(images->setAmount(QStringLiteral("autoTone"), v));
        EXPECT_TRUE(images->busy());
        ASSERT_TRUE(settle(w));
        ASSERT_FALSE(images->statusIsError()) << images->statusText().toStdString();
        EXPECT_NE(shown(w).id, original);
        EXPECT_FLOAT_EQ(shown(w).imageEdit->enhance.autoTone, static_cast<float>(v));
    }
    EXPECT_EQ(w.project()->project().assets.size(), 2u) << "versions in between are gone";
    EXPECT_FALSE(w.mediaBin()->thumbnailUrlForAsset(shown(w).id.value()).isEmpty());
    ASSERT_TRUE(images->setUpscale(2));
    ASSERT_TRUE(settle(w));
    EXPECT_EQ(image(shown(w)).width(), 960);
    EXPECT_EQ(images->sizeText(), QStringLiteral("480 x 320  to  960 x 640"));
    w.project()->undo();
    EXPECT_EQ(images->recipe().value(QStringLiteral("upscale")).toInt(), 1);
    EXPECT_NEAR(images->recipe().value(QStringLiteral("autoTone")).toDouble(), 0.9, 1e-6);
    w.project()->undo();
    EXPECT_EQ(shown(w).id, original);
    EXPECT_FALSE(images->isEdited());
    w.project()->redo();
    w.project()->redo();
    EXPECT_EQ(images->recipe().value(QStringLiteral("upscale")).toInt(), 2);

    // A change right before undo must not come back later
    ASSERT_TRUE(images->setAmount(QStringLiteral("detail"), 0.7));
    w.project()->undo();
    ASSERT_TRUE(settle(w));
    EXPECT_NEAR(images->recipe().value(QStringLiteral("detail")).toDouble(), 0.0, 1e-6);
    ASSERT_TRUE(images->resetPicture());
    ASSERT_TRUE(settle(w));
    EXPECT_EQ(shown(w).id, original);

    ASSERT_TRUE(images->setAmount(QStringLiteral("detail"), 0.7));
    images->cancel();
    ASSERT_TRUE(settle(w));
    EXPECT_FALSE(images->isEdited());

    images->openPicture(QUrl::fromLocalFile(str(root_ / "missing.png")));
    ASSERT_TRUE(settle(w));
    EXPECT_TRUE(images->statusIsError());
    EXPECT_EQ(w.project()->project().sequences.size(), sequences + 1);
    w.shutdown();
}

TEST_F(ImageStudioTest, BrushRemovesObjectsAndCorrectsTheCutout) {
    AppWorkspace w(root_ / "app");
    auto* images = w.images();
    open(w, photo("a.jpg"));
    EXPECT_FALSE(images->strokeBegin(400, 400, kView, kView, kMargin)); // No brush yet
    images->setBrushMode(1);
    images->setBrushSize(0.05);
    EXPECT_GT(images->brushRadiusPx(kView, kView, kMargin), 30.0);
    paintStroke(w, 0.08, 0.15, 0.12, 0.15);
    EXPECT_EQ(images->viewportStrokes(kView, kView, kMargin).size(), 1);
    ASSERT_TRUE(settle(w));
    ASSERT_FALSE(images->statusIsError()) << images->statusText().toStdString();
    EXPECT_TRUE(images->viewportStrokes(kView, kView, kMargin).isEmpty());
    const QColor wall = image(shown(w)).pixelColor(48, 48);
    EXPECT_NEAR(wall.green(), 90, 12) << "the green dot is gone";
    EXPECT_NEAR(wall.blue(), 170, 12);

    ASSERT_TRUE(images->setBackgroundMode(1));
    ASSERT_TRUE(settle(w));
    EXPECT_EQ(image(shown(w)).pixelColor(20, 300).alpha(), 0);
    EXPECT_EQ(image(shown(w)).pixelColor(240, 160).alpha(), 255);
    images->setBrushMode(2);
    paintStroke(w, 0.05, 0.9, 0.1, 0.9);
    ASSERT_TRUE(settle(w));
    EXPECT_GT(image(shown(w)).pixelColor(36, 288).alpha(), 230);
    EXPECT_EQ(images->viewportStrokes(kView, kView, kMargin).size(), 1);
    ASSERT_TRUE(images->clearStrokes(2));
    ASSERT_TRUE(images->setBackgroundColor(0, QStringLiteral("#FF0000")));
    ASSERT_TRUE(images->setBackgroundMode(2));
    ASSERT_TRUE(settle(w));
    EXPECT_GT(image(shown(w)).pixelColor(20, 300).red(), 250);
    EXPECT_FALSE(images->setBackgroundMode(5)); // No picture was chosen
    ASSERT_TRUE(images->setBackgroundPicture(photo("beach.png", 200, 300)));
    ASSERT_TRUE(settle(w));
    EXPECT_NEAR(image(shown(w)).pixelColor(20, 300).blue(), 170, 6);

    // The face cutout is another crop, where the brush would not match
    images->setFindersForTesting([] { return std::pair<std::unique_ptr<ai::IFaceFinder>, std::unique_ptr<ai::ITextFinder>>{std::make_unique<OneFace>(ai::PictureRect{190, 110, 100, 110}), nullptr}; });
    ASSERT_TRUE(images->resetPicture());
    ASSERT_TRUE(settle(w));
    EXPECT_EQ(images->brushMode(), 0);
    ASSERT_TRUE(images->setBackgroundSubject(1));
    ASSERT_TRUE(settle(w));
    ASSERT_FALSE(images->statusIsError()) << images->statusText().toStdString();
    EXPECT_LT(image(shown(w)).width(), 200);
    EXPECT_EQ(image(shown(w)).pixelColor(1, 1).alpha(), 0);
    images->setBrushMode(2);
    EXPECT_FALSE(images->strokeBegin(400, 400, kView, kView, kMargin));

    images->savePicture(QUrl::fromLocalFile(str(root_ / "saved")));
    ASSERT_TRUE(settle(w));
    EXPECT_TRUE(std::filesystem::exists(root_ / "saved.png"));
    w.shutdown();
}

TEST_F(ImageStudioTest, MissingEditedPicturesAreMadeAgain) {
    AppWorkspace w(root_ / "app");
    auto* images = w.images();
    open(w, photo("a.png"));
    const QString clip = w.timeline()->selectedClipId();
    ASSERT_TRUE(images->setBackgroundMode(1));
    ASSERT_TRUE(settle(w));
    const auto file = shown(w).filePath;
    const QImage before = image(shown(w));
    ASSERT_TRUE(w.project()->saveProjectAsPath(str(root_ / "p.cutpro")));
    w.project()->newProject(QStringLiteral("Empty"));
    ASSERT_TRUE(settle(w));
    EXPECT_FALSE(images->hasPicture());
    ASSERT_TRUE(std::filesystem::remove(file));
    ASSERT_TRUE(w.project()->openProjectPath(str(root_ / "p.cutpro")));
    ASSERT_TRUE(settle(w));
    EXPECT_FALSE(images->statusIsError()) << images->statusText().toStdString();
    ASSERT_TRUE(std::filesystem::exists(file));
    w.timeline()->selectClip(clip);
    EXPECT_EQ(image(shown(w)), before);
    EXPECT_EQ(images->recipe().value(QStringLiteral("backgroundMode")).toInt(), 1);

    w.project()->newProject(QStringLiteral("Empty"));
    ASSERT_TRUE(settle(w));
    std::filesystem::remove(file);
    std::filesystem::remove(root_ / "a.png");
    ASSERT_TRUE(w.project()->openProjectPath(str(root_ / "p.cutpro")));
    ASSERT_TRUE(settle(w));
    EXPECT_TRUE(images->statusIsError());
    w.shutdown();
}

TEST_F(ImageStudioTest, DesignsTakePhotosTextsAndLooks) {
    AppWorkspace w(root_ / "app");
    auto* images = w.images();
    for (const QVariant& kind : images->designKinds()) {
        const QVariantList templates = images->designTemplates(kind.toMap().value(QStringLiteral("value")).toInt());
        ASSERT_FALSE(templates.isEmpty());
        for (const QVariant& t : templates) {
            const QString id = t.toMap().value(QStringLiteral("id")).toString();
            ASSERT_TRUE(images->createDesign(id)) << id.toStdString();
            ASSERT_TRUE(images->isDesign());
            EXPECT_EQ(images->designTemplateId(), id);
            EXPECT_EQ(images->openPhotoCount(), t.toMap().value(QStringLiteral("photos")).toInt());
        }
    }
    EXPECT_FALSE(images->createDesign(QStringLiteral("nope")));

    // Two pictures side by side: the canvas follows them
    ASSERT_TRUE(images->createDesign(QStringLiteral("combine_side")));
    images->addPhotos({photo("a.png", 400, 300), photo("b.jpg", 200, 300)});
    ASSERT_TRUE(settle(w));
    EXPECT_EQ(images->openPhotoCount(), 0);
    EXPECT_NEAR(static_cast<double>(w.project()->sequenceWidth()) / w.project()->sequenceHeight(), 2.0, 0.02);
    EXPECT_EQ(images->projectPictures().size(), 2);

    ASSERT_TRUE(images->createDesign(QStringLiteral("combine_side")));
    images->addPhotos({QUrl::fromLocalFile(str(root_ / "a.png"))});
    ASSERT_TRUE(settle(w));
    EXPECT_EQ(images->projectPictures().size(), 2) << "a photo that is known is not imported twice";
    EXPECT_EQ(images->openPhotoCount(), 1);

    ASSERT_TRUE(images->setGap(0.05));
    images->beginAdjust();
    ASSERT_TRUE(images->setCorner(0.1));
    ASSERT_TRUE(images->setCorner(0.2));
    w.project()->undo();
    EXPECT_NEAR(images->designCorner(), 0.0, 1e-6);
    EXPECT_NEAR(images->designGap(), 0.05, 1e-6);
    ASSERT_TRUE(images->changeTemplate(QString::fromStdString(core::DesignCatalog::templates().front().id)));
    EXPECT_EQ(images->projectPictures().size(), 2);
    ASSERT_TRUE(images->setPalette(QStringLiteral("night")));
    EXPECT_EQ(images->designPaletteId(), QStringLiteral("night"));

    const QString meme = images->designTemplates(static_cast<int>(core::DesignKind::Meme)).front().toMap().value(QStringLiteral("id")).toString();
    ASSERT_TRUE(images->createDesign(meme));
    ASSERT_FALSE(images->designTexts().isEmpty());
    ASSERT_TRUE(images->setDesignText(0, QStringLiteral("When the tests pass")));
    EXPECT_EQ(images->designTexts().front().compare(QStringLiteral("When the tests pass"), Qt::CaseInsensitive), 0);
    ASSERT_TRUE(images->placePhoto(images->projectPictures().front().toMap().value(QStringLiteral("id")).toString()));

    ASSERT_TRUE(images->exportDesign(QUrl::fromLocalFile(str(root_ / "meme.png")), false, 0.5));
    ASSERT_TRUE(settle(w));
    ASSERT_FALSE(images->statusIsError()) << images->statusText().toStdString();
    const QImage out(str(root_ / "meme.png"));
    EXPECT_EQ(out.width(), w.project()->sequenceWidth() / 2);
    EXPECT_NEAR(out.pixelColor(out.width() / 2, out.height() / 2).red(), 235, 12) << "the photo is in place";

    const QString logo = images->designTemplates(static_cast<int>(core::DesignKind::Logo)).front().toMap().value(QStringLiteral("id")).toString();
    ASSERT_TRUE(images->createDesign(logo));
    ASSERT_TRUE(images->exportDesign(QUrl::fromLocalFile(str(root_ / "logo.png")), true, 1.0));
    ASSERT_TRUE(settle(w));
    const QImage clear = QImage(str(root_ / "logo.png")).convertToFormat(QImage::Format_ARGB32);
    ASSERT_FALSE(clear.isNull());
    EXPECT_EQ(clear.pixelColor(2, 2).alpha(), 0);
    ASSERT_TRUE(images->exportDesign(QUrl::fromLocalFile(str(root_ / "logo_full.png")), false, 1.0));
    ASSERT_TRUE(settle(w));
    const QColor paper = QImage(str(root_ / "logo_full.png")).pixelColor(2, 2);
    const QColor wanted(images->designTemplates(static_cast<int>(core::DesignKind::Logo)).front().toMap().value(QStringLiteral("background")).toString());
    EXPECT_NEAR(paper.red(), wanted.red(), 2);
    EXPECT_NEAR(paper.blue(), wanted.blue(), 2);
    EXPECT_TRUE(pump([&] {
        const auto live = w.playback()->latestFrameDescriptor();
        return live != nullptr && std::abs(live->clearColor.r - wanted.redF()) < 0.01 && std::abs(live->clearColor.b - wanted.blueF()) < 0.01;
    }, 5000)) << "the preview has the same background";
    EXPECT_TRUE(images->exportDesign(QUrl::fromLocalFile(str(root_ / "logo.jpg")), true, 1.0));
    ASSERT_TRUE(settle(w));
    EXPECT_TRUE(images->statusIsError()) << "JPEG has no transparency";
    w.shutdown();
}

TEST_F(ImageStudioTest, GeneratesWithAModelOfTheUser) {
    AppWorkspace w(root_ / "app");
    auto* images = w.images();
    images->refreshModels();
    pump([] { return false; }, 100);
    EXPECT_FALSE(images->canGenerate());
    EXPECT_FALSE(images->generate(QStringLiteral("a cat"), {}, 0, 7));

    const auto folder = root_ / "app" / "models" / "image-generation" / "tiny";
    std::filesystem::create_directories(folder / "tokenizer");
    std::ofstream(folder / "tokenizer" / "vocab.json") << R"({"a</w>":1,"<|startoftext|>":20,"<|endoftext|>":21})";
    std::ofstream(folder / "tokenizer" / "merges.txt") << "#version: 0.2\n";
    ASSERT_TRUE(ai::test::writeTinyGraph(folder / "text_encoder" / "model.onnx", {{"input_ids", 7, {1, 77}}}, {"last_hidden_state", 1, {1, 77, 1}}, {},
                                         {{"Cast", {"input_ids"}, "f", {{"to", {1}}}}, {"Unsqueeze", {"f"}, "last_hidden_state", {{"axes", {2}}}, true}}));
    ASSERT_TRUE(ai::test::writeTinyGraph(folder / "unet" / "model.onnx",
                                         {{"sample", 1, {-1, 4, -1, -1}}, {"timestep", 1, {1}}, {"encoder_hidden_states", 1, {-1, -1, 1}}, {"timestep_cond", 1, {-1, 256}}},
                                         {"out_sample", 1, {-1, 4, -1, -1}}, {}, {{"Identity", {"sample"}, "out_sample", {}}}));
    ASSERT_TRUE(ai::test::writeTinyGraph(folder / "vae_decoder" / "model.onnx", {{"latent_sample", 1, {-1, 4, -1, -1}}}, {"sample", 1, {-1, 3, -1, -1}},
                                         {{"w", {3, 4, 1, 1}, {0.05f, 0, 0, 0, 0, 0.05f, 0, 0, 0, 0, 0.05f, 0}}, {"roi", {0}, {}}, {"scales", {4}, {1, 1, 8, 8}}},
                                         {{"Conv", {"latent_sample", "w"}, "rgb", {}}, {"Resize", {"rgb", "roi", "scales"}, "sample", {}}}));
    images->refreshModels();
    ASSERT_TRUE(pump([&] { return images->canGenerate(); }));
    EXPECT_EQ(images->generatorModelId(), QStringLiteral("tiny"));
    EXPECT_FALSE(images->generate(QStringLiteral("  "), {}, 0, 7));
    ASSERT_TRUE(images->generate(QStringLiteral("a cat"), {}, 1, 7));
    ASSERT_TRUE(settle(w));
    ASSERT_FALSE(images->statusIsError()) << images->statusText().toStdString();
    ASSERT_EQ(images->projectPictures().size(), 1);
    const auto& asset = w.project()->project().assets.begin()->second;
    EXPECT_EQ(asset.licenseNote, "Made with AI (tiny)");
    EXPECT_EQ(asset.video->width, 768u);
    std::size_t clips = 0;
    for (const core::Track& t : w.project()->activeSequence()->tracks) clips += t.clips.size();
    EXPECT_EQ(clips, 1u);
    w.shutdown();
}

} // namespace
} // namespace cutpro::app
