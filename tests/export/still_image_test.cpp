#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/export/pipeline/cover_frame_exporter.h>
#include <cutpro/export/pipeline/still_image_io.h>
#include <cutpro/media/probe/media_prober.h>

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QString>
#include <QtGui/QImage>

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>

namespace cutpro::export_engine {
namespace {

class StillImageTest : public ::testing::Test {
protected:
    static void SetUpTestSuite() { // Qt finds its JPEG plugin only with an application object
        static int argc = 1;
        static char name[] = "cutpro_export_tests";
        static char* argv[] = {name, nullptr};
        if (QCoreApplication::instance() == nullptr) app_ = std::make_unique<QCoreApplication>(argc, argv);
    }
    static void TearDownTestSuite() { app_.reset(); }
    void SetUp() override {
        dir_ = std::filesystem::temp_directory_path() / ("cutpro_still_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
        std::filesystem::create_directories(dir_);
    }
    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }

    [[nodiscard]] std::filesystem::path save(const QImage& image, const char* name) const {
        const auto path = dir_ / name;
        EXPECT_TRUE(image.save(QString::fromStdString(path.string()), nullptr, 98)) << name;
        return path;
    }

    // Renders the picture alone on a canvas of its own size
    [[nodiscard]] QImage render(const std::filesystem::path& file, bool transparent, std::uint32_t w = 0, std::uint32_t h = 0) const {
        const auto probed = media::MediaProber::probeFile(file, core::AssetId{"pic"});
        EXPECT_TRUE(probed.hasValue());
        if (!probed) return {};
        core::Project project;
        project.assets.emplace(probed->asset.id, probed->asset);
        core::Sequence seq;
        seq.id = core::SequenceId{"s"};
        seq.frameRate = core::kRate30;
        seq.width = w != 0 ? w : probed->asset.video->width;
        seq.height = h != 0 ? h : probed->asset.video->height;
        core::Track track;
        track.id = core::TrackId{"v"};
        core::Clip clip;
        clip.id = core::ClipId{"c"};
        clip.source = core::MediaClipSource{probed->asset.id};
        clip.timelineStart = core::RationalTime{0, core::kRate30};
        clip.duration = core::RationalTime{90, core::kRate30};
        clip.sourceIn = core::RationalTime{0, core::kRate30};
        track.clips.push_back(clip);
        seq.tracks.push_back(track);
        project.activeSequenceId = seq.id;
        project.sequences.emplace(seq.id, seq);
        const auto snapshot = core::SequenceSnapshot::create(project, seq.id, 1);
        CoverExportOptions options;
        options.outputPath = dir_ / "out.png";
        options.transparentBackground = transparent;
        const auto done = CoverFrameExporter::exportCoverImage(**snapshot, options);
        EXPECT_TRUE(done.hasValue()) << (done ? "" : done.error().message);
        return QImage(QString::fromStdString(options.outputPath.string())).convertToFormat(QImage::Format_RGBA8888);
    }

    std::filesystem::path dir_;
    static inline std::unique_ptr<QCoreApplication> app_;
};

constexpr std::array<QRgb, 6> kColors{qRgb(220, 30, 30), qRgb(30, 200, 40), qRgb(30, 50, 220), qRgb(250, 220, 20), qRgb(128, 128, 128), qRgb(250, 250, 250)};

[[nodiscard]] QImage bars(int w, int h) {
    QImage image(w, h, QImage::Format_RGB888);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) image.setPixel(x, y, kColors[static_cast<std::size_t>(x * 6 / w)]);
    }
    return image;
}

} // namespace

