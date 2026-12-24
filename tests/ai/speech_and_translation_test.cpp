#include <cutpro/ai/captions/word_level_aligner.h>
#include <cutpro/ai/speech/narration.h>
#include <cutpro/ai/speech/speech_synthesizer.h>
#include <cutpro/ai/translation/text_translator.h>
#include <cutpro/audio/mixer/audio_clip_decoder.h>

#include "tiny_onnx_builder.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace cutpro::ai {
namespace {

using test::TinyProtoWriter;

class SpeechAndTranslationTest : public ::testing::Test {
protected:
    void SetUp() override {
        dir_ = std::filesystem::temp_directory_path() /
               ("cutpro_speech_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir_);
    }
    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }
    std::filesystem::path dir_;
};

// One second per word at rate 1, as a constant tone.
class FakeSynthesizer final : public ISpeechSynthesizer {
public:
    core::Result<std::vector<SpeechVoice>> voices() override { return std::vector<SpeechVoice>{}; }
    core::Result<SynthesizedSpeech> speak(std::string_view text, const SpeechOptions& options) override {
        rates.push_back(options.rate);
        SynthesizedSpeech out;
        out.sampleRate = 16000;
        const auto words = static_cast<double>(std::count(text.begin(), text.end(), ' ') + 1);
        out.mono.assign(static_cast<std::size_t>(16000.0 * words / options.rate), 0.25f);
        return out;
    }
    std::vector<double> rates;
};

void appendFloatField(TinyProtoWriter& w, std::uint32_t number, float value) {
    w.writeTag(number, 5);
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, 4);
    // Fixed32 little endian, written through a one-field message to reach the raw bytes
    for (int i = 0; i < 4; ++i) w.writeRawByte(static_cast<std::uint8_t>(bits >> (8 * i)));
}

void writeFile(const std::filesystem::path& path, const void* data, std::size_t size) {
    std::ofstream(path, std::ios::binary).write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
}

void writeSpm(const std::filesystem::path& path, const std::vector<std::pair<std::string, float>>& pieces, int type = 1) {
    TinyProtoWriter model;
    for (const auto& [text, score] : pieces) {
        TinyProtoWriter piece;
        piece.writeStringField(1, text);
        appendFloatField(piece, 2, score);
        model.writeSubMessage(1, piece);
    }
    TinyProtoWriter trainer;
    trainer.writeVarintField(3, static_cast<std::uint64_t>(type));
    model.writeSubMessage(2, trainer);
    writeFile(path, model.bytes().data(), model.bytes().size());
}

const std::string kStart = "\xE2\x96\x81";

TEST_F(SpeechAndTranslationTest, NarrationKeepsLinesOnTimeAndSpeedsUpOnlyWhenNeeded) {
    FakeSynthesizer voice;
    const auto wav = dir_ / "n.wav";
    const auto out = renderNarration(
        voice, {{"a", 2.0}, {"b c", 4.0}, {"...", 5.0}, {"d e f g", 5.5}, {"h", 6.0}}, {}, wav);
    ASSERT_TRUE(out.hasValue()) << out.error().message;
    ASSERT_EQ(out->cues.size(), 4U); // "..." has nothing to read
    EXPECT_NEAR(out->startSeconds, 2.0, 1e-9);
    EXPECT_NEAR(out->cues[1].startTime.toSecondsDouble(), 4.0, 1e-3);
    EXPECT_NEAR(out->cues[1].endTime().toSecondsDouble(), 5.4, 0.05); // 2 s of speech in the 1.5 s before the next
    EXPECT_NEAR(out->cues[2].startTime.toSecondsDouble(), 5.5, 0.03);
    EXPECT_EQ(out->spedUpLines, 2U);
    EXPECT_EQ(out->lateLines, 1U); // Even at 1.6 times, the four words do not fit into half a second
    EXPECT_NEAR(*std::max_element(voice.rates.begin(), voice.rates.end()), 1.6, 1e-9);
    EXPECT_EQ(voice.rates.size(), 6U);

    auto decoder = audio::AudioClipDecoder::open(wav, 48000);
    ASSERT_TRUE(decoder.hasValue()) << decoder.error().message;
    std::vector<float> samples(2 * 48000);
    ASSERT_TRUE(decoder.value()->readStereoFrames(48000, 48000, samples.data())); // The gap after the first line
    EXPECT_LT(std::abs(samples[2 * 24000]), 1e-3f);
    ASSERT_TRUE(decoder.value()->readStereoFrames(0, 48000, samples.data()));
    EXPECT_NEAR(samples[2 * 24000], 0.25f, 0.01f);

    decoder.value().reset(); // Lets go of the file
    std::stop_source stop;
    stop.request_stop();
    EXPECT_EQ(renderNarration(voice, {{"a", 0.0}}, {}, wav, {}, stop.get_token()).error().code, core::ErrorCode::Cancelled);
    EXPECT_FALSE(std::filesystem::exists(wav)); // Nothing half-finished stays behind
    EXPECT_FALSE(renderNarration(voice, {{" ! ", 0.0}}, {}, wav).hasValue());
}

