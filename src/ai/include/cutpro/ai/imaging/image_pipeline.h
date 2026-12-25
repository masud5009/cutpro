#pragma once

#include <cutpro/ai/imaging/finders.h>
#include <cutpro/ai/imaging/picture.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/core/model/image_edit.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace cutpro::ai {

// Models the user may have put into the models folder. Everything works without them.
struct ImageModels {
    std::filesystem::path removal; // LaMa: "image" [1,3,H,W] in 0..1 and "mask" [1,1,H,W]
    std::filesystem::path enlarge; // Real-ESRGAN: [1,3,H,W] in 0..1 to a multiple of that size
};
[[nodiscard]] std::filesystem::path imageModelsDirectory(const std::filesystem::path& appDataRoot);
[[nodiscard]] ImageModels findImageModels(const std::filesystem::path& folder);

// Fills the masked area with the removal model; only masked pixels change.
[[nodiscard]] core::Result<void> removeAreaWithModel(Picture& picture, const Plane& mask, const std::filesystem::path& model,
                                                     EphemeralModelManager& manager, std::stop_token stop = {});
// Enlarges by the model's own factor, tile by tile.
[[nodiscard]] core::Result<Picture> enlargeWithModel(const Picture& picture, const std::filesystem::path& model,
                                                     EphemeralModelManager& manager, std::stop_token stop = {},
                                                     const PictureProgress& onProgress = {});

// Configurable tiled Real-ESRGAN session runner with overlap border & automatic
// GPU->smaller-tile->CPU fallback ladder for video upscaling.
// Holds one ONNX session lease while alive; calling `unload()` or destroying the runner releases
// all model memory immediately (`manager.isLoaded() == false`).
struct TiledUpscaleModelOptions {
    int preferredTileSize = 192;
    int overlapBorder = 12;
    bool forceCpu = false;
    bool simulateDmlFailure = false;
};

class VideoUpscaleModelRunner {
public:
    VideoUpscaleModelRunner(std::filesystem::path modelPath,
                            EphemeralModelManager& manager,
                            TiledUpscaleModelOptions options = {});
    ~VideoUpscaleModelRunner();

    VideoUpscaleModelRunner(const VideoUpscaleModelRunner&) = delete;
    VideoUpscaleModelRunner& operator=(const VideoUpscaleModelRunner&) = delete;

    [[nodiscard]] core::Result<Picture> upscaleFrame(const Picture& picture,
                                                     std::stop_token stop = {},
                                                     const PictureProgress& onProgress = {});
    void unload() noexcept;
    [[nodiscard]] int tileSizeUsed() const noexcept { return activeTile_; }
    [[nodiscard]] const std::string& providerUsed() const noexcept { return activeProvider_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    int activeTile_ = 0;
    std::string activeProvider_;
};

// Finds the subject with a matting model such as MODNet.
[[nodiscard]] core::Result<Plane> findSubjectWithModel(const Picture& picture, const std::filesystem::path& model, EphemeralModelManager& manager,
                                                       std::stop_token stop = {});

// What an edit may use. Everything is optional.
struct ImageEditTools {
    IFaceFinder* faces = nullptr;
    ITextFinder* texts = nullptr;
    const Picture* backdrop = nullptr; // For `ImageBackgroundMode::Picture`
    std::function<core::Result<Plane>(const Picture&, std::stop_token)> subject; // A matting model
    std::function<core::Result<void>(Picture&, const Plane&, std::stop_token)> remove;
    std::function<core::Result<Picture>(const Picture&, std::stop_token)> enlarge;
};

// Results of the slow first steps, so that moving a slider does not repeat them. Holds the work on
// one picture at most and nothing above `kMaxBytes`.
class ImageEditCache {
public:
    static constexpr std::size_t kMaxBytes = 128U * 1024U * 1024U;
    void clear();
    [[nodiscard]] std::size_t bytes() const noexcept;

private:
    friend core::Result<struct ImageEditResult> applyImageEdit(const Picture&, const core::ImageEdit&, const ImageEditTools&,
                                                               ImageEditCache*, std::stop_token, const PictureProgress&);
    std::string removedKey_;
    Picture removed_;
    std::string matteKey_;
    std::uint32_t matteWidth_ = 0;
    std::vector<std::uint8_t> matte_;
};

struct ImageEditResult {
    Picture picture;
    std::vector<std::string> notes; // What could not be done, for the user
};

// Applies a whole recipe to the original picture. With `cache`, the caller clears it when the
// original changes.
[[nodiscard]] core::Result<ImageEditResult> applyImageEdit(const Picture& original, const core::ImageEdit& edit, const ImageEditTools& tools,
                                                           ImageEditCache* cache = nullptr, std::stop_token stop = {},
                                                           const PictureProgress& onProgress = {});

} // namespace cutpro::ai
