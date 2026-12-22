#include <cutpro/ai/runtime/onnx_session_factory.h>

#pragma warning(push, 0)
#include <onnxruntime_cxx_api.h>
#if defined(_WIN32)
#include <dml_provider_factory.h>
#endif
#pragma warning(pop)

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <system_error>
#include <thread>

namespace cutpro::ai {

namespace {

[[nodiscard]] std::string fsPathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (const char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

[[nodiscard]] std::filesystem::path detectOsLocalAppData() {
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

// Lightweight process-wide `Ort::Env` (~few KB logger/allocator registry; zero model weights!).
[[nodiscard]] Ort::Env& sharedOrtEnv() {
    static Ort::Env sEnv(ORT_LOGGING_LEVEL_ERROR, "cutpro_ai");
    return sEnv;
}

[[nodiscard]] bool tryAppendDirectMlProvider(Ort::SessionOptions& sessionOptions,
                                             int deviceId = 0) noexcept {
#if defined(_WIN32)
    const OrtApi& ortApi = Ort::GetApi();
    const OrtDmlApi* dmlApi = nullptr;
    OrtStatus* getApiStatus = ortApi.GetExecutionProviderApi(
        "DML", ORT_API_VERSION, reinterpret_cast<const void**>(&dmlApi));
    if (getApiStatus != nullptr) {
        ortApi.ReleaseStatus(getApiStatus);
        return false;
    }
    if (dmlApi == nullptr) {
        return false;
    }

    // DirectML EP requires sequential execution and disabled memory pattern
    sessionOptions.DisableMemPattern();
    sessionOptions.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);

    OrtStatus* appendStatus =
        dmlApi->SessionOptionsAppendExecutionProvider_DML(sessionOptions, deviceId);
    if (appendStatus != nullptr) {
        ortApi.ReleaseStatus(appendStatus);
        return false;
    }
    return true;
#else
    (void)sessionOptions;
    (void)deviceId;
    return false;
#endif
}

} // namespace

OnnxSessionInstance::~OnnxSessionInstance() = default;

const std::vector<OnnxMattingModelPreset>& OnnxSessionFactory::builtInMattingPresets() {
    static const std::vector<OnnxMattingModelPreset> kPresets = {
        OnnxMattingModelPreset{
            .id = "modnet-apache2",
            .displayName = "MODNet Portrait Matting (Apache-2.0 • ~25 MB)",
            .fileName = "modnet_photographic_portrait_matting.onnx",
            .spdxLicense = "Apache-2.0",
            .defaultInputWidth = 512,
            .defaultInputHeight = 512,
            .estimatedBytes = 26ULL * 1024ULL * 1024ULL,
        },
        OnnxMattingModelPreset{
            .id = "mediapipe-selfie-apache2",
            .displayName = "MediaPipe Selfie Fast (Apache-2.0 • ~1 MB)",
            .fileName = "selfie_segmentation.onnx",
            .spdxLicense = "Apache-2.0",
            .defaultInputWidth = 256,
            .defaultInputHeight = 256,
            .estimatedBytes = 4ULL * 1024ULL * 1024ULL,
        },
        OnnxMattingModelPreset{
            .id = "u2netp-apache2",
            .displayName = "U2-NetP Lightweight (Apache-2.0 • ~4.7 MB)",
            .fileName = "u2netp.onnx",
            .spdxLicense = "Apache-2.0",
            .defaultInputWidth = 320,
            .defaultInputHeight = 320,
            .estimatedBytes = 6ULL * 1024ULL * 1024ULL,
        },
    };
    return kPresets;
}

const OnnxMattingModelPreset* OnnxSessionFactory::findMattingPreset(
    std::string_view presetId) noexcept {
    for (const OnnxMattingModelPreset& p : builtInMattingPresets()) {
        if (p.id == presetId || p.fileName == presetId) {
            return &p;
        }
    }
    return nullptr;
}

std::filesystem::path OnnxSessionFactory::defaultMattingModelsDirectory(
    const std::filesystem::path& appDataRoot) {
    const std::filesystem::path base =
        appDataRoot.empty() ? detectOsLocalAppData() : appDataRoot;
    return base / "models" / "matting";
}

std::filesystem::path OnnxSessionFactory::resolveMattingModelPath(
    std::string_view presetIdOrFileName,
    const std::filesystem::path& modelsDir,
    const std::filesystem::path& customOverridePath) {
    if (!customOverridePath.empty()) {
        return customOverridePath;
    }
    const std::filesystem::path baseDir =
        modelsDir.empty() ? defaultMattingModelsDirectory() : modelsDir;
    if (const auto* preset = findMattingPreset(presetIdOrFileName); preset != nullptr) {
        return baseDir / preset->fileName;
    }
    if (!presetIdOrFileName.empty()) {
        const std::u8string u8(presetIdOrFileName.begin(), presetIdOrFileName.end());
        const std::filesystem::path p(u8);
        return p.is_absolute() ? p : (baseDir / p);
    }
    return baseDir / "modnet_photographic_portrait_matting.onnx";
}

bool OnnxSessionFactory::isMattingModelAvailableOnDisk(
    std::string_view presetIdOrFileName,
    const std::filesystem::path& modelsDir,
    const std::filesystem::path& customOverridePath) {
    const std::filesystem::path target =
        resolveMattingModelPath(presetIdOrFileName, modelsDir, customOverridePath);
    std::error_code ec;
    return std::filesystem::exists(target, ec) &&
           std::filesystem::is_regular_file(target, ec) &&
           std::filesystem::file_size(target, ec) > 32U && !ec;
}

core::Result<void> OnnxSessionFactory::validatePermissiveModelFileName(
    const std::filesystem::path& modelPath) {
    const std::string lowerName = toLowerAscii(fsPathToUtf8(modelPath.filename()));
    if (lowerName.starts_with("rvm_") || lowerName.find("robustvideomatting") != std::string::npos) {
        return core::Err(
            core::ErrorCode::InvalidArgument,
            "RobustVideoMatting (RVM) is GPL-3.0 and prohibited by CutPro licensing rules; "
            "use Apache-2.0 MODNet, MediaPipe Selfie Segmentation, or U2-NetP instead.");
    }
    if (lowerName.find("rmbg-1.4") != std::string::npos ||
        lowerName.find("rmbg_1_4") != std::string::npos) {
        return core::Err(
            core::ErrorCode::InvalidArgument,
            "RMBG-1.4 uses a non-commercial license and is prohibited by CutPro licensing rules; "
            "use Apache-2.0 MODNet, MediaPipe Selfie Segmentation, or U2-NetP instead.");
    }
    return core::Result<void>::ok();
}

core::Result<OnnxSessionLease> OnnxSessionFactory::acquireSession(
    const std::filesystem::path& modelPath,
    ExecutionProviderPreference providerPref,
    EphemeralModelManager& modelManager,
    int intraOpThreads) {
    if (modelPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "ONNX model path cannot be empty");
    }

