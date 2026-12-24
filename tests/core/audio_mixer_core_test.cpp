#include <cutpro/core/commands/audio_commands.h>
#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/math/audio_dsp_math.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <string>

namespace cutpro::core {
namespace {

TEST(AudioMixerCoreTest,
     JsonAndTemplateRoundTripPreservesFiveBandEqCompressorLimiterAndDenoiseWhileStrippingLocalPaths) {
    Project proj;
    proj.name = "Pro Audio Mixer Schema Test";

    MediaAsset asset;
    asset.id = AssetId{"asset_a1"};
    asset.name = "voiceover.wav";
    asset.filePath = "C:/Users/PrivateStudio/Audio/voiceover.wav";
    asset.kind = MediaKind::Audio;
    asset.duration = RationalTime{150, kRate30};
    asset.audio = AudioStreamInfo{48000, 2, "pcm_s16le"};
    proj.assets.emplace(asset.id, asset);

    Sequence seq;
    seq.id = SequenceId{"seq_mix"};
    seq.name = "Mix Sequence";
    seq.sampleRate = 48000;

    // Master Bus with Broadcast preset + custom AI denoise path
    seq.masterBus = *AudioChannelStripPresetCatalog::buildPreset("broadcast_14_lufs");
    seq.masterBus.gainDb.setStaticValue(-1.5f);
    seq.masterBus.pan.setStaticValue(0.05f);
    seq.masterBus.denoise = NoiseReductionSettings{
        NoiseReductionMode::AiOnnx,
        0.65f,
        "C:/Users/PrivateStudio/Models/master_denoise.onnx",
    };

    Track a1;
    a1.id = TrackId{"a1"};
    a1.name = "Dialogue";
    a1.type = TrackType::Audio;
    a1.solo = true;
    a1.channelStrip = *AudioChannelStripPresetCatalog::buildPreset("voice_clarity");
    a1.channelStrip.denoise = NoiseReductionSettings{
        NoiseReductionMode::AiOnnx,
        0.55f,
        "C:/Users/PrivateStudio/Models/dialogue_denoise.onnx",
    };

    Clip cVoice;
    cVoice.id = ClipId{"c_vo"};
    cVoice.name = "VO Clip";
    cVoice.source = MediaClipSource{asset.id};
    cVoice.duration = RationalTime{90, kRate30};
    cVoice.audioSettings.denoise = NoiseReductionSettings{
        NoiseReductionMode::Spectral,
        0.40f,
        "C:/Users/PrivateStudio/Models/clip_denoise.onnx",
    };
    a1.clips = {cVoice};

    seq.tracks = {a1};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    // 1. Lossless Project JSON round-trip
    const auto jsonRes = serializeProjectToJson(proj);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;
    const auto loadedRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(loadedRes.hasValue()) << loadedRes.error().message;

    const Sequence& lSeq = loadedRes.value().sequences.at(seq.id);
    EXPECT_EQ(lSeq.masterBus, seq.masterBus);
    EXPECT_EQ(lSeq.tracks[0].channelStrip, a1.channelStrip);
    EXPECT_EQ(lSeq.tracks[0].clips[0].audioSettings.denoise, cVoice.audioSettings.denoise);

    // 2. Legacy `"ai_rnnoise"` string backward-compatibility check
    std::string legacyJson = jsonRes.value();
    const std::size_t pos = legacyJson.find("\"ai_onnx\"");
    ASSERT_NE(pos, std::string::npos);
    legacyJson.replace(pos, 9U, "\"ai_rnnoise\"");
    const auto legacyLoaded = deserializeProjectFromJson(legacyJson);
    ASSERT_TRUE(legacyLoaded.hasValue()) << legacyLoaded.error().message;
    EXPECT_EQ(legacyLoaded.value().sequences.at(seq.id).masterBus.denoise.mode,
              NoiseReductionMode::AiOnnx);

    // 3. `.cptpl` Template export strips all local `PrivateStudio` `.onnx` paths while keeping DSP!
    TemplateManifest manifest;
    manifest.isTemplate = true;
    manifest.templateId = "podcast_mix_tpl";
    manifest.templateName = "Podcast Mix";
    PlaceholderSlot slot;
    slot.id = PlaceholderId{"slot_vo"};
    slot.label = "Voiceover";
    slot.boundClipId = cVoice.id;
    slot.expectedMediaType = PlaceholderMediaType::Audio;
    slot.targetDuration = cVoice.duration;
    manifest.placeholders = {slot};

    const auto tplPkg = exportProjectToTemplate(proj, manifest);
    ASSERT_TRUE(tplPkg.hasValue()) << tplPkg.error().message;
    const auto tplJson = serializeTemplateToJson(tplPkg.value());
    ASSERT_TRUE(tplJson.hasValue()) << tplJson.error().message;
    EXPECT_EQ(tplJson.value().find("PrivateStudio"), std::string::npos);

    const auto instProj = instantiateTemplate(tplPkg.value());
    ASSERT_TRUE(instProj.hasValue());
    const Sequence& iSeq = instProj.value().sequences.at(seq.id);
    EXPECT_EQ(iSeq.tracks[0].channelStrip.eqBands, a1.channelStrip.eqBands);
    EXPECT_EQ(iSeq.tracks[0].channelStrip.compressor, a1.channelStrip.compressor);
    EXPECT_TRUE(iSeq.tracks[0].channelStrip.denoise.modelPath.empty());
    EXPECT_TRUE(iSeq.masterBus.denoise.modelPath.empty());
}

TEST(AudioMixerCoreTest, AnalyticalRbjEqMagnitudeResponseMatchesExpectedFilterPhysicsAndPresets) {
    // 1. Default 5-band EQ is exact `0.0 dB` flat pass-through across `20 Hz .. 20 kHz`
    AudioChannelStrip flatStrip;
    ensureFiveBandEq(flatStrip);
    EXPECT_FALSE(hasActiveChannelStripDsp(flatStrip));
    for (double f : {20.0, 100.0, 1000.0, 5000.0, 18000.0}) {
        EXPECT_NEAR(computeEqMagnitudeResponseDb(flatStrip, f, 48000.0), 0.0, 1e-6);
    }

    // 2. Peaking `+6.0 dB @ 1000 Hz (Q = 2.0)`
    ParametricEqBand peakBand{true, EqFilterType::Peaking, 1000.0f, 6.0f, 2.0f};
    EXPECT_NEAR(computeEqBandMagnitudeDb(peakBand, 1000.0, 48000.0), 6.0, 0.05);
    EXPECT_NEAR(computeEqBandMagnitudeDb(peakBand, 100.0, 48000.0), 0.0, 0.15);
    EXPECT_NEAR(computeEqBandMagnitudeDb(peakBand, 10000.0, 48000.0), 0.0, 0.15);

    // 3. HighPass `@ 200 Hz (Q = 0.7071)` -> `< -22 dB` at `50 Hz`, `~0 dB` at `2 kHz`
    ParametricEqBand hpfBand{true, EqFilterType::HighPass, 200.0f, 0.0f, 0.7071f};
    EXPECT_LT(computeEqBandMagnitudeDb(hpfBand, 50.0, 48000.0), -22.0);
    EXPECT_NEAR(computeEqBandMagnitudeDb(hpfBand, 2000.0, 48000.0), 0.0, 0.05);

    // 4. LowShelf `+6 dB @ 150 Hz` & HighShelf `-6 dB @ 8 kHz`
    ParametricEqBand lowShelf{true, EqFilterType::LowShelf, 150.0f, 6.0f, 0.7071f};
    EXPECT_NEAR(computeEqBandMagnitudeDb(lowShelf, 25.0, 48000.0), 6.0, 0.25);
    EXPECT_NEAR(computeEqBandMagnitudeDb(lowShelf, 5000.0, 48000.0), 0.0, 0.10);

    ParametricEqBand highShelf{true, EqFilterType::HighShelf, 8000.0f, -6.0f, 0.7071f};
    EXPECT_NEAR(computeEqBandMagnitudeDb(highShelf, 200.0, 48000.0), 0.0, 0.10);
    EXPECT_NEAR(computeEqBandMagnitudeDb(highShelf, 19000.0, 48000.0), -6.0, 0.60);

    // 5. All 5 built-in presets build cleanly
    EXPECT_EQ(AudioChannelStripPresetCatalog::builtInPresets().size(), 5U);
    for (const auto& spec : AudioChannelStripPresetCatalog::builtInPresets()) {
        const auto built = AudioChannelStripPresetCatalog::buildPreset(spec.id);
        ASSERT_TRUE(built.has_value()) << spec.id;
        EXPECT_EQ(built->eqBands.size(), 5U);
        const auto curve = sampleEqResponseCurveDb(*built, 96, 48000.0);
        EXPECT_EQ(curve.size(), 96U);
    }
}

TEST(AudioMixerCoreTest,
     SetAudioChannelStripCommandSupportsTrackAndMasterUndoRedoCoalescingAndLockGuard) {
    Project proj;
    Sequence seq;
    seq.id = SequenceId{"seq_1"};

    Track a1;
    a1.id = TrackId{"a1"};
    a1.name = "A1";
    a1.type = TrackType::Audio;
    seq.tracks = {a1};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    CommandStack stack{32};

    // 1. Coalesced fader drag on Track `a1` (`4` updates -> `1` undo entry)
    for (float db : {-3.0f, -6.0f, -9.5f, -12.0f}) {
        AudioChannelStrip s;
        ensureFiveBandEq(s);
        s.gainDb.setStaticValue(db);
        ASSERT_TRUE(stack
                        .execute(std::make_unique<SetAudioChannelStripCommand>(
                                     seq.id, a1.id, s, "mixer.fader.a1.1", "Drag Fader"),
                                 proj)
                        .hasValue());
    }
    EXPECT_EQ(stack.undoCount(), 1U);
    EXPECT_NEAR(proj.sequences.at(seq.id).tracks[0].channelStrip.gainDb.staticValue(), -12.0f, 1e-5f);

    // 2. Master Bus (`targetTrackId == std::nullopt`) preset & undo/redo
    const AudioChannelStrip broadcastMaster =
        *AudioChannelStripPresetCatalog::buildPreset("broadcast_14_lufs");
    ASSERT_TRUE(stack
                    .execute(std::make_unique<SetAudioChannelStripCommand>(
                                 seq.id, std::nullopt, broadcastMaster, "", "Apply Master Preset"),
                             proj)
                    .hasValue());
    EXPECT_EQ(stack.undoCount(), 2U);
    EXPECT_TRUE(proj.sequences.at(seq.id).masterBus.limiter.enabled);

    ASSERT_TRUE(stack.undo(proj).hasValue()); // Undo Master
    EXPECT_FALSE(proj.sequences.at(seq.id).masterBus.limiter.enabled);
    ASSERT_TRUE(stack.undo(proj).hasValue()); // Undo coalesced Track fader drag
    EXPECT_NEAR(proj.sequences.at(seq.id).tracks[0].channelStrip.gainDb.staticValue(), 0.0f, 1e-5f);

    ASSERT_TRUE(stack.redo(proj).hasValue());
    EXPECT_NEAR(proj.sequences.at(seq.id).tracks[0].channelStrip.gainDb.staticValue(), -12.0f, 1e-5f);

    // 3. Locked track rejects strip mutation cleanly
    proj.sequences.at(seq.id).tracks[0].locked = true;
    AudioChannelStrip blockedStrip;
    const auto errRes = stack.execute(
        std::make_unique<SetAudioChannelStripCommand>(seq.id, a1.id, blockedStrip), proj);
    EXPECT_FALSE(errRes.hasValue());
    EXPECT_EQ(errRes.error().code, ErrorCode::InvalidState);
}

} // namespace
} // namespace cutpro::core
