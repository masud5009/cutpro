#include <cutpro/media/ffmpeg_info.h>
#include <cutpro/render/rhi_info.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

namespace {

bool containsItem(const std::vector<std::string>& items, const std::string& target) {
    return std::find(items.begin(), items.end(), target) != items.end();
}

std::string joinList(const std::vector<std::string>& items) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
            out += ", ";
        }
        out += items[i];
    }
    return out;
}

TEST(FfmpegLicenseGuardTest, ConfigurationIsStrictlyLgplWithoutGplOrNonfree) {
    const std::string config = cutpro::media::ffmpegConfiguration();
    const std::string license = cutpro::media::ffmpegLicense();
    const auto caps = cutpro::media::queryFfmpegCapabilities();

    std::cout << "[FFmpeg Version]       " << caps.version << "\n"
              << "[FFmpeg License]       " << license << "\n"
              << "[FFmpeg Configuration] " << config << "\n"
              << "[FFmpeg HW Devices]    " << joinList(caps.hwDeviceTypes) << "\n"
              << "[FFmpeg Decoders]      " << joinList(caps.availableDecoders) << "\n"
              << "[FFmpeg Encoders]      " << joinList(caps.availableEncoders) << "\n";

    ASSERT_FALSE(config.empty());
    ASSERT_FALSE(license.empty());

    // Strict No-GPL / No-Nonfree assertions (AGENTS.md Rule 4)
    EXPECT_EQ(config.find("--enable-gpl"), std::string::npos)
        << "Forbidden --enable-gpl flag detected in FFmpeg configuration!";
    EXPECT_EQ(config.find("--enable-nonfree"), std::string::npos)
        << "Forbidden --enable-nonfree flag detected in FFmpeg configuration!";
    EXPECT_EQ(config.find("--enable-libx264"), std::string::npos);
    EXPECT_EQ(config.find("--enable-libx265"), std::string::npos);
    EXPECT_EQ(config.find("--enable-libfdk-aac"), std::string::npos);
    EXPECT_EQ(config.find("--enable-frei0r"), std::string::npos);
    EXPECT_EQ(config.find("--enable-libvidstab"), std::string::npos);
    EXPECT_EQ(config.find("--enable-librubberband"), std::string::npos);
    EXPECT_EQ(config.find("--enable-openssl"), std::string::npos);

    EXPECT_NE(license.find("LGPL"), std::string::npos)
        << "Expected LGPL license string, got: " << license;
    EXPECT_TRUE(cutpro::media::isFfmpegLgplCompliant());

    // Verify all 5 core FFmpeg shared libraries are linked and reporting valid versions
    EXPECT_GT(caps.avcodecVersion, 0u);
    EXPECT_GT(caps.avformatVersion, 0u);
    EXPECT_GT(caps.avutilVersion, 0u);
    EXPECT_GT(caps.swscaleVersion, 0u);
    EXPECT_GT(caps.swresampleVersion, 0u);

#if defined(_WIN32)
    EXPECT_TRUE(containsItem(caps.hwDeviceTypes, "d3d11va"))
        << "Expected d3d11va hardware acceleration support on Windows.";
    EXPECT_TRUE(containsItem(caps.availableEncoders, "h264_mf"))
        << "Expected Windows Media Foundation h264_mf encoder support.";
#endif
    EXPECT_TRUE(containsItem(caps.availableDecoders, "h264"));
    EXPECT_TRUE(containsItem(caps.availableEncoders, "aac"));
}

TEST(RenderLayerGuardTest, PreferredRhiBackendMatchesPlatform) {
#if defined(_WIN32)
    EXPECT_EQ(cutpro::render::preferredRhiBackendName(), "D3D11");
#elif defined(__APPLE__)
    EXPECT_EQ(cutpro::render::preferredRhiBackendName(), "Metal");
#else
    EXPECT_EQ(cutpro::render::preferredRhiBackendName(), "Vulkan");
#endif
}

} // namespace
