#include <cutpro/audio/dsp/clip_voice_chain.h>

#include <cutpro/audio/dsp/biquad_eq.h>
#include <cutpro/audio/dsp/dynamics_processor.h>
#include <cutpro/audio/dsp/fft.h>
#include <cutpro/audio/dsp/pitch_shifter.h>
#include <cutpro/audio/dsp/spectral_denoiser.h>
#include <cutpro/audio/dsp/voice_separator.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace cutpro::audio {

namespace {

using core::EqFilterType;
using core::ParametricEqBand;
using core::VoiceCharacter;

constexpr VoiceCharacterInfo kCharacters[] = {
    {VoiceCharacter::None, "Original", "No voice change"},
    {VoiceCharacter::Deep, "Deep", "Lower, fuller voice"},
    {VoiceCharacter::High, "High", "Higher, lighter voice"},
    {VoiceCharacter::Chipmunk, "Chipmunk", "Tiny cartoon voice"},
    {VoiceCharacter::Monster, "Monster", "Very low, rough growl"},
    {VoiceCharacter::Robot, "Robot", "Flat metallic monotone"},
    {VoiceCharacter::Alien, "Alien", "Ringing, unearthly tone"},
    {VoiceCharacter::Telephone, "Telephone", "Narrow phone line sound"},
    {VoiceCharacter::Radio, "Radio", "Old broadcast speaker"},
    {VoiceCharacter::Megaphone, "Megaphone", "Loud, harsh loudhailer"},
    {VoiceCharacter::Echo, "Echo", "Repeats that fade away"},
    {VoiceCharacter::Cave, "Cave", "Long, large reverb"},
    {VoiceCharacter::Underwater, "Underwater", "Muffled and wobbling"},
};

struct Recipe {
    float pitch = 0.0f;
    bool robot = false;
    float ringHz = 0.0f;
    float highPassHz = 0.0f;
    float lowPassHz = 0.0f;
    float drive = 0.0f;
    float echo = 0.0f;
    float reverb = 0.0f;
    float wobble = 0.0f;
    float gain = 1.0f;
};

[[nodiscard]] Recipe recipeFor(VoiceCharacter c) noexcept {
    switch (c) {
        case VoiceCharacter::Deep: return {.pitch = -4.0f};
        case VoiceCharacter::High: return {.pitch = 4.0f};
        case VoiceCharacter::Chipmunk: return {.pitch = 9.0f};
        case VoiceCharacter::Monster: return {.pitch = -9.0f, .drive = 2.5f, .reverb = 0.12f};
        case VoiceCharacter::Robot: return {.robot = true, .highPassHz = 120.0f, .gain = 1.6f};
        case VoiceCharacter::Alien: return {.pitch = 3.0f, .ringHz = 62.0f, .reverb = 0.18f};
        case VoiceCharacter::Telephone:
            return {.highPassHz = 350.0f, .lowPassHz = 3200.0f, .drive = 1.5f};
        case VoiceCharacter::Radio:
            return {.highPassHz = 220.0f, .lowPassHz = 5000.0f, .drive = 2.0f};
        case VoiceCharacter::Megaphone:
            return {.highPassHz = 500.0f, .lowPassHz = 4200.0f, .drive = 6.0f, .echo = 0.15f};
        case VoiceCharacter::Echo: return {.echo = 0.45f};
        case VoiceCharacter::Cave: return {.reverb = 0.55f};
        case VoiceCharacter::Underwater: return {.lowPassHz = 550.0f, .wobble = 1.0f, .gain = 1.5f};
        case VoiceCharacter::None: break;
    }
    return {};
}

[[nodiscard]] float dbToGain(float db) noexcept {
    return std::pow(10.0f, db / 20.0f);
}

// Gives every frame the same phase, which turns speech into a flat buzz at one note.
class RobotVoice {
public:
    static constexpr std::size_t kSize = 1024;
    static constexpr std::size_t kHop = 512;

