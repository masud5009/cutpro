#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cutpro::audio {

struct LoudnessReport {
    float integratedLufs = -100.0f; // ITU-R BS.1770-4, both gates applied
    float peakDb = -100.0f;         // Highest sample
};

// Integrated loudness of a whole recording, fed in blocks of any size.
class IntegratedLoudness {
public:
    explicit IntegratedLoudness(std::uint32_t sampleRate);

    void addFrames(const float* interleavedStereo, std::size_t frameCount);
    [[nodiscard]] LoudnessReport report() const;

private:
    struct Stage {
        double b0, b1, b2, a1, a2;
        double z1[2]{};
        double z2[2]{};
        [[nodiscard]] double run(double x, std::size_t channel) noexcept;
    };

    Stage shelf_;
    Stage highPass_;
    std::size_t slotFrames_; // 100 ms
    std::size_t slotFill_ = 0;
    double slotSum_ = 0.0;
    float peak_ = 0.0f;
    std::vector<float> slots_; // Mean square per 100 ms
};

// Gain that brings a recording to `targetLufs` without pushing its peak above -1 dB.
[[nodiscard]] float normalizationGainDb(const LoudnessReport& report, float targetLufs) noexcept;

} // namespace cutpro::audio
