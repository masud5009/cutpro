#include <cutpro/audio/dsp/level_meter.h>

#include "dsp/k_weighting.h"

#include <algorithm>
#include <cmath>

namespace cutpro::audio {

namespace {

[[nodiscard]] inline float linearToDbClamped(double lin) noexcept {
    if (!std::isfinite(lin) || lin <= 1e-5) {
        return LevelMeter::kSilenceFloorDb;
    }
    return static_cast<float>(std::max<double>(LevelMeter::kSilenceFloorDb, 20.0 * std::log10(lin)));
}

[[nodiscard]] inline float meanSquareToDbClamped(double ms) noexcept {
    if (!std::isfinite(ms) || ms <= 1e-10) {
        return LevelMeter::kSilenceFloorDb;
    }
    return static_cast<float>(std::max<double>(LevelMeter::kSilenceFloorDb, 10.0 * std::log10(ms)));
}

[[nodiscard]] inline float kWeightedPowerToLufs(double sumChannelMeanSq) noexcept {
    if (!std::isfinite(sumChannelMeanSq) || sumChannelMeanSq <= 1e-10) {
        return LevelMeter::kSilenceFloorDb;
    }
    // ITU-R BS.1770-4 Eq. (2): L_K = -0.691 + 10 * log10(sum_i G_i * z_i)
    const double lufs = -0.691 + 10.0 * std::log10(sumChannelMeanSq);
    return static_cast<float>(std::max<double>(LevelMeter::kSilenceFloorDb, lufs));
}

} // namespace

LevelMeter::LevelMeter() noexcept {
    configure(48000);
}

void LevelMeter::reset() noexcept {
    stage1PreFilter_.resetState();
    stage2RlbHighPass_.resetState();
    lufsSlotPower_.fill(0.0);
    rmsSlotL_.fill(0.0);
    rmsSlotR_.fill(0.0);
    slotWriteIdx_ = 0;
    rmsSlotWriteIdx_ = 0;
    filledLufsSlots_ = 0;
    filledRmsSlots_ = 0;
    curSlotKPowerSum_ = 0.0;
    curSlotSqSumL_ = 0.0;
    curSlotSqSumR_ = 0.0;
    curSlotSamples_ = 0;
    peakHoldLinear_ = 0.0f;
    peakHoldCountdownSamples_ = 0;

    peakLeftDb_.store(kSilenceFloorDb, std::memory_order_relaxed);
    peakRightDb_.store(kSilenceFloorDb, std::memory_order_relaxed);
    peakHoldDb_.store(kSilenceFloorDb, std::memory_order_relaxed);
    rmsLeftDb_.store(kSilenceFloorDb, std::memory_order_relaxed);
    rmsRightDb_.store(kSilenceFloorDb, std::memory_order_relaxed);
    momentaryLufs_.store(kSilenceFloorDb, std::memory_order_relaxed);
    shortTermLufs_.store(kSilenceFloorDb, std::memory_order_relaxed);
    gainReductionDb_.store(0.0f, std::memory_order_relaxed);
    clipped_.store(false, std::memory_order_relaxed);
}

void LevelMeter::resetClipAndHold() noexcept {
    resetHoldRequested_.store(true, std::memory_order_release);
    clipped_.store(false, std::memory_order_release);
    peakHoldDb_.store(kSilenceFloorDb, std::memory_order_release);
}

void LevelMeter::configure(std::uint32_t sampleRate) noexcept {
    const std::uint32_t sr = std::max<std::uint32_t>(8000U, sampleRate);
    if (sr == sampleRate_) {
        return;
    }
    sampleRate_ = sr;
    samplesPer100Ms_ = std::max<std::size_t>(1U, static_cast<std::size_t>(sr) / 10U);

    const KWeighting w = designKWeighting(static_cast<double>(sr));
    const auto apply = [](KWeightBiquad& stage, const std::array<double, 5>& c) {
        stage.b0 = c[0];
        stage.b1 = c[1];
        stage.b2 = c[2];
        stage.a1 = c[3];
        stage.a2 = c[4];
    };
    apply(stage1PreFilter_, w.shelf);
    apply(stage2RlbHighPass_, w.highPass);
    reset();
}

void LevelMeter::processBlock(const float* interleavedStereo,
                              std::size_t frameCount,
                              float externalGainReductionDb) noexcept {
    if (interleavedStereo == nullptr || frameCount == 0U) {
        return;
    }

    if (resetHoldRequested_.exchange(false, std::memory_order_acq_rel)) {
        peakHoldLinear_ = 0.0f;
        peakHoldCountdownSamples_ = 0;
    }

    float blockPeakL = 0.0f;
    float blockPeakR = 0.0f;
    double blockSqL = 0.0;
    double blockSqR = 0.0;
    bool blockClipped = false;

    KWeightBiquad& s1 = stage1PreFilter_;
    KWeightBiquad& s2 = stage2RlbHighPass_;

    for (std::size_t i = 0; i < frameCount; ++i) {
        float rawL = interleavedStereo[i * 2U + 0];
        float rawR = interleavedStereo[i * 2U + 1];
        if (!std::isfinite(rawL)) rawL = 0.0f;
        if (!std::isfinite(rawR)) rawR = 0.0f;

        const float absL = std::abs(rawL);
        const float absR = std::abs(rawR);
        blockPeakL = std::max(blockPeakL, absL);
        blockPeakR = std::max(blockPeakR, absR);
        if (absL >= 0.9988f || absR >= 0.9988f) {
            blockClipped = true;
        }

        const double dL = static_cast<double>(rawL);
        const double dR = static_cast<double>(rawR);
        blockSqL += dL * dL;
        blockSqR += dR * dR;

        // K-Weighting Stage 1 (Pre-filter High-Shelf)
        const double y1L = s1.b0 * dL + s1.z1L;
        s1.z1L = s1.b1 * dL - s1.a1 * y1L + s1.z2L;
        s1.z2L = s1.b2 * dL - s1.a2 * y1L;

        const double y1R = s1.b0 * dR + s1.z1R;
        s1.z1R = s1.b1 * dR - s1.a1 * y1R + s1.z2R;
        s1.z2R = s1.b2 * dR - s1.a2 * y1R;

        // K-Weighting Stage 2 (RLB High-Pass)
        const double kL = s2.b0 * y1L + s2.z1L;
        s2.z1L = s2.b1 * y1L - s2.a1 * kL + s2.z2L;
        s2.z2L = s2.b2 * y1L - s2.a2 * kL;

        const double kR = s2.b0 * y1R + s2.z1R;
        s2.z1R = s2.b1 * y1R - s2.a1 * kR + s2.z2R;
        s2.z2R = s2.b2 * y1R - s2.a2 * kR;

        curSlotKPowerSum_ += (kL * kL + kR * kR);
        curSlotSqSumL_ += dL * dL;
        curSlotSqSumR_ += dR * dR;
        ++curSlotSamples_;

        if (curSlotSamples_ >= samplesPer100Ms_) {
            const double invN = 1.0 / static_cast<double>(curSlotSamples_);
            lufsSlotPower_[slotWriteIdx_] = curSlotKPowerSum_ * invN;
            slotWriteIdx_ = (slotWriteIdx_ + 1U) % kShortTermSlots;
            if (filledLufsSlots_ < kShortTermSlots) {
                ++filledLufsSlots_;
            }

            rmsSlotL_[rmsSlotWriteIdx_] = curSlotSqSumL_ * invN;
            rmsSlotR_[rmsSlotWriteIdx_] = curSlotSqSumR_ * invN;
            rmsSlotWriteIdx_ = (rmsSlotWriteIdx_ + 1U) % kMomentarySlots;
            if (filledRmsSlots_ < kMomentarySlots) {
                ++filledRmsSlots_;
            }

            curSlotKPowerSum_ = 0.0;
            curSlotSqSumL_ = 0.0;
            curSlotSqSumR_ = 0.0;
            curSlotSamples_ = 0;
        }
    }

    // Denormal protection on K-weighting filter state
    if (std::abs(s1.z1L) < 1e-20) s1.z1L = 0.0;
    if (std::abs(s1.z2L) < 1e-20) s1.z2L = 0.0;
    if (std::abs(s1.z1R) < 1e-20) s1.z1R = 0.0;
    if (std::abs(s1.z2R) < 1e-20) s1.z2R = 0.0;
    if (std::abs(s2.z1L) < 1e-20) s2.z1L = 0.0;
    if (std::abs(s2.z2L) < 1e-20) s2.z2L = 0.0;
    if (std::abs(s2.z1R) < 1e-20) s2.z1R = 0.0;
    if (std::abs(s2.z2R) < 1e-20) s2.z2R = 0.0;

    // Peak hold (`1.5 s` hold, then smooth `12 dB/s` falloff)
    const float blockMaxPeak = std::max(blockPeakL, blockPeakR);
    if (blockMaxPeak >= peakHoldLinear_) {
        peakHoldLinear_ = blockMaxPeak;
        peakHoldCountdownSamples_ = static_cast<std::size_t>(sampleRate_) * 3U / 2U;
    } else if (peakHoldCountdownSamples_ > frameCount) {
        peakHoldCountdownSamples_ -= frameCount;
    } else {
        peakHoldCountdownSamples_ = 0;
        const float sec = static_cast<float>(frameCount) / static_cast<float>(sampleRate_);
        peakHoldLinear_ *= std::pow(10.0f, (-12.0f * sec) * 0.05f);
        peakHoldLinear_ = std::max(peakHoldLinear_, blockMaxPeak);
    }

    // Compute sliding 400 ms RMS (or current block RMS before first 100 ms slot completes)
    double meanSqL = blockSqL / static_cast<double>(frameCount);
    double meanSqR = blockSqR / static_cast<double>(frameCount);
    if (filledRmsSlots_ > 0U) {
        double sumL = 0.0;
        double sumR = 0.0;
        for (std::size_t i = 0; i < filledRmsSlots_; ++i) {
            sumL += rmsSlotL_[i];
            sumR += rmsSlotR_[i];
        }
        meanSqL = sumL / static_cast<double>(filledRmsSlots_);
        meanSqR = sumR / static_cast<double>(filledRmsSlots_);
    }

    // Compute Momentary (400 ms = last 4 slots) & Short-Term (3.0 s = last 30 slots) LUFS
    double momMeanPower =
        (curSlotSamples_ > 0U) ? (curSlotKPowerSum_ / static_cast<double>(curSlotSamples_)) : 0.0;
    double stMeanPower = momMeanPower;
    if (filledLufsSlots_ > 0U) {
        const std::size_t momCount = std::min<std::size_t>(kMomentarySlots, filledLufsSlots_);
        double momSum = 0.0;
        for (std::size_t i = 0; i < momCount; ++i) {
            const std::size_t idx =
                (slotWriteIdx_ + kShortTermSlots - 1U - i) % kShortTermSlots;
            momSum += lufsSlotPower_[idx];
        }
        momMeanPower = momSum / static_cast<double>(momCount);

        double stSum = 0.0;
        for (std::size_t i = 0; i < filledLufsSlots_; ++i) {
            stSum += lufsSlotPower_[i];
        }
        stMeanPower = stSum / static_cast<double>(filledLufsSlots_);
    }

    peakLeftDb_.store(linearToDbClamped(blockPeakL), std::memory_order_relaxed);
    peakRightDb_.store(linearToDbClamped(blockPeakR), std::memory_order_relaxed);
    peakHoldDb_.store(linearToDbClamped(peakHoldLinear_), std::memory_order_relaxed);
    rmsLeftDb_.store(meanSquareToDbClamped(meanSqL), std::memory_order_relaxed);
    rmsRightDb_.store(meanSquareToDbClamped(meanSqR), std::memory_order_relaxed);
    momentaryLufs_.store(kWeightedPowerToLufs(momMeanPower), std::memory_order_relaxed);
    shortTermLufs_.store(kWeightedPowerToLufs(stMeanPower), std::memory_order_relaxed);
    gainReductionDb_.store(std::max(0.0f, externalGainReductionDb), std::memory_order_relaxed);
    if (blockClipped) {
        clipped_.store(true, std::memory_order_release);
    }
}

BusMeterSnapshot LevelMeter::readSnapshot() const noexcept {
    BusMeterSnapshot snap;
    snap.peakLeftDb = peakLeftDb_.load(std::memory_order_relaxed);
    snap.peakRightDb = peakRightDb_.load(std::memory_order_relaxed);
    snap.peakHoldDb = peakHoldDb_.load(std::memory_order_relaxed);
    snap.rmsLeftDb = rmsLeftDb_.load(std::memory_order_relaxed);
    snap.rmsRightDb = rmsRightDb_.load(std::memory_order_relaxed);
    snap.momentaryLufs = momentaryLufs_.load(std::memory_order_relaxed);
    snap.shortTermLufs = shortTermLufs_.load(std::memory_order_relaxed);
    snap.gainReductionDb = gainReductionDb_.load(std::memory_order_relaxed);
    snap.clipped = clipped_.load(std::memory_order_acquire);
    return snap;
}

} // namespace cutpro::audio
