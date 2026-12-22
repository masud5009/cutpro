#pragma once

#include <cstdint>

namespace cutpro::core {

enum class ColorPrimaries : std::uint8_t {
    BT601 = 0,
    BT709 = 1,
    BT2020 = 2,
};

enum class TransferCharacteristics : std::uint8_t {
    BT709 = 0,
    SRGB = 1,
    PQ = 2,
    HLG = 3,
    Linear = 4,
};

enum class MatrixCoefficients : std::uint8_t {
    IdentityRGB = 0,
    BT601 = 1,
    BT709 = 2,
    BT2020NCL = 3,
};

enum class ColorRange : std::uint8_t {
    Limited = 0,
    Full = 1,
};

struct ColorSpace {
    ColorPrimaries primaries = ColorPrimaries::BT709;
    TransferCharacteristics transfer = TransferCharacteristics::BT709;
    MatrixCoefficients matrix = MatrixCoefficients::BT709;
    ColorRange range = ColorRange::Limited;

    [[nodiscard]] static constexpr ColorSpace bt601Limited() noexcept {
        return ColorSpace{
            ColorPrimaries::BT601,
            TransferCharacteristics::BT709,
            MatrixCoefficients::BT601,
            ColorRange::Limited,
        };
    }

    [[nodiscard]] static constexpr ColorSpace bt709Limited() noexcept {
        return ColorSpace{
            ColorPrimaries::BT709,
            TransferCharacteristics::BT709,
            MatrixCoefficients::BT709,
            ColorRange::Limited,
        };
    }

    [[nodiscard]] static constexpr ColorSpace bt2020PqLimited() noexcept {
        return ColorSpace{
            ColorPrimaries::BT2020,
            TransferCharacteristics::PQ,
            MatrixCoefficients::BT2020NCL,
            ColorRange::Limited,
        };
    }

    [[nodiscard]] static constexpr ColorSpace bt2020HlgLimited() noexcept {
        return ColorSpace{
            ColorPrimaries::BT2020,
            TransferCharacteristics::HLG,
            MatrixCoefficients::BT2020NCL,
            ColorRange::Limited,
        };
    }

    [[nodiscard]] static constexpr ColorSpace srgbFull() noexcept {
        return ColorSpace{
            ColorPrimaries::BT709,
            TransferCharacteristics::SRGB,
            MatrixCoefficients::IdentityRGB,
            ColorRange::Full,
        };
    }

    [[nodiscard]] constexpr bool isHdr() const noexcept {
        return transfer == TransferCharacteristics::PQ || transfer == TransferCharacteristics::HLG;
    }

    [[nodiscard]] constexpr friend bool operator==(const ColorSpace&,
                                                   const ColorSpace&) noexcept = default;
};

} // namespace cutpro::core