TEST_F(SpeechAndTranslationTest, SplitsTextIntoSentences) {
    const auto lines = splitIntoSentences("Hello there. Ask Dr. Who! Fine?\nNew line", 1.5);
    ASSERT_EQ(lines.size(), 4U);
    EXPECT_EQ(lines[1].text, "Ask Dr. Who!");
    EXPECT_EQ(lines[3].text, "New line");
    EXPECT_EQ(lines[3].startSeconds, 1.5);
}

TEST_F(SpeechAndTranslationTest, TrimsSilenceAndMovesWords) {
    SynthesizedSpeech s;
    s.sampleRate = 1000;
    s.mono.assign(3000, 0.0f);
    std::fill(s.mono.begin() + 500, s.mono.begin() + 1500, 0.5f);
    s.words = {core::TimedWord{"a", core::RationalTime{500, core::Rational{1000, 1}}, core::RationalTime{2500, core::Rational{1000, 1}}}};
    trimSilence(s);
    EXPECT_EQ(s.mono.size(), 1100U);
    EXPECT_NEAR(s.words[0].startOffset.toSecondsDouble(), 0.05, 1e-6);
    EXPECT_NEAR(s.words[0].duration.toSecondsDouble(), 1.05, 1e-6);
    EXPECT_FALSE(decodePcm16Wav({1, 2, 3}).hasValue());
}

#if defined(_WIN32)
TEST_F(SpeechAndTranslationTest, WindowsVoiceSpeaksWithWordTimes) {
    const auto voice = createSystemSpeechSynthesizer();
    const auto voices = voice->voices();
    ASSERT_TRUE(voices.hasValue()) << voices.error().message;
    const auto english = std::find_if(voices->begin(), voices->end(), [](const SpeechVoice& v) { return v.language.starts_with("en"); });
    if (english == voices->end()) {
        GTEST_SKIP() << "No English voice is installed on this computer";
    }
    SpeechOptions options;
    options.voiceId = english->id;
    const auto normal = voice->speak("Hello world, this - is CutPro.", options);
    ASSERT_TRUE(normal.hasValue()) << normal.error().message;
    EXPECT_GT(normal->mono.size(), normal->sampleRate); // Longer than a second
    EXPECT_GT(*std::max_element(normal->mono.begin(), normal->mono.end()), 0.05f);
    ASSERT_EQ(normal->words.size(), 6U);
    EXPECT_EQ(normal->words[1].text, "world,");
    for (std::size_t i = 1; i < normal->words.size(); ++i) {
        EXPECT_GE(normal->words[i].startOffset, normal->words[i - 1].startOffset) << i;
    }
    EXPECT_GT(normal->words[5].startOffset.toSecondsDouble(), 0.6);

    options.rate = 2.0;
    const auto fast = voice->speak("Hello world, this - is CutPro.", options);
    ASSERT_TRUE(fast.hasValue());
    EXPECT_LT(fast->mono.size(), normal->mono.size() * 3 / 4);
    options.voiceId = "no such voice";
    EXPECT_FALSE(voice->speak("Hello", options).hasValue());
}
#endif

TEST_F(SpeechAndTranslationTest, SentencePiecePicksTheMostLikelySplit) {
    writeSpm(dir_ / "s.spm", {{kStart, -5.0f}, {kStart + "un", -2.0f}, {"happy", -2.0f}, {"hap", -4.0f}, {"py", -4.0f},
                              {kStart + "caf\xC3\xA9", -3.0f}, {"'", -3.0f}, {"s", -3.0f}});
    const auto model = SentencePieceModel::load(dir_ / "s.spm");
    ASSERT_TRUE(model.hasValue()) << model.error().message;
    EXPECT_EQ(model->encode("  unhappy"), (std::vector<std::string>{kStart + "un", "happy"}));
    EXPECT_EQ(model->encode("caf\xC3\xA9\xE2\x80\x99s"), (std::vector<std::string>{kStart + "caf\xC3\xA9", "'", "s"}));
    EXPECT_EQ(model->encode("\xE6\x97\xA5"), (std::vector<std::string>{kStart, "\xE6\x97\xA5"})); // Unknown stays whole
    EXPECT_TRUE(model->encode(" ").empty());
    EXPECT_EQ(SentencePieceModel::decode({kStart + "un", "happy", kStart + "s"}), "unhappy s");

    writeSpm(dir_ / "bpe.spm", {{"a", 0.0f}}, 2);
    EXPECT_FALSE(SentencePieceModel::load(dir_ / "bpe.spm").hasValue());
    writeFile(dir_ / "bad.spm", "\x0A\xFFxx", 4);
    EXPECT_FALSE(SentencePieceModel::load(dir_ / "bad.spm").hasValue());
}

