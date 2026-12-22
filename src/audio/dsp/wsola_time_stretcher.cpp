#include <cutpro/audio/dsp/wsola_time_stretcher.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace cutpro::audio {

WsolaTimeStretcher::WsolaTimeStretcher() {
    rebuildWindow(48000);
}

void WsolaTimeStretcher::rebuildWindow(std::uint32_t sampleRate) {
    const std::uint32_t safeSr = std::max<std::uint32_t>(8000U, sampleRate);
    const double scale = static_cast<double>(safeSr) / 48000.0;

    // Keep `windowFrames_` an even integer (`hopFrames_ = windowFrames_ / 2`) so periodic Hann
    // satisfies exact COLA (`w[n] + w[n + H] == 1.0f` for all `n`!).
    const auto rawWin = static_cast<std::size_t>(std::clamp(std::llround(1024.0 * scale), 256LL, 4096LL));
    const std::size_t evenWin = (rawWin + 1U) & ~std::size_t{1U};

    if (sampleRate_ == safeSr && windowFrames_ == evenWin && !hannWindow_.empty()) {
        return;
    }

    sampleRate_ = safeSr;
    windowFrames_ = evenWin;
    hopFrames_ = evenWin / 2U;
    searchRadiusFrames_ = std::max<std::size_t>(64U, hopFrames_ / 2U);
    corrFrames_ = std::min<std::size_t>(hopFrames_, std::max<std::size_t>(64U, hopFrames_ / 2U));

    hannWindow_.resize(windowFrames_);
    const double twoPiOverN =
        (2.0 * std::numbers::pi_v<double>) / static_cast<double>(windowFrames_);
    for (std::size_t n = 0; n < windowFrames_; ++n) {
        hannWindow_[n] =
            static_cast<float>(0.5 * (1.0 - std::cos(twoPiOverN * static_cast<double>(n))));
    }

    olaTailStereo_.assign(hopFrames_ * 2U, 0.0f);
    refScratchStereo_.resize(corrFrames_ * 2U, 0.0f);
    searchScratchStereo_.resize((windowFrames_ + 2U * searchRadiusFrames_) * 2U, 0.0f);
}

void WsolaTimeStretcher::reset(std::uint32_t sampleRate,
                               double speedRate,
                               std::int64_t startOutputFrame,
                               const StereoSourceReader& sourceReader) {
    rebuildWindow(sampleRate);
    speedRate_ = std::clamp(std::isfinite(speedRate) ? speedRate : 1.0,
                            kMinSupportedSpeed,
                            kMaxAudibleSpeed);

    const std::int64_t clampedStart = std::max<std::int64_t>(0, startOutputFrame);
    nextOutputFrame_ = clampedStart;

    readyStereo_.clear();
    readyReadOffsetFrames_ = 0;
    std::fill(olaTailStereo_.begin(), olaTailStereo_.end(), 0.0f);

    const auto hop64 = static_cast<std::int64_t>(hopFrames_);
    const std::int64_t targetHop = clampedStart / hop64;
    const auto skipInHop = static_cast<std::size_t>(clampedStart % hop64);

    if (targetHop == 0) {
        firstGrainPending_ = true;
        nextHopIndex_ = 0;
        lastGrainInputPos_ = 0;
    } else {
        // Seed `olaTailStereo_` from the preceding grain `targetHop - 1` so seeks start at
        // full COLA unity gain without an initial 10 ms amplitude dip.
        firstGrainPending_ = false;
        const std::int64_t prevHop = targetHop - 1;
        const auto prevNominalPos = static_cast<std::int64_t>(
            std::llround(static_cast<double>(prevHop) * static_cast<double>(hopFrames_) * speedRate_));
        lastGrainInputPos_ = prevNominalPos;
        nextHopIndex_ = targetHop;

        if (sourceReader) {
            sourceReader(prevNominalPos + hop64, hopFrames_, olaTailStereo_.data());
            for (std::size_t n = 0; n < hopFrames_; ++n) {
                const float wTail = hannWindow_[hopFrames_ + n];
                olaTailStereo_[n * 2U + 0] *= wTail;
                olaTailStereo_[n * 2U + 1] *= wTail;
            }
        }
    }

    if (skipInHop > 0 && sourceReader) {
        synthesizeNextHop(sourceReader);
        const std::size_t avail = readyStereo_.size() / 2U;
        readyReadOffsetFrames_ = std::min(skipInHop, avail);
    }
}

