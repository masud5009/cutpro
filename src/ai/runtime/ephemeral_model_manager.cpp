#include <cutpro/ai/runtime/ephemeral_model_manager.h>

#pragma warning(push, 0)
#include <whisper.h>
#pragma warning(pop)

#include <algorithm>
#include <cstdlib>
#include <system_error>

namespace cutpro::ai {

namespace {

[[nodiscard]] std::string fsPathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::filesystem::path detectOsLocalAppDataDir() {
#if defined(_WIN32)
    char* buf = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&buf, &len, "LOCALAPPDATA") == 0 && buf != nullptr) {
        std::string val(buf);
        std::free(buf);
        if (!val.empty()) {
            return std::filesystem::path(std::u8string(val.begin(), val.end())) / "CutPro";
        }
    }
    if (buf != nullptr) {
        std::free(buf);
    }
#endif
    return std::filesystem::current_path() / "cutpro_data";
}

void silentWhisperLogCallback(enum ggml_log_level, const char*, void*) {
    // Keep console/stderr quiet during automated headless tests and studio operation.
}

void ensureQuietWhisperLogging() {
    static const bool configured = []() {
        whisper_log_set(silentWhisperLogCallback, nullptr);
        return true;
    }();
    (void)configured;
}

} // namespace

EphemeralModelManager::EphemeralModelManager(std::filesystem::path modelsRootDir)
    : whisperModelsDir_(modelsRootDir.empty() ? defaultWhisperModelsDirectory()
                                              : std::move(modelsRootDir)) {}

const std::vector<WhisperModelPreset>& EphemeralModelManager::builtInWhisperPresets() {
    static const std::vector<WhisperModelPreset> kPresets = {
        WhisperModelPreset{
            .id = "tiny-q5_1",
            .displayName = "Whisper Tiny (Q5_1 • Fast, ~32 MB)",
            .fileName = "ggml-tiny-q5_1.bin",
            .estimatedBytes = 32ULL * 1024ULL * 1024ULL,
            .multilingual = true,
        },
        WhisperModelPreset{
            .id = "base-q5_1",
            .displayName = "Whisper Base (Q5_1 • Balanced, ~60 MB)",
            .fileName = "ggml-base-q5_1.bin",
            .estimatedBytes = 60ULL * 1024ULL * 1024ULL,
            .multilingual = true,
        },
        WhisperModelPreset{
            .id = "small-q5_1",
            .displayName = "Whisper Small (Q5_1 • High Accuracy, ~190 MB)",
            .fileName = "ggml-small-q5_1.bin",
            .estimatedBytes = 190ULL * 1024ULL * 1024ULL,
            .multilingual = true,
        },
    };
    return kPresets;
}

const WhisperModelPreset* EphemeralModelManager::findWhisperPreset(
    std::string_view presetId) noexcept {
    for (const WhisperModelPreset& p : builtInWhisperPresets()) {
        if (p.id == presetId || p.fileName == presetId) {
            return &p;
        }
    }
    return nullptr;
}

std::filesystem::path EphemeralModelManager::defaultWhisperModelsDirectory(
    const std::filesystem::path& appDataRoot) {
    const std::filesystem::path base =
        appDataRoot.empty() ? detectOsLocalAppDataDir() : appDataRoot;
    return base / "models" / "whisper";
}

void EphemeralModelManager::setWhisperModelsDirectory(std::filesystem::path dir) {
    whisperModelsDir_ = std::move(dir);
}

std::filesystem::path EphemeralModelManager::resolveWhisperModelPath(
    std::string_view presetIdOrFileName,
    const std::filesystem::path& customOverridePath) const {
    if (!customOverridePath.empty()) {
        return customOverridePath;
    }
    if (const WhisperModelPreset* preset = findWhisperPreset(presetIdOrFileName);
        preset != nullptr) {
        return whisperModelsDir_ / preset->fileName;
    }
    if (!presetIdOrFileName.empty()) {
        const std::u8string u8(presetIdOrFileName.begin(), presetIdOrFileName.end());
        const std::filesystem::path candidate(u8);
        if (candidate.is_absolute()) {
            return candidate;
        }
        return whisperModelsDir_ / candidate;
    }
    return whisperModelsDir_ / "ggml-base-q5_1.bin";
}

