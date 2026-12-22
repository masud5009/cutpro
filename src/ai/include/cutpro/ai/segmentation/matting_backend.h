#pragma once

#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/ai/runtime/onnx_session_factory.h>
#include <cutpro/ai/segmentation/alpha_matte_cache.h>
#include <cutpro/core/result.h>
#include <cutpro/media/decode/video_frame.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>

namespace cutpro::ai {

struct MattingSessionStats {
    std::string activeProvider; // "DirectML" or "CPU"
    bool fellBackToCpu = false;
    std::size_t framesProcessed = 0;
};

class IMattingBackend {
public:
    using NextFramePullFn =
        std::function<core::Result<std::shared_ptr<const media::VideoFrame>>(std::stop_token)>;
    using MatteProducedFn =
        std::function<bool(std::shared_ptr<const AlphaMatteFrame> matte, std::size_t frameIndex)>;

    virtual ~IMattingBackend() = default;

    [[nodiscard]] virtual core::Result<MattingSessionStats> processStream(
        const std::filesystem::path& modelPath,
        ExecutionProviderPreference providerPref,
        EphemeralModelManager& modelManager,
        const NextFramePullFn& pullNextFrame,
        const MatteProducedFn& onMatteProduced,
        std::uint32_t maxMatteHeight = 540,
        std::stop_token stopToken = {}) = 0;
};

// Production `ONNX Runtime` (`DirectML` GPU + `CPU` fallback) video matting backend:
// - Supports standard `NCHW` `[1, 3, H, W]` and `NHWC` `[1, H, W, 3]` `float32` portrait/salient
//   matting graphs (Apache-2.0 `MODNet`, `MediaPipe Selfie Segmentation`, `U2-NetP`).
// - Holds `Ort::Session` inside an ephemeral `OnnxSessionLease` and destroys it immediately when
//   `processStream` returns (`0 MB` idle AI RAM).
class OnnxMattingBackend final : public IMattingBackend {
public:
    OnnxMattingBackend() = default;
    ~OnnxMattingBackend() override = default;

    [[nodiscard]] core::Result<MattingSessionStats> processStream(
        const std::filesystem::path& modelPath,
        ExecutionProviderPreference providerPref,
        EphemeralModelManager& modelManager,
        const NextFramePullFn& pullNextFrame,
        const MatteProducedFn& onMatteProduced,
        std::uint32_t maxMatteHeight = 540,
        std::stop_token stopToken = {}) override;
};

} // namespace cutpro::ai
