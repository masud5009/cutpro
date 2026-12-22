#include <cutpro/export/presets/export_preset_registry.h>

namespace cutpro::export_engine {

ExportPresetRegistry::ExportPresetRegistry() {
    presets_.reserve(6);

    // 1. 1080p HD (Standard YouTube / Desktop MP4)
    {
        ExportPreset p;
        p.id = "mp4_1080p";
        p.name = "1080p HD (H.264)";
        p.description = "Full HD 1920x1080 H.264 MP4 with 192 kbps AAC audio";
        p.recommendedExtension = ".mp4";
        p.settings.width = 1920;
        p.settings.height = 1080;
        p.settings.frameRate = core::kRate30;
        p.settings.container = ExportContainer::Mp4;
        p.settings.videoCodec = VideoCodecPreference::H264;
        p.settings.audioCodec = AudioCodecPreference::Aac;
        p.settings.videoBitrateBps = 12'000'000ULL;
        p.settings.audioBitrateBps = 192'000ULL;
        p.settings.sampleRate = 48000;
        p.settings.gopSize = 60;
        p.settings.colorSpace = core::ColorSpace::bt709Limited();
        p.settings.fastStart = true;
        presets_.push_back(std::move(p));
    }

    // 2. 4K UHD (3840x2160 MP4)
    {
        ExportPreset p;
        p.id = "mp4_4k";
        p.name = "4K UHD (H.264)";
        p.description = "Ultra HD 3840x2160 H.264 MP4 with 256 kbps AAC audio";
        p.recommendedExtension = ".mp4";
        p.settings.width = 3840;
        p.settings.height = 2160;
        p.settings.frameRate = core::kRate30;
        p.settings.container = ExportContainer::Mp4;
        p.settings.videoCodec = VideoCodecPreference::H264;
        p.settings.audioCodec = AudioCodecPreference::Aac;
        p.settings.videoBitrateBps = 40'000'000ULL;
        p.settings.audioBitrateBps = 256'000ULL;
        p.settings.sampleRate = 48000;
        p.settings.gopSize = 60;
        p.settings.colorSpace = core::ColorSpace::bt709Limited();
        p.settings.fastStart = true;
        presets_.push_back(std::move(p));
    }

    // 3. 9:16 Vertical Social (TikTok / Reels / Shorts 1080x1920 MP4)
    {
        ExportPreset p;
        p.id = "social_vertical_9x16";
        p.name = "9:16 Vertical Social (1080x1920)";
        p.description = "Vertical 1080x1920 H.264 MP4 optimized for Shorts, Reels, and TikTok";
        p.recommendedExtension = ".mp4";
        p.settings.width = 1080;
        p.settings.height = 1920;
        p.settings.frameRate = core::kRate30;
        p.settings.container = ExportContainer::Mp4;
        p.settings.videoCodec = VideoCodecPreference::H264;
        p.settings.audioCodec = AudioCodecPreference::Aac;
        p.settings.videoBitrateBps = 12'000'000ULL;
        p.settings.audioBitrateBps = 192'000ULL;
        p.settings.sampleRate = 48000;
        p.settings.gopSize = 60;
        p.settings.colorSpace = core::ColorSpace::bt709Limited();
        p.settings.fastStart = true;
        presets_.push_back(std::move(p));
    }

    // 4. Draft 720p (Fast review export)
    {
        ExportPreset p;
        p.id = "draft_720p";
        p.name = "Draft 720p";
        p.description = "Fast 1280x720 H.264 MP4 for quick client/rough-cut review";
        p.recommendedExtension = ".mp4";
        p.settings.width = 1280;
        p.settings.height = 720;
        p.settings.frameRate = core::kRate30;
        p.settings.container = ExportContainer::Mp4;
        p.settings.videoCodec = VideoCodecPreference::H264;
        p.settings.audioCodec = AudioCodecPreference::Aac;
        p.settings.videoBitrateBps = 4'000'000ULL;
        p.settings.audioBitrateBps = 128'000ULL;
        p.settings.sampleRate = 48000;
        p.settings.gopSize = 30;
        p.settings.colorSpace = core::ColorSpace::bt709Limited();
        p.settings.fastStart = true;
        presets_.push_back(std::move(p));
    }

    // 5. Audio-Only M4A (AAC)
    {
        ExportPreset p;
        p.id = "audio_m4a";
        p.name = "Audio Only (M4A / AAC)";
        p.description = "Compressed stereo AAC audio in M4A container";
        p.recommendedExtension = ".m4a";
        p.settings.width = 0;
        p.settings.height = 0;
        p.settings.container = ExportContainer::M4a;
        p.settings.videoCodec = VideoCodecPreference::None;
        p.settings.audioCodec = AudioCodecPreference::Aac;
        p.settings.audioBitrateBps = 256'000ULL;
        p.settings.sampleRate = 48000;
        p.settings.includeAudio = true;
        p.settings.fastStart = true;
        presets_.push_back(std::move(p));
    }

    // 6. Audio-Only WAV (Lossless 16-bit PCM)
    {
        ExportPreset p;
        p.id = "audio_wav";
        p.name = "Audio Only (WAV 16-bit PCM)";
        p.description = "Uncompressed stereo 16-bit PCM audio in WAV container";
        p.recommendedExtension = ".wav";
        p.settings.width = 0;
        p.settings.height = 0;
        p.settings.container = ExportContainer::Wav;
        p.settings.videoCodec = VideoCodecPreference::None;
        p.settings.audioCodec = AudioCodecPreference::PcmS16Le;
        p.settings.sampleRate = 48000;
        p.settings.includeAudio = true;
        p.settings.fastStart = false;
        presets_.push_back(std::move(p));
    }
}

std::optional<ExportPreset> ExportPresetRegistry::findPreset(std::string_view presetId) const {
    for (const ExportPreset& p : presets_) {
        if (p.id == presetId) {
            return p;
        }
    }
    return std::nullopt;
}

std::optional<ExportSettings> ExportPresetRegistry::makeSettingsFromPreset(
    std::string_view presetId,
    const std::filesystem::path& outputPath) const {
    auto found = findPreset(presetId);
    if (!found.has_value()) {
        return std::nullopt;
    }
    ExportSettings s = std::move(found->settings);
    s.outputPath = outputPath;
    return s;
}

} // namespace cutpro::export_engine