TEST_F(StillImageTest, ColoursSurviveInEveryFormatAndSize) {
    struct Case { const char* name; int w; int h; };
    for (const Case c : {Case{"small.png", 600, 300}, Case{"large.png", 1920, 1080}, Case{"small.jpg", 600, 300}, Case{"large.jpg", 1920, 1080}, Case{"small.bmp", 600, 300}}) {
        const QImage out = render(save(bars(c.w, c.h), c.name), false);
        ASSERT_EQ(out.width(), c.w) << c.name;
        for (int i = 0; i < 6; ++i) {
            const QRgb want = kColors[static_cast<std::size_t>(i)];
            const QRgb got = out.pixel(c.w * (2 * i + 1) / 12, c.h / 2);
            EXPECT_NEAR(qRed(got), qRed(want), 6) << c.name << " bar " << i;
            EXPECT_NEAR(qGreen(got), qGreen(want), 6) << c.name << " bar " << i;
            EXPECT_NEAR(qBlue(got), qBlue(want), 6) << c.name << " bar " << i;
        }
    }
}

TEST_F(StillImageTest, TransparentPicturesShowWhatIsBelowThem) {
    QImage image(400, 300, QImage::Format_ARGB32);
    image.fill(qRgba(200, 60, 40, 0));
    for (int y = 0; y < 300; ++y) {
        for (int x = 100; x < 300; ++x) image.setPixel(x, y, qRgba(200, 60, 40, x < 200 ? 255 : 128));
    }
    const auto file = save(image, "cut.png");
    const QImage clear = render(file, true);
    EXPECT_EQ(qAlpha(clear.pixel(30, 150)), 0);
    EXPECT_EQ(qAlpha(clear.pixel(150, 150)), 255);
    EXPECT_NEAR(qAlpha(clear.pixel(250, 150)), 128, 4);
    EXPECT_NEAR(qRed(clear.pixel(250, 150)), 200, 8);
    const QImage black = render(file, false);
    EXPECT_LT(qRed(black.pixel(30, 150)), 4);
    EXPECT_NEAR(qRed(black.pixel(250, 150)), 100, 8);

    // With a palette, as many stickers and logos have
    const QImage indexed = image.convertToFormat(QImage::Format_Indexed8);
    EXPECT_EQ(qAlpha(render(save(indexed, "indexed.png"), true).pixel(30, 150)), 0);

    CoverExportOptions jpeg;
    jpeg.outputPath = dir_ / "x.jpg";
    jpeg.transparentBackground = true;
    core::Project project = core::Project{};
    core::Sequence seq;
    seq.id = core::SequenceId{"s"};
    seq.frameRate = core::kRate30;
    project.sequences.emplace(seq.id, seq);
    EXPECT_FALSE(CoverFrameExporter::exportCoverImage(**core::SequenceSnapshot::create(project, seq.id, 1), jpeg).hasValue());
}

