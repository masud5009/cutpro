#include <cutpro/ai/translation/text_translator.h>

#include <cutpro/ai/runtime/onnx_session_factory.h>
#include <cutpro/core/model/caption_text.h>

#include <nlohmann/json.hpp>

#pragma warning(push, 0)
#include <onnxruntime_cxx_api.h>
#pragma warning(pop)

#include <algorithm>
#include <array>
#include <fstream>
#include <span>
#include <system_error>

namespace cutpro::ai {

namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::string utf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

struct Vocabulary {
    std::unordered_map<std::string, std::int64_t> ids;
    std::vector<std::string> pieces;
    std::int64_t end = 0;
    std::int64_t unknown = 0;
    std::int64_t pad = 0; // Also starts every translation
};

[[nodiscard]] core::Result<Vocabulary> loadVocabulary(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    const nlohmann::json json = nlohmann::json::parse(in, nullptr, /*allow_exceptions=*/false);
    Vocabulary out;
    if (json.is_object()) {
        for (const auto& [piece, id] : json.items()) {
            if (id.is_number_integer() && id.get<std::int64_t>() >= 0 && id.get<std::int64_t>() < 1'000'000) {
                out.ids.emplace(piece, id.get<std::int64_t>());
            }
        }
    }
    const auto end = out.ids.find("</s>");
    const auto unknown = out.ids.find("<unk>");
    const auto pad = out.ids.find("<pad>");
    if (end == out.ids.end() || unknown == out.ids.end() || pad == out.ids.end()) {
        return core::Err(core::ErrorCode::ParseError, "vocab.json is not the vocabulary of a translation model");
    }
    out.end = end->second;
    out.unknown = unknown->second;
    out.pad = pad->second;
    for (const auto& [piece, id] : out.ids) {
        if (static_cast<std::size_t>(id) >= out.pieces.size()) {
            out.pieces.resize(static_cast<std::size_t>(id) + 1);
        }
        out.pieces[static_cast<std::size_t>(id)] = piece;
    }
    return out;
}

[[nodiscard]] bool isLanguageToken(std::string_view piece) noexcept {
    return piece.size() > 4 && piece.starts_with(">>") && piece.ends_with("<<");
}

// Prefers the smaller quantized file. A merged decoder needs extra inputs, so it does not count.
[[nodiscard]] fs::path findNetwork(const fs::path& folder, std::string_view stem) {
    fs::path best;
    std::error_code ec;
    for (const fs::path& dir : {folder, folder / "onnx"}) {
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            const std::string name = utf8(entry.path().filename());
            if (!name.starts_with(stem) || !name.ends_with(".onnx") || name.find("merged") != std::string::npos ||
                name.find("with_past") != std::string::npos || name.find("fp16") != std::string::npos ||
                name.find("q4") != std::string::npos) {
                continue;
            }
            const bool quantized =
                name.find("quantized") != std::string::npos || name.find("int8") != std::string::npos;
            if (best.empty() || quantized) {
                best = entry.path();
            }
        }
    }
    return best;
}