void WsolaTimeStretcher::resetAnchored(std::uint32_t sampleRate,
                                       std::int64_t startOutputFrame,
                                       const NominalSourcePositionFn& nominalPositionFn,
                                       const StereoSourceReader& sourceReader) {
    rebuildWindow(sampleRate);
    speedRate_ = 1.0;

    const std::int64_t clampedStart = std::max<std::int64_t>(0, startOutputFrame);
    nextOutputFrame_ = clampedStart;

    readyStereo_.clear();
    readyReadOffsetFrames_ = 0;
    std::fill(olaTailStereo_.begin(), olaTailStereo_.end(), 0.0f);

    const auto hop64 = static_cast<std::int64_t>(hopFrames_);
    const std::int64_t targetHop = clampedStart / hop64;
    const auto skipInHop = static_cast<std::size_t>(clampedStart % hop64);

    if (targetHop == 0) {
        firstGrainPending_ = true;
        nextHopIndex_ = 0;
        lastGrainInputPos_ = 0;
    } else {
        firstGrainPending_ = false;
        const std::int64_t prevHop = targetHop - 1;
        const double prevNominal =
            nominalPositionFn ? nominalPositionFn(prevHop * hop64)
                              : static_cast<double>(prevHop * hop64);
        const auto prevNominalPos = static_cast<std::int64_t>(std::llround(prevNominal));
        lastGrainInputPos_ = prevNominalPos;
        nextHopIndex_ = targetHop;

        if (sourceReader) {
            sourceReader(prevNominalPos + hop64, hopFrames_, olaTailStereo_.data());
            for (std::size_t n = 0; n < hopFrames_; ++n) {
                const float wTail = hannWindow_[hopFrames_ + n];
                olaTailStereo_[n * 2U + 0] *= wTail;
                olaTailStereo_[n * 2U + 1] *= wTail;
            }
        }
    }

    if (skipInHop > 0 && sourceReader) {
        synthesizeNextHop(sourceReader, nominalPositionFn);
        const std::size_t avail = readyStereo_.size() / 2U;
        readyReadOffsetFrames_ = std::min(skipInHop, avail);
    }
}