    RobotVoice() {
        for (std::size_t n = 0; n < kSize; ++n) {
            window_[n] = static_cast<float>(
                0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(n) / kSize));
        }
    }
    void reset() noexcept {
        in_.fill(0.0f);
        out_.fill(0.0f);
        fill_ = 0;
    }
    void processBlock(float* stereo, std::size_t frames) noexcept {
        for (std::size_t i = 0; i < frames; ++i) {
            in_[kHop + fill_] = 0.5f * (stereo[i * 2U] + stereo[i * 2U + 1U]);
            stereo[i * 2U] = stereo[i * 2U + 1U] = out_[fill_];
            if (++fill_ < kHop) {
                continue;
            }
            fill_ = 0;
            std::copy(out_.begin() + kHop, out_.end(), out_.begin());
            std::fill(out_.end() - kHop, out_.end(), 0.0f);
            for (std::size_t n = 0; n < kSize; ++n) {
                re_[n] = in_[n] * window_[n];
                im_[n] = 0.0f;
            }
            std::copy(in_.begin() + kHop, in_.end(), in_.begin());
            fft_.transform(re_, im_, false);
            for (std::size_t n = 0; n < kSize; ++n) {
                // Alternating signs put the pulse in the middle of the frame, under the window
                re_[n] = std::hypot(re_[n], im_[n]) * (n % 2U == 0U ? 1.0f : -1.0f);
                im_[n] = 0.0f;
            }
            fft_.transform(re_, im_, true);
            for (std::size_t n = 0; n < kSize; ++n) {
                out_[n] += re_[n] * window_[n];
            }
        }
    }

private:
    Fft fft_{kSize};
    std::array<float, kSize> window_{}, in_{}, out_{}, re_{}, im_{};
    std::size_t fill_ = 0;
};

// Echo, room and the wobbling delay share one delay memory per use.
class SpaceEffects {
public:
    void reset() noexcept {
        std::fill(echo_.begin(), echo_.end(), 0.0f);
        std::fill(room_.begin(), room_.end(), 0.0f);
        std::fill(wobble_.begin(), wobble_.end(), 0.0f);
        damp_.fill(0.0f);
        pos_ = 0;
    }
    void processBlock(float* stereo, std::size_t frames, const Recipe& r, float sampleRate) noexcept {
        const auto echoFrames = static_cast<std::size_t>(std::min(0.28f * sampleRate, kEcho - 1.0f));
        for (std::size_t i = 0; i < frames; ++i, ++pos_) {
            for (std::size_t c = 0; c < 2U; ++c) {
                float x = stereo[i * 2U + c];
                if (r.wobble > 0.0f) {
                    write(wobble_, kWobble, c, x);
                    const double phase = 2.0 * std::numbers::pi * 1.3 *
                                         static_cast<double>(pos_) / static_cast<double>(sampleRate);
                    x = readInterpolated(wobble_, kWobble, c, 240.0 + 200.0 * std::sin(phase));
                }
                if (r.echo > 0.0f) {
                    const float delayed = read(echo_, kEcho, c, echoFrames);
                    write(echo_, kEcho, c, x + delayed * 0.45f);
                    x += delayed * r.echo;
                }
                if (r.reverb > 0.0f) {
                    x += r.reverb * room(c, x);
                }
                stereo[i * 2U + c] = x;
            }
        }
    }

private:
    static constexpr std::size_t kEcho = 32768;
    static constexpr std::size_t kRoom = 8192;
    static constexpr std::size_t kWobble = 1024;
    static constexpr std::array<std::size_t, 4> kCombs{1687, 1931, 2221, 2473};
    static constexpr std::array<std::size_t, 2> kAllPass{347, 113};

    void write(std::vector<float>& line, std::size_t size, std::size_t c, float v) noexcept {
        line[(pos_ & (size - 1U)) * 2U + c] = v;
    }
    [[nodiscard]] float read(const std::vector<float>& line,
                             std::size_t size,
                             std::size_t c,
                             std::size_t delay) const noexcept {
        return line[((pos_ - delay) & (size - 1U)) * 2U + c];
    }
    [[nodiscard]] float readInterpolated(const std::vector<float>& line,
                                         std::size_t size,
                                         std::size_t c,
                                         double delay) const noexcept {
        const auto whole = static_cast<std::size_t>(delay);
        const auto f = static_cast<float>(delay - static_cast<double>(whole));
        return (1.0f - f) * read(line, size, c, whole) + f * read(line, size, c, whole + 1U);
    }
    // Six delay lines per channel: four damped combs in parallel, then two all-pass stages
    [[nodiscard]] float room(std::size_t c, float x) noexcept {
        float sum = 0.0f;
        for (std::size_t n = 0; n < kCombs.size(); ++n) {
            float& cell = roomCell(n, c, 0);
            float& low = damp_[n * 2U + c];
            const float delayed = roomCell(n, c, kCombs[n] + c * 37U);
            low += 0.35f * (delayed - low);
            cell = x + 0.84f * low;
            sum += delayed;
        }
        float y = 0.35f * sum;
        for (std::size_t n = 0; n < kAllPass.size(); ++n) {
            const std::size_t line = kCombs.size() + n;
            const float delayed = roomCell(line, c, kAllPass[n]);
            roomCell(line, c, 0) = y + 0.5f * delayed;
            y = delayed - 0.5f * y;
        }
        return y;
    }
    [[nodiscard]] float& roomCell(std::size_t line, std::size_t c, std::size_t delay) noexcept {
        return room_[(line * 2U + c) * kRoom + ((pos_ - delay) & (kRoom - 1U))];
    }

