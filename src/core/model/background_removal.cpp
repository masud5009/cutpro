#include <cutpro/core/model/clip.h>

#include <algorithm>
#include <cmath>
#include <system_error>

namespace cutpro::core {

std::pair<std::uint64_t, std::int64_t> captureMediaFileSignature(
    const std::filesystem::path& filePath) noexcept {
    if (filePath.empty()) {
        return {0, 0};
    }
    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec) ||
        !std::filesystem::is_regular_file(filePath, ec) || ec) {
        return {0, 0};
    }
    const auto sz = static_cast<std::uint64_t>(std::filesystem::file_size(filePath, ec));
    if (ec) {
        return {0, 0};
    }
    const auto ftime = std::filesystem::last_write_time(filePath, ec);
    if (ec) {
        return {sz, 0};
    }
    const auto ticks = static_cast<std::int64_t>(ftime.time_since_epoch().count());
    return {sz, ticks};
}

TimeRange computeRequiredMatteSourceSpan(const Clip& clip) {
    const Rational fps = clip.duration.rate();
    if (clip.timeRemap.isFreezeFrame()) {
        const RationalTime frozen = clip.timeRemap.frozenSourceTime.value_or(clip.sourceIn)
                                        .rescaledTo(fps, RoundingMode::Nearest);
        return TimeRange{frozen, RationalTime{1, fps}};
    }

    if (clip.timeRemap.mode == TimeRemapMode::Constant) {
        const double rate =
            std::clamp(clip.timeRemap.rate, TimeRemap::kMinConstantRate, TimeRemap::kMaxConstantRate);
        const Rational rateRat = Rational::fromDouble(rate, 1000000).valueOr(Rational{1, 1});
        const RationalTime span =
            clip.timeRemap.constantSourceSpan.has_value()
                ? clip.timeRemap.constantSourceSpan->rescaledTo(fps, RoundingMode::Ceil)
                : clip.duration.scaledBy(rateRat, RoundingMode::Ceil)
                      .valueOr(clip.duration)
                      .rescaledTo(fps, RoundingMode::Ceil);
        const RationalTime safeSpan =
            (span > RationalTime{0, fps}) ? span : RationalTime{1, fps};
        return TimeRange{clip.sourceIn.rescaledTo(fps, RoundingMode::Floor), safeSpan};
    }

    // Piecewise Bezier SpeedRampCurve: sample min/max source time across `[0, clip.duration]`
    RationalTime minSrc = clip.mapToSourceTime(RationalTime{0, fps});
    RationalTime maxSrc = minSrc;
    constexpr int kSamples = 16;
    for (int i = 1; i <= kSamples; ++i) {
        const Rational frac{i, kSamples};
        const RationalTime t =
            clip.duration.scaledBy(frac, RoundingMode::Nearest).valueOr(clip.duration);
        const RationalTime mapped = clip.mapToSourceTime(t);
        if (mapped < minSrc) minSrc = mapped;
        if (mapped > maxSrc) maxSrc = mapped;
    }
    const RationalTime start = minSrc.rescaledTo(fps, RoundingMode::Floor);
    RationalTime dur = (maxSrc - minSrc).rescaledTo(fps, RoundingMode::Ceil);
    if (dur < RationalTime{1, fps}) {
        dur = RationalTime{1, fps};
    }
    return TimeRange{start, dur};
}

bool isMatteCacheValidForClip(const Clip& clip,
                              const MediaAsset& asset,
                              std::string_view expectedModelId) {
    const BackgroundRemovalSettings& bg = clip.backgroundRemoval;
    if (bg.matteCachePath.empty() || bg.matteSourceDuration.value() <= 0) {
        return false;
    }

    if (!expectedModelId.empty() && bg.modelId != expectedModelId) {
        return false;
    }

    std::error_code ec;
    if (!std::filesystem::exists(bg.matteCachePath, ec) ||
        !std::filesystem::is_regular_file(bg.matteCachePath, ec) || ec) {
        return false;
    }

    // Verify source media file on disk has not changed size or mtime since matte generation
    if (!asset.filePath.empty() && bg.sourceFileSizeSnapshot > 0) {
        const auto [curSize, curTicks] = captureMediaFileSignature(asset.filePath);
        if (curSize != 0) {
            if (curSize != bg.sourceFileSizeSnapshot ||
                curTicks != bg.sourceLastWriteTicksSnapshot) {
                return false;
            }
        }
    }

    // Verify cached `[matteSourceIn, matteSourceIn + matteSourceDuration)` covers clip's required span
    // within half-frame rounding tolerance (`2 ms`).
    const TimeRange req = computeRequiredMatteSourceSpan(clip);
    const double cachedStartSec = bg.matteSourceIn.toSecondsDouble();
    const double cachedEndSec =
        cachedStartSec + bg.matteSourceDuration.toSecondsDouble();
    const double reqStartSec = req.start().toSecondsDouble();
    const double reqEndSec = req.end().toSecondsDouble();

    constexpr double kToleranceSec = 0.002;
    if (reqStartSec + kToleranceSec < cachedStartSec) {
        return false;
    }
    if (reqEndSec - kToleranceSec > cachedEndSec) {
        return false;
    }
    return true;
}

} // namespace cutpro::core