bool EphemeralModelManager::isWhisperModelAvailableOnDisk(
    std::string_view presetIdOrFileName,
    const std::filesystem::path& customOverridePath) const {
    const std::filesystem::path target =
        resolveWhisperModelPath(presetIdOrFileName, customOverridePath);
    std::error_code ec;
    return std::filesystem::exists(target, ec) &&
           std::filesystem::is_regular_file(target, ec) &&
           std::filesystem::file_size(target, ec) > 1024U && !ec;
}

core::Result<EphemeralModelManager::WhisperContextLease>
EphemeralModelManager::acquireWhisperContext(const std::filesystem::path& modelPath,
                                             bool useGpuIfSupported) {
    ensureQuietWhisperLogging();

    if (modelPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Whisper GGML model file path cannot be empty");
    }

    std::error_code ec;
    if (!std::filesystem::exists(modelPath, ec) || !std::filesystem::is_regular_file(modelPath, ec)) {
        return core::Err(core::ErrorCode::NotFound,
                         "Whisper GGML model file not found: " + fsPathToUtf8(modelPath));
    }

    const std::uintmax_t diskBytes = std::filesystem::file_size(modelPath, ec);
    if (ec || diskBytes < 128U) {
        return core::Err(core::ErrorCode::IoError,
                         "Whisper GGML model file is empty or unreadable: " +
                             fsPathToUtf8(modelPath));
    }

    whisper_context_params cparams = whisper_context_default_params();
    cparams.use_gpu = useGpuIfSupported;
    cparams.flash_attn = false;

    const std::string utf8Path = fsPathToUtf8(modelPath);
    whisper_context* rawCtx = whisper_init_from_file_with_params(utf8Path.c_str(), cparams);
    if (rawCtx == nullptr) {
        return core::Err(core::ErrorCode::DecodeError,
                         "whisper_init_from_file_with_params failed to load GGML model: " +
                             utf8Path);
    }

    // Track working-set estimate (~file size + ~24 MB KV/compute scratch overhead)
    const std::uint64_t estimatedResidentBytes =
        static_cast<std::uint64_t>(diskBytes) + (24ULL * 1024ULL * 1024ULL);
    onLeaseAcquired(estimatedResidentBytes);

    return WhisperContextLease(
        rawCtx,
        estimatedResidentBytes,
        this,
        [](whisper_context* ctx) noexcept {
            if (ctx != nullptr) {
                whisper_free(ctx);
            }
        });
}

std::string EphemeralModelManager::whisperSystemInfo() {
    ensureQuietWhisperLogging();
    const char* info = whisper_print_system_info();
    return (info != nullptr) ? std::string(info) : std::string{};
}

void EphemeralModelManager::onLeaseAcquired(std::uint64_t bytes) noexcept {
    activeLeases_.fetch_add(1, std::memory_order_acq_rel);
    const std::uint64_t newLoaded =
        loadedBytes_.fetch_add(bytes, std::memory_order_acq_rel) + bytes;
    totalLoads_.fetch_add(1, std::memory_order_relaxed);

    std::uint64_t prevPeak = peakLoadedBytes_.load(std::memory_order_relaxed);
    while (newLoaded > prevPeak &&
           !peakLoadedBytes_.compare_exchange_weak(
               prevPeak, newLoaded, std::memory_order_acq_rel, std::memory_order_relaxed)) {
    }
}

void EphemeralModelManager::onLeaseReleased(std::uint64_t bytes) noexcept {
    const std::uint64_t prevBytes = loadedBytes_.load(std::memory_order_relaxed);
    if (bytes >= prevBytes) {
        loadedBytes_.store(0, std::memory_order_release);
    } else {
        loadedBytes_.fetch_sub(bytes, std::memory_order_acq_rel);
    }
    const std::uint32_t prevLeases = activeLeases_.fetch_sub(1, std::memory_order_acq_rel);
    if (prevLeases <= 1U) {
        loadedBytes_.store(0, std::memory_order_release);
    }
    totalUnloads_.fetch_add(1, std::memory_order_relaxed);
}

} // namespace cutpro::ai