    if (const auto licRes = validatePermissiveModelFileName(modelPath); !licRes) {
        return core::Err(licRes.error().code, licRes.error().message);
    }

    std::error_code ec;
    if (!std::filesystem::exists(modelPath, ec) || !std::filesystem::is_regular_file(modelPath, ec)) {
        return core::Err(core::ErrorCode::NotFound,
                         "ONNX matting model file not found: " + fsPathToUtf8(modelPath));
    }

    const std::uintmax_t fileBytes = std::filesystem::file_size(modelPath, ec);
    if (ec || fileBytes < 16U) {
        return core::Err(core::ErrorCode::IoError,
                         "ONNX matting model file is empty or unreadable: " +
                             fsPathToUtf8(modelPath));
    }

    const unsigned int hwCores = std::max(1U, std::thread::hardware_concurrency());
    const int threads = (intraOpThreads > 0)
                            ? intraOpThreads
                            : static_cast<int>(std::clamp(hwCores > 1U ? hwCores - 1U : 1U, 1U, 6U));

    // Estimate resident memory (~model file size + ~32 MB activation/workspace scratch)
    const std::uint64_t estimatedResidentBytes =
        static_cast<std::uint64_t>(fileBytes) + (32ULL * 1024ULL * 1024ULL);

    return modelManager.acquireCustomModel<OnnxSessionInstance>(
        estimatedResidentBytes,
        [&]() -> core::Result<OnnxSessionInstance*> {
            Ort::Env& env = sharedOrtEnv();
#if defined(_WIN32)
            const std::wstring modelPathNative = modelPath.wstring();
            const ORTCHAR_T* ortModelPath = modelPathNative.c_str();
#else
            const std::string modelPathUtf8 = fsPathToUtf8(modelPath);
            const ORTCHAR_T* ortModelPath = modelPathUtf8.c_str();
#endif

            bool fellBack = false;

            // 1. Try DirectML GPU Execution Provider first when `Auto` is selected
            if (providerPref == ExecutionProviderPreference::Auto) {
                try {
                    Ort::SessionOptions dmlOpts;
                    dmlOpts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
                    dmlOpts.SetIntraOpNumThreads(threads);
                    if (tryAppendDirectMlProvider(dmlOpts, /*deviceId=*/0)) {
                        auto sess = std::make_unique<Ort::Session>(env, ortModelPath, dmlOpts);
                        auto* inst = new OnnxSessionInstance{};
                        inst->session = std::move(sess);
                        inst->activeProvider = "DirectML";
                        inst->fellBackToCpu = false;
                        return inst;
                    }
                    fellBack = true;
                } catch (const Ort::Exception&) {
                    // DirectML adapter/driver or operator unsupported -> fall back to CPU cleanly!
                    fellBack = true;
                }
            } else if (providerPref == ExecutionProviderPreference::SimulateDmlFailureForTest) {
                fellBack = true;
            }

            // 2. CPU Execution Provider (`ForceCpu` or automatic fallback from DirectML)
            try {
                Ort::SessionOptions cpuOpts;
                cpuOpts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
                cpuOpts.SetIntraOpNumThreads(threads);

                auto sess = std::make_unique<Ort::Session>(env, ortModelPath, cpuOpts);
                auto* inst = new OnnxSessionInstance{};
                inst->session = std::move(sess);
                inst->activeProvider = "CPU";
                inst->fellBackToCpu = fellBack;
                return inst;
            } catch (const Ort::Exception& ex) {
                return core::Err(core::ErrorCode::DecodeError,
                                 std::string("ONNX Runtime failed to load model: ") + ex.what());
            }
        },
        [](OnnxSessionInstance* inst) noexcept { delete inst; });
}

std::string OnnxSessionFactory::onnxRuntimeVersionString() {
    const char* ver = OrtGetApiBase()->GetVersionString();
    return (ver != nullptr) ? std::string(ver) : std::string{};
}

std::vector<std::string> OnnxSessionFactory::availableExecutionProviders() {
    return Ort::GetAvailableProviders();
}

} // namespace cutpro::ai
