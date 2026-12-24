#include <cutpro/core/jobs/adaptive_quality.h>

#include <algorithm>

namespace cutpro::core {

namespace {

constexpr double kWindowSeconds = 0.75;
constexpr double kTooManyLost = 0.20;
constexpr double kNoneLost = 0.05;
constexpr double kTrialSeconds = 6.0;
constexpr double kMaxPatience = 60.0;

} // namespace

void AdaptiveQuality::openWindow(double nowSeconds) noexcept {
    windowStart_ = nowSeconds;
    shown_ = 0;
    passed_ = 0;
}

void AdaptiveQuality::restart() noexcept {
    windowStart_ = -1.0;
    goodSince_ = -1.0;
    raisedAt_ = -1.0;
}

int AdaptiveQuality::onFrame(std::int64_t advanced, double nowSeconds) noexcept {
    if (windowStart_ < 0.0 || nowSeconds < windowStart_ || advanced <= 0) {
        // The first frame, or a jump: opening files and seeking say nothing about the speed
        openWindow(nowSeconds);
        return level_;
    }
    ++shown_;
    passed_ += advanced;
    if (nowSeconds - windowStart_ < kWindowSeconds) {
        return level_;
    }

    const double lost = 1.0 - static_cast<double>(shown_) / static_cast<double>(std::max<std::int64_t>(1, passed_));
    openWindow(nowSeconds);
    if (lost > kTooManyLost) {
        if (raisedAt_ >= 0.0 && nowSeconds - raisedAt_ < kTrialSeconds) {
            patience_ = std::min(kMaxPatience, patience_ * 2.0);
        }
        raisedAt_ = -1.0;
        goodSince_ = -1.0;
        level_ = std::min(kCoarsest, level_ + 1);
    } else if (lost > kNoneLost) {
        goodSince_ = -1.0;
    } else if (goodSince_ < 0.0) {
        goodSince_ = nowSeconds;
    } else if (level_ > 0 && nowSeconds - goodSince_ >= patience_) {
        --level_;
        raisedAt_ = nowSeconds;
        goodSince_ = -1.0;
    }
    return level_;
}

} // namespace cutpro::core
