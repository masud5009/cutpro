#pragma once

#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/core/result.h>
#include <cutpro/core/serialization/subtitle_io.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cutpro::ai {

// Unigram SentencePiece tokenizer (`source.spm` / `target.spm` of a translation model).
class SentencePieceModel {
public:
    [[nodiscard]] static core::Result<SentencePieceModel> load(const std::filesystem::path& file);

    // The most likely split of the text. Word starts carry U+2581. Characters the model does not know
    // come back as pieces of their own.
    [[nodiscard]] std::vector<std::string> encode(std::string_view utf8Text) const;
    [[nodiscard]] static std::string decode(const std::vector<std::string>& pieces);

private:
    std::unordered_map<std::string, float> scores_;
    std::size_t longestPiece_ = 1;
    float unknownScore_ = 0.0f;
};

// A folder with a Marian (OPUS-MT) model exported to ONNX: an encoder, a decoder, `source.spm` and
// `vocab.json`. The folder name tells the languages, e.g. "opus-mt-en-es".
struct TranslationModel {
    std::string id; // Folder name
    std::filesystem::path folder;
    std::filesystem::path encoder;
    std::filesystem::path decoder;
    std::vector<std::string> targets; // Language codes a multilingual model can translate to
    std::string problem;              // Why it cannot be used; empty when complete
};

[[nodiscard]] std::filesystem::path translationModelsDirectory(const std::filesystem::path& appDataRoot);

// Reads files, so call it on a worker thread.
[[nodiscard]] std::vector<TranslationModel> findTranslationModels(const std::filesystem::path& folder);

class ITextTranslator {
public:
    virtual ~ITextTranslator() = default;

    // One translation per text, in order.
    [[nodiscard]] virtual core::Result<std::vector<std::string>> translate(
        const TranslationModel& model,
        const std::string& target,
        const std::vector<std::string>& texts,
        EphemeralModelManager& modelManager,
        std::function<void(double)> onProgress,
        std::stop_token stop) = 0;
};

// Runs the model with ONNX Runtime on the CPU and frees it before returning.
class MarianTranslator final : public ITextTranslator {
public:
    [[nodiscard]] core::Result<std::vector<std::string>> translate(const TranslationModel& model,
                                                                   const std::string& target,
                                                                   const std::vector<std::string>& texts,
                                                                   EphemeralModelManager& modelManager,
                                                                   std::function<void(double)> onProgress,
                                                                   std::stop_token stop) override;
};

// Translates captions sentence by sentence, because half a sentence translates badly, and deals
// the words of each sentence out to its captions by length. Returns cues with only the translated text.
[[nodiscard]] core::Result<std::vector<core::TimedCaptionCue>> translateCues(
    ITextTranslator& translator,
    const TranslationModel& model,
    const std::string& target,
    const std::vector<core::TimedCaptionCue>& cues,
    EphemeralModelManager& modelManager,
    std::function<void(double)> onProgress = {},
    std::stop_token stop = {});

} // namespace cutpro::ai
