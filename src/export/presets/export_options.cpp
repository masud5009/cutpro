#include <cutpro/export/presets/export_options.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace cutpro::export_engine {

namespace {

constexpr double kReferencePixels = 1920.0 * 1080.0;

// Bits that a codec needs for the same look, against H.264
[[nodiscard]] double codecFactor(VideoCodecPreference codec) noexcept {
    switch (codec) {
        case VideoCodecPreference::Hevc: return 0.6;
        case VideoCodecPreference::Av1: return 0.5;
        case VideoCodecPreference::ProRes: return 12.0;
        case VideoCodecPreference::H264:
        case VideoCodecPreference::None: break;
    }
    return 1.0;
}

// Larger pictures and faster ones need fewer bits for each pixel
[[nodiscard]] double sizeFactor(PictureSize size, core::Rational rate) noexcept {
    const double pixels = static_cast<double>(size.width) * size.height / kReferencePixels;
    return std::pow(pixels, 0.9) * std::pow(rate.toDouble() / 30.0, 0.75);
}

// Published data rates at 1080p and 29.97 frames per second; they grow with the pixels per second
[[nodiscard]] double proResBitrate(ProResProfile profile, PictureSize size, core::Rational rate) noexcept {
    const double base = profile == ProResProfile::High ? 220e6 : (profile == ProResProfile::Standard ? 147e6 : 102e6);
    return base * (static_cast<double>(size.width) * size.height / kReferencePixels) * (rate.toDouble() / 29.97);
}

[[nodiscard]] std::uint64_t audioBitrate(const ExportSettings& s) noexcept {
    if (!s.hasAudio()) return 0;
    return s.audioCodec == AudioCodecPreference::PcmS16Le ? static_cast<std::uint64_t>(s.sampleRate) * 32U : s.audioBitrateBps;
}

} // namespace

std::span<const VideoCodecPreference> codecsOf(ExportContainer container) noexcept {
    static constexpr std::array kMp4{VideoCodecPreference::H264, VideoCodecPreference::Hevc, VideoCodecPreference::Av1};
    static constexpr std::array kMov{VideoCodecPreference::H264, VideoCodecPreference::Hevc, VideoCodecPreference::ProRes};
    if (container == ExportContainer::Mp4) return kMp4;
    if (container == ExportContainer::Mov) return kMov;
    return {};
}

std::string_view codecName(VideoCodecPreference codec) noexcept {
    switch (codec) {
        case VideoCodecPreference::H264: return "H.264";
        case VideoCodecPreference::Hevc: return "H.265 (HEVC)";
        case VideoCodecPreference::ProRes: return "ProRes 422";
        case VideoCodecPreference::Av1: return "AV1";
        case VideoCodecPreference::None: break;
    }
    return "Sound only";
}

std::string_view extensionOf(ExportContainer container) noexcept {
    switch (container) {
        case ExportContainer::Mov: return ".mov";
        case ExportContainer::M4a: return ".m4a";
        case ExportContainer::Wav: return ".wav";
        case ExportContainer::Mp4: break;
    }
    return ".mp4";
}

PictureSize scaledSize(std::uint32_t width, std::uint32_t height, std::uint32_t shortSide) noexcept {
    const double w = std::max(2U, width);
    const double h = std::max(2U, height);
    const double scale = shortSide == 0 ? 1.0 : shortSide / std::min(w, h);
    const auto even = [scale](double side) {
        return static_cast<std::uint32_t>(std::clamp(std::llround(side * scale / 2.0) * 2LL, 2LL, 8192LL));
    };
    return {even(w), even(h)};
}

core::Rational usualFrameRate(core::Rational rate) noexcept {
    if (rate.num <= 0 || rate.den <= 0) return core::kRate30;
    const double fps = rate.toDouble();
    core::Rational best = rate;
    double distance = 0.01 * fps;
    for (const core::Rational& usual : kFrameRates) {
        if (const double d = std::abs(usual.toDouble() - fps); d < distance) {
            distance = d;
            best = usual;
        }
    }
    if (best.toDouble() > 120.0) return core::Rational{120, 1};
    return best.toDouble() < 1.0 ? core::Rational{1, 1} : best;
}

