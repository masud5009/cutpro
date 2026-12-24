#include <cutpro/audio/library/sound_library.h>

#include "library/synth.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>
#include <string>

namespace cutpro::audio {

namespace {

using namespace synth;

constexpr int kBeatsPerBar = 4;

// One piece of music: chords, a drum pattern of sixteen steps per bar, and settings per part.
// Pattern letters: `x` full hit, `o` soft hit, anything else is a rest.
struct Song {
    std::string_view id;
    double bpm = 120.0;
    int bars = 16;
    int root = 48; // MIDI note of the scale's first degree
    bool minor = false;
    std::array<int, 4> chords{};   // Scale degrees, one per bar
    bool sevenths = false;
    double swing = 0.0;            // Delay of every second sixteenth, in sixteenths
    std::string_view kick, snare, hat, extra;
    Drum kickSound = Drum::Kick;
    Drum snareSound = Drum::Snare;
    Drum hatSound = Drum::Hat;
    Drum extraSound = Drum::Shaker;
    std::string_view bass;         // Sixteenths; `x` root, `5` fifth, `8` octave
    Voice bassVoice;
    Voice padVoice;                // Level 0 leaves the part out
    std::string_view arp;          // Sixteenths; digits pick chord notes, 0 is the root
    Voice arpVoice;
    std::string_view melody;       // Two bars of eighths; digits are scale steps, `-` rests
    Voice melodyVoice;
    float room = 0.15f;
    float roomSeconds = 1.4f;
    float echo = 0.0f;
    float pump = 0.0f;             // How far other parts dip on every beat
};

[[nodiscard]] int scaleNote(const Song& s, int degree) {
    constexpr std::array<int, 7> kMajor{0, 2, 4, 5, 7, 9, 11};
    constexpr std::array<int, 7> kMinor{0, 2, 3, 5, 7, 8, 10};
    const int octave = degree >= 0 ? degree / 7 : -((6 - degree) / 7);
    const auto step = static_cast<std::size_t>(degree - octave * 7);
    return s.root + 12 * octave + (s.minor ? kMinor : kMajor)[step];
}

constexpr Voice kPluckBass{.timbre = Timbre::Saw, .attack = 0.004, .decay = 0.35, .release = 0.05,
                           .detune = 0.0, .bright = 0.7f, .darken = 0.08, .level = 0.42f};
constexpr Voice kSubBass{.timbre = Timbre::Soft, .attack = 0.01, .decay = 0.9, .release = 0.08,
                         .detune = 0.0, .bright = 0.6f, .darken = 0.2, .level = 0.5f};
constexpr Voice kWarmPad{.timbre = Timbre::Saw, .attack = 0.35, .decay = 0.0, .release = 0.5,
                         .detune = 14.0, .bright = 0.35f, .darken = 0.0, .level = 0.10f, .pan = 0.0f,
                         .spread = 0.8f};
constexpr Voice kSoftPad{.timbre = Timbre::Soft, .attack = 0.7, .decay = 0.0, .release = 0.9,
                         .detune = 10.0, .bright = 0.8f, .darken = 0.0, .level = 0.14f, .pan = 0.0f,
                         .spread = 0.9f};
constexpr Voice kKeys{.timbre = Timbre::Keys, .attack = 0.004, .decay = 0.7, .release = 0.12,
                      .detune = 4.0, .bright = 0.9f, .darken = 0.3, .level = 0.2f, .pan = 0.0f,
                      .spread = 0.4f};
constexpr Voice kPluck{.timbre = Timbre::Saw, .attack = 0.002, .decay = 0.2, .release = 0.05,
                       .detune = 6.0, .bright = 0.9f, .darken = 0.06, .level = 0.16f, .pan = 0.15f,
                       .spread = 0.5f};
constexpr Voice kBellVoice{.timbre = Timbre::Bell, .attack = 0.002, .decay = 0.6, .release = 0.2,
                           .detune = 3.0, .bright = 0.8f, .darken = 0.15, .level = 0.13f, .pan = -0.15f,
                           .spread = 0.4f};
constexpr Voice kLead{.timbre = Timbre::Square, .attack = 0.02, .decay = 1.2, .release = 0.12,
                      .detune = 9.0, .bright = 0.6f, .darken = 0.5, .level = 0.12f, .pan = 0.1f,
                      .spread = 0.5f};
constexpr Voice kNone{.level = 0.0f};

constexpr Song kSongs[] = {
    {.id = "music_bright_start", .bpm = 112, .root = 48, .chords = {0, 4, 5, 3},
     .kick = "x...x...x...x...", .snare = "....x.......x...", .hat = "..x...x...x...x.",
     .extra = "o.o.o.o.o.o.o.o.", .snareSound = Drum::Clap, .bass = "x..x..x.x..x..x.",
     .bassVoice = kPluckBass, .padVoice = kWarmPad, .arp = "0.1.2.1.0.1.2.3.", .arpVoice = kPluck,
     .melody = "4-5-7---5-4-2---", .melodyVoice = kBellVoice, .echo = 0.25f, .pump = 0.35f},
    {.id = "music_easy_afternoon", .bpm = 82, .root = 53, .chords = {3, 2, 1, 0}, .sevenths = true,
     .swing = 0.3, .kick = "x......x..x.....", .snare = "....x.......x..o", .hat = "x.x.x.x.x.x.x.x.",
     .kickSound = Drum::SoftKick, .snareSound = Drum::Rim, .bass = "x.....x...x...5.",
     .bassVoice = kSubBass, .padVoice = kSoftPad, .arp = "0...2...3...1...", .arpVoice = kKeys,
     .melody = "--4-5-2---1-0---", .melodyVoice = kKeys, .room = 0.2f},
    {.id = "music_neon_drive", .bpm = 100, .root = 45, .minor = true, .chords = {0, 5, 2, 6},
     .kick = "x...x...x...x...", .snare = "....x.......x...", .hat = "x.x.x.x.x.x.x.x.",
     .bass = "xx8xxx8xxx8xxx8x", .bassVoice = kPluckBass, .padVoice = kWarmPad,
     .arp = "0123210301232103", .arpVoice = kPluck, .melody = "7---6-4---2-4---",
     .melodyVoice = kLead, .room = 0.22f, .echo = 0.3f, .pump = 0.3f},
    {.id = "music_full_speed", .bpm = 128, .root = 45, .minor = true, .chords = {0, 5, 3, 4},
     .kick = "x...x...x...x...", .snare = "....x.......x...", .hat = "..x...x...x...x.",
     .extra = "xoxoxoxoxoxoxoxo", .snareSound = Drum::Clap, .hatSound = Drum::OpenHat,
     .bass = "..x...x...x...x.", .bassVoice = kPluckBass, .padVoice = kWarmPad,
     .arp = "0.12.0.20.12.03.", .arpVoice = kPluck, .melody = "4-4-7-5-4-2-0---",
     .melodyVoice = kLead, .echo = 0.2f, .pump = 0.6f},
    {.id = "music_quiet_morning", .bpm = 72, .bars = 12, .root = 55, .chords = {0, 5, 3, 4},
     .bass = "x.......5.......", .bassVoice = kSubBass, .padVoice = kSoftPad,
     .arp = "0...1...2...3...", .arpVoice = kKeys, .melody = "4---2---5---4---",
     .melodyVoice = kKeys, .room = 0.4f, .roomSeconds = 2.8f},
    {.id = "music_block_party", .bpm = 92, .root = 43, .minor = true, .chords = {0, 0, 5, 4},
     .swing = 0.2, .kick = "x.....x.x..x....", .snare = "....x.......x...", .hat = "x.xxx.x.x.x.x.xx",
     .bass = "x.....x.8..5....", .bassVoice = kSubBass, .padVoice = kNone,
     .arp = "0..0..2...3.1...", .arpVoice = kKeys, .melody = "0---2-0---4-2---",
     .melodyVoice = kBellVoice},
    {.id = "music_open_road", .bpm = 104, .root = 50, .chords = {0, 3, 5, 4},
     .kick = "x.......x.......", .snare = "....o.......o...", .extra = "x.o.x.o.x.o.x.o.",
     .kickSound = Drum::SoftKick, .snareSound = Drum::Clap, .bass = "x.....x.5.....x.",
     .bassVoice = kSubBass, .padVoice = kSoftPad, .arp = "0.21.23.0.21.23.", .arpVoice = kPluck,
     .melody = "2-4-5---4-2-1---", .melodyVoice = kKeys, .room = 0.25f},
    {.id = "music_rising_hope", .bpm = 84, .root = 45, .minor = true, .chords = {0, 5, 2, 6},
     .kick = "x.......x.......", .extra = "..x..x..x..x..x.", .kickSound = Drum::Tom,
     .extraSound = Drum::Tom, .bass = "x.......x.......", .bassVoice = kSubBass,
     .padVoice = {.timbre = Timbre::Saw, .attack = 0.6, .decay = 0.0, .release = 0.8, .detune = 18.0,
                  .bright = 0.5f, .darken = 0.0, .level = 0.13f, .pan = 0.0f, .spread = 1.0f},
     .arp = "0.1.2.3.2.1.0.1.", .arpVoice = kPluck, .melody = "4-------7---6---",
     .melodyVoice = kLead, .room = 0.45f, .roomSeconds = 3.0f},
    {.id = "music_deep_focus", .bpm = 64, .bars = 10, .root = 48, .chords = {0, 4, 3, 4},
     .bass = "x...............", .bassVoice = kSubBass, .padVoice = kSoftPad,
     .arp = "0.....2.....1...", .arpVoice = kBellVoice, .melody = "", .melodyVoice = kNone,
     .room = 0.55f, .roomSeconds = 3.5f, .echo = 0.35f},
    {.id = "music_happy_hop", .bpm = 120, .root = 48, .chords = {0, 3, 0, 4},
     .kick = "x.......x.......", .snare = "....x.......x...", .extra = "..o...o...o...o.",
     .kickSound = Drum::SoftKick, .snareSound = Drum::Clap, .bass = "x...5...x...5...",
     .bassVoice = kPluckBass, .padVoice = kNone, .arp = "0.12.12.0.12.12.",
     .arpVoice = {.timbre = Timbre::Keys, .attack = 0.002, .decay = 0.16, .release = 0.04,
                  .detune = 3.0, .bright = 1.0f, .darken = 0.08, .level = 0.2f, .pan = 0.1f, .spread = 0.3f},
     .melody = "4-2-4-5-4-2-1-0-", .melodyVoice = kBellVoice},
    {.id = "music_closing_in", .bpm = 96, .root = 41, .minor = true, .chords = {0, 0, 1, 0},
     .kick = "x.........x.....", .extra = "x..x..x..x..x.x.", .kickSound = Drum::Tom,
     .extraSound = Drum::Rim, .bass = "x.x.x.x.x.x.x.x.", .bassVoice = kPluckBass,
     .padVoice = kWarmPad, .arp = "0...0...1...0...", .arpVoice = kBellVoice, .melody = "",
     .melodyVoice = kNone, .room = 0.35f, .roomSeconds = 2.4f, .echo = 0.3f},
    {.id = "music_after_dark", .bpm = 140, .root = 42, .minor = true, .chords = {0, 5, 3, 4},
     .kick = "x.....x.........", .snare = "........x.......", .hat = "x.x.x.xxx.x.xxxx",
     .snareSound = Drum::Clap, .bass = "x.....x.....8...", .bassVoice = kSubBass,
     .padVoice = kSoftPad, .arp = "0.....2...1.....", .arpVoice = kBellVoice,
     .melody = "4---5---2-------", .melodyVoice = kBellVoice, .room = 0.3f, .echo = 0.25f},
    {.id = "music_first_dance", .bpm = 72, .bars = 12, .root = 53, .chords = {0, 4, 5, 3},
     .extra = "o...o...o...o...", .bass = "x.......5.......", .bassVoice = kSubBass, .padVoice = kSoftPad,
     .arp = "0.1.2.3.2.1.2.1.", .arpVoice = kKeys, .melody = "4-5-4-2-1---2---", .melodyVoice = kBellVoice,
     .room = 0.42f, .roomSeconds = 2.8f},
    {.id = "music_party_balloons", .bpm = 126, .root = 50, .chords = {0, 5, 3, 4},
     .kick = "x...x...x...x...", .snare = "....x.......x...", .hat = "..x...x...x...x.",
     .extra = "o.oo.oo.o.oo.oo.", .snareSound = Drum::Clap, .hatSound = Drum::OpenHat, .bass = "x..x..x.8..x..5.",
     .bassVoice = kPluckBass, .padVoice = kNone, .arp = "0.2.1.2.3.2.1.2.", .arpVoice = kPluck,
     .melody = "4-4-5-7-5-4-2-4-", .melodyVoice = kBellVoice, .echo = 0.15f, .pump = 0.3f},
    {.id = "music_clear_vision", .bpm = 108, .root = 50, .chords = {0, 3, 4, 3},
     .kick = "x.......x.......", .snare = "....o.......o...", .hat = "x.x.x.x.x.x.x.x.",
     .kickSound = Drum::SoftKick, .snareSound = Drum::Rim, .bass = "x.x.x.x.x.x.x.x.", .bassVoice = kSubBass,
     .padVoice = kWarmPad, .arp = "0.2.1.2.0.2.1.3.", .arpVoice = kPluck, .melody = "7---5---4---2---",
     .melodyVoice = kKeys, .room = 0.25f, .echo = 0.3f, .pump = 0.2f},
    {.id = "music_trend_alert", .bpm = 130, .root = 43, .minor = true, .chords = {0, 3, 5, 4},
     .kick = "x...x...x...x...", .snare = "....x.......x..x", .hat = "x.x.x.x.x.xxx.x.",
     .extra = "..x..x....x..x..", .snareSound = Drum::Clap, .extraSound = Drum::Rim, .bass = "x.x..x.8x.x..x.5",
     .bassVoice = kPluckBass, .padVoice = kNone, .arp = "0..2..1.0..2..3.", .arpVoice = kPluck,
     .melody = "0-0-2-4---2-0---", .melodyVoice = kLead, .echo = 0.18f, .pump = 0.55f},
    {.id = "music_photo_album", .bpm = 90, .root = 48, .chords = {0, 2, 3, 4},
     .kick = "x.......x.......", .extra = "..o...o...o...o.", .kickSound = Drum::SoftKick,
     .bass = "x.......x...5...", .bassVoice = kSubBass, .padVoice = kSoftPad, .arp = "0.2.3.2.0.2.3.2.",
     .arpVoice = kKeys, .melody = "2-4---5-4-2---1-", .melodyVoice = kBellVoice, .room = 0.35f, .roomSeconds = 2.2f},
    {.id = "music_rainy_window", .bpm = 76, .root = 50, .minor = true, .chords = {3, 6, 2, 0}, .sevenths = true,
     .swing = 0.34, .kick = "x.....x...x.....", .snare = "....x.......x...", .hat = "x.xox.x.x.xox.x.",
     .kickSound = Drum::SoftKick, .snareSound = Drum::Rim, .bass = "x.....x...5.....", .bassVoice = kSubBass,
     .padVoice = kSoftPad, .arp = "..0...2...1...3.", .arpVoice = kKeys, .melody = "4---2-1---0-----",
     .melodyVoice = kKeys, .room = 0.28f, .echo = 0.15f},
    {.id = "music_last_summit", .bpm = 90, .root = 40, .minor = true, .chords = {0, 5, 2, 6},
     .kick = "x.....x.x.....x.", .snare = "....x.......x.xx", .extra = "x.xxx.xxx.xxx.xx",
     .kickSound = Drum::Tom, .extraSound = Drum::Rim, .bass = "x.xxx.xxx.xxx.xx", .bassVoice = kPluckBass,
     .padVoice = {.timbre = Timbre::Saw, .attack = 0.25, .decay = 0.0, .release = 0.6, .detune = 20.0,
                  .bright = 0.7f, .darken = 0.0, .level = 0.15f, .pan = 0.0f, .spread = 1.0f},
     .arp = "0.0.1.0.2.0.1.0.", .arpVoice = kPluck, .melody = "7---9---8---4---", .melodyVoice = kLead,
     .room = 0.5f, .roomSeconds = 3.2f},
    {.id = "music_island_time", .bpm = 106, .root = 55, .chords = {0, 4, 5, 3}, .swing = 0.1,
     .kick = "x..x..x.x..x..x.", .snare = "....x.......x...", .hat = "..x...x...x...x.",
     .extra = "o.o.o.o.o.o.o.o.", .kickSound = Drum::SoftKick, .snareSound = Drum::Rim, .bass = "x..x..5.x..x..8.",
     .bassVoice = kSubBass, .padVoice = kSoftPad, .arp = "0..1..2.0..1..3.", .arpVoice = kBellVoice,
     .melody = "4-5-4-2---4-2-1-", .melodyVoice = kPluck, .room = 0.24f, .echo = 0.2f},
};

[[nodiscard]] constexpr double songSeconds(const Song& s) {
    return s.bars * kBeatsPerBar * 60.0 / s.bpm;
}

[[nodiscard]] std::vector<float> renderSong(const Song& s, const std::stop_token& stop) {
    const double beat = 60.0 / s.bpm;
    const double step = beat / 4.0;
    // Whole frames per beat, so repeats of the file stay on the beat
    Canvas drums(songSeconds(s), true);
    Canvas parts(songSeconds(s), true);
    const auto stepTime = [&](int bar, int i) {
        return (bar * 16 + i + (i % 2 == 1 ? s.swing : 0.0)) * step;
    };
    const auto hitLevel = [](std::string_view pattern, int i) {
        const char c = pattern.empty() ? '.' : pattern[static_cast<std::size_t>(i) % pattern.size()];
        return c == 'x' ? 1.0f : c == 'o' ? 0.55f : 0.0f;
    };
    for (int bar = 0; bar < s.bars; ++bar) {
        if (stop.stop_requested()) {
            return {};
        }
        // Parts come in one after another: chords first, then drums, then the melody
        const bool withDrums = bar >= 2;
        const bool withHats = bar >= 4;
        const bool withMelody = bar >= s.bars / 2 || (bar >= 4 && bar % 8 < 4);
        const bool lastBar = bar == s.bars - 1;
        const int degree = s.chords[static_cast<std::size_t>(bar) % s.chords.size()];
        const double barStart = bar * kBeatsPerBar * beat;

        std::array<int, 4> chord{};
        for (int n = 0; n < 4; ++n) {
            const int up = n < 3 ? n * 2 : (s.sevenths ? 6 : 7);
            chord[static_cast<std::size_t>(n)] = scaleNote(s, degree + up);
        }
        // Keep chords near the middle of the keyboard whatever the degree
        const int shift = chord[0] > s.root + 7 ? -12 : 0;

        if (s.padVoice.level > 0.0f) {
            for (const int note : chord) {
                playNote(parts, barStart, kBeatsPerBar * beat, noteHz(note + shift + 12), s.padVoice);
            }
        }
        for (int i = 0; i < 16; ++i) {
            const double at = stepTime(bar, i);
            const float accent = i % 4 == 0 ? 1.0f : 0.85f;
            if (withDrums) {
                const bool fill = lastBar && i >= 12;
                if (const float l = hitLevel(s.kick, i); l > 0.0f && !fill) {
                    playDrum(drums, at, s.kickSound, 0.8f * l);
                }
                if (const float l = hitLevel(s.snare, i); l > 0.0f || (fill && !s.snare.empty())) {
                    playDrum(drums, at, s.snareSound, 0.5f * std::max(l, fill ? 0.35f + 0.1f * (i - 12) : 0.0f));
                }
            }
            if (withHats) {
                if (const float l = hitLevel(s.hat, i); l > 0.0f) {
                    playDrum(drums, at, s.hatSound, 0.35f * l * accent, 0.2f);
                }
                if (const float l = hitLevel(s.extra, i); l > 0.0f) {
                    playDrum(drums, at, s.extraSound, 0.3f * l * accent, -0.25f);
                }
            }
            if (const char c = s.bass.empty() ? '.' : s.bass[static_cast<std::size_t>(i)]; c != '.') {
                const int note = scaleNote(s, degree) + shift - 12 + (c == '5' ? 7 : c == '8' ? 12 : 0);
                playNote(parts, at, step * 1.8, noteHz(note), s.bassVoice);
            }
            if (const char c = s.arp.empty() ? '.' : s.arp[static_cast<std::size_t>(i)]; c != '.') {
                Voice v = s.arpVoice;
                v.level *= accent;
                playNote(parts, at, step * 1.5,
                         noteHz(chord[static_cast<std::size_t>(c - '0') % 4U] + shift + 12), v);
            }
        }
        if (withMelody && !s.melody.empty()) {
            const int half = bar % 2 == 0 ? 0 : 8;
            for (int i = 0; i < 8; ++i) {
                const char c = s.melody[static_cast<std::size_t>(half + i) % s.melody.size()];
                if (c != '-') {
                    playNote(parts, barStart + i * beat / 2.0, beat * 0.9,
                             noteHz(scaleNote(s, c - '0') + 24), s.melodyVoice);
                }
            }
        }
        if (bar == 4 && !s.hat.empty()) {
            playDrum(drums, barStart, Drum::Crash, 0.35f, 0.1f);
        }
    }
    if (s.echo > 0.0f) {
        addDelay(parts, beat * 0.75, 0.45f, s.echo);
    }
    addReverb(parts, s.room * 1.6f, s.roomSeconds);
    addReverb(drums, s.room * 0.35f, 0.7f);
    const std::size_t n = parts.frames();
    for (std::size_t i = 0; i < n; ++i) {
        const double inBeat = std::fmod(static_cast<double>(i) / kRate, beat) / beat;
        const float dip = 1.0f - s.pump * static_cast<float>(std::pow(1.0 - inBeat, 2.5));
        parts.samples[i * 2U] = parts.samples[i * 2U] * dip + drums.samples[i * 2U];
        parts.samples[i * 2U + 1U] = parts.samples[i * 2U + 1U] * dip + drums.samples[i * 2U + 1U];
    }
    finish(parts, 0.89f, 1.3f);
    return std::move(parts.samples);
}

// ---- Sound effects --------------------------------------------------------------------------

// Fills a canvas from a function of time that returns one mono sample.
void paint(Canvas& c, const std::function<float(double)>& sample, double panFrom = 0.0, double panTo = 0.0) {
    const std::size_t n = c.frames();
    for (std::size_t i = 0; i < n; ++i) {
        const float x = sample(static_cast<double>(i) / kRate);
        const auto pan = static_cast<float>(
            panFrom + (panTo - panFrom) * static_cast<double>(i) / static_cast<double>(n));
        c.add(static_cast<std::int64_t>(i), x * (1.0f - std::max(0.0f, pan)),
              x * (1.0f + std::min(0.0f, pan)));
    }
}

[[nodiscard]] double hump(double t, double length, double peakAt) {
    return t < peakAt ? std::pow(t / peakAt, 2.0)
                      : std::pow(std::max(0.0, 1.0 - (t - peakAt) / (length - peakAt)), 1.6);
}

void whoosh(Canvas& c, double length, double from, double top, float damping) {
    Noise noise(3);
    StateFilter f;
    paint(c, [&](double t) {
        const double e = hump(t, length, length * 0.55);
        return static_cast<float>(e) *
               f.run(noise.next(), static_cast<float>(from + (top - from) * e), damping).band;
    }, -0.7, 0.7);
}

// Continuous weather-like noise that repeats without a seam: the end is blended into the start.
void ambience(Canvas& c, const std::function<float(double, std::size_t)>& sample) {
    const std::size_t n = c.frames();
    const std::size_t blend = static_cast<std::size_t>(kRate);
    std::vector<float> extra(blend * 2U);
    for (std::size_t i = 0; i < n + blend; ++i) {
        for (std::size_t ch = 0; ch < 2U; ++ch) {
            const float x = sample(static_cast<double>(i) / kRate, ch);
            if (i < n) {
                c.samples[i * 2U + ch] = x;
            } else {
                extra[(i - n) * 2U + ch] = x;
            }
        }
    }
    for (std::size_t i = 0; i < blend; ++i) {
        const float in = std::sqrt(static_cast<float>(i) / static_cast<float>(blend));
        const float out = std::sqrt(1.0f - static_cast<float>(i) / static_cast<float>(blend));
        for (std::size_t ch = 0; ch < 2U; ++ch) {
            c.samples[i * 2U + ch] = c.samples[i * 2U + ch] * in + extra[i * 2U + ch] * out;
        }
    }
    c.wraps = true;
}

struct Effect {
    SoundLibraryItem item;
    void (*render)(Canvas&);
};

constexpr double kTau = 2.0 * std::numbers::pi;

[[nodiscard]] float decay(double t, double seconds) {
    return static_cast<float>(std::exp(-t / seconds));
}

constexpr Voice kChime{.timbre = Timbre::Bell, .attack = 0.002, .decay = 0.35, .release = 0.2,
                       .detune = 2.0, .bright = 0.6f, .darken = 0.12, .level = 0.4f, .pan = 0.0f, .spread = 0.3f};

const Effect kEffects[] = {
    {{"sfx_whoosh_fast", "Fast Whoosh", SoundKind::Effect, "Transitions", "Quick pass-by for hard cuts", 0.5},
     [](Canvas& c) { whoosh(c, 0.5, 300.0, 3800.0, 0.5f); }},
    {{"sfx_whoosh_slow", "Slow Whoosh", SoundKind::Effect, "Transitions", "Long soft pass-by", 1.4},
     [](Canvas& c) { whoosh(c, 1.4, 150.0, 1700.0, 0.6f); }},
    {{"sfx_swish", "Swish", SoundKind::Effect, "Transitions", "Short airy flick for text", 0.25},
     [](Canvas& c) { whoosh(c, 0.25, 1500.0, 7000.0, 0.8f); }},
    {{"sfx_riser", "Riser", SoundKind::Effect, "Transitions", "Builds tension into a cut", 3.0},
     [](Canvas& c) {
         Noise noise(5);
         StateFilter f;
         double phase = 0.0;
         paint(c, [&](double t) {
             const double u = t / 3.0;
             phase += 110.0 * std::exp2(2.5 * u) / kRate;
             const double saw = 2.0 * (phase - std::floor(phase)) - 1.0;
             const auto x = static_cast<float>(0.35 * saw) + 0.6f * noise.next();
             return static_cast<float>(u * u) * f.run(x, static_cast<float>(300.0 + 6000.0 * u * u), 0.6f).low;
         });
         addReverb(c, 0.4f, 1.0f);
     }},
    {{"sfx_downer", "Downer", SoundKind::Effect, "Transitions", "Power-down slide", 1.8},
     [](Canvas& c) {
         double phase = 0.0;
         paint(c, [&](double t) {
             phase += (50.0 + 500.0 * std::exp(-t / 0.5)) / kRate;
             return static_cast<float>(std::sin(kTau * phase) + 0.3 * std::sin(2.0 * kTau * phase)) * decay(t, 0.7);
         });
         addReverb(c, 0.4f, 1.2f);
     }},
    {{"sfx_impact_deep", "Deep Impact", SoundKind::Effect, "Impacts", "Low cinematic hit with a tail", 2.5},
     [](Canvas& c) {
         playDrum(c, 0.0, Drum::Kick, 1.0f);
         double phase = 0.0;
         paint(c, [&](double t) {
             phase += (38.0 + 60.0 * std::exp(-t / 0.08)) / kRate;
             return static_cast<float>(std::sin(kTau * phase)) * decay(t, 0.6);
         });
         playDrum(c, 0.0, Drum::Crash, 0.25f);
         addReverb(c, 0.9f, 2.2f);
     }},
    {{"sfx_hit", "Punch Hit", SoundKind::Effect, "Impacts", "Tight hit for beats and jokes", 0.5},
     [](Canvas& c) {
         playDrum(c, 0.0, Drum::Kick, 0.9f);
         playDrum(c, 0.0, Drum::Snare, 0.8f);
         addReverb(c, 0.2f, 0.4f);
     }},
    {{"sfx_drum_roll", "Drum Roll", SoundKind::Effect, "Impacts", "Snare roll and final hit", 2.6},
     [](Canvas& c) {
         for (int i = 0; i < 44; ++i) {
             playDrum(c, i * 0.045, Drum::Snare, 0.18f + 0.010f * static_cast<float>(i), i % 2 == 0 ? 0.1f : -0.1f);
         }
         playDrum(c, 1.98, Drum::Kick, 1.0f);
         playDrum(c, 1.98, Drum::Snare, 1.0f);
         playDrum(c, 1.98, Drum::Crash, 0.7f);
     }},
    {{"sfx_pop", "Pop", SoundKind::Effect, "Interface", "Bubble pop for stickers and text", 0.15},
     [](Canvas& c) {
         double phase = 0.0;
         paint(c, [&](double t) {
             phase += (350.0 + 900.0 * std::min(1.0, t / 0.05)) / kRate;
             return static_cast<float>(std::sin(kTau * phase)) * decay(t, 0.025);
         });
     }},
    {{"sfx_click", "Click", SoundKind::Effect, "Interface", "Dry button click", 0.08},
     [](Canvas& c) { playDrum(c, 0.0, Drum::Rim, 1.0f); }},
    {{"sfx_typing", "Typing", SoundKind::Effect, "Interface", "Keyboard typing for typewriter titles", 2.0},
     [](Canvas& c) {
         Noise noise(11);
         for (double t = 0.02; t < 1.9; t += 0.09 + 0.05 * std::abs(noise.next())) {
             playDrum(c, t, Drum::Rim, 0.5f + 0.3f * std::abs(noise.next()), 0.3f * noise.next());
             playDrum(c, t + 0.006, Drum::Hat, 0.5f);
         }
     }},
    {{"sfx_shutter", "Camera Shutter", SoundKind::Effect, "Interface", "Photo click for freeze frames", 0.35},
     [](Canvas& c) {
         playDrum(c, 0.0, Drum::Rim, 0.8f);
         playDrum(c, 0.004, Drum::Snare, 0.35f);
         playDrum(c, 0.11, Drum::Rim, 0.6f);
         playDrum(c, 0.115, Drum::Snare, 0.45f);
     }},
    {{"sfx_ding", "Ding", SoundKind::Effect, "Alerts", "Single clear bell", 1.5},
     [](Canvas& c) { playNote(c, 0.0, 1.2, noteHz(88), {.timbre = Timbre::Bell, .attack = 0.001, .decay = 0.45,
                                                       .release = 0.25, .detune = 1.0, .bright = 0.8f, .darken = 0.15,
                                                       .level = 0.6f}); addReverb(c, 0.2f, 1.0f); }},
    {{"sfx_success", "Success", SoundKind::Effect, "Alerts", "Rising chime for good news", 1.2},
     [](Canvas& c) {
         const int notes[] = {72, 76, 79, 84};
         for (int i = 0; i < 4; ++i) {
             playNote(c, i * 0.09, 0.5, noteHz(notes[i]), kChime);
         }
         addReverb(c, 0.25f, 0.9f);
     }},
    {{"sfx_error", "Error", SoundKind::Effect, "Alerts", "Wrong-answer buzz", 0.6},
     [](Canvas& c) {
         const Voice buzz{.timbre = Timbre::Saw, .attack = 0.004, .decay = 0.0, .release = 0.03, .detune = 20.0,
                          .bright = 0.9f, .darken = 0.0, .level = 0.5f};
         playNote(c, 0.0, 0.2, noteHz(45), buzz);
         playNote(c, 0.26, 0.28, noteHz(41), buzz);
     }},
    {{"sfx_notification", "Notification", SoundKind::Effect, "Alerts", "Two-note message tone", 0.8},
     [](Canvas& c) {
         playNote(c, 0.0, 0.12, noteHz(79), kChime);
         playNote(c, 0.13, 0.4, noteHz(86), kChime);
     }},
    {{"sfx_countdown", "Countdown", SoundKind::Effect, "Alerts", "Three beeps and a long one", 4.0},
     [](Canvas& c) {
         const Voice beep{.timbre = Timbre::Sine, .attack = 0.003, .decay = 0.0, .release = 0.02, .detune = 0.0,
                          .level = 0.5f};
         for (int i = 0; i < 4; ++i) {
             playNote(c, i, i < 3 ? 0.12 : 0.7, i < 3 ? 880.0 : 1320.0, beep);
         }
     }},
    {{"sfx_coin", "Coin", SoundKind::Effect, "Fun", "Game pick-up", 0.6},
     [](Canvas& c) {
         const Voice v{.timbre = Timbre::Square, .attack = 0.001, .decay = 0.22, .release = 0.05, .detune = 0.0,
                       .bright = 0.8f, .darken = 0.0, .level = 0.4f};
         playNote(c, 0.0, 0.07, noteHz(83), v);
         playNote(c, 0.07, 0.45, noteHz(88), v);
     }},
    {{"sfx_laser", "Laser", SoundKind::Effect, "Fun", "Arcade zap", 0.4},
     [](Canvas& c) {
         double phase = 0.0;
         paint(c, [&](double t) {
             phase += (180.0 + 2400.0 * std::exp(-t / 0.07)) / kRate;
             return (phase - std::floor(phase) < 0.5 ? 0.7f : -0.7f) * decay(t, 0.12);
         });
     }},
    {{"sfx_boing", "Boing", SoundKind::Effect, "Fun", "Cartoon spring", 0.9},
     [](Canvas& c) {
         double phase = 0.0;
         paint(c, [&](double t) {
             phase += (170.0 + 120.0 * t + 70.0 * std::sin(kTau * 13.0 * t) * std::exp(-t / 0.4)) / kRate;
             return static_cast<float>(std::sin(kTau * phase) + 0.4 * std::sin(3.0 * kTau * phase)) * decay(t, 0.28);
         });
     }},
    {{"sfx_glitch", "Glitch", SoundKind::Effect, "Fun", "Digital stutter for glitch effects", 0.7},
     [](Canvas& c) {
         Noise noise(23);
         float held = 0.0f;
         std::int64_t next = 0;
         double hz = 400.0;
         bool on = true;
         std::int64_t i = 0;
         paint(c, [&](double t) {
             if (i++ >= next) {
                 next = i + 900 + static_cast<std::int64_t>(2200.0f * std::abs(noise.next()));
                 hz = 80.0 + 3000.0 * std::abs(noise.next());
                 on = noise.next() > -0.4f;
             }
             if (i % 7 == 0) {
                 held = 0.5f * noise.next() + (std::sin(kTau * hz * t) > 0.0 ? 0.5f : -0.5f);
             }
             return on ? held : 0.0f;
         });
     }},
    {{"sfx_heartbeat", "Heartbeat", SoundKind::Effect, "Tension", "Slow pulse, repeats cleanly", 4.0},
     [](Canvas& c) {
         for (int i = 0; i < 4; ++i) {
             playDrum(c, i, Drum::SoftKick, 1.0f);
             playDrum(c, i + 0.24, Drum::SoftKick, 0.7f);
         }
     }},
    {{"sfx_clock", "Ticking Clock", SoundKind::Effect, "Tension", "Tick and tock, repeats cleanly", 4.0},
     [](Canvas& c) {
         for (int i = 0; i < 4; ++i) {
             playDrum(c, i, Drum::Rim, 0.9f);
             playDrum(c, i + 0.5, Drum::Rim, 0.55f, 0.1f);
         }
         addReverb(c, 0.15f, 0.5f);
     }},
    {{"sfx_rain", "Rain", SoundKind::Effect, "Ambience", "Steady rain, repeats cleanly", 12.0},
     [](Canvas& c) {
         std::array<Noise, 2> noise{Noise(31), Noise(37)};
         std::array<StateFilter, 2> f{};
         std::array<float, 2> drop{};
         ambience(c, [&, i = std::size_t{0}](double, std::size_t ch) mutable {
             const float n = noise[ch].next();
             if (++i % 97U == 0U && noise[ch].next() > 0.86f) {
                 drop[ch] = 1.0f;
             }
             drop[ch] *= 0.997f;
             return 0.35f * f[ch].run(n, 2600.0f, 1.2f).high + 0.8f * drop[ch] * n;
         });
     }},
    {{"sfx_wind", "Wind", SoundKind::Effect, "Ambience", "Gusting wind, repeats cleanly", 12.0},
     [](Canvas& c) {
         std::array<Noise, 2> noise{Noise(41), Noise(43)};
         std::array<StateFilter, 2> f{};
         ambience(c, [&](double t, std::size_t ch) {
             const double gust = 0.5 + 0.3 * std::sin(kTau * t / 6.0 + 0.4 * static_cast<double>(ch)) +
                                 0.2 * std::sin(kTau * t / 2.4);
             return static_cast<float>(0.4 + gust) *
                    f[ch].run(noise[ch].next(), static_cast<float>(220.0 + 520.0 * gust), 0.25f).band;
         });
     }},
    {{"sfx_waves", "Ocean Waves", SoundKind::Effect, "Ambience", "Waves on a beach, repeats cleanly", 16.0},
     [](Canvas& c) {
         std::array<Noise, 2> noise{Noise(47), Noise(53)};
         std::array<StateFilter, 2> f{};
         ambience(c, [&](double t, std::size_t ch) {
             const double u = std::fmod(t + 0.25 * static_cast<double>(ch), 8.0) / 8.0;
             const double swell = std::pow(std::sin(std::numbers::pi * u), 3.0);
             return static_cast<float>(0.12 + swell) *
                    f[ch].run(noise[ch].next(), static_cast<float>(400.0 + 2600.0 * swell), 1.1f).low;
         });
     }},
    {{"sfx_reverse", "Reverse Swell", SoundKind::Effect, "Transitions", "Cymbal played backwards into a cut", 1.6},
     [](Canvas& c) {
         Noise noise(59);
         StateFilter f;
         paint(c, [&](double t) {
             const double u = t / 1.6;
             const double end = std::min(1.0, (1.6 - t) / 0.02);
             return static_cast<float>(std::pow(u, 3.0) * end) *
                    f.run(noise.next(), static_cast<float>(3000.0 + 5000.0 * u), 0.9f).high;
         });
     }},
    {{"sfx_tape_stop", "Tape Stop", SoundKind::Effect, "Transitions", "Music grinding to a halt", 1.1},
     [](Canvas& c) {
         double phase = 0.0;
         paint(c, [&](double t) {
             const double u = std::max(0.0, 1.0 - t / 1.0);
             phase += 330.0 * u * u / kRate;
             const double tone = std::sin(kTau * phase) + 0.5 * std::sin(1.5 * kTau * phase) + 0.35 * std::sin(2.52 * kTau * phase);
             return static_cast<float>(tone * std::min(1.0, u * 6.0));
         });
     }},
    {{"sfx_scratch", "Record Scratch", SoundKind::Effect, "Fun", "Vinyl stop for a surprise", 0.7},
     [](Canvas& c) {
         Noise noise(61);
         StateFilter f;
         paint(c, [&](double t) {
             const double move = std::abs(std::sin(kTau * 2.4 * t)) * std::exp(-t / 0.35);
             return static_cast<float>(move) * f.run(noise.next(), static_cast<float>(500.0 + 4200.0 * move), 0.22f).band;
         });
     }},
    {{"sfx_sub_drop", "Sub Drop", SoundKind::Effect, "Impacts", "Deep falling bass for reveals", 2.0},
     [](Canvas& c) {
         double phase = 0.0;
         paint(c, [&](double t) {
             phase += (30.0 + 75.0 * std::exp(-t / 0.5)) / kRate;
             return static_cast<float>(std::sin(kTau * phase) + 0.2 * std::sin(2.0 * kTau * phase)) *
                    static_cast<float>(std::min(1.0, t / 0.01)) * decay(t, 0.75);
         });
     }},
    {{"sfx_firework", "Firework", SoundKind::Effect, "Celebration", "Whistle, bang and crackle", 3.2},
     [](Canvas& c) {
         Noise noise(67);
         StateFilter f;
         double phase = 0.0;
         float spark = 0.0f;
         paint(c, [&](double t) {
             if (t < 0.9) {
                 phase += (900.0 + 1300.0 * t + 40.0 * std::sin(kTau * 9.0 * t)) / kRate;
                 return static_cast<float>(0.16 * std::sin(kTau * phase) * std::min(1.0, t * 4.0));
             }
             const double b = t - 0.9;
             const float n = noise.next();
             if (b > 0.35 && noise.next() > 0.9985f - 0.0010f * decay(b, 1.0)) {
                 spark = 1.0f;
             }
             spark *= 0.985f;
             return 1.5f * decay(b, 0.28) * f.run(n, static_cast<float>(180.0 + 1800.0 * std::exp(-b / 0.08)), 0.8f).low +
                    0.5f * spark * n * decay(b, 1.1);
         });
         addReverb(c, 0.5f, 1.8f);
     }},
    {{"sfx_applause", "Applause", SoundKind::Effect, "Celebration", "A room full of clapping hands", 4.0},
     [](Canvas& c) {
         Noise noise(71);
         for (int person = 0; person < 26; ++person) {
             const double pace = 0.17 + 0.07 * std::abs(noise.next());
             const float side = 0.8f * noise.next();
             for (double t = 0.25 * std::abs(noise.next()); t < 3.6; t += pace * (1.0 + 0.12 * noise.next())) {
                 const double fade = std::min({1.0, t / 0.4 + 0.3, (3.8 - t) / 1.4});
                 playDrum(c, t, Drum::Clap, static_cast<float>(0.16 * fade) * (0.7f + 0.3f * std::abs(noise.next())), side);
             }
         }
         addReverb(c, 0.3f, 1.0f);
     }},
    {{"sfx_party_horn", "Party Horn", SoundKind::Effect, "Celebration", "Paper blow-out for birthdays", 0.9},
     [](Canvas& c) {
         double phase = 0.0;
         paint(c, [&](double t) {
             phase += (330.0 + 90.0 * std::min(1.0, t / 0.08) + 9.0 * std::sin(kTau * 26.0 * t)) / kRate;
             double reed = 0.0;
             for (int k = 1; k <= 9; ++k) {
                 reed += std::sin(kTau * k * phase) / std::sqrt(static_cast<double>(k));
             }
             const double shape = std::min({1.0, t / 0.02, (0.85 - t) / 0.08});
             return static_cast<float>(0.35 * std::max(0.0, shape) * reed);
         });
         addReverb(c, 0.2f, 0.6f);
     }},
    {{"sfx_wedding_bells", "Wedding Bells", SoundKind::Effect, "Celebration", "Church bells ringing in turn", 5.0},
     [](Canvas& c) {
         const int notes[] = {76, 74, 72, 67, 76, 72, 74, 67};
         for (int i = 0; i < 8; ++i) {
             playNote(c, i * 0.45, 1.4, noteHz(notes[i]), {.timbre = Timbre::Bell, .attack = 0.002, .decay = 1.1,
                                                          .release = 0.4, .detune = 5.0, .bright = 1.0f, .darken = 0.4,
                                                          .level = 0.4f, .pan = i % 2 == 0 ? -0.3f : 0.3f, .spread = 0.4f});
         }
         addReverb(c, 0.7f, 2.6f);
     }},
    {{"sfx_magic", "Magic Sparkle", SoundKind::Effect, "Celebration", "Glittering run of small bells", 1.8},
     [](Canvas& c) {
         const int steps[] = {0, 2, 4, 7, 9};
         for (int i = 0; i < 18; ++i) {
             Voice v = kChime;
             v.level = 0.22f;
             v.pan = 0.7f * static_cast<float>(std::sin(i * 1.9));
             playNote(c, i * 0.055, 0.35, noteHz(84 + 12 * (i / 5) - (i >= 15 ? 12 : 0) + steps[i % 5]), v);
         }
         addReverb(c, 0.5f, 1.6f);
     }},
    {{"sfx_cash", "Cash Register", SoundKind::Effect, "Alerts", "Ka-ching for offers and prices", 1.2},
     [](Canvas& c) {
         playDrum(c, 0.0, Drum::Rim, 0.9f);
         playDrum(c, 0.05, Drum::Snare, 0.4f);
         for (const double at : {0.14, 0.19}) {
             playNote(c, at, 0.8, noteHz(at < 0.15 ? 93 : 98), kChime);
         }
         playDrum(c, 0.16, Drum::Hat, 0.7f);
     }},
    {{"sfx_page_turn", "Page Turn", SoundKind::Effect, "Interface", "Paper sweep for albums and slideshows", 0.6},
     [](Canvas& c) {
         Noise noise(73);
         StateFilter f;
         paint(c, [&](double t) {
             const double e = 0.6 * hump(t, 0.6, 0.18) + std::exp(-std::pow((t - 0.42) / 0.03, 2.0));
             const float rustle = 0.55f + 0.45f * std::abs(noise.next());
             return static_cast<float>(e) * rustle * f.run(noise.next(), static_cast<float>(2200.0 + 2600.0 * t), 0.9f).high;
         }, 0.5, -0.5);
     }},
    {{"sfx_knock", "Door Knock", SoundKind::Effect, "Tension", "Three knocks on wood", 1.1},
     [](Canvas& c) {
         for (int i = 0; i < 3; ++i) {
             playDrum(c, 0.02 + i * 0.24, Drum::Tom, 0.8f);
             playDrum(c, 0.02 + i * 0.24, Drum::Rim, 0.6f);
         }
         addReverb(c, 0.2f, 0.5f);
     }},
    {{"sfx_fireplace", "Fireplace", SoundKind::Effect, "Ambience", "Crackling fire, repeats cleanly", 12.0},
     [](Canvas& c) {
         std::array<Noise, 2> noise{Noise(79), Noise(83)};
         std::array<StateFilter, 2> f{};
         std::array<float, 2> crack{};
         ambience(c, [&](double t, std::size_t ch) {
             const float n = noise[ch].next();
             if (noise[ch].next() > 0.99975f) {
                 crack[ch] = 0.4f + 0.6f * std::abs(noise[ch].next());
             }
             crack[ch] *= 0.985f;
             const auto roar = static_cast<float>(0.10 + 0.04 * std::sin(kTau * t / 4.0));
             return roar * f[ch].run(n, 320.0f, 0.9f).low * 3.0f + crack[ch] * n;
         });
     }},
    {{"sfx_night", "Summer Night", SoundKind::Effect, "Ambience", "Crickets chirping, repeats cleanly", 12.0},
     [](Canvas& c) {
         std::array<Noise, 2> noise{Noise(89), Noise(97)};
         std::array<StateFilter, 2> f{};
         ambience(c, [&](double t, std::size_t ch) {
             double x = 0.0;
             for (int k = 0; k < 3; ++k) { // Three crickets, each with its own pace and pitch
                 const double u = std::fmod(t / (0.75 + 0.25 * k) + 0.3 * k, 1.0);
                 const double chirp = u < 0.35 ? std::pow(std::sin(kTau * 0.5 * std::fmod(u / 0.35 * 4.0, 1.0)), 2.0) : 0.0;
                 const double side = k == 1 ? 0.7 : (k == 0) == (ch == 0U) ? 1.0 : 0.35;
                 x += side * chirp * std::sin(kTau * (4100.0 + 350.0 * k) * t);
             }
             return static_cast<float>(0.18 * x) + 0.05f * f[ch].run(noise[ch].next(), 700.0f, 1.0f).low;
         });
     }},
};

struct SongInfo {
    std::string_view id, name, category, description;
};

constexpr SongInfo kSongInfo[] = {
    {"music_bright_start", "Bright Start", "Uplifting", "Clean, positive drive for intros and business videos"},
    {"music_easy_afternoon", "Easy Afternoon", "Chill", "Laid-back swing with soft keys"},
    {"music_neon_drive", "Neon Drive", "Electronic", "Retro synths over a steady beat"},
    {"music_full_speed", "Full Speed", "Energetic", "Club beat for sport and fast cuts"},
    {"music_quiet_morning", "Quiet Morning", "Calm", "Slow keys and warm pads, no drums"},
    {"music_block_party", "Block Party", "Hip-Hop", "Head-nod groove with deep bass"},
    {"music_open_road", "Open Road", "Uplifting", "Plucked travel tune with hand claps"},
    {"music_rising_hope", "Rising Hope", "Cinematic", "Wide strings-like pads and toms"},
    {"music_deep_focus", "Deep Focus", "Calm", "Sparse ambient bed for talking"},
    {"music_happy_hop", "Happy Hop", "Fun", "Bouncy tune for kids, food and pets"},
    {"music_closing_in", "Closing In", "Cinematic", "Uneasy pulse for suspense"},
    {"music_after_dark", "After Dark", "Hip-Hop", "Half-time beat with bell melody"},
    {"music_first_dance", "First Dance", "Romantic", "Tender keys and bells for weddings and love stories"},
    {"music_photo_album", "Photo Album", "Romantic", "Warm and nostalgic, for slideshows"},
    {"music_party_balloons", "Party Balloons", "Fun", "Cheerful dance tune for birthdays"},
    {"music_clear_vision", "Clear Vision", "Business", "Confident and tidy, for companies and tutorials"},
    {"music_trend_alert", "Trend Alert", "Energetic", "Punchy loop for short vertical videos"},
    {"music_rainy_window", "Rainy Window", "Chill", "Lo-fi keys with a lazy swing"},
    {"music_last_summit", "Last Summit", "Cinematic", "Big drums and pads for trailers"},
    {"music_island_time", "Island Time", "Uplifting", "Sunny groove for holidays and beaches"},
};

[[nodiscard]] const Song* findSong(std::string_view id) noexcept {
    const auto it = std::find_if(std::begin(kSongs), std::end(kSongs), [&](const Song& s) { return s.id == id; });
    return it != std::end(kSongs) ? &*it : nullptr;
}

} // namespace

std::span<const SoundLibraryItem> soundLibrary() noexcept {
    static const std::vector<SoundLibraryItem> kItems = [] {
        std::vector<SoundLibraryItem> all;
        for (const SongInfo& info : kSongInfo) {
            const Song* song = findSong(info.id);
            all.push_back({info.id, info.name, SoundKind::Music, info.category, info.description,
                           songSeconds(*song), song->bpm});
        }
        for (const Effect& e : kEffects) {
            all.push_back(e.item);
        }
        return all;
    }();
    return kItems;
}

const SoundLibraryItem* findSoundLibraryItem(std::string_view id) noexcept {
    for (const SoundLibraryItem& item : soundLibrary()) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

std::vector<float> renderSoundLibraryItem(std::string_view id, std::stop_token stop) {
    if (const Song* song = findSong(id)) {
        return renderSong(*song, stop);
    }
    for (const Effect& e : kEffects) {
        if (e.item.id == id) {
            Canvas canvas(e.item.durationSeconds);
            e.render(canvas);
            finish(canvas, 0.8f, 1.1f);
            return std::move(canvas.samples);
        }
    }
    return {};
}

} // namespace cutpro::audio
