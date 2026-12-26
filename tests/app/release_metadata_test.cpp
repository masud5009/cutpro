#include "app_workspace.h"

#include <gtest/gtest.h>

#include <filesystem>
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

} // namespace
} // namespace cutpro::app