// ---- A translation model small enough to build here ----
// Vocabulary: 0 </s>, 1 <unk>, 2 _hello, 3 _world, 4 _hola, 5 _mundo, 6 >>es<<, 7 <pad>.
// The encoder passes the token ids on as its hidden state; the decoder's next token is the
// translation of the source token at the same place, so the result depends on the whole chain.

TinyProtoWriter valueInfo(const std::string& name, int type, const std::vector<std::string>& dims) {
    TinyProtoWriter shape;
    for (const std::string& d : dims) {
        shape.writeSubMessage(1, d == "1" ? test::makeDimValue(1) : test::makeDimParam(d));
    }
    TinyProtoWriter tensor;
    tensor.writeVarintField(1, static_cast<std::uint64_t>(type));
    tensor.writeSubMessage(2, shape);
    TinyProtoWriter typeProto;
    typeProto.writeSubMessage(1, tensor);
    TinyProtoWriter out;
    out.writeStringField(1, name);
    out.writeSubMessage(2, typeProto);
    return out;
}

struct Attribute {
    std::string name;
    std::int64_t value;
    bool list;
};

TinyProtoWriter node(const std::string& op, const std::vector<std::string>& in, const std::string& out,
                     const std::vector<Attribute>& attributes = {}) {
    TinyProtoWriter n;
    for (const std::string& i : in) n.writeStringField(1, i);
    n.writeStringField(2, out);
    n.writeStringField(4, op);
    for (const Attribute& a : attributes) {
        TinyProtoWriter w;
        w.writeStringField(1, a.name);
        w.writeVarintField(a.list ? 8 : 3, static_cast<std::uint64_t>(a.value));
        w.writeVarintField(20, a.list ? 7 : 2);
        n.writeSubMessage(5, w);
    }
    return n;
}

template <typename T>
TinyProtoWriter constant(const std::string& name, int type, const std::vector<std::uint64_t>& dims, const std::vector<T>& data) {
    TinyProtoWriter t;
    for (const auto d : dims) t.writeVarintField(1, d);
    t.writeVarintField(2, static_cast<std::uint64_t>(type));
    t.writeStringField(8, name);
    t.writeBytesField(9, data.data(), data.size() * sizeof(T));
    return t;
}

void writeModel(const std::filesystem::path& path, const std::vector<TinyProtoWriter>& nodes,
                const std::vector<TinyProtoWriter>& constants, const std::vector<TinyProtoWriter>& inputs,
                const TinyProtoWriter& output) {
    TinyProtoWriter graph;
    for (const auto& n : nodes) graph.writeSubMessage(1, n);
    graph.writeStringField(2, "tiny");
    for (const auto& c : constants) graph.writeSubMessage(5, c);
    for (const auto& i : inputs) graph.writeSubMessage(11, i);
    graph.writeSubMessage(12, output);
    TinyProtoWriter opset;
    opset.writeStringField(1, "");
    opset.writeVarintField(2, 11);
    TinyProtoWriter model;
    model.writeVarintField(1, 7);
    model.writeSubMessage(7, graph);
    model.writeSubMessage(8, opset);
    writeFile(path, model.bytes().data(), model.bytes().size());
}

