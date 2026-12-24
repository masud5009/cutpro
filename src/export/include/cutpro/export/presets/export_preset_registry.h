#pragma once

#include <cutpro/export/presets/export_options.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::export_engine {

enum class PresetGroup : std::uint8_t {
    General = 0,
    Social = 1,
    Sound = 2,
};

struct ExportPreset {
    std::string id;
    std::string name;
    std::string description;
    PresetGroup group = PresetGroup::General;
    ExportOptions options;
    // What the platform asks for; 0 and false where it does not say
    double maxSeconds = 0.0;
    bool wantsUpright = false; // Upright or square

    std::string recommendedExtension; // From `options`
    ExportSettings settings;          // For a 16:9 project, or a 9:16 one if the preset wants that
};

class ExportPresetRegistry {
public:
    ExportPresetRegistry();

    [[nodiscard]] const std::vector<ExportPreset>& presets() const noexcept { return presets_; }
    [[nodiscard]] std::optional<ExportPreset> findPreset(std::string_view presetId) const;

    // Returns `ExportSettings` initialized from `presetId` with `outputPath` set.
    [[nodiscard]] std::optional<ExportSettings> makeSettingsFromPreset(
        std::string_view presetId,
        const std::filesystem::path& outputPath) const;

private:
    std::vector<ExportPreset> presets_;
};

} // namespace cutpro::export_engine
