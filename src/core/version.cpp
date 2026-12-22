#include <cutpro/core/version.h>

#include <nlohmann/json.hpp>

namespace cutpro::core {

std::string buildManifestJson() {
    const nlohmann::json manifest = {
        {"application", "CutPro"},
        {"version", std::string(versionString())},
        {"schemaVersion", currentSchemaVersion()},
    };
    return manifest.dump();
}

} // namespace cutpro::core
