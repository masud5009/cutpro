#pragma once

#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/core/result.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Ort {
struct Session;
}

namespace cutpro::ai {

enum class ExecutionProviderPreference : std::uint8_t {
    Auto = 0,                      // Try DmlExecutionProvider (GPU) -> automatic fallback to CPU
    ForceCpu = 1,                  // CPUExecutionProvider only
    SimulateDmlFailureForTest = 2, // Deterministic test hook verifying DML -> CPU fallback path
};

struct OnnxMattingModelPreset {
    std::string id;              // e.g. "modnet-apache2", "mediapipe-selfie-apache2", "u2netp-apache2"
    std::string displayName;     // Studio UI label with explicit license tag
    std::string fileName;        // Expected `.onnx` file name
    std::string spdxLicense;     // "Apache-2.0"
    std::uint32_t defaultInputWidth = 512;
    std::uint32_t defaultInputHeight = 512;
    std::uint64_t estimatedBytes = 0;
};

struct OnnxSessionInstance {
    ~OnnxSessionInstance();

    std::unique_ptr<Ort::Session> session;
    std::string activeProvider; // "DirectML" or "CPU"
    bool fellBackToCpu = false;
};

using OnnxSessionLease = EphemeralModelManager::ModelLease<OnnxSessionInstance>;

// Creates ephemeral ONNX Runtime inference sessions (`Microsoft.ML.OnnxRuntime.DirectML` 1.24.4)
// tracked by `EphemeralModelManager` so GPU/CPU model weights are destroyed immediately when a
// background matting job finishes, errors, or is cancelled (`0 MB` idle AI RAM).
class OnnxSessionFactory {
public:
    [[nodiscard]] static const std::vector<OnnxMattingModelPreset>& builtInMattingPresets();
    [[nodiscard]] static const OnnxMattingModelPreset* findMattingPreset(
        std::string_view presetId) noexcept;

    [[nodiscard]] static std::filesystem::path defaultMattingModelsDirectory(
        const std::filesystem::path& appDataRoot = {});

    [[nodiscard]] static std::filesystem::path resolveMattingModelPath(
        std::string_view presetIdOrFileName,
        const std::filesystem::path& modelsDir,
        const std::filesystem::path& customOverridePath = {});

    [[nodiscard]] static bool isMattingModelAvailableOnDisk(
        std::string_view presetIdOrFileName,
        const std::filesystem::path& modelsDir,
        const std::filesystem::path& customOverridePath = {});

    // Rejects known GPL / non-commercial model filenames (e.g. `rvm_*`, `rmbg-1.4*`) per `AGENTS.md` Rule 4.
    [[nodiscard]] static core::Result<void> validatePermissiveModelFileName(
        const std::filesystem::path& modelPath);

    [[nodiscard]] static core::Result<OnnxSessionLease> acquireSession(
        const std::filesystem::path& modelPath,
        ExecutionProviderPreference providerPref,
        EphemeralModelManager& modelManager,
        int intraOpThreads = 0);

    [[nodiscard]] static std::string onnxRuntimeVersionString();
    [[nodiscard]] static std::vector<std::string> availableExecutionProviders();
};

} // namespace cutpro::ai
