#include <cutpro/ai/runtime/app_data_path.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/ai/runtime/onnx_session_factory.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stop_token>
#include <string>
#include <system_error>

namespace cutpro::ai {
namespace {

class AppDataPathTest : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<std::uint64_t> sSeq{1};
        const auto tag = std::to_string(sSeq.fetch_add(1)) + "_" +
                         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        tempDir_ = std::filesystem::temp_directory_path() / ("cutpro_appdata_path_test_" + tag);
        std::filesystem::create_directories(tempDir_);
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(tempDir_, ec);
    }

    static void writeFile(const std::filesystem::path& path, const std::string& content) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

    static std::string readFile(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        EXPECT_TRUE(in.is_open());
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    std::filesystem::path tempDir_;
};

TEST_F(AppDataPathTest, DefaultPathsMatchCanonicalAppLocalDataLayout) {
    const std::filesystem::path root = defaultAppDataRoot();
    ASSERT_FALSE(root.empty());

#if defined(_WIN32)
    const std::filesystem::path legacy = legacyAppDataRoot();
    if (!legacy.empty()) {
        EXPECT_EQ(legacy.filename(), "CutPro");
        EXPECT_EQ(root, legacy / "CutPro");
        EXPECT_TRUE(isNestedLegacyTarget(legacy, root));
        EXPECT_FALSE(isNestedLegacyTarget(legacy, tempDir_ / "cutpro_data"));
    }
#endif

    EXPECT_EQ(EphemeralModelManager::defaultWhisperModelsDirectory(),
              root / "models" / "whisper");
    EXPECT_EQ(OnnxSessionFactory::defaultMattingModelsDirectory(),
              root / "models" / "matting");
}

TEST_F(AppDataPathTest, MigratesNestedLegacyModelsWithoutTouchingTargetOrUserFiles) {
    const std::filesystem::path legacyRoot = tempDir_ / "CutPro";
    const std::filesystem::path targetRoot = legacyRoot / "CutPro";

    writeFile(legacyRoot / "models" / "whisper" / "ggml-tiny-q5_1.bin", "legacy-whisper-bytes");
    writeFile(legacyRoot / "models" / "matting" / "u2netp.onnx", "legacy-matting-bytes");
    writeFile(legacyRoot / "notes.txt", "unrelated-user-file");
    writeFile(targetRoot / "models" / "whisper" / "ggml-base-q5_1.bin", "existing-target-whisper");
    writeFile(targetRoot / "shortcuts.json", "{\"ok\":true}");

    const LegacyMigrationResult res = migrateLegacyModels(legacyRoot, targetRoot);
    EXPECT_EQ(res.movedFiles, 2u);
    EXPECT_EQ(res.skippedExisting, 0u);
    EXPECT_EQ(res.failedFiles, 0u);

    // Moved into canonical `<legacyRoot>/CutPro/models/...`
    EXPECT_EQ(readFile(targetRoot / "models" / "whisper" / "ggml-tiny-q5_1.bin"),
              "legacy-whisper-bytes");
    EXPECT_EQ(readFile(targetRoot / "models" / "matting" / "u2netp.onnx"),
              "legacy-matting-bytes");

    // Existing files inside target and unrelated files in legacy root remain untouched
    EXPECT_EQ(readFile(targetRoot / "models" / "whisper" / "ggml-base-q5_1.bin"),
              "existing-target-whisper");
    EXPECT_EQ(readFile(targetRoot / "shortcuts.json"), "{\"ok\":true}");
    EXPECT_EQ(readFile(legacyRoot / "notes.txt"), "unrelated-user-file");

    // Empty legacy `models/` tree is cleaned up; legacy root stays intact
    EXPECT_FALSE(std::filesystem::exists(legacyRoot / "models"));
    EXPECT_TRUE(std::filesystem::is_directory(legacyRoot));
}

TEST_F(AppDataPathTest, SkipsConflictingDestinationFilesWithoutDataLoss) {
    const std::filesystem::path legacyRoot = tempDir_ / "CutPro";
    const std::filesystem::path targetRoot = legacyRoot / "CutPro";

    const auto legacyConflict = legacyRoot / "models" / "whisper" / "ggml-base-q5_1.bin";
    const auto targetConflict = targetRoot / "models" / "whisper" / "ggml-base-q5_1.bin";
    const auto legacyUnique = legacyRoot / "models" / "whisper" / "ggml-small-q5_1.bin";

    writeFile(legacyConflict, "old-version");
    writeFile(targetConflict, "newer-version");
    writeFile(legacyUnique, "unique-legacy");

    const LegacyMigrationResult res = migrateLegacyModels(legacyRoot, targetRoot);
    EXPECT_EQ(res.movedFiles, 1u);
    EXPECT_EQ(res.skippedExisting, 1u);
    EXPECT_EQ(res.failedFiles, 0u);

    EXPECT_EQ(readFile(targetConflict), "newer-version");
    EXPECT_EQ(readFile(legacyConflict), "old-version");
    EXPECT_EQ(readFile(targetRoot / "models" / "whisper" / "ggml-small-q5_1.bin"),
              "unique-legacy");
    EXPECT_TRUE(std::filesystem::exists(legacyConflict));
    EXPECT_FALSE(std::filesystem::exists(legacyUnique));
}

TEST_F(AppDataPathTest, RespectsCancellationAndEmptyPaths) {
    const LegacyMigrationResult emptyRes = migrateLegacyModels({}, tempDir_ / "dst");
    EXPECT_EQ(emptyRes.movedFiles, 0u);
    EXPECT_EQ(emptyRes.skippedExisting, 0u);
    EXPECT_EQ(emptyRes.failedFiles, 0u);

    const std::filesystem::path legacyRoot = tempDir_ / "CutPro";
    const std::filesystem::path targetRoot = legacyRoot / "CutPro";
    writeFile(legacyRoot / "models" / "whisper" / "ggml-tiny-q5_1.bin", "keep-me");

    std::stop_source stopSource;
    stopSource.request_stop();
    const LegacyMigrationResult cancelledRes =
        migrateLegacyModels(legacyRoot, targetRoot, stopSource.get_token());
    EXPECT_EQ(cancelledRes.movedFiles, 0u);
    EXPECT_TRUE(std::filesystem::exists(legacyRoot / "models" / "whisper" / "ggml-tiny-q5_1.bin"));
    EXPECT_FALSE(std::filesystem::exists(targetRoot / "models" / "whisper" / "ggml-tiny-q5_1.bin"));
}

} // namespace
} // namespace cutpro::ai
