#pragma once

#include <cutpro/ai/imaging/picture.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/ai/runtime/onnx_session_factory.h>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace cutpro::ai {

// A Stable Diffusion 1.x model, or its fast LCM variant, exported to ONNX. The folder has the
// usual layout: text_encoder/, unet/ and vae_decoder/ with model.onnx in each, and tokenizer/ with
// vocab.json and merges.txt.
struct GeneratorModel {
    std::string id; // Folder name
    std::filesystem::path folder;
    std::string problem; // Why it cannot be used; empty when it is complete
};
[[nodiscard]] std::filesystem::path generatorModelsDirectory(const std::filesystem::path& appDataRoot);
[[nodiscard]] std::vector<GeneratorModel> findGeneratorModels(const std::filesystem::path& folder);

// Splits a prompt into the 77 tokens of CLIP.
class ClipTokenizer {
public:
    static constexpr std::size_t kLength = 77;
    [[nodiscard]] static core::Result<ClipTokenizer> load(const std::filesystem::path& folder);
    [[nodiscard]] std::vector<std::int32_t> encode(const std::string& text) const;

private:
    std::map<std::string, std::int32_t> ids_;
    std::map<std::pair<std::string, std::string>, int> ranks_;
    std::int32_t start_ = 0;
    std::int32_t end_ = 0;
};

struct GenerateRequest {
    std::string prompt;
    std::string avoid;           // Not used by LCM models
    std::uint32_t width = 512;   // Multiples of 64 from 256 to 1024
    std::uint32_t height = 512;
    std::uint64_t seed = 1;      // The same seed and prompt give the same picture
    int steps = 0;               // 0: 4 for LCM models, 20 for others
    float guidance = 0.0f;       // 0: 8 for LCM models, 7.5 for others
    ExecutionProviderPreference provider = ExecutionProviderPreference::Auto;
};

// Loads one part of the model at a time and frees it before the next.
[[nodiscard]] core::Result<Picture> generatePicture(const GeneratorModel& model, const GenerateRequest& request, EphemeralModelManager& manager,
                                                    const PictureProgress& onProgress = {}, std::stop_token stop = {});

} // namespace cutpro::ai