    std::vector<float> echo_ = std::vector<float>(kEcho * 2U);
    std::vector<float> wobble_ = std::vector<float>(kWobble * 2U);
    std::vector<float> room_ = std::vector<float>(kRoom * 2U * (kCombs.size() + kAllPass.size()));
    std::array<float, kCombs.size() * 2U> damp_{};
    std::size_t pos_ = 0;
};

// Turns down harsh "s" sounds: the band above 5.5 kHz is reduced while it dominates.
class DeEsser {
public:
    void reset() noexcept { low_.fill(0.0f), high_ = 0.0f, full_ = 0.0f; }
    void processBlock(float* stereo, std::size_t frames, float amount, float sampleRate) noexcept {
        const float split = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * 5500.0f / sampleRate);
        const float follow = 1.0f - std::exp(-1.0f / (0.004f * sampleRate));
        for (std::size_t i = 0; i < frames; ++i) {
            float* s = stereo + i * 2U;
            std::array<float, 2> hiss{};
            for (std::size_t c = 0; c < 2U; ++c) {
                low_[c] += split * (s[c] - low_[c]);
                hiss[c] = s[c] - low_[c];
            }
            high_ += follow * (hiss[0] * hiss[0] + hiss[1] * hiss[1] - high_);
            full_ += follow * (s[0] * s[0] + s[1] * s[1] - full_);
            const float share = high_ / (full_ + 1e-9f);
            const float cut = amount * std::clamp((share - 0.35f) / 0.4f, 0.0f, 0.75f);
            s[0] -= cut * hiss[0];
            s[1] -= cut * hiss[1];
        }
    }

private:
    std::array<float, 2> low_{};
    float high_ = 0.0f;
    float full_ = 0.0f;
};

} // namespace

std::span<const VoiceCharacterInfo> voiceCharacters() noexcept {
    return kCharacters;
}

struct ClipVoiceChain::Impl {
    core::AudioClipSettings settings;
    std::uint32_t sampleRate = 48000;
    Recipe recipe;

    std::unique_ptr<VoiceSeparator> separator;
    std::unique_ptr<SpectralDenoiser> denoiser;

    struct Enhancer {
        SpectralDenoiser denoiser;
        BiquadEQ eq;
        DynamicsCompressor compressor;
        BrickwallLimiter limiter;
        DeEsser deEsser;
    };
    std::unique_ptr<Enhancer> enhancer;

    struct Changer {
        PitchShifter pitch;
        RobotVoice robot;
        SpaceEffects space;
        BiquadEQ band;
        double ringPhase = 0.0;
        std::vector<float> dry; // Ring that keeps the original voice in step with the changed one
        std::size_t dryPos = 0;
    };
    static constexpr std::size_t kDryFrames = 8192;
    std::unique_ptr<Changer> changer;
    BiquadEQ tone;

    [[nodiscard]] std::size_t changerLatency() const noexcept {
        if (!settings.voiceChanger.isEnabled() || changer == nullptr) {
            return 0;
        }
        return changer->pitch.latencyFrames() + (recipe.robot ? RobotVoice::kSize : 0U);
    }

