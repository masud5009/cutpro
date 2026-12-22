#pragma once

#include <string_view>

namespace cutpro::render {

[[nodiscard]] std::string_view preferredRhiBackendName() noexcept;

} // namespace cutpro::render