[[nodiscard]] std::string translateOne(Ort::Session& encoder,
                                       Ort::Session& decoder,
                                       const Vocabulary& vocab,
                                       std::vector<std::int64_t> source,
                                       std::stop_token stop) {
    const Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const auto ints = [&](std::vector<std::int64_t>& values) {
        const std::array<std::int64_t, 2> shape{1, static_cast<std::int64_t>(values.size())};
        return Ort::Value::CreateTensor<std::int64_t>(memory, values.data(), values.size(), shape.data(), shape.size());
    };
    std::vector<std::int64_t> mask(source.size(), 1);

    std::array<Ort::Value, 2> encoderIn{ints(source), ints(mask)};
    const std::array<const char*, 2> encoderNames{"input_ids", "attention_mask"};
    const std::array<const char*, 1> encoderOut{"last_hidden_state"};
    std::vector<Ort::Value> hidden = encoder.Run(
        Ort::RunOptions{nullptr}, encoderNames.data(), encoderIn.data(), 2, encoderOut.data(), 1);
    const std::vector<std::int64_t> hiddenShape = hidden[0].GetTensorTypeAndShapeInfo().GetShape();
    float* hiddenData = hidden[0].GetTensorMutableData<float>();
    const std::size_t hiddenSize = hidden[0].GetTensorTypeAndShapeInfo().GetElementCount();

    std::vector<std::int64_t> output{vocab.pad};
    const std::size_t longest = std::min<std::size_t>(400, source.size() * 3 + 16);
    while (output.size() < longest && !stop.stop_requested()) {
        std::array<Ort::Value, 3> decoderIn{
            ints(output),
            Ort::Value::CreateTensor<float>(memory, hiddenData, hiddenSize, hiddenShape.data(), hiddenShape.size()),
            ints(mask)};
        const std::array<const char*, 3> decoderNames{"input_ids", "encoder_hidden_states", "encoder_attention_mask"};
        const std::array<const char*, 1> decoderOut{"logits"};
        const std::vector<Ort::Value> logits = decoder.Run(
            Ort::RunOptions{nullptr}, decoderNames.data(), decoderIn.data(), 3, decoderOut.data(), 1);
        const std::vector<std::int64_t> shape = logits[0].GetTensorTypeAndShapeInfo().GetShape();
        if (shape.size() != 3 || shape[1] != static_cast<std::int64_t>(output.size()) || shape[2] <= 0) {
            throw Ort::Exception("The decoder has an unexpected output shape", ORT_FAIL);
        }
        const auto width = static_cast<std::size_t>(shape[2]);
        const std::span<const float> last(logits[0].GetTensorData<float>() + (output.size() - 1) * width, width);
        std::int64_t best = vocab.end;
        float bestScore = -std::numeric_limits<float>::infinity();
        for (std::size_t i = 0; i < width; ++i) {
            if (static_cast<std::int64_t>(i) != vocab.pad && last[i] > bestScore) {
                bestScore = last[i];
                best = static_cast<std::int64_t>(i);
            }
        }
        if (best == vocab.end) {
            break;
        }
        output.push_back(best);
    }
    std::vector<std::string> pieces;
    for (std::size_t i = 1; i < output.size(); ++i) {
        const auto id = static_cast<std::size_t>(output[i]);
        if (output[i] != vocab.unknown && id < vocab.pieces.size() && !isLanguageToken(vocab.pieces[id])) {
            pieces.push_back(vocab.pieces[id]);
        }
    }
    return SentencePieceModel::decode(pieces);
}

} // namespace

fs::path translationModelsDirectory(const fs::path& appDataRoot) {
    return appDataRoot / "models" / "translation";
}

std::vector<TranslationModel> findTranslationModels(const fs::path& folder) {
    std::vector<TranslationModel> out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        if (!entry.is_directory(ec)) {
            continue;
        }
        TranslationModel model;
        model.folder = entry.path();
        model.id = utf8(entry.path().filename());
        model.encoder = findNetwork(model.folder, "encoder_model");
        model.decoder = findNetwork(model.folder, "decoder_model");
        if (model.encoder.empty() || model.decoder.empty()) {
            model.problem = "encoder_model.onnx or decoder_model.onnx is missing";
        } else if (!fs::exists(model.folder / "source.spm", ec)) {
            model.problem = "source.spm is missing";
        } else if (const auto vocab = loadVocabulary(model.folder / "vocab.json"); !vocab) {
            model.problem = "vocab.json is missing or damaged";
        } else {
            for (const auto& [piece, id] : vocab->ids) {
                if (isLanguageToken(piece)) {
                    model.targets.push_back(piece.substr(2, piece.size() - 4));
                }
            }
            std::sort(model.targets.begin(), model.targets.end());
        }
        out.push_back(std::move(model));
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    return out;
}