    void runEnhancer(float* s, std::size_t n) noexcept {
        const float amount = std::clamp(settings.enhance.amount, 0.0f, 1.0f);
        Enhancer& e = *enhancer;
        // Never quite off, so its fixed delay stays the same while the slider moves
        e.denoiser.processBlock(s, n, 0.05f + 0.35f * amount, sampleRate);
        const std::array<ParametricEqBand, 4> bands{{
            {true, EqFilterType::HighPass, 85.0f, 0.0f, 0.707f},
            {true, EqFilterType::Peaking, 280.0f, -3.5f * amount, 1.0f},
            {true, EqFilterType::Peaking, 3400.0f, 4.0f * amount, 0.9f},
            {true, EqFilterType::HighShelf, 9000.0f, 2.5f * amount, 0.707f},
        }};
        e.eq.configure(bands, true, sampleRate);
        e.eq.processBlock(s, n);
        e.deEsser.processBlock(s, n, amount, static_cast<float>(sampleRate));
        e.compressor.configure({.enabled = true,
                                .thresholdDb = -26.0f,
                                .ratio = 1.0f + 2.0f * amount,
                                .attackMs = 8.0f,
                                .releaseMs = 140.0f,
                                .kneeDb = 6.0f,
                                .makeupGainDb = 5.0f * amount},
                               sampleRate);
        e.compressor.processBlock(s, n);
        e.limiter.configure({.enabled = true, .ceilingDb = -1.0f, .releaseMs = 80.0f}, sampleRate);
        e.limiter.processBlock(s, n);
    }

    void runChanger(float* s, std::size_t n) noexcept {
        Changer& c = *changer;
        const float wet = std::clamp(settings.voiceChanger.mix, 0.0f, 1.0f);
        const std::size_t delay = changerLatency();
        const auto rate = static_cast<float>(sampleRate);
        constexpr std::size_t kChunk = 256;
        std::array<float, kChunk * 2U> dry{};
        for (std::size_t done = 0; done < n; done += kChunk) {
            const std::size_t count = std::min(kChunk, n - done);
            float* x = s + done * 2U;
            for (std::size_t i = 0; i < count; ++i, ++c.dryPos) {
                const std::size_t to = (c.dryPos & (kDryFrames - 1U)) * 2U;
                c.dry[to] = x[i * 2U];
                c.dry[to + 1U] = x[i * 2U + 1U];
                const std::size_t from = ((c.dryPos - delay) & (kDryFrames - 1U)) * 2U;
                dry[i * 2U] = c.dry[from];
                dry[i * 2U + 1U] = c.dry[from + 1U];
            }
            c.pitch.processBlock(x, count);
            if (recipe.robot) {
                c.robot.processBlock(x, count);
            }
            if (recipe.ringHz > 0.0f) {
                const double step = 2.0 * std::numbers::pi * static_cast<double>(recipe.ringHz) / rate;
                for (std::size_t i = 0; i < count; ++i) {
                    const float ring = 0.35f + 0.65f * static_cast<float>(std::sin(c.ringPhase));
                    c.ringPhase = std::fmod(c.ringPhase + step, 2.0 * std::numbers::pi);
                    x[i * 2U] *= ring;
                    x[i * 2U + 1U] *= ring;
                }
            }
            const std::array<ParametricEqBand, 4> bands{{
                {recipe.highPassHz > 0.0f, EqFilterType::HighPass, recipe.highPassHz, 0.0f, 0.707f},
                {recipe.highPassHz > 0.0f, EqFilterType::HighPass, recipe.highPassHz, 0.0f, 0.9f},
                {recipe.lowPassHz > 0.0f, EqFilterType::LowPass, recipe.lowPassHz, 0.0f, 0.707f},
                {recipe.lowPassHz > 0.0f, EqFilterType::LowPass, recipe.lowPassHz, 0.0f, 0.9f},
            }};
            c.band.configure(bands, true, sampleRate);
            c.band.processBlock(x, count);
            if (recipe.drive > 0.0f) {
                const float makeUp = 1.0f / std::tanh(recipe.drive);
                for (std::size_t i = 0; i < count * 2U; ++i) {
                    x[i] = std::tanh(x[i] * recipe.drive) * makeUp * 0.8f;
                }
            }
            if (recipe.echo > 0.0f || recipe.reverb > 0.0f || recipe.wobble > 0.0f) {
                c.space.processBlock(x, count, recipe, rate);
            }
            for (std::size_t i = 0; i < count * 2U; ++i) {
                x[i] = dry[i] + wet * (x[i] * recipe.gain - dry[i]);
            }
        }
    }
};

