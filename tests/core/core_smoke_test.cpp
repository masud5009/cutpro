#include <cutpro/core/version.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <memory>
#include <string>

#if defined(QT_CORE_LIB) || defined(QT_VERSION)
#error "cutpro_core_tests must NEVER compile with Qt headers or definitions!"
#endif

#if defined(LIBAVCODEC_VERSION_MAJOR) || defined(LIBAVUTIL_VERSION_MAJOR)
#error "cutpro_core_tests must NEVER compile with FFmpeg headers or definitions!"
#endif

namespace {

TEST(CoreSmokeTest, VersionAndManifestAreValidJson) {
    EXPECT_EQ(cutpro::core::versionString(), "0.1.0");
    EXPECT_EQ(cutpro::core::currentSchemaVersion(), 1);

    const std::string rawJson = cutpro::core::buildManifestJson();
    ASSERT_FALSE(rawJson.empty());

    const auto parsed = nlohmann::json::parse(rawJson);
    EXPECT_EQ(parsed.at("application").get<std::string>(), "CutPro");
    EXPECT_EQ(parsed.at("version").get<std::string>(), "0.1.0");
    EXPECT_EQ(parsed.at("schemaVersion").get<int>(), 1);
}

TEST(CoreSmokeTest, AtomicSharedPtrSnapshotSupport) {
    // Validates MSVC 19.30+ C++20 std::atomic<std::shared_ptr<const T>> required for SequenceSnapshot
    std::atomic<std::shared_ptr<const int>> snapshot{std::make_shared<const int>(42)};
    const auto firstRead = snapshot.load(std::memory_order_acquire);
    ASSERT_NE(firstRead, nullptr);
    EXPECT_EQ(*firstRead, 42);

    snapshot.store(std::make_shared<const int>(99), std::memory_order_release);
    const auto secondRead = snapshot.load(std::memory_order_acquire);
    ASSERT_NE(secondRead, nullptr);
    EXPECT_EQ(*secondRead, 99);
    EXPECT_EQ(*firstRead, 42);
}

} // namespace
