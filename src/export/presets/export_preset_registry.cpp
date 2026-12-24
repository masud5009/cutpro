#include <cutpro/export/presets/export_preset_registry.h>

#include <utility>

namespace cutpro::export_engine {

ExportPresetRegistry::ExportPresetRegistry() {
    const auto add = [this](const char* id, const char* name, const char* description, PresetGroup group, ExportOptions options,
                            double maxSeconds = 0.0, bool upright = false) {
        ExportPreset p{id, name, description, group, normalized(options), maxSeconds, upright, {}, {}};
        p.recommendedExtension = extensionOf(options.container);
        ExportSource canvas;
        canvas.seconds = 60.0;
        if (upright) std::swap(canvas.width, canvas.height);
        if (auto settings = resolveExport(p.options, canvas); settings) p.settings = std::move(settings.value());
        presets_.push_back(std::move(p));
    };
    const auto video = [](std::uint32_t shortSide, int quality = 60) {
        ExportOptions o;
        o.shortSide = shortSide;
        o.quality = quality;
        return o;
    };

    add("mp4_1080p", "1080p HD", "Plays everywhere. The right choice for most videos.", PresetGroup::General, video(1080));
    add("mp4_2k", "2K (1440p)", "Sharper than HD on large monitors.", PresetGroup::General, video(1440));
    {
        ExportOptions o = video(2160);
        o.audioKbps = 256;
        add("mp4_4k", "4K Ultra HD", "The sharpest picture for large screens.", PresetGroup::General, o);
    }
    {
        ExportOptions o = video(720, 40);
        o.audioKbps = 128;
        add("draft_720p", "Draft 720p", "Small and quick, to show a rough cut.", PresetGroup::General, o);
    }
    {
        ExportOptions o = video(0);
        o.container = ExportContainer::Mov;
        o.videoCodec = VideoCodecPreference::ProRes;
        add("mov_prores", "Master (ProRes)", "Very large files for more editing or archiving.", PresetGroup::General, o);
    }
    {
        ExportOptions o = video(1080);
        o.rateMode = RateMode::FileSize;
        o.fileMegabytes = 25.0;
        o.audioKbps = 128;
        add("small_file", "Small file (25 MB)", "For chats and email. Uses a smaller picture when it has to.", PresetGroup::General, o);
    }
    {
        ExportOptions o = video(1080, 75);
        o.audioKbps = 320;
        add("youtube", "YouTube", "1080p with room for YouTube's own compression.", PresetGroup::Social, o);
    }
    add("social_vertical_9x16", "Shorts, Reels, TikTok", "1080p for upright videos of up to 3 minutes.", PresetGroup::Social, video(1080), 180.0, true);
    {
        ExportOptions o = video(1080);
        o.audioKbps = 128;
        add("x_post", "X", "1080p for posts of up to 140 seconds.", PresetGroup::Social, o, 140.0);
    }
    {
        ExportOptions o;
        o.container = ExportContainer::M4a;
        o.audioKbps = 256;
        add("audio_m4a", "Sound (M4A)", "Compressed sound without the picture.", PresetGroup::Sound, o);
        o.container = ExportContainer::Wav;
        add("audio_wav", "Sound (WAV)", "Uncompressed sound without the picture.", PresetGroup::Sound, o);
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