core::Result<std::vector<std::string>> MarianTranslator::translate(const TranslationModel& model,
                                                                   const std::string& target,
                                                                   const std::vector<std::string>& texts,
                                                                   EphemeralModelManager& modelManager,
                                                                   std::function<void(double)> onProgress,
                                                                   std::stop_token stop) {
    if (!model.problem.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, model.id + ": " + model.problem);
    }
    const auto vocab = loadVocabulary(model.folder / "vocab.json");
    if (!vocab) return core::Err(vocab.error().code, vocab.error().message);
    const auto tokenizer = SentencePieceModel::load(model.folder / "source.spm");
    if (!tokenizer) return core::Err(tokenizer.error().code, tokenizer.error().message);

    std::vector<std::int64_t> prefix;
    if (!target.empty()) {
        const auto token = vocab->ids.find(">>" + target + "<<");
        if (token == vocab->ids.end()) {
            return core::Err(core::ErrorCode::InvalidArgument, model.id + " cannot translate to '" + target + "'");
        }
        prefix.push_back(token->second);
    } else if (model.targets.size() > 1) {
        return core::Err(core::ErrorCode::InvalidArgument, "Choose the language to translate to");
    }

    // The sentence length changes with every call, which the GPU path handles badly
    auto encoder = OnnxSessionFactory::acquireSession(model.encoder, ExecutionProviderPreference::ForceCpu, modelManager);
    if (!encoder) return core::Err(encoder.error().code, encoder.error().message);
    auto decoder = OnnxSessionFactory::acquireSession(model.decoder, ExecutionProviderPreference::ForceCpu, modelManager);
    if (!decoder) return core::Err(decoder.error().code, decoder.error().message);

    std::vector<std::string> out;
    try {
        for (const std::string& text : texts) {
            if (stop.stop_requested()) {
                return core::Err(core::ErrorCode::Cancelled, "Translation cancelled");
            }
            std::vector<std::int64_t> ids = prefix;
            for (const std::string& piece : tokenizer->encode(text)) {
                const auto it = vocab->ids.find(piece);
                ids.push_back(it != vocab->ids.end() ? it->second : vocab->unknown);
            }
            const bool empty = ids.size() == prefix.size();
            ids.resize(std::min<std::size_t>(ids.size(), 500)); // The models end at 512
            ids.push_back(vocab->end);
            out.push_back(empty ? std::string{}
                                : translateOne(*encoder->get()->session, *decoder->get()->session, *vocab, std::move(ids), stop));
            if (onProgress) {
                onProgress(static_cast<double>(out.size()) / static_cast<double>(texts.size()));
            }
        }
    } catch (const Ort::Exception& e) {
        return core::Err(core::ErrorCode::DecodeError, std::string("The translation model failed: ") + e.what());
    }
    if (stop.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Translation cancelled");
    }
    return out;
}

core::Result<std::vector<core::TimedCaptionCue>> translateCues(ITextTranslator& translator,
                                                               const TranslationModel& model,
                                                               const std::string& target,
                                                               const std::vector<core::TimedCaptionCue>& cues,
                                                               EphemeralModelManager& modelManager,
                                                               std::function<void(double)> onProgress,
                                                               std::stop_token stop) {
    struct Group {
        std::size_t first = 0;
        std::size_t count = 0;
    };
    std::vector<Group> groups;
    std::vector<std::string> texts;
    bool open = false;
    for (std::size_t i = 0; i < cues.size(); ++i) {
        const bool farApart = i > 0 && (cues[i].startTime - cues[i - 1].endTime()).toSecondsDouble() > 2.0;
        if (!open || farApart || groups.back().count >= 6) {
            groups.push_back(Group{i, 0});
            texts.emplace_back();
        }
        ++groups.back().count;
        std::string& text = texts.back();
        const std::vector<std::string_view> words = core::splitWords(cues[i].text);
        for (const std::string_view w : words) {
            text.append(text.empty() ? "" : " ").append(w);
        }
        open = true;
        for (const std::string_view mark : {".", "!", "?", "\xE0\xA5\xA4", "\xE3\x80\x82", "\xD8\x9F"}) {
            open = open && !(words.empty() || words.back().ends_with(mark));
        }
    }
    const auto translated = translator.translate(model, target, texts, modelManager, std::move(onProgress), stop);
    if (!translated) return core::Err(translated.error().code, translated.error().message);
    if (translated->size() != texts.size()) {
        return core::Err(core::ErrorCode::InternalError, "The translation has the wrong number of sentences");
    }

    std::vector<core::TimedCaptionCue> out;
    for (std::size_t g = 0; g < groups.size(); ++g) {
        const std::vector<std::string_view> words = core::splitWords((*translated)[g]);
        std::size_t total = 0;
        for (std::size_t i = 0; i < groups[g].count; ++i) {
            total += std::max<std::size_t>(1, core::countCodepoints(cues[groups[g].first + i].text));
        }
        std::size_t length = 0;
        std::size_t next = 0;
        for (std::size_t i = 0; i < groups[g].count; ++i) {
            const core::TimedCaptionCue& source = cues[groups[g].first + i];
            length += std::max<std::size_t>(1, core::countCodepoints(source.text));
            const std::size_t end = i + 1 == groups[g].count ? words.size() : (words.size() * length + total / 2) / total;
            core::TimedCaptionCue cue;
            cue.startTime = source.startTime;
            cue.duration = source.duration;
            for (; next < end; ++next) {
                cue.text.append(cue.text.empty() ? "" : " ").append(words[next]);
            }
            if (!cue.text.empty()) {
                out.push_back(std::move(cue));
            }
        }
    }
    return out;
}

} // namespace cutpro::ai