void WsolaTimeStretcher::synthesizeNextHop(const StereoSourceReader& sourceReader,
                                           const NominalSourcePositionFn& nominalPositionFn) {
    // Compact consumed FIFO prefix if empty
    const std::size_t totalReadyFrames = readyStereo_.size() / 2U;
    if (readyReadOffsetFrames_ >= totalReadyFrames) {
        readyStereo_.clear();
        readyReadOffsetFrames_ = 0;
    } else if (readyReadOffsetFrames_ >= hopFrames_ * 2U) {
        readyStereo_.erase(
            readyStereo_.begin(),
            readyStereo_.begin() + static_cast<std::ptrdiff_t>(readyReadOffsetFrames_ * 2U));
        readyReadOffsetFrames_ = 0;
    }

    const std::size_t appendOffsetFloats = readyStereo_.size();
    readyStereo_.resize(appendOffsetFloats + hopFrames_ * 2U, 0.0f);
    float* dstHop = readyStereo_.data() + appendOffsetFloats;

    if (!sourceReader) {
        std::fill(olaTailStereo_.begin(), olaTailStereo_.end(), 0.0f);
        ++nextHopIndex_;
        return;
    }

    if (firstGrainPending_) {
        firstGrainPending_ = false;
        const auto startInputPos =
            nominalPositionFn ? static_cast<std::int64_t>(std::llround(nominalPositionFn(0))) : 0LL;
        // Grain 0 at `startInputPos`: un-windowed first half `[0..H-1]` preserves exact transient
        // attack at `t = 0`, and `hann[H..2H-1]` prepares the exact COLA tail for Grain 1!
        searchScratchStereo_.assign(windowFrames_ * 2U, 0.0f);
        sourceReader(startInputPos, windowFrames_, searchScratchStereo_.data());

        std::memcpy(dstHop, searchScratchStereo_.data(), hopFrames_ * 2U * sizeof(float));
        for (std::size_t n = 0; n < hopFrames_; ++n) {
            const float wTail = hannWindow_[hopFrames_ + n];
            olaTailStereo_[n * 2U + 0] =
                searchScratchStereo_[(hopFrames_ + n) * 2U + 0] * wTail;
            olaTailStereo_[n * 2U + 1] =
                searchScratchStereo_[(hopFrames_ + n) * 2U + 1] * wTail;
        }

        lastGrainInputPos_ = startInputPos;
        nextHopIndex_ = 1;
        return;
    }

    const std::int64_t hopIdx = nextHopIndex_++;
    const std::int64_t hopOutFrame = hopIdx * static_cast<std::int64_t>(hopFrames_);
    const double nominalPos =
        nominalPositionFn
            ? nominalPositionFn(hopOutFrame)
            : (static_cast<double>(hopOutFrame) * speedRate_);
    const auto centerCand = static_cast<std::int64_t>(std::llround(nominalPos));
    const std::int64_t naturalContPos =
        lastGrainInputPos_ + static_cast<std::int64_t>(hopFrames_);

    // 1. Fetch natural continuation reference `[naturalContPos .. naturalContPos + corrFrames_)`
    refScratchStereo_.assign(corrFrames_ * 2U, 0.0f);
    sourceReader(naturalContPos, corrFrames_, refScratchStereo_.data());

    double refEnergy = 0.0;
    for (std::size_t j = 0; j < corrFrames_ * 2U; ++j) {
        const double v = static_cast<double>(refScratchStereo_[j]);
        refEnergy += v * v;
    }

    // 2. Fetch full candidate search span `[centerCand - R, centerCand + R + windowFrames_)` in 1 read
    const auto radius64 = static_cast<std::int64_t>(searchRadiusFrames_);
    const std::int64_t searchSpanStart = centerCand - radius64;
    const std::size_t searchSpanFrames = windowFrames_ + 2U * searchRadiusFrames_;
    searchScratchStereo_.assign(searchSpanFrames * 2U, 0.0f);
    sourceReader(searchSpanStart, searchSpanFrames, searchScratchStereo_.data());

    std::size_t bestCandOffsetInSpan = searchRadiusFrames_; // Defaults to `delta = 0` (`centerCand`)

    if (refEnergy > 1e-10) {
        const std::size_t numCandidates = 2U * searchRadiusFrames_ + 1U;

        // Initialize sliding candidate energy for `candIdx = 0`
        double candEnergy = 0.0;
        for (std::size_t j = 0; j < corrFrames_; ++j) {
            const double l = static_cast<double>(searchScratchStereo_[j * 2U + 0]);
            const double r = static_cast<double>(searchScratchStereo_[j * 2U + 1]);
            candEnergy += l * l + r * r;
        }

        double bestScore = -2.0;
        for (std::size_t candIdx = 0; candIdx < numCandidates; ++candIdx) {
            const float* candPtr = searchScratchStereo_.data() + candIdx * 2U;
            double dot = 0.0;
            for (std::size_t j = 0; j < corrFrames_ * 2U; ++j) {
                dot += static_cast<double>(refScratchStereo_[j]) *
                       static_cast<double>(candPtr[j]);
            }

            const double denom = std::sqrt((refEnergy + 1e-12) * ( std::max(0.0, candEnergy) + 1e-12 ));
            double normCorr = (denom > 0.0) ? (dot / denom) : 0.0;

            // Slight bias toward nominal center (`1e-4`) breaks ties deterministically without drift
            const double distNorm =
                std::abs(static_cast<double>(candIdx) - static_cast<double>(searchRadiusFrames_)) /
                static_cast<double>(searchRadiusFrames_);
            normCorr -= 1e-4 * distNorm;

            if (normCorr > bestScore) {
                bestScore = normCorr;
                bestCandOffsetInSpan = candIdx;
            }

            // O(1) sliding energy update for next candidate
            if (candIdx + 1U < numCandidates) {
                const double oldL = static_cast<double>(candPtr[0]);
                const double oldR = static_cast<double>(candPtr[1]);
                const double newL = static_cast<double>(candPtr[corrFrames_ * 2U + 0]);
                const double newR = static_cast<double>(candPtr[corrFrames_ * 2U + 1]);
                candEnergy += (newL * newL + newR * newR) - (oldL * oldL + oldR * oldR);
                if (candEnergy < 0.0) {
                    candEnergy = 0.0;
                }
            }
        }
    }

    // 3. Overlap-add best phase-locked grain onto `olaTailStereo_` and store new tail
    const float* chosenGrain = searchScratchStereo_.data() + bestCandOffsetInSpan * 2U;
    for (std::size_t n = 0; n < hopFrames_; ++n) {
        const float wHead = hannWindow_[n];
        dstHop[n * 2U + 0] = olaTailStereo_[n * 2U + 0] + chosenGrain[n * 2U + 0] * wHead;
        dstHop[n * 2U + 1] = olaTailStereo_[n * 2U + 1] + chosenGrain[n * 2U + 1] * wHead;

        const float wTail = hannWindow_[hopFrames_ + n];
        olaTailStereo_[n * 2U + 0] = chosenGrain[(hopFrames_ + n) * 2U + 0] * wTail;
        olaTailStereo_[n * 2U + 1] = chosenGrain[(hopFrames_ + n) * 2U + 1] * wTail;
    }

    lastGrainInputPos_ = searchSpanStart + static_cast<std::int64_t>(bestCandOffsetInSpan);
}

