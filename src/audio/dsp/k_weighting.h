#pragma once

#include <array>
#include <cmath>
#include <numbers>

namespace cutpro::audio {

// The two ITU-R BS.1770-4 K-weighting stages as {b0, b1, b2, a1, a2}.
struct KWeighting {
    std::array<double, 5> shelf{};
    std::array<double, 5> highPass{};
};

[[nodiscard]] inline KWeighting designKWeighting(double fs) noexcept {
    KWeighting w;
    if (fs == 48000.0) {
        // Exact official Table 1 & Table 2 coefficients
        w.shelf = {1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241,
                   0.73248077421585};
        w.highPass = {1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621};
        return w;
    }
    // Bilinear-warped analog prototype for other sample rates
    {
        constexpr double f0 = 1681.974450955533;
        constexpr double gDb = 3.999843853973347;
        constexpr double q = 0.7071752369554196;
        const double k = std::tan(std::numbers::pi_v<double> * f0 / fs);
        const double vh = std::pow(10.0, gDb / 20.0);
        const double vb = std::pow(vh, 0.4996667741545416);
        const double a0 = 1.0 + k / q + k * k;
        w.shelf = {(vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0,
                   (vh - vb * k / q + k * k) / a0, 2.0 * (k * k - 1.0) / a0,
                   (1.0 - k / q + k * k) / a0};
    }
    {
        constexpr double f0 = 38.13547087602444;
        constexpr double q = 0.5003270373238773;
        const double k = std::tan(std::numbers::pi_v<double> * f0 / fs);
        const double a0 = 1.0 + k / q + k * k;
        w.highPass = {1.0 / a0, -2.0 / a0, 1.0 / a0, 2.0 * (k * k - 1.0) / a0,
                      (1.0 - k / q + k * k) / a0};
    }
    return w;
}

} // namespace cutpro::audio