ClipVoiceChain::ClipVoiceChain() : impl_(std::make_unique<Impl>()) {}
ClipVoiceChain::~ClipVoiceChain() = default;
ClipVoiceChain::ClipVoiceChain(ClipVoiceChain&&) noexcept = default;
ClipVoiceChain& ClipVoiceChain::operator=(ClipVoiceChain&&) noexcept = default;

bool ClipVoiceChain::isNeeded(const core::AudioClipSettings& s) noexcept {
    return s.stem.isEnabled() || s.denoise.isEnabled() || s.enhance.isEnabled() ||
           s.voiceChanger.isEnabled() || s.tone.isEnabled();
}

void ClipVoiceChain::configure(const core::AudioClipSettings& settings, std::uint32_t sampleRate) {
    Impl& d = *impl_;
    d.sampleRate = sampleRate;
    d.settings.stem = settings.stem;
    d.settings.denoise = settings.denoise;
    d.settings.enhance = settings.enhance;
    d.settings.voiceChanger = settings.voiceChanger;
    d.settings.tone = settings.tone;
    if (settings.stem.isEnabled() && d.separator == nullptr) {
        d.separator = std::make_unique<VoiceSeparator>();
    }
    if (settings.denoise.isEnabled() && d.denoiser == nullptr) {
        d.denoiser = std::make_unique<SpectralDenoiser>();
    }
    if (settings.enhance.isEnabled() && d.enhancer == nullptr) {
        d.enhancer = std::make_unique<Impl::Enhancer>();
    }
    if (settings.voiceChanger.isEnabled()) {
        if (d.changer == nullptr) {
            d.changer = std::make_unique<Impl::Changer>();
            d.changer->dry.resize(Impl::kDryFrames * 2U);
        }
        d.recipe = recipeFor(settings.voiceChanger.character);
        d.changer->pitch.configure(d.recipe.pitch + settings.voiceChanger.pitchSemitones, sampleRate);
    }
    const std::array<ParametricEqBand, 3> bands{{
        {true, EqFilterType::LowShelf, 180.0f, settings.tone.bassDb, 0.707f},
        {true, EqFilterType::Peaking, 1200.0f, settings.tone.midDb, 0.6f},
        {true, EqFilterType::HighShelf, 5500.0f, settings.tone.trebleDb, 0.707f},
    }};
    d.tone.configure(bands, settings.tone.isEnabled(), sampleRate);
}

std::size_t ClipVoiceChain::latencyFrames() const noexcept {
    const core::AudioClipSettings& s = impl_->settings;
    return (s.stem.isEnabled() ? VoiceSeparator::kLatencyFrames : 0U) +
           (s.denoise.isEnabled() ? SpectralDenoiser::kFftSize : 0U) +
           (s.enhance.isEnabled() ? SpectralDenoiser::kFftSize : 0U) + impl_->changerLatency();
}

void ClipVoiceChain::reset() noexcept {
    Impl& d = *impl_;
    if (d.separator) d.separator->reset();
    if (d.denoiser) d.denoiser->reset();
    if (d.enhancer) {
        d.enhancer->denoiser.reset();
        d.enhancer->eq.reset();
        d.enhancer->compressor.reset();
        d.enhancer->limiter.reset();
        d.enhancer->deEsser.reset();
    }
    if (d.changer) {
        d.changer->pitch.reset();
        d.changer->robot.reset();
        d.changer->space.reset();
        d.changer->band.reset();
        d.changer->ringPhase = 0.0;
        std::fill(d.changer->dry.begin(), d.changer->dry.end(), 0.0f);
        d.changer->dryPos = 0;
    }
    d.tone.reset();
}

void ClipVoiceChain::processBlock(float* interleavedStereo, std::size_t frameCount) noexcept {
    Impl& d = *impl_;
    if (d.settings.stem.isEnabled()) {
        d.separator->processBlock(interleavedStereo, frameCount, d.settings.stem, d.sampleRate);
    }
    if (d.settings.denoise.isEnabled()) {
        d.denoiser->processWithSettings(
            interleavedStereo, frameCount, d.settings.denoise, d.sampleRate);
    }
    if (d.settings.enhance.isEnabled()) {
        d.runEnhancer(interleavedStereo, frameCount);
    }
    if (d.settings.voiceChanger.isEnabled()) {
        d.runChanger(interleavedStereo, frameCount);
    }
    if (d.settings.tone.isEnabled()) {
        d.tone.processBlock(interleavedStereo, frameCount);
    }
}

} // namespace cutpro::audio
