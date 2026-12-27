#include "app_workspace.h"

#include <QCoreApplication>
#include <QFile>
#include <QImage>

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>

namespace cutpro::app {
namespace {

TEST(ReleaseMetadataTest, ExposesVersionAndLgplFfmpegInfoForAboutDialog) {
    const std::filesystem::path tempRoot =
        std::filesystem::temp_directory_path() / "cutpro_release_metadata_test";
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);

    AppWorkspace workspace(tempRoot);

    EXPECT_FALSE(workspace.appVersion().isEmpty());
    EXPECT_FALSE(workspace.ffmpegVersion().isEmpty());
    EXPECT_TRUE(workspace.ffmpegLicense().contains(QStringLiteral("LGPL"), Qt::CaseInsensitive));

    const QString cfg = workspace.ffmpegConfiguration();
    EXPECT_FALSE(cfg.isEmpty());
    EXPECT_FALSE(cfg.contains(QStringLiteral("--enable-gpl")));
    EXPECT_FALSE(cfg.contains(QStringLiteral("--enable-nonfree")));
    EXPECT_FALSE(cfg.contains(QStringLiteral("--enable-libx264")));
    EXPECT_FALSE(cfg.contains(QStringLiteral("--enable-libx265")));
    EXPECT_FALSE(cfg.contains(QStringLiteral("--enable-libfdk-aac")));

    workspace.shutdown();
    std::filesystem::remove_all(tempRoot, ec);
}

TEST(ReleaseMetadataTest, BrandingAssetsAreValidForAppAndInstaller) {
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString brandingDir = appDir + QStringLiteral("/assets/branding");
    const QString logoSvg = appDir + QStringLiteral("/assets/icons/cutpro-logo.svg");

    ASSERT_TRUE(QFile::exists(logoSvg));
    ASSERT_TRUE(QFile::exists(brandingDir + QStringLiteral("/cutpro.svg")));

    const QImage png256(brandingDir + QStringLiteral("/cutpro-256.png"));
    ASSERT_FALSE(png256.isNull());
    EXPECT_EQ(png256.width(), 256);
    EXPECT_EQ(png256.height(), 256);
    EXPECT_TRUE(png256.hasAlphaChannel());
    // Outer corners stay transparent for crisp rounded-squircle rendering
    EXPECT_EQ(qAlpha(png256.pixel(0, 0)), 0);

    const QImage banner(brandingDir + QStringLiteral("/installer-banner.bmp"));
    ASSERT_FALSE(banner.isNull());
    EXPECT_EQ(banner.width(), 164);
    EXPECT_EQ(banner.height(), 314);

    const QImage small(brandingDir + QStringLiteral("/installer-small.bmp"));
    ASSERT_FALSE(small.isNull());
    EXPECT_EQ(small.width(), 55);
    EXPECT_EQ(small.height(), 55);

    QFile icoFile(brandingDir + QStringLiteral("/cutpro.ico"));
    ASSERT_TRUE(icoFile.open(QIODevice::ReadOnly));
    const QByteArray bytes = icoFile.readAll();
    ASSERT_GE(bytes.size(), 6);

    auto readU16 = [&](int offset) -> std::uint16_t {
        std::uint16_t v = 0;
        std::memcpy(&v, bytes.constData() + offset, 2);
        return v;
    };
    auto readU32 = [&](int offset) -> std::uint32_t {
        std::uint32_t v = 0;
        std::memcpy(&v, bytes.constData() + offset, 4);
        return v;
    };

    EXPECT_EQ(readU16(0), 0u);
    EXPECT_EQ(readU16(2), 1u);
    const std::uint16_t count = readU16(4);
    ASSERT_GE(count, 7u);
    ASSERT_GE(bytes.size(), 6 + static_cast<qsizetype>(count) * 16);

    std::set<int> widths;
    for (int i = 0; i < count; ++i) {
        const int entry = 6 + i * 16;
        const int w = static_cast<unsigned char>(bytes.at(entry)) == 0
                          ? 256
                          : static_cast<unsigned char>(bytes.at(entry));
        const std::uint32_t imgSize = readU32(entry + 8);
        const std::uint32_t imgOffset = readU32(entry + 12);
        EXPECT_GT(imgSize, 0u);
        EXPECT_LE(static_cast<qsizetype>(imgOffset + imgSize), bytes.size());
        widths.insert(w);
    }

    for (const int expected : {16, 24, 32, 48, 64, 128, 256}) {
        EXPECT_EQ(widths.count(expected), 1u) << "Missing ICO size " << expected;
    }
}

} // namespace
} // namespace cutpro::app