void WsolaTimeStretcher::pullFrames(std::size_t outputFrameCount,
                                    float* outInterleavedStereo,
                                    const StereoSourceReader& sourceReader) {
    pullFramesAnchored(outputFrameCount, outInterleavedStereo, {}, sourceReader);
}

void WsolaTimeStretcher::pullFramesAnchored(std::size_t outputFrameCount,
                                            float* outInterleavedStereo,
                                            const NominalSourcePositionFn& nominalPositionFn,
                                            const StereoSourceReader& sourceReader) {
    if (outInterleavedStereo == nullptr || outputFrameCount == 0) {
        return;
    }

    std::size_t written = 0;
    while (written < outputFrameCount) {
        const std::size_t totalReady = readyStereo_.size() / 2U;
        const std::size_t avail =
            (totalReady > readyReadOffsetFrames_) ? (totalReady - readyReadOffsetFrames_) : 0U;
        if (avail == 0) {
            synthesizeNextHop(sourceReader, nominalPositionFn);
            continue;
        }

        const std::size_t chunk = std::min(avail, outputFrameCount - written);
        std::memcpy(outInterleavedStereo + written * 2U,
                    readyStereo_.data() + readyReadOffsetFrames_ * 2U,
                    chunk * 2U * sizeof(float));
        readyReadOffsetFrames_ += chunk;
        written += chunk;
    }

    nextOutputFrame_ += static_cast<std::int64_t>(outputFrameCount);
}

std::vector<float> WsolaTimeStretcher::processBuffer(const float* inputStereo,
                                                     std::size_t inputFrames,
                                                     std::uint32_t sampleRate,
                                                     double speedRate,
                                                     bool preservePitch) {
    if (inputStereo == nullptr || inputFrames == 0 || !std::isfinite(speedRate) ||
        speedRate < kMinSupportedSpeed || speedRate > kMaxAudibleSpeed) {
        return {};
    }

    const auto outFrames = static_cast<std::size_t>(
        std::max<std::int64_t>(1, std::llround(static_cast<double>(inputFrames) / speedRate)));
    std::vector<float> out(outFrames * 2U, 0.0f);

    if (std::abs(speedRate - 1.0) < 1e-6) {
        const std::size_t copyFrames = std::min(inputFrames, outFrames);
        std::memcpy(out.data(), inputStereo, copyFrames * 2U * sizeof(float));
        return out;
    }

    if (!preservePitch) {
        // Varispeed fractional resampling (pitch shifts proportionally with `speedRate`)
        for (std::size_t i = 0; i < outFrames; ++i) {
            const double srcPos = static_cast<double>(i) * speedRate;
            const auto i0 = static_cast<std::size_t>(std::clamp<std::int64_t>(
                static_cast<std::int64_t>(std::floor(srcPos)),
                0,
                static_cast<std::int64_t>(inputFrames - 1)));
            const std::size_t i1 = std::min(i0 + 1U, inputFrames - 1U);
            const auto frac = static_cast<float>(std::clamp(srcPos - static_cast<double>(i0), 0.0, 1.0));
            out[i * 2U + 0] =
                inputStereo[i0 * 2U + 0] * (1.0f - frac) + inputStereo[i1 * 2U + 0] * frac;
            out[i * 2U + 1] =
                inputStereo[i0 * 2U + 1] * (1.0f - frac) + inputStereo[i1 * 2U + 1] * frac;
        }
        return out;
    }

    StereoSourceReader memReader = [&](std::int64_t srcIdx,
                                       std::size_t count,
                                       float* dst) {
        std::memset(dst, 0, count * 2U * sizeof(float));
        const auto inTotal = static_cast<std::int64_t>(inputFrames);
        const std::int64_t reqEnd = srcIdx + static_cast<std::int64_t>(count);
        const std::int64_t validStart = std::max<std::int64_t>(0, srcIdx);
        const std::int64_t validEnd = std::min<std::int64_t>(inTotal, reqEnd);
        if (validEnd <= validStart) {
            return;
        }
        const auto dstOff = static_cast<std::size_t>(validStart - srcIdx);
        const auto copyCount = static_cast<std::size_t>(validEnd - validStart);
        std::memcpy(dst + dstOff * 2U,
                    inputStereo + static_cast<std::size_t>(validStart) * 2U,
                    copyCount * 2U * sizeof(float));
    };

    WsolaTimeStretcher stretcher;
    stretcher.reset(sampleRate, speedRate, 0, memReader);
    stretcher.pullFrames(outFrames, out.data(), memReader);
    return out;
}

} // namespace cutpro::audio
