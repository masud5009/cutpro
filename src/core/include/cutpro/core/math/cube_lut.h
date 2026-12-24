#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/result.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

// Adobe / Iridas `.cube` 3D LUT container & exact 6-tetrahedron CPU evaluator.
// - Supports `LUT_3D_SIZE` in `[2 .. 65]`, `TITLE`, `DOMAIN_MIN`, `DOMAIN_MAX`, `#` comments,
//   UTF-8 BOM, CRLF/LF line endings, and UTF-8 `std::filesystem::path` on Windows.
// - Lattice storage follows the `.cube` specification: Red varies fastest, then Green, then Blue
//   (`index(ir, ig, ib) = (ib * size + ig) * size + ir`).
struct CubeLut {
    static constexpr std::uint32_t kMinSize = 2U;
    static constexpr std::uint32_t kMaxSize = 65U;

    std::string title;
    std::uint32_t size = 0;
    Vec3 domainMin{0.0f, 0.0f, 0.0f};
    Vec3 domainMax{1.0f, 1.0f, 1.0f};
    std::vector<Vec3> table;

    [[nodiscard]] bool isValid() const noexcept {
        return size >= kMinSize && size <= kMaxSize &&
               table.size() ==
                   static_cast<std::size_t>(size) * size * size &&
               domainMax.x > domainMin.x && domainMax.y > domainMin.y &&
               domainMax.z > domainMin.z;
    }

    [[nodiscard]] const Vec3& vertexAt(std::uint32_t ir,
                                       std::uint32_t ig,
                                       std::uint32_t ib) const noexcept {
        const std::size_t idx =
            (static_cast<std::size_t>(ib) * size + ig) * size + ir;
        return table[idx];
    }

    // Evaluates the 3D LUT at `(r, g, b)` using Sakamoto 6-tetrahedron subdivision along the
    // neutral `(0,0,0) -> (1,1,1)` main diagonal (matching `color_grade.frag` identically).
    [[nodiscard]] Vec3 sampleTetrahedral(float r, float g, float b) const noexcept;

    [[nodiscard]] Vec3 sampleTetrahedral(Vec3 rgb) const noexcept {
        return sampleTetrahedral(rgb.x, rgb.y, rgb.z);
    }

    [[nodiscard]] static CubeLut makeIdentity(std::uint32_t lutSize = 17U);

    [[nodiscard]] static Result<CubeLut> parseFromString(std::string_view cubeText);
    [[nodiscard]] static Result<CubeLut> parseFromFile(const std::filesystem::path& filePath);
};

} // namespace cutpro::core