void writeTinyTranslationModel(const std::filesystem::path& folder) {
    constexpr int kFloat = 1;
    constexpr int kInt64 = 7;
    std::filesystem::create_directories(folder);
    writeModel(folder / "encoder_model.onnx",
               {node("Cast", {"input_ids"}, "f", {{"to", kFloat, false}}),
                node("Unsqueeze", {"f"}, "last_hidden_state", {{"axes", 2, true}})},
               {}, {valueInfo("input_ids", kInt64, {"B", "S"}), valueInfo("attention_mask", kInt64, {"B", "S"})},
               valueInfo("last_hidden_state", kFloat, {"B", "S", "1"}));
    // Source tokens, without the language token in front, cut to the decoder's length, then looked up
    std::vector<float> table(64, 0.0f);
    const int next[8] = {0, 1, 4, 5, 0, 0, 0, 0};
    for (std::size_t i = 0; i < 8; ++i) {
        table[i * 8 + static_cast<std::size_t>(next[i])] = 1.0f;
        table[i * 8 + 7] = 9.0f; // <pad> must never win
    }
    writeModel(folder / "decoder_model.onnx",
               {node("Shape", {"input_ids"}, "shape"),
                node("Gather", {"shape", "one"}, "length", {{"axis", 0, false}}),
                node("Add", {"length", "one"}, "stop"),
                node("Squeeze", {"encoder_hidden_states"}, "flat", {{"axes", 2, true}}),
                node("Slice", {"flat", "one", "stop", "one"}, "source"),
                node("Cast", {"source"}, "ids", {{"to", kInt64, false}}),
                node("Gather", {"table", "ids"}, "logits", {{"axis", 0, false}})},
               {constant<float>("table", kFloat, {8, 8}, table), constant<std::int64_t>("one", kInt64, {1}, {1})},
               {valueInfo("input_ids", kInt64, {"B", "T"}), valueInfo("encoder_attention_mask", kInt64, {"B", "S"}),
                valueInfo("encoder_hidden_states", kFloat, {"B", "S", "1"})},
               valueInfo("logits", kFloat, {"B", "T", "V"}));
    writeSpm(folder / "source.spm", {{kStart + "hello", -1.0f}, {kStart + "world", -1.0f}});
    const std::string vocab = R"({"</s>":0,"<unk>":1,")" + kStart + R"(hello":2,")" + kStart + R"(world":3,")" + kStart +
                              R"(hola":4,")" + kStart + R"(mundo":5,">>es<<":6,"<pad>":7})";
    writeFile(folder / "vocab.json", vocab.data(), vocab.size());
}

core::TimedCaptionCue cue(std::int64_t startMs, const std::string& text) {
    core::TimedCaptionCue c;
    c.startTime = core::RationalTime{startMs, core::Rational{1000, 1}};
    c.duration = core::RationalTime{900, core::Rational{1000, 1}};
    c.text = text;
    return c;
}

TEST_F(SpeechAndTranslationTest, MarianModelTranslatesWholeSentencesAcrossCues) {
    writeTinyTranslationModel(dir_ / "opus-mt-en-es");
    std::filesystem::create_directories(dir_ / "broken");
    const auto models = findTranslationModels(dir_);
    ASSERT_EQ(models.size(), 2U);
    EXPECT_FALSE(models[0].problem.empty());
    ASSERT_TRUE(models[1].problem.empty()) << models[1].problem;
    EXPECT_EQ(models[1].targets, std::vector<std::string>{"es"});

    EphemeralModelManager manager;
    MarianTranslator translator;
    const auto texts = translator.translate(models[1], "es", {"hello world", "", "world hello hello"}, manager, {}, {});
    ASSERT_TRUE(texts.hasValue()) << texts.error().message;
    EXPECT_EQ(texts.value(), (std::vector<std::string>{"hola mundo", "", "mundo hola hola"}));
    EXPECT_FALSE(manager.isLoaded()); // Freed right away
    EXPECT_EQ(manager.totalLoadsCompleted(), 2U);
    EXPECT_FALSE(translator.translate(models[1], "fr", {"hello"}, manager, {}, {}).hasValue());
    EXPECT_FALSE(translator.translate(models[0], "", {"hello"}, manager, {}, {}).hasValue());

    // One sentence over two captions, and a later one of its own
    const auto cues = translateCues(translator, models[1], "es", {cue(0, "hello"), cue(1000, "world hello"), cue(9000, "world")}, manager);
    ASSERT_TRUE(cues.hasValue()) << cues.error().message;
    ASSERT_EQ(cues->size(), 3U);
    EXPECT_EQ(cues.value()[0].text, "hola");
    EXPECT_EQ(cues.value()[1].text, "mundo hola");
    EXPECT_EQ(cues.value()[2].text, "mundo");
    EXPECT_EQ(cues.value()[2].startTime, cue(9000, "").startTime);

    std::stop_source stop;
    stop.request_stop();
    EXPECT_EQ(translator.translate(models[1], "es", {"hello"}, manager, {}, stop.get_token()).error().code,
              core::ErrorCode::Cancelled);
}

TEST_F(SpeechAndTranslationTest, SoundDescriptionsAreNotCaptions) {
    const std::vector<RawWhisperToken> tokens{
        {" [", 0, 100, 1.0f, true}, {"Music", 100, 200}, {"]", 200, 300}, {" \xE2\x99\xAA", 300, 400}, {" Hello", 400, 700},
        {" (", 800, 850}, {"soft", 850, 900}, {" laughter", 900, 1000}, {")", 1000, 1050}, {" again", 1100, 1300}};
    const auto cues = WordLevelAligner::alignToCues(tokens);
    ASSERT_EQ(cues.size(), 1U);
    EXPECT_EQ(cues[0].text, "Hello again");
}

} // namespace
} // namespace cutpro::ai
