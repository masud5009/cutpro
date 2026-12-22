#pragma once

#include <string>
#include <string_view>

namespace cutpro::core {

[[nodiscard]] constexpr std::string_view versionString() noexcept {
    return "0.1.0";
}

[[nodiscard]] constexpr int currentSchemaVersion() noexcept {
    return 1;
}

[[nodiscard]] std::string buildManifestJson();

} // namespace cutpro::core