TEST_F(StillImageTest, PicturesAreRecognizedAndTurnedUpright) {
    const auto png = media::MediaProber::probeFile(save(bars(320, 200), "a.png"), core::AssetId{"a"});
    ASSERT_TRUE(png.hasValue());
    EXPECT_EQ(png->asset.kind, core::MediaKind::Image);

    // Top half red, bottom half blue, stored lying on its side with the note "turn 90 degrees clockwise"
    QImage stored(300, 200, QImage::Format_RGB888);
    for (int y = 0; y < 200; ++y) {
        for (int x = 0; x < 300; ++x) stored.setPixel(x, y, x < 150 ? qRgb(220, 30, 30) : qRgb(30, 50, 220));
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    ASSERT_TRUE(stored.save(&buffer, "JPG", 98));
    const std::array<unsigned char, 36> exif{0xFF, 0xE1, 0x00, 0x22, 'E', 'x', 'i', 'f', 0, 0, 'I', 'I', 42, 0, 8, 0, 0, 0,
                                             1, 0, 0x12, 0x01, 3, 0, 1, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0};
    const auto file = dir_ / "camera.jpg";
    {
        std::ofstream out(file, std::ios::binary);
        out.write(bytes.constData(), 2);
        out.write(reinterpret_cast<const char*>(exif.data()), static_cast<std::streamsize>(exif.size()));
        out.write(bytes.constData() + 2, bytes.size() - 2);
    }
    const auto upright = readStillImage(file);
    ASSERT_TRUE(upright.hasValue());
    EXPECT_EQ(upright->width, 200u);
    EXPECT_EQ(upright->height, 300u);
    EXPECT_GT(upright->row(20)[100 * 4], 180);
    const auto probed = media::MediaProber::probeFile(file, core::AssetId{"a"});
    ASSERT_TRUE(probed.hasValue());
    EXPECT_EQ(probed->asset.kind, core::MediaKind::Image);
    EXPECT_EQ(probed->asset.duration.value(), 0) << "a picture lasts as long as its clip";
    const QImage shown = render(file, false, 200, 300);
    EXPECT_GT(qRed(shown.pixel(100, 20)), 180);
    EXPECT_GT(qBlue(shown.pixel(100, 280)), 180);
    EXPECT_GT(qRed(shown.pixel(5, 140)), 180) << "the picture fills the canvas";
}

TEST_F(StillImageTest, SavingKeepsPixelsAndReportsProblems) {
    ai::Picture p(50, 40);
    for (std::size_t i = 0; i < p.rgba.size(); ++i) p.rgba[i] = static_cast<std::uint8_t>(i * 7);
    for (const bool fast : {false, true}) {
        ASSERT_TRUE(writeStillImage(p, dir_ / "sub" / "a.png", {94, fast}).hasValue());
        const auto back = readStillImage(dir_ / "sub" / "a.png");
        ASSERT_TRUE(back.hasValue());
        EXPECT_EQ(back->rgba, p.rgba);
    }
    ai::Picture clear(16, 16);
    for (std::size_t i = 3; i < clear.rgba.size(); i += 4) clear.rgba[i] = 0;
    ASSERT_TRUE(writeStillImage(clear, dir_ / "b.jpg").hasValue());
    EXPECT_GT(readStillImage(dir_ / "b.jpg")->rgba[0], 250);
    EXPECT_FALSE(writeStillImage(p, dir_ / "a.gif").hasValue());
    EXPECT_FALSE(writeStillImage(ai::Picture{}, dir_ / "c.png").hasValue());
    // An uncompressed TIFF, which Qt cannot read here
    {
        const std::array<unsigned short, 2 + 2> head{0x4949, 42, 8, 0};
        std::ofstream tiff(dir_ / "t.tiff", std::ios::binary);
        tiff.write(reinterpret_cast<const char*>(head.data()), 8);
        const auto entry = [&tiff](unsigned short tag, unsigned short type, unsigned count, unsigned value) {
            tiff.write(reinterpret_cast<const char*>(&tag), 2).write(reinterpret_cast<const char*>(&type), 2);
            tiff.write(reinterpret_cast<const char*>(&count), 4).write(reinterpret_cast<const char*>(&value), 4);
        };
        const unsigned short entries = 9;
        tiff.write(reinterpret_cast<const char*>(&entries), 2);
        const unsigned bits = 8 + 2 + 9 * 12 + 4;
        entry(256, 3, 1, 32);
        entry(257, 3, 1, 16);
        entry(258, 3, 3, bits);
        entry(259, 3, 1, 1);
        entry(262, 3, 1, 2);
        entry(273, 4, 1, bits + 6);
        entry(277, 3, 1, 3);
        entry(278, 3, 1, 16);
        entry(279, 4, 1, 32 * 16 * 3);
        const std::array<unsigned short, 5> tail{0, 0, 8, 8, 8};
        tiff.write(reinterpret_cast<const char*>(tail.data()), 10);
        for (int i = 0; i < 32 * 16; ++i) tiff.put(static_cast<char>(210)).put(static_cast<char>(60)).put(static_cast<char>(40));
    }
    const auto tiff = readStillImage(dir_ / "t.tiff");
    ASSERT_TRUE(tiff.hasValue()) << tiff.error().message;
    EXPECT_EQ(tiff->width, 32u);
    EXPECT_NEAR(tiff->rgba[0], 210, 3);
    EXPECT_NEAR(tiff->rgba[1], 60, 3);
    EXPECT_NEAR(tiff->rgba[2], 40, 3);
    EXPECT_FALSE(readStillImage(dir_ / "missing.png").hasValue());
    std::ofstream(dir_ / "bad.png") << "no picture";
    EXPECT_FALSE(readStillImage(dir_ / "bad.png").hasValue());
}

} // namespace cutpro::export_engine