ExportOptions normalized(ExportOptions o) noexcept {
    if (o.audioOnly()) {
        o.videoCodec = VideoCodecPreference::None;
        o.includeAudio = true;
    } else {
        const auto codecs = codecsOf(o.container);
        if (std::find(codecs.begin(), codecs.end(), o.videoCodec) == codecs.end()) o.videoCodec = codecs.front();
    }
    if (o.videoCodec == VideoCodecPreference::ProRes || o.audioOnly()) o.rateMode = RateMode::Quality;
    if (o.shortSide != 0) o.shortSide = std::clamp(o.shortSide, 144U, 4320U);
    if (o.frameRate.num <= 0 || o.frameRate.den <= 0) o.frameRate = {0, 1};
    o.quality = std::clamp(o.quality, 0, 100);
    o.bitrateMbps = std::isfinite(o.bitrateMbps) ? std::clamp(o.bitrateMbps, kMinBitrateMbps, kMaxBitrateMbps) : 12.0;
    o.fileMegabytes = std::isfinite(o.fileMegabytes) ? std::clamp(o.fileMegabytes, 1.0, 100'000.0) : 25.0;
    o.audioKbps = std::clamp(o.audioKbps, 48U, 320U);
    return o;
}

std::uint64_t bitrateForQuality(VideoCodecPreference codec, PictureSize size, core::Rational rate, int quality) noexcept {
    // 60 is 12 Mbps for H.264 at 1080p and 30 frames per second; 20 more doubles it
    const double bits = 12e6 * codecFactor(codec) * sizeFactor(size, rate) * std::exp2((std::clamp(quality, 0, 100) - 60) / 20.0);
    return static_cast<std::uint64_t>(std::clamp(bits, kMinBitrateMbps * 1e6, kMaxBitrateMbps * 1e6));
}

core::Result<ExportSettings> resolveExport(const ExportOptions& picked, const ExportSource& source) {
    const ExportOptions o = normalized(picked);
    ExportSettings s;
    s.container = o.container;
    s.videoCodec = o.videoCodec;
    s.includeAudio = o.includeAudio;
    s.audioBitrateBps = o.audioKbps * 1000ULL;
    s.fastStart = o.container != ExportContainer::Wav;
    const bool uncompressed = o.container == ExportContainer::Wav || o.videoCodec == VideoCodecPreference::ProRes;
    s.audioCodec = uncompressed ? AudioCodecPreference::PcmS16Le : AudioCodecPreference::Aac;
    s.frameRate = o.frameRate.num > 0 ? o.frameRate : usualFrameRate(source.frameRate);
    if (o.audioOnly()) {
        s.width = 0;
        s.height = 0;
        return s;
    }

    PictureSize size = scaledSize(source.width, source.height, o.shortSide);
    s.gopSize = static_cast<std::uint32_t>(std::max(1.0, std::round(s.frameRate.toDouble() * 2.0)));
    if (o.videoCodec == VideoCodecPreference::ProRes) {
        s.proResProfile = o.quality < 40 ? ProResProfile::Light : (o.quality < 80 ? ProResProfile::Standard : ProResProfile::High);
        s.videoBitrateBps = static_cast<std::uint64_t>(proResBitrate(s.proResProfile, size, s.frameRate));
    } else if (o.rateMode == RateMode::Bitrate) {
        s.videoBitrateBps = static_cast<std::uint64_t>(o.bitrateMbps * 1e6);
    } else if (o.rateMode == RateMode::Quality) {
        s.videoBitrateBps = bitrateForQuality(o.videoCodec, size, s.frameRate, o.quality);
        if (source.videoBitrateBps > 0) {
            const double same = static_cast<double>(source.videoBitrateBps) * codecFactor(o.videoCodec) / codecFactor(source.videoCodec);
            const double most = std::max(kMinBitrateMbps * 1e6, 1.1 * same);
            s.videoBitrateBps = std::min(s.videoBitrateBps, static_cast<std::uint64_t>(most));
        }
    } else {
        if (source.seconds <= 0.0) {
            return core::Err(core::ErrorCode::InvalidArgument, "There is nothing to export yet");
        }
        s.maxFileBytes = static_cast<std::uint64_t>(o.fileMegabytes * 1e6);
        // The encoders overshoot a little, and the container needs some room for its index
        const double total = 0.94 * 8.0 * static_cast<double>(s.maxFileBytes) / source.seconds;
        if (s.hasAudio()) {
            const double most = std::clamp(0.15 * total, 48e3, static_cast<double>(s.audioBitrateBps));
            for (const std::uint64_t kbps : {320, 256, 192, 128, 96, 64, 48}) {
                if (static_cast<double>(kbps) * 1e3 <= most) {
                    s.audioBitrateBps = kbps * 1000ULL;
                    break;
                }
            }
        }
        const double video = total - static_cast<double>(s.hasAudio() ? s.audioBitrateBps : 0);
        // Below about a tenth of the usual bitrate a smaller picture looks better than a large one
        const auto least = [&](PictureSize p) { return std::max(120e3, 1.2e6 * codecFactor(o.videoCodec) * sizeFactor(p, s.frameRate)); };
        for (const std::uint32_t side : {1440U, 1080U, 720U, 540U, 480U, 360U, 240U}) {
            if (video >= least(size)) break;
            if (side < std::min(size.width, size.height)) size = scaledSize(source.width, source.height, side);
        }
        if (video < least(size)) {
            const double needed = (least(size) + (s.hasAudio() ? 48e3 : 0.0)) * source.seconds / (0.94 * 8e6);
            return core::Err(core::ErrorCode::InvalidArgument,
                             "The file cannot be that small: this length needs at least " +
                                 std::to_string(static_cast<long long>(std::ceil(needed))) + " MB");
        }
        s.videoBitrateBps = std::min(static_cast<std::uint64_t>(video), bitrateForQuality(o.videoCodec, size, s.frameRate, 90));
    }
    s.width = size.width;
    s.height = size.height;
    return s;
}

std::uint64_t estimatedBytes(const ExportSettings& s, double seconds) noexcept {
    const std::uint64_t bits = (s.hasVideo() ? s.videoBitrateBps : 0) + audioBitrate(s);
    return static_cast<std::uint64_t>(static_cast<double>(bits) / 8.0 * std::max(0.0, seconds));
}

} // namespace cutpro::export_engine
