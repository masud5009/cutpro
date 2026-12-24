#include <cutpro/core/model/video_template_catalog.h>

#include <cutpro/core/model/canvas_presets.h>
#include <cutpro/core/model/design_catalog.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/text_preset.h>
#include <cutpro/core/model/transition_catalog.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

namespace cutpro::core {

namespace {

constexpr RectF kFull{0.0f, 0.0f, 1.0f, 1.0f};

[[nodiscard]] constexpr ColorRGBA rgb(unsigned hex, float alpha = 1.0f) noexcept {
    return ColorRGBA{static_cast<float>((hex >> 16U) & 0xFFU) / 255.0f, static_cast<float>((hex >> 8U) & 0xFFU) / 255.0f,
                     static_cast<float>(hex & 0xFFU) / 255.0f, alpha};
}

// Slow camera moves that never show the edge of the picture
enum class Move : std::uint8_t { None, Push, Pull, Left, Right };

struct Shot {
    const char* label;
    double beats;
    const char* transition = nullptr; // Into the next shot; none is a hard cut
    Move move = Move::None;
};

// Layers from bottom to top
enum Layer : int { kBack = 0, kMain = 1, kCells = 2, kPanels = 3, kStickers = 4, kTexts = 5 };

class Builder {
public:
    explicit Builder(const VideoTemplateInfo& info) : info_(info) {
        sequence_.id = SequenceId{"seq_main"};
        sequence_.name = std::string(info.name);
        sequence_.width = info.width;
        sequence_.height = info.height;
        sequence_.aspectLabel = CanvasPresetCatalog::inferAspectLabel(info.width, info.height);
        source_.id = AssetId{"src_template"};
        source_.name = "src_template";
        source_.kind = MediaKind::Video;
        source_.duration = RationalTime{1, kRate30};
        source_.video = VideoStreamInfo{info.width, info.height, kRate30, false, "nv12", "placeholder", ColorSpace::bt709Limited()};
    }

    // Shots one after another, from `start` on; all times are in beats of the music
    void shots(std::initializer_list<Shot> list, double start = 0.0, const RectF& cell = kFull, int layer = kMain) {
        Track& track = trackFor(layer, frame(start), frame(start + 1.0e6));
        std::optional<std::pair<ClipId, const char*>> before;
        double at = start;
        for (const Shot& shot : list) {
            Clip clip = mediaClip(shot, at, cell);
            if (before.has_value() && before->second != nullptr) {
                addTransition(track, before->first, clip, before->second);
            }
            before = std::pair{clip.id, shot.transition};
            track.clips.push_back(std::move(clip));
            at += shot.beats;
        }
    }

    // One picture or clip in a part of the frame
    void cell(const char* label, double start, double beats, const RectF& where, int layer = kCells,
              ClipInOutAnimationType in = ClipInOutAnimationType::Fade) {
        Clip clip = mediaClip(Shot{label, beats}, start, where);
        clip.animation.inAnimation = {in, RationalTime{10, kRate30}, 1.0f};
        put(layer, std::move(clip));
    }

    void text(const char* preset, const char* words, double start, double beats, Vec2 position, float size,
              std::optional<ColorRGBA> color = std::nullopt) {
        const TextPreset* found = TextPresetCatalog::find(preset);
        if (found == nullptr) {
            error_ = std::string("Unknown text preset: ") + preset;
            return;
        }
        Clip clip = makeClipFromTextPreset(*found, ClipId{"text_" + std::to_string(++texts_)}, RationalTime{frame(start), kRate30}, kRate30, 0.0f);
        auto& source = std::get<TextClipSource>(clip.source);
        CaptionStyle& style = source.style;
        const float k = size / std::max(1.0f, style.fontSize);
        source.text = words;
        style.fontSize = size;
        style.letterSpacing *= k;
        style.strokeWidth *= k;
        style.shadow.offsetX *= k;
        style.shadow.offsetY *= k;
        style.shadow.blurRadius *= k;
        style.backgroundBox.paddingX *= k;
        style.backgroundBox.paddingY *= k;
        style.backgroundBox.cornerRadius *= k;
        style.accent.thickness *= k;
        style.accent.gap *= k;
        style.extrusion.depth *= k;
        style.secondaryLine.letterSpacing *= k;
        style.alignment = TextAlignment::Center;
        if (color.has_value()) {
            style.fillColor = *color;
            style.gradient.enabled = false;
        }
        clip.name = std::string(words).substr(0, std::string_view(words).find('\n'));
        clip.duration = RationalTime{frame(start + beats) - frame(start), kRate30};
        const RationalTime longest{std::max<std::int64_t>(1, clip.duration.value() / 3), kRate30};
        for (ClipInOutAnimation* a : {&clip.animation.inAnimation, &clip.animation.outAnimation}) {
            a->duration = std::min(a->duration, longest);
        }
        style.unitAnimation.duration = std::min(style.unitAnimation.duration, RationalTime{std::max<std::int64_t>(1, clip.duration.value() / 2), kRate30});
        clip.transform.position = AnimatableProperty<Vec2>{position};
        put(kTexts, std::move(clip));
    }

    void sticker(const char* id, double start, double beats, Vec2 position, float scale = 1.0f, float rotation = 0.0f) {
        Clip clip;
        clip.id = ClipId{"sticker_" + std::to_string(++stickers_)};
        clip.name = id;
        StickerClipSource source;
        source.stickerId = std::string("builtin:") + id;
        source.loopAnimation = true;
        clip.source = std::move(source);
        clip.transform.position = AnimatableProperty<Vec2>{position};
        clip.transform.scale = AnimatableProperty<Vec2>{Vec2{scale, scale}};
        clip.transform.rotationDegrees = AnimatableProperty<float>{rotation};
        clip.animation.inAnimation = {ClipInOutAnimationType::PopZoom, RationalTime{8, kRate30}, 1.0f};
        clip.animation.outAnimation = {ClipInOutAnimationType::Fade, RationalTime{6, kRate30}, 1.0f};
        time(clip, start, beats);
        put(kStickers, std::move(clip));
    }

    // A plain area of color
    void panel(unsigned hex, float alpha, const RectF& where, double start, double beats, int layer = kPanels,
               ClipInOutAnimationType in = ClipInOutAnimationType::Fade) {
        Clip clip;
        clip.id = ClipId{"panel_" + std::to_string(++panels_)};
        clip.name = "Panel";
        clip.source = SolidColorSource{rgb(hex)};
        clip.opacity = AnimatableProperty<float>{alpha};
        clip.transform.scale = AnimatableProperty<Vec2>{Vec2{where.width, where.height}};
        clip.transform.position = AnimatableProperty<Vec2>{Vec2{where.x + where.width * 0.5f - 0.5f, where.y + where.height * 0.5f - 0.5f}};
        clip.animation.inAnimation = {in, RationalTime{10, kRate30}, 1.0f};
        time(clip, start, beats);
        put(layer, std::move(clip));
    }

    void look(const char* filterId, float intensity) {
        filter_ = filterId;
        intensity_ = intensity;
    }
    void background(unsigned hex) { sequence_.background.solidColor = rgb(hex); }

    [[nodiscard]] Result<TemplatePackage> build() {
        for (auto& [layer, track] : tracks_) {
            for (Clip& clip : track.clips) {
                if (filter_ != nullptr && std::holds_alternative<MediaClipSource>(clip.source) &&
                    !FilterPresetCatalog::setOrUpdateClipFilter(clip, filter_, intensity_)) {
                    error_ = std::string("Unknown filter: ") + filter_;
                }
            }
        }
        if (!error_.empty()) {
            return Err(ErrorCode::InvalidState, error_);
        }
        std::stable_sort(tracks_.begin(), tracks_.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        constexpr std::array<const char*, 6> kNames{"Background", "Main Video", "Pictures", "Panels", "Stickers", "Titles"};
        int number = 0;
        for (auto& [layer, track] : tracks_) {
            track.id = TrackId{"v" + std::to_string(++number)};
            track.name = "V" + std::to_string(number) + "  \xE2\x80\xA2  " + kNames[static_cast<std::size_t>(layer)];
            sequence_.tracks.push_back(std::move(track));
        }
        Track audio;
        audio.id = TrackId{"a1"};
        audio.name = "A1  \xE2\x80\xA2  Main Audio";
        audio.type = TrackType::Audio;
        sequence_.tracks.push_back(std::move(audio));

        Project project;
        project.name = std::string(info_.name);
        project.assets.emplace(source_.id, source_);
        project.activeSequenceId = sequence_.id;
        project.sequences.emplace(sequence_.id, sequence_);
        TemplateManifest manifest;
        manifest.templateId = std::string(info_.id);
        manifest.templateName = std::string(info_.name);
        manifest.author = "CutPro Studio";
        manifest.category = std::string(info_.category);
        manifest.description = std::string(info_.description);
        for (std::string_view rest = info_.keywords; !rest.empty();) {
            const std::size_t space = std::min(rest.find(' '), rest.size());
            manifest.tags.emplace_back(rest.substr(0, space));
            rest.remove_prefix(std::min(space + 1, rest.size()));
        }
        manifest.musicId = std::string(info_.musicId);
        manifest.placeholders = std::move(slots_);
        return exportProjectToTemplate(project, std::move(manifest));
    }

private:
    [[nodiscard]] std::int64_t frame(double beats) const { return std::llround(beats * 60.0 * 30.0 / info_.bpm); }

    void time(Clip& clip, double start, double beats) const {
        clip.timelineStart = RationalTime{frame(start), kRate30};
        clip.duration = RationalTime{frame(start + beats) - frame(start), kRate30};
    }

    [[nodiscard]] Clip mediaClip(const Shot& shot, double start, const RectF& where) {
        const std::string number = std::to_string(slots_.size() + 1);
        Clip clip;
        clip.id = ClipId{"shot_" + number};
        clip.name = shot.label;
        clip.source = MediaClipSource{source_.id};
        time(clip, start, shot.beats);
        fitPhotoToCell(clip, info_.width, info_.height, info_.width, info_.height, where, DesignShape::Rectangle, 0.0f);
        using In = ClipInOutAnimationType;
        const ClipInOutAnimation whole{In::KenBurnsZoomIn, clip.duration, 0.55f};
        switch (shot.move) {
            case Move::Push: clip.animation.outAnimation = whole; break;
            case Move::Pull: clip.animation.inAnimation = whole; break;
            case Move::Left: clip.animation.inAnimation = {In::KenBurnsPanLeft, clip.duration, 0.8f}; break;
            case Move::Right: clip.animation.inAnimation = {In::KenBurnsPanRight, clip.duration, 0.8f}; break;
            case Move::None: break;
        }
        PlaceholderSlot slot;
        slot.id = PlaceholderId{"slot_" + number};
        slot.label = shot.label;
        slot.boundClipId = clip.id;
        slot.targetDuration = clip.duration;
        slot.aspectRatioHint = Rational{std::max<std::int64_t>(1, std::llround(where.width * static_cast<float>(info_.width))),
                                        std::max<std::int64_t>(1, std::llround(where.height * static_cast<float>(info_.height)))};
        slot.expectedMediaType = PlaceholderMediaType::Any;
        slot.hint = "Photo or video";
        slot.frame = where;
        slots_.push_back(std::move(slot));
        return clip;
    }

    void addTransition(Track& track, const ClipId& from, const Clip& to, const char* id) {
        const TransitionSpec* spec = TransitionCatalog::findTransition(id);
        if (spec == nullptr) {
            error_ = std::string("Unknown transition: ") + id;
            return;
        }
        Transition t;
        t.id = TransitionId{"transition_" + std::to_string(++transitions_)};
        t.fromClipId = from;
        t.toClipId = to.id;
        t.alignment = CutAlignment::Center;
        const std::int64_t room = std::min(track.clips.back().duration.value(), to.duration.value()) / 2;
        t.duration = RationalTime{std::clamp<std::int64_t>(spec->defaultDuration.value(), 2, std::max<std::int64_t>(2, room)), kRate30};
        TransitionCatalog::applyDefaultParameters(t, *spec);
        track.transitions.push_back(std::move(t));
    }

    [[nodiscard]] Track& trackFor(int layer, std::int64_t from, std::int64_t to) {
        for (auto& [l, track] : tracks_) {
            const bool free = std::none_of(track.clips.begin(), track.clips.end(), [&](const Clip& c) {
                return c.timelineStart.value() < to && from < c.timelineStart.value() + c.duration.value();
            });
            if (l == layer && free) {
                return track;
            }
        }
        Track track;
        track.type = TrackType::Video;
        tracks_.emplace_back(layer, std::move(track));
        return tracks_.back().second;
    }

    void put(int layer, Clip clip) {
        Track& track = trackFor(layer, clip.timelineStart.value(), clip.timelineStart.value() + clip.duration.value());
        const auto at = std::find_if(track.clips.begin(), track.clips.end(), [&](const Clip& c) { return clip.timelineStart < c.timelineStart; });
        track.clips.insert(at, std::move(clip));
    }

    const VideoTemplateInfo& info_;
    Sequence sequence_;
    MediaAsset source_;
    std::vector<std::pair<int, Track>> tracks_;
    std::vector<PlaceholderSlot> slots_;
    const char* filter_ = nullptr;
    float intensity_ = 1.0f;
    std::string error_;
    int texts_ = 0;
    int stickers_ = 0;
    int panels_ = 0;
    int transitions_ = 0;
};

struct Entry {
    VideoTemplateInfo info;
    void (*fill)(Builder&);
};

using In = ClipInOutAnimationType;
constexpr std::uint32_t W = 1920;
constexpr std::uint32_t H = 1080;

const Entry kEntries[] = {
    // ---- Reels ----------------------------------------------------------------------------------
    {{"reels_travel_diary", "Travel Diary", "Reels", "Six holiday shots with a route title and a warm look", "vertical trip holiday vlog",
      H, W, "music_island_time", 106},
     [](Builder& b) {
         b.look("ocean_breeze", 0.8f);
         b.shots({{"Arrival", 4, "whip_pan_left", Move::Push}, {"The view", 4, "slide_up", Move::Pull}, {"Local food", 2, nullptr, Move::Push},
                  {"Street life", 2, "whip_pan_right", Move::Left}, {"Best moment", 4, "zoom_in", Move::Push}, {"Goodbye", 4, nullptr, Move::Pull}});
         b.text("title_main", "Bali\nTRAVEL DIARY", 0.5, 3.5, {0.0f, -0.05f}, 120.0f);
         b.sticker("airplane", 0.5, 3.5, {0.0f, -0.24f}, 0.9f);
         b.text("social_follow", "Day one", 4.5, 3.0, {0.0f, 0.32f}, 46.0f);
         b.sticker("location_pin", 4.5, 3.0, {0.0f, 0.22f}, 0.55f);
         b.text("social_big_words", "SO GOOD", 8.0, 4.0, {0.0f, 0.28f}, 84.0f);
         b.text("social_follow", "Save this for your trip", 16.5, 3.5, {0.0f, 0.28f}, 42.0f);
     }},
    {{"reels_before_after", "Before and After", "Reels", "Two pictures above each other, then the big reveal", "vertical makeover compare result",
      H, W, "music_trend_alert", 130, 2.6},
     [](Builder& b) {
         b.background(0x0B1020);
         b.cell("Before", 0, 8, {0.0f, 0.0f, 1.0f, 0.495f}, kCells, In::SlideDown);
         b.cell("After", 2, 6, {0.0f, 0.505f, 1.0f, 0.495f}, kCells, In::SlideUp);
         b.shots({{"Reveal", 8, nullptr, Move::Push}}, 8.0);
         b.text("social_question", "Before", 0.5, 7.5, {0.0f, -0.05f}, 46.0f);
         b.text("social_hook", "After", 2.5, 5.5, {0.0f, 0.05f}, 46.0f);
         b.text("social_big_words", "WHAT A CHANGE", 8.5, 5.0, {0.0f, -0.28f}, 78.0f);
         b.sticker("anim_sparkles", 8.5, 6.0, {0.28f, -0.17f}, 1.2f);
         b.text("social_follow", "Follow for more", 11.0, 5.0, {0.0f, 0.30f}, 48.0f);
     }},
    {{"reels_day_in_life", "Day in My Life", "Reels", "Seven short moments with the time of day", "vertical vlog routine morning",
      H, W, "music_easy_afternoon", 82},
     [](Builder& b) {
         b.look("instant_photo", 0.7f);
         b.shots({{"Good morning", 3, "cross_dissolve", Move::Push}, {"Coffee", 2, nullptr, Move::Pull}, {"On my way", 2, "slide_left", Move::Left},
                  {"At work", 2, nullptr, Move::Push}, {"Lunch", 2, "slide_left", Move::Right}, {"Sport", 2, nullptr, Move::Push},
                  {"Evening", 3, nullptr, Move::Pull}});
         b.text("title_main", "A day in\nMY LIFE", 0.3, 2.7, {0.0f, -0.10f}, 96.0f);
         b.text("social_question", "7:30", 3.0, 2.0, {0.0f, -0.32f}, 48.0f);
         b.text("social_question", "8:15", 5.0, 2.0, {0.0f, -0.32f}, 48.0f);
         b.text("social_question", "10:00", 7.0, 2.0, {0.0f, -0.32f}, 48.0f);
         b.text("social_question", "13:00", 9.0, 2.0, {0.0f, -0.32f}, 48.0f);
         b.text("social_question", "18:00", 11.0, 2.0, {0.0f, -0.32f}, 48.0f);
         b.text("occasion_thanks", "See you tomorrow", 13.3, 2.7, {0.0f, 0.0f}, 60.0f);
     }},
    {{"reels_beat_cuts", "Beat Cuts", "Reels", "Eight hard cuts right on the beat", "vertical fast sport fashion hype",
      H, W, "music_full_speed", 128, 8.4},
     [](Builder& b) {
         b.look("blockbuster", 0.75f);
         b.shots({{"Shot 1", 2, "camera_flash", Move::Push}, {"Shot 2", 2, nullptr, Move::Pull}, {"Shot 3", 2, "glitch_rgb", Move::Push},
                  {"Shot 4", 2, nullptr, Move::Left}, {"Shot 5", 2, "zoom_blur_through", Move::Push}, {"Shot 6", 2, nullptr, Move::Right},
                  {"Shot 7", 2, "camera_shake_cut", Move::Push}, {"Final shot", 6, nullptr, Move::Pull}});
         b.text("title_headline", "READY", 0, 2, {0.0f, 0.0f}, 150.0f);
         b.text("title_headline", "SET", 2, 2, {0.0f, 0.0f}, 150.0f);
         b.text("title_headline", "GO", 4, 2, {0.0f, 0.0f}, 180.0f);
         b.text("three_d_retro", "YOUR NAME", 14.5, 5.5, {0.0f, 0.0f}, 100.0f);
     }},

    // ---- YouTube Shorts -------------------------------------------------------------------------
    {{"shorts_top_five", "Top 5 List", "YouTube Shorts", "A countdown with big numbers", "vertical ranking facts list",
      H, W, "music_block_party", 92},
     [](Builder& b) {
         b.shots({{"Opening", 4, "whip_pan_left", Move::Push}, {"Number 5", 4, "slide_up", Move::Push}, {"Number 4", 4, "slide_up", Move::Pull},
                  {"Number 3", 4, "slide_up", Move::Push}, {"Number 2", 4, "slide_up", Move::Pull}, {"Number 1", 6, nullptr, Move::Push}});
         b.text("social_hook", "TOP 5", 0.3, 3.7, {0.0f, -0.12f}, 120.0f);
         b.text("social_question", "You need to see number 1", 0.8, 3.2, {0.0f, 0.02f}, 34.0f);
         b.text("social_list_number", "#5\nYour fifth pick", 4.3, 3.7, {0.0f, -0.27f}, 120.0f);
         b.text("social_list_number", "#4\nYour fourth pick", 8.3, 3.7, {0.0f, -0.27f}, 120.0f);
         b.text("social_list_number", "#3\nYour third pick", 12.3, 3.7, {0.0f, -0.27f}, 120.0f);
         b.text("social_list_number", "#2\nYour second pick", 16.3, 3.7, {0.0f, -0.27f}, 120.0f);
         b.text("social_list_number", "#1\nThe winner", 20.3, 5.7, {0.0f, -0.27f}, 150.0f);
         b.sticker("anim_subscribe", 22, 4, {0.0f, 0.30f}, 1.3f);
     }},
    {{"shorts_quick_tip", "Quick Tip", "YouTube Shorts", "A question, three steps and the result", "vertical howto tutorial hack",
      H, W, "music_clear_vision", 108, 1.2},
     [](Builder& b) {
         b.look("clean_studio", 0.6f);
         b.shots({{"The problem", 5, "zoom_in", Move::Push}, {"Step 1", 5, "slide_left", Move::None}, {"Step 2", 5, "slide_left", Move::None},
                  {"Step 3", 5, "cross_dissolve", Move::None}, {"Result", 6, nullptr, Move::Push}});
         b.text("social_hook", "DID YOU KNOW?", 0.3, 4.7, {0.0f, -0.28f}, 62.0f);
         b.text("social_question", "Step 1: get ready", 5.3, 4.7, {0.0f, 0.30f}, 44.0f);
         b.text("social_question", "Step 2: do the trick", 10.3, 4.7, {0.0f, 0.30f}, 44.0f);
         b.text("social_question", "Step 3: finish it", 15.3, 4.7, {0.0f, 0.30f}, 44.0f);
         b.text("social_big_words", "DONE!", 20.3, 3.0, {0.0f, -0.25f}, 130.0f);
         b.sticker("check_burst", 20.3, 3.0, {0.0f, -0.08f}, 1.3f);
         b.text("social_follow", "Subscribe for more tips", 23.0, 3.0, {0.0f, 0.30f}, 42.0f);
     }},
    {{"shorts_story_time", "Story Time", "YouTube Shorts", "One long clip with a hook, chapters and a question", "vertical talking vlog story",
      H, W, "music_deep_focus", 64, 9.0},
     [](Builder& b) {
         b.shots({{"Your story, part 1", 8, "cross_dissolve", Move::Push}, {"Your story, part 2", 8, "cross_dissolve", Move::Pull},
                  {"The ending", 6, nullptr, Move::Push}});
         b.text("anim_typewriter", "Story time...", 0.2, 3.8, {0.0f, -0.28f}, 58.0f);
         b.text("social_hook", "PLOT TWIST", 8.2, 2.6, {0.0f, -0.28f}, 76.0f);
         b.text("social_question", "What would you do?", 17.0, 5.0, {0.0f, 0.28f}, 46.0f);
         b.sticker("anim_typing", 17.0, 5.0, {0.0f, 0.17f}, 0.9f);
     }},
    {{"shorts_product_review", "Product Review", "YouTube Shorts", "Close-ups with a rating at the end", "vertical unboxing gadget test stars",
      H, W, "music_neon_drive", 100, 13.0},
     [](Builder& b) {
         b.look("clarity_punch", 0.7f);
         b.shots({{"Unboxing", 4, "motion_pull_in", Move::Push}, {"First look", 4, "spin_cw", Move::Left}, {"Close-up", 4, "slide_left", Move::Push},
                  {"In use", 4, "zoom_blur_through", Move::None}, {"Final verdict", 8, nullptr, Move::Pull}});
         b.text("title_headline", "WORTH IT?", 0.3, 3.7, {0.0f, -0.24f}, 118.0f);
         b.text("social_question", "Looks great", 4.3, 3.7, {0.0f, 0.30f}, 48.0f);
         b.text("social_question", "Feels solid", 8.3, 3.7, {0.0f, 0.30f}, 48.0f);
         b.text("social_question", "Works every day", 12.3, 3.7, {0.0f, 0.30f}, 48.0f);
         b.text("social_big_words", "MY RATING", 16.3, 7.7, {0.0f, -0.29f}, 84.0f);
         for (int i = 0; i < 5; ++i) {
             b.sticker(i < 4 ? "star_burst" : "anim_spinning_star", 17.0 + 0.5 * i, 7.0 - 0.5 * i, {-0.32f + 0.16f * static_cast<float>(i), -0.19f}, 0.48f);
         }
         b.text("social_follow", "Would you buy it?", 19.5, 4.5, {0.0f, 0.30f}, 46.0f);
     }},

    // ---- TikTok ---------------------------------------------------------------------------------
    {{"tiktok_wait_for_it", "Wait for It", "TikTok", "Builds up slowly, then flashes to the punchline", "vertical funny surprise viral",
      H, W, "music_trend_alert", 130, 10.8},
     [](Builder& b) {
         b.shots({{"The build-up", 12, "camera_flash", Move::Push}, {"The surprise", 4, "glitch_rgb", Move::None}, {"Again, closer", 4, "glitch_scanline", Move::Push},
                  {"Reaction", 6, nullptr, Move::Pull}});
         b.text("social_hook", "WAIT FOR IT", 0.5, 7.5, {0.0f, -0.28f}, 72.0f);
         b.sticker("countdown_321", 8, 4, {0.0f, -0.26f}, 1.1f);
         b.text("social_big_words", "NO WAY!", 12, 4, {0.0f, 0.24f}, 120.0f);
         b.text("social_big_words", "ONE MORE TIME", 16, 4, {0.0f, 0.24f}, 76.0f);
         b.sticker("laughing", 20.5, 5.5, {0.26f, -0.26f}, 1.1f, 10.0f);
         b.text("social_follow", "Tag a friend", 21, 5, {0.0f, 0.28f}, 50.0f);
     }},
    {{"tiktok_outfit_check", "Outfit Check", "TikTok", "Four looks with fast spins and names", "vertical fashion style clothes",
      H, W, "music_after_dark", 140},
     [](Builder& b) {
         b.look("candy_bright", 0.6f);
         b.shots({{"Look 1", 8, "spin_cw", Move::Push}, {"Look 2", 8, "spin_ccw", Move::Push}, {"Look 3", 8, "flip_3d_y", Move::Push},
                  {"Look 4", 8, nullptr, Move::Push}});
         b.text("social_big_words", "OUTFIT CHECK", 0.5, 7.0, {0.0f, -0.32f}, 82.0f);
         b.text("social_question", "Monday", 1.5, 6.0, {0.0f, 0.32f}, 48.0f);
         b.text("social_question", "Date night", 8.8, 6.7, {0.0f, 0.32f}, 48.0f);
         b.text("social_question", "Weekend", 16.8, 6.7, {0.0f, 0.32f}, 48.0f);
         b.text("social_hook", "WHICH ONE?", 24.8, 7.2, {0.0f, 0.30f}, 76.0f);
         b.sticker("fire", 25.5, 6.5, {0.0f, 0.17f}, 0.7f);
     }},
    {{"tiktok_three_facts", "Three Facts", "TikTok", "Quick facts over your clips, with a question at the end", "vertical learn education list",
      H, W, "music_block_party", 92},
     [](Builder& b) {
         b.look("neon_night", 0.55f);
         b.shots({{"Opening", 3, "zoom_in", Move::Push}, {"Fact 1", 5, "wipe_up", Move::Pull}, {"Fact 2", 5, "wipe_up", Move::Push},
                  {"Fact 3", 5, "wipe_up", Move::Pull}, {"Closing", 4, nullptr, Move::Push}});
         b.text("title_headline", "3 FACTS", 0.2, 2.8, {0.0f, -0.06f}, 150.0f);
         b.text("anim_word_pop", "Fact one\ngoes here", 3.4, 4.4, {0.0f, -0.20f}, 76.0f);
         b.text("anim_word_pop", "Fact two\ngoes here", 8.4, 4.4, {0.0f, -0.20f}, 76.0f);
         b.text("anim_word_pop", "Fact three\ngoes here", 13.4, 4.4, {0.0f, -0.20f}, 76.0f);
         b.text("social_follow", "Which one surprised you?", 18.2, 3.8, {0.0f, 0.26f}, 38.0f);
         b.sticker("comment_bubble", 18.2, 3.8, {0.0f, 0.14f}, 0.7f);
     }},
    {{"tiktok_glow_up", "Glow Up", "TikTok", "Then and now with a sparkling reveal", "vertical transformation past present",
      H, W, "music_neon_drive", 100, 10.0},
     [](Builder& b) {
         b.shots({{"Then", 8, "camera_flash", Move::Push}, {"Now, shot 1", 2, nullptr, Move::Push}, {"Now, shot 2", 2, nullptr, Move::Pull},
                  {"Now, shot 3", 2, "zoom_in", Move::Push}, {"Best shot", 6, nullptr, Move::Push}});
         b.text("title_quote", "This was me...", 0.5, 6.5, {0.0f, 0.26f}, 60.0f);
         b.text("style_neon_glow", "...and now", 8, 6, {0.0f, 0.28f}, 80.0f);
         b.sticker("anim_sparkles", 14, 6, {-0.30f, -0.26f}, 1.3f);
         b.sticker("anim_sparkles", 14.5, 5.5, {0.30f, -0.12f}, 0.9f);
         b.text("social_big_words", "GLOW UP", 14.5, 5.5, {0.0f, 0.26f}, 112.0f);
     }},

    // ---- Instagram ------------------------------------------------------------------------------
    {{"insta_photo_dump", "Photo Dump", "Instagram", "Framed pictures that pile up on a soft background", "post square memories collage",
      H, H, "music_photo_album", 90, 4.2},
     [](Builder& b) {
         b.background(0xF4ECE2);
         struct Spot { const char* label; RectF at; };
         constexpr Spot spots[] = {{"Photo 1", {0.08f, 0.09f, 0.40f, 0.48f}}, {"Photo 2", {0.54f, 0.06f, 0.38f, 0.40f}},
                                   {"Photo 3", {0.12f, 0.62f, 0.34f, 0.30f}}, {"Photo 4", {0.52f, 0.52f, 0.40f, 0.40f}}};
         double at = 0.0;
         for (const Spot& s : spots) {
             b.panel(0xFFFFFF, 1.0f, {s.at.x - 0.015f, s.at.y - 0.015f, s.at.width + 0.03f, s.at.height + 0.03f}, at, 12.0 - at, kMain);
             b.cell(s.label, at, 12.0 - at, s.at);
             at += 2.0;
         }
         b.shots({{"Big photo", 6, "cross_dissolve", Move::Push}, {"Last photo", 6, nullptr, Move::Pull}}, 12.0, kFull, kPanels);
         b.sticker("washi_tape", 0.3, 11.7, {-0.22f, -0.42f}, 0.7f, -8.0f);
         b.sticker("heart", 7, 5, {0.0f, 0.03f}, 0.5f, -12.0f);
         b.text("occasion_thanks", "Lately", 12.5, 5.5, {0.0f, 0.0f}, 120.0f);
     }},
    {{"insta_quote", "Quote Post", "Instagram", "A moving picture behind your words", "post portrait saying motivation",
      1080, 1350, "music_quiet_morning", 72, 3.0},
     [](Builder& b) {
         b.look("soft_matte", 0.8f);
         b.shots({{"Background", 12, nullptr, Move::Push}});
         b.panel(0x000000, 0.42f, kFull, 0, 12);
         b.sticker("quote_marks", 0.5, 11.5, {0.0f, -0.26f}, 0.7f);
         b.text("title_quote", "Small steps\nevery day\nadd up.", 0.7, 11.3, {0.0f, 0.0f}, 96.0f);
         b.text("social_link_bio", "@YOURNAME", 2.0, 10.0, {0.0f, 0.36f}, 36.0f);
     }},
    {{"insta_story_shop", "Story Shop", "Instagram", "A product story with price and a swipe up", "vertical story product sale link",
      H, W, "music_bright_start", 112},
     [](Builder& b) {
         b.look("clean_studio", 0.7f);
         b.shots({{"Product", 8, "slide_up", Move::Push}, {"Detail", 6, "slide_up", Move::Left}, {"In use", 10, nullptr, Move::Push}});
         b.sticker("new_badge", 0.5, 7.5, {0.0f, -0.36f}, 1.3f);
         b.text("title_main", "New arrivals\nTHIS WEEK", 0.8, 7.0, {0.0f, 0.26f}, 78.0f);
         b.text("social_hook", "ONLY 29.99", 8.4, 5.4, {0.0f, 0.28f}, 72.0f);
         b.text("social_question", "Tap to shop", 14.5, 9.0, {0.0f, -0.32f}, 54.0f);
         b.sticker("anim_swipe_up", 15, 9, {0.0f, 0.32f}, 1.2f);
     }},
    {{"insta_recipe", "Recipe Card", "Instagram", "Steps of a recipe under a square picture", "post portrait food cooking kitchen",
      1080, 1350, "music_happy_hop", 120},
     [](Builder& b) {
         b.background(0xFFF7ED);
         b.look("tasty_warm", 0.85f);
         b.shots({{"Finished dish", 8, "slide_left", Move::Push}, {"Ingredients", 8, "slide_left", Move::None}, {"Cooking", 8, "slide_left", Move::None},
                  {"Serve", 8, nullptr, Move::Push}}, 0.0, {0.0f, 0.0f, 1.0f, 0.74f});
         b.panel(0xFFF7ED, 1.0f, {0.0f, 0.74f, 1.0f, 0.26f}, 0, 32, kPanels, In::None);
         constexpr ColorRGBA ink{0.27f, 0.13f, 0.06f, 1.0f};
         b.text("title_quote", "Lemon Pasta", 0.5, 7.5, {0.0f, 0.37f}, 92.0f, ink);
         b.text("title_quote", "Pasta, lemon, butter,\nparmesan", 8.5, 7.5, {0.0f, 0.37f}, 60.0f, ink);
         b.text("title_quote", "Cook, toss and\nseason well", 16.5, 7.5, {0.0f, 0.37f}, 60.0f, ink);
         b.text("title_quote", "Enjoy!", 24.5, 7.5, {0.0f, 0.37f}, 104.0f, ink);
         b.sticker("anim_heartbeat", 25, 7, {0.34f, 0.37f}, 0.55f);
     }},

    // ---- Intros ---------------------------------------------------------------------------------
    {{"intro_cinematic", "Cinematic Intro", "Intro", "Slow shots, wide letters and film bars", "film movie opening travel",
      W, H, "music_rising_hope", 84, 8.2},
     [](Builder& b) {
         b.look("teal_orange", 0.85f);
         b.shots({{"Wide shot", 4, "dip_to_black", Move::Push}, {"Detail", 4, "dip_to_black", Move::Left}, {"Hero shot", 6, nullptr, Move::Push}});
         b.panel(0x000000, 1.0f, {0.0f, 0.0f, 1.0f, 0.12f}, 0, 14, kPanels, In::None);
         b.panel(0x000000, 1.0f, {0.0f, 0.88f, 1.0f, 0.12f}, 0, 14, kPanels, In::None);
         b.text("title_credits", "A FILM BY\nYour Name", 0.5, 3.2, {0.0f, 0.0f}, 48.0f);
         b.text("title_cinematic", "THE JOURNEY\nBEGINS HERE", 8.4, 5.4, {0.0f, 0.0f}, 118.0f);
     }},
    {{"intro_channel", "Channel Intro", "Intro", "Five quick cuts and your channel name", "youtube logo fast opener",
      W, H, "music_full_speed", 128, 6.2},
     [](Builder& b) {
         b.look("vivid_pop", 0.7f);
         b.shots({{"Clip 1", 2, "whip_pan_left", Move::Push}, {"Clip 2", 2, "whip_pan_right", Move::Pull}, {"Clip 3", 2, "zoom_blur_through", Move::Push},
                  {"Clip 4", 2, "camera_flash", Move::Push}, {"Behind your name", 8, nullptr, Move::Push}});
         b.panel(0x0B1020, 0.55f, kFull, 8, 8);
         b.text("three_d_block", "YOUR CHANNEL", 8.3, 7.7, {0.0f, -0.06f}, 150.0f);
         b.text("social_link_bio", "NEW VIDEO EVERY WEEK", 9.5, 6.5, {0.0f, 0.20f}, 44.0f);
         b.sticker("anim_bell", 10, 6, {0.0f, 0.37f}, 0.65f);
     }},
    {{"intro_minimal", "Minimal Intro", "Intro", "One calm shot with a framed title", "clean simple elegant business",
      W, H, "music_clear_vision", 108},
     [](Builder& b) {
         b.look("soft_matte", 0.7f);
         b.shots({{"Opening shot", 12, nullptr, Move::Push}});
         b.panel(0x0F172A, 0.35f, kFull, 0, 12);
         b.text("title_framed", "YOUR TITLE", 1, 10.5, {0.0f, 0.0f}, 100.0f);
     }},
    {{"intro_glitch", "Glitch Intro", "Intro", "Digital glitches and a neon title", "gaming tech neon digital",
      W, H, "music_neon_drive", 100, 7.0},
     [](Builder& b) {
         b.look("neon_night", 0.9f);
         b.shots({{"Clip 1", 2, "glitch_rgb", Move::Push}, {"Clip 2", 2, "glitch_scanline", Move::Pull}, {"Clip 3", 2, "glitch_rgb", Move::Push},
                  {"Title shot", 7, nullptr, Move::Push}});
         b.panel(0x05030F, 0.5f, kFull, 6, 7);
         b.text("style_neon_glow", "GAME ON", 6.3, 6.7, {0.0f, -0.03f}, 190.0f);
         b.text("anim_typewriter", "press start", 7.5, 5.5, {0.0f, 0.18f}, 54.0f);
         b.sticker("neon_frame", 6.3, 6.7, {0.0f, 0.0f}, 5.2f);
     }},

    // ---- Outros ---------------------------------------------------------------------------------
    {{"outro_end_screen", "End Screen", "Outro", "Places for two videos and a subscribe button", "youtube subscribe next video",
      W, H, "music_bright_start", 112, 4.0},
     [](Builder& b) {
         b.background(0x111827);
         b.shots({{"Background", 32, nullptr, Move::Push}});
         b.panel(0x0B1020, 0.72f, kFull, 0, 32);
         b.text("title_main", "Thanks for watching\nMORE VIDEOS FOR YOU", 0.5, 31.5, {0.0f, -0.35f}, 88.0f);
         b.panel(0xFFFFFF, 1.0f, {0.063f, 0.333f, 0.414f, 0.414f}, 1, 31, kStickers);
         b.panel(0xFFFFFF, 1.0f, {0.523f, 0.333f, 0.414f, 0.414f}, 1.5, 30.5, kStickers);
         b.cell("Next video", 1, 31, {0.07f, 0.34f, 0.40f, 0.40f}, kTexts);
         b.cell("Best video", 1.5, 30.5, {0.53f, 0.34f, 0.40f, 0.40f}, kTexts);
         b.sticker("anim_subscribe", 2, 30, {0.0f, 0.38f}, 1.2f);
     }},
    {{"outro_credits", "Rolling Credits", "Outro", "Names over calm pictures that fade to black", "film movie names end",
      W, H, "music_quiet_morning", 72},
     [](Builder& b) {
         b.look("moody_film", 0.8f);
         b.shots({{"Picture 1", 6, "cross_dissolve", Move::Push}, {"Picture 2", 6, "cross_dissolve", Move::Pull}, {"Picture 3", 6, "dip_to_black", Move::Push},
                  {"Last picture", 4, nullptr, Move::Pull}});
         b.panel(0x000000, 0.45f, kFull, 0, 22);
         b.text("title_credits", "DIRECTED BY\nYour Name", 0.5, 5, {0.0f, 0.0f}, 58.0f);
         b.text("title_credits", "CAMERA\nFirst Name\nSecond Name", 6.2, 5, {0.0f, 0.0f}, 58.0f);
         b.text("title_credits", "MUSIC\nCutPro Library", 12.2, 5, {0.0f, 0.0f}, 58.0f);
         b.text("title_cinematic", "THE END\nTHANK YOU", 18, 4, {0.0f, 0.0f}, 100.0f);
     }},
    {{"outro_follow", "Follow Me", "Outro", "A vertical ending with your handle", "vertical social handle end",
      H, W, "music_island_time", 106, 3.0},
     [](Builder& b) {
         b.shots({{"Last clip", 12, nullptr, Move::Push}});
         b.panel(0x4338CA, 0.55f, kFull, 0, 12);
         b.text("social_big_words", "LIKED IT?", 0.3, 11.7, {0.0f, -0.18f}, 110.0f);
         b.sticker("anim_heartbeat", 1, 11, {0.0f, -0.02f}, 1.0f);
         b.sticker("follow_button", 2, 10, {0.0f, 0.13f}, 1.3f);
         b.text("social_question", "@yourname", 3, 9, {0.0f, 0.25f}, 50.0f);
     }},
    {{"outro_logo", "Logo Ending", "Outro", "Your logo on a clean background with contact details", "business brand company contact",
      W, H, "music_clear_vision", 108, 4.0},
     [](Builder& b) {
         b.background(0xF8FAFC);
         b.cell("Your logo", 0.5, 11.5, {0.39f, 0.16f, 0.22f, 0.3911f}, kCells, In::ZoomIn);
         constexpr ColorRGBA ink{0.06f, 0.09f, 0.16f, 1.0f};
         b.text("title_chapter", "www.yourcompany.com\nLet's work together", 2, 10, {0.0f, 0.22f}, 38.0f, ink);
         b.panel(0x2563EB, 1.0f, {0.40f, 0.62f, 0.20f, 0.006f}, 1.5, 10.5, kPanels, In::ZoomIn);
         b.text("title_quote", "hello@yourcompany.com", 3, 9, {0.0f, 0.38f}, 36.0f, ink);
     }},

    // ---- Slideshows -----------------------------------------------------------------------------
    {{"slideshow_classic", "Classic Album", "Slideshow", "Eight photos with gentle moves and soft fades", "photo family memories album",
      W, H, "music_photo_album", 90, 2.4},
     [](Builder& b) {
         b.look("instant_photo", 0.45f);
         b.shots({{"Photo 1", 6, "cross_dissolve", Move::Push}, {"Photo 2", 6, "cross_dissolve", Move::Left}, {"Photo 3", 6, "cross_dissolve", Move::Pull},
                  {"Photo 4", 6, "cross_dissolve", Move::Right}, {"Photo 5", 6, "cross_dissolve", Move::Push}, {"Photo 6", 6, "cross_dissolve", Move::Left},
                  {"Photo 7", 6, "cross_dissolve", Move::Pull}, {"Photo 8", 8, nullptr, Move::Push}});
         b.text("title_main", "Our Memories\nTHE BEST OF THE YEAR", 0.7, 5, {0.0f, 0.0f}, 116.0f);
         b.text("occasion_thanks", "To many more", 43, 6.5, {0.0f, 0.30f}, 84.0f);
     }},
    {{"slideshow_frames", "Photo Frames", "Slideshow", "White frames, two pictures at a time", "photo collage gallery pairs",
      W, H, "music_easy_afternoon", 82, 3.0},
     [](Builder& b) {
         b.background(0xE7DED2);
         const RectF left{0.07f, 0.13f, 0.40f, 0.70f};
         const RectF right{0.53f, 0.13f, 0.40f, 0.70f};
         const char* labels[] = {"Photo 1", "Photo 2", "Photo 3", "Photo 4", "Photo 5", "Photo 6"};
         for (int pair = 0; pair < 3; ++pair) {
             const double at = 6.0 * pair;
             for (int side = 0; side < 2; ++side) {
                 const RectF r = side == 0 ? left : right;
                 b.panel(0xFFFFFF, 1.0f, {r.x - 0.012f, r.y - 0.021f, r.width + 0.024f, r.height + 0.10f}, at + side, 6.0 - side, kMain,
                         side == 0 ? In::SlideRight : In::SlideLeft);
                 b.cell(labels[pair * 2 + side], at + side, 6.0 - side, r, kCells, side == 0 ? In::SlideRight : In::SlideLeft);
             }
         }
         constexpr ColorRGBA ink{0.27f, 0.21f, 0.17f, 1.0f};
         b.text("title_quote", "Summer days", 1.0, 5.0, {0.0f, 0.44f}, 46.0f, ink);
         b.text("title_quote", "Together", 7.0, 5.0, {0.0f, 0.44f}, 46.0f, ink);
         b.text("title_quote", "Always", 13.0, 5.0, {0.0f, 0.44f}, 46.0f, ink);
     }},
    {{"slideshow_modern", "Modern Motion", "Slideshow", "Photos with cubes, flips and slides", "photo dynamic fast 3d",
      W, H, "music_bright_start", 112},
     [](Builder& b) {
         b.shots({{"Photo 1", 4, "cube_rotate_3d", Move::Push}, {"Photo 2", 4, "slide_left", Move::Pull}, {"Photo 3", 4, "flip_3d_y", Move::Push},
                  {"Photo 4", 4, "zoom_in", Move::Left}, {"Photo 5", 4, "split_vertical", Move::Push}, {"Photo 6", 4, "iris_circle", Move::Pull},
                  {"Photo 7", 4, "cube_rotate_3d", Move::Right}, {"Photo 8", 6, nullptr, Move::Push}});
         b.text("title_headline", "MY YEAR", 0.4, 3.6, {0.0f, 0.0f}, 190.0f);
         b.text("social_question", "January", 4.3, 3.4, {0.0f, 0.36f}, 46.0f);
         b.text("social_question", "Summer", 12.3, 3.4, {0.0f, 0.36f}, 46.0f);
         b.text("social_question", "December", 24.3, 3.4, {0.0f, 0.36f}, 46.0f);
         b.text("title_main", "What a ride\nSEE YOU NEXT YEAR", 28.6, 5.2, {0.0f, 0.0f}, 120.0f);
     }},
    {{"slideshow_vertical", "Phone Album", "Slideshow", "Six vertical photos for a phone screen", "vertical photo mobile story",
      H, W, "music_first_dance", 72},
     [](Builder& b) {
         b.look("soft_skin", 0.6f);
         b.shots({{"Photo 1", 4, "blur_dissolve", Move::Push}, {"Photo 2", 4, "slide_up", Move::Pull}, {"Photo 3", 4, "blur_dissolve", Move::Push},
                  {"Photo 4", 4, "slide_up", Move::Pull}, {"Photo 5", 4, "blur_dissolve", Move::Push}, {"Photo 6", 5, nullptr, Move::Pull}});
         b.text("title_quote", "Little\nmoments", 0.5, 3.3, {0.0f, 0.0f}, 110.0f);
         b.text("title_quote", "Big memories", 20.5, 4.5, {0.0f, 0.28f}, 74.0f);
         b.sticker("anim_floating_hearts", 20.5, 4.5, {0.0f, 0.06f}, 1.8f);
     }},

    // ---- Business -------------------------------------------------------------------------------
    {{"business_flash_sale", "Flash Sale", "Business", "A loud offer with a price and a deadline", "promo discount shop offer",
      H, H, "music_trend_alert", 130, 1.6},
     [](Builder& b) {
         b.look("high_contrast", 0.6f);
         b.shots({{"Product 1", 8, "wipe_diagonal", Move::Push}, {"Product 2", 8, "wipe_diagonal", Move::Pull}, {"Product 3", 8, "zoom_in", Move::Push},
                  {"Your shop", 10, nullptr, Move::Push}});
         b.panel(0x000000, 0.30f, kFull, 0, 34);
         b.text("occasion_sale", "SALE\nUP TO 50% OFF", 0.4, 7.6, {0.0f, 0.0f}, 200.0f);
         b.sticker("percent_off", 9, 6.5, {0.30f, -0.30f}, 1.2f, 10.0f);
         b.text("title_main", "Best sellers\nWHILE STOCKS LAST", 8.6, 7.0, {0.0f, 0.30f}, 92.0f);
         b.text("social_hook", "FROM 9.99", 16.6, 7.0, {0.0f, 0.30f}, 96.0f);
         b.text("occasion_event", "Ends Sunday\nSHOP NOW", 24.6, 9.4, {0.0f, -0.05f}, 124.0f);
         b.sticker("shopping_cart", 26, 8, {0.0f, 0.28f}, 0.9f);
     }},
    {{"business_company", "Company Story", "Business", "Who you are in four points", "corporate about team promo",
      W, H, "music_clear_vision", 108},
     [](Builder& b) {
         b.look("clarity_punch", 0.5f);
         b.shots({{"Office", 6, "slide_left", Move::Push}, {"Team", 6, "slide_left", Move::Right}, {"Product", 6, "slide_left", Move::Push},
                  {"Customers", 6, "cross_dissolve", Move::Pull}, {"Closing shot", 8, nullptr, Move::Push}});
         b.panel(0x0F172A, 0.88f, {0.0f, 0.72f, 1.0f, 0.28f}, 0, 24, kPanels, In::SlideUp);
         b.panel(0x2563EB, 1.0f, {0.0f, 0.715f, 1.0f, 0.010f}, 0, 24, kPanels, In::SlideRight);
         b.text("title_main", "Who we are\nA SMALL TEAM WITH BIG IDEAS", 0.5, 5.3, {0.0f, 0.36f}, 80.0f);
         b.text("title_main", "Our team\nPEOPLE WHO CARE", 6.5, 5.3, {0.0f, 0.36f}, 80.0f);
         b.text("title_main", "What we make\nBUILT TO LAST", 12.5, 5.3, {0.0f, 0.36f}, 80.0f);
         b.text("title_main", "Who we help\nMORE THAN 500 CUSTOMERS", 18.5, 5.3, {0.0f, 0.36f}, 80.0f);
         b.panel(0x0F172A, 0.60f, kFull, 24, 8);
         b.text("occasion_event", "Let's talk\nWWW.YOURCOMPANY.COM", 24.6, 7.4, {0.0f, 0.0f}, 130.0f);
     }},
    {{"business_launch", "Product Launch", "Business", "A teaser that ends with the name and the date", "promo new technology reveal",
      W, H, "music_last_summit", 90, 13.0},
     [](Builder& b) {
         b.look("blockbuster", 0.8f);
         b.shots({{"Teaser 1", 4, "dip_to_black", Move::Push}, {"Teaser 2", 4, "dip_to_black", Move::Left}, {"Teaser 3", 2, nullptr, Move::Push},
                  {"Teaser 4", 2, "camera_flash", Move::Pull}, {"The product", 10, nullptr, Move::Push}});
         b.text("title_cinematic", "FASTER", 0.5, 3.2, {0.0f, 0.0f}, 130.0f);
         b.text("title_cinematic", "SMARTER", 4.5, 3.2, {0.0f, 0.0f}, 130.0f);
         b.text("title_cinematic", "YOURS", 8.0, 4.0, {0.0f, 0.0f}, 160.0f);
         b.text("three_d_gold", "PRODUCT ONE", 12.6, 9.4, {0.0f, -0.24f}, 140.0f);
         b.text("social_link_bio", "AVAILABLE JUNE 1", 15, 7, {0.0f, 0.34f}, 54.0f);
     }},
    {{"business_open_house", "Property Tour", "Business", "Rooms of a home with facts and contact", "real estate house rent promo",
      W, H, "music_open_road", 104},
     [](Builder& b) {
         b.look("clean_studio", 0.7f);
         b.shots({{"Front of the house", 8, "cross_dissolve", Move::Push}, {"Living room", 6, "wipe_right", Move::Left}, {"Kitchen", 6, "wipe_right", Move::Right},
                  {"Bedroom", 6, "wipe_right", Move::Left}, {"Garden", 8, nullptr, Move::Push}});
         b.text("occasion_event", "Welcome home\n12 GARDEN STREET", 0.6, 7.0, {0.0f, 0.0f}, 124.0f);
         b.text("social_question", "Bright living room, 35 m2", 8.6, 5.0, {0.0f, 0.36f}, 46.0f);
         b.text("social_question", "New kitchen", 14.6, 5.0, {0.0f, 0.36f}, 46.0f);
         b.text("social_question", "3 bedrooms", 20.6, 5.0, {0.0f, 0.36f}, 46.0f);
         b.panel(0x000000, 0.40f, kFull, 27, 7);
         b.text("title_main", "Book a visit\nCALL 555 0100", 27, 7, {0.0f, 0.0f}, 120.0f);
         b.sticker("phone_call", 27.5, 6.5, {0.0f, 0.27f}, 0.7f);
     }},

    // ---- Weddings -------------------------------------------------------------------------------
    {{"wedding_film", "Wedding Film", "Wedding", "The day in seven slow scenes", "love marriage romantic film",
      W, H, "music_first_dance", 72, 2.8},
     [](Builder& b) {
         b.look("bridal_white", 0.75f);
         b.shots({{"Getting ready", 6, "cross_dissolve", Move::Push}, {"The dress", 4, "cross_dissolve", Move::Left}, {"Ceremony", 6, "cross_dissolve", Move::Push},
                  {"The rings", 4, "cross_dissolve", Move::Pull}, {"The kiss", 4, "dip_to_white", Move::Push}, {"Party", 4, "cross_dissolve", Move::Right},
                  {"First dance", 8, nullptr, Move::Pull}});
         b.text("occasion_wedding", "Anna & Leo\nJUNE 12", 0.8, 5, {0.0f, 0.0f}, 150.0f);
         b.sticker("gold_divider", 1.2, 4.6, {0.0f, 0.18f}, 1.3f);
         b.text("title_quote", "I do", 16.3, 3.4, {0.0f, 0.30f}, 90.0f);
         b.text("occasion_wedding", "Happily ever after\nTHANK YOU FOR SHARING OUR DAY", 28.8, 7, {0.0f, 0.0f}, 116.0f);
     }},
    {{"wedding_save_date", "Save the Date", "Wedding", "A vertical invitation to send to guests", "vertical invitation love story",
      H, W, "music_quiet_morning", 72, 3.5},
     [](Builder& b) {
         b.look("rosy_glow", 0.6f);
         b.shots({{"Photo of you two", 7, "blur_dissolve", Move::Push}, {"Second photo", 8, nullptr, Move::Pull}});
         b.panel(0x2A1420, 0.38f, kFull, 0, 15);
         b.text("occasion_save_date", "SAVE THE DATE", 0.6, 6, {0.0f, -0.02f}, 50.0f);
         b.sticker("wedding_rings", 0.9, 5.7, {0.0f, -0.17f}, 0.8f);
         b.text("occasion_wedding", "Anna & Leo\nJUNE 12", 7.4, 7.6, {0.0f, -0.06f}, 92.0f);
         b.text("title_quote", "Old Mill Garden\nat 3 o'clock", 8.6, 6.4, {0.0f, 0.14f}, 48.0f);
         b.sticker("anim_floating_hearts", 8.6, 6.4, {0.0f, 0.34f}, 1.4f);
     }},
    {{"wedding_album", "Wedding Album", "Wedding", "Photos in white frames on a rose background", "photo love slideshow elegant",
      W, H, "music_first_dance", 72},
     [](Builder& b) {
         b.background(0xEBD5D3);
         b.look("bridal_white", 0.6f);
         const RectF big{0.20f, 0.10f, 0.60f, 0.72f};
         const RectF left{0.08f, 0.13f, 0.38f, 0.66f};
         const RectF right{0.54f, 0.13f, 0.38f, 0.66f};
         const auto framed = [&](const char* label, double at, double beats, const RectF& r) {
             b.panel(0xFFFFFF, 1.0f, {r.x - 0.012f, r.y - 0.021f, r.width + 0.024f, r.height + 0.042f}, at, beats, kMain);
             b.cell(label, at, beats, r);
         };
         constexpr ColorRGBA ink{0.42f, 0.22f, 0.24f, 1.0f};
         framed("The couple", 0, 6, big);
         b.text("title_quote", "Anna & Leo", 0.8, 5.2, {0.0f, 0.41f}, 70.0f, ink);
         framed("Photo 2", 6, 6, left);
         framed("Photo 3", 7, 5, right);
         b.text("title_quote", "June 12", 6.8, 5.2, {0.0f, 0.40f}, 60.0f, ink);
         framed("Photo 4", 12, 6, left);
         framed("Photo 5", 13, 5, right);
         b.sticker("heart", 13.5, 4.5, {0.0f, 0.0f}, 0.45f);
         framed("Last photo", 18, 7, big);
         b.text("title_quote", "Forever starts here", 18.8, 6.2, {0.0f, 0.41f}, 64.0f, ink);
     }},
    {{"wedding_invitation", "Golden Invitation", "Wedding", "Your names in gold over one picture", "invitation post square elegant",
      1080, 1350, "music_photo_album", 90, 4.5},
     [](Builder& b) {
         b.shots({{"Your photo", 18, nullptr, Move::Push}});
         b.panel(0x1C1206, 0.55f, kFull, 0, 18);
         b.text("title_quote", "Together with their families", 0.8, 17.2, {0.0f, -0.32f}, 42.0f);
         b.text("occasion_festive", "Anna & Leo\nINVITE YOU TO THEIR WEDDING", 1.6, 16.4, {0.0f, -0.08f}, 128.0f);
         b.sticker("gold_divider", 2.5, 15.5, {0.0f, 0.08f}, 1.4f);
         b.text("title_quote", "Saturday, June 12\nOld Mill Garden", 3.5, 14.5, {0.0f, 0.22f}, 54.0f);
     }},

    // ---- Birthdays ------------------------------------------------------------------------------
    {{"birthday_party", "Birthday Party", "Birthday", "Colorful party moments with balloons", "party fun kids celebration",
      W, H, "music_party_balloons", 126},
     [](Builder& b) {
         b.look("candy_bright", 0.8f);
         b.shots({{"Birthday child", 8, "iris_circle", Move::Push}, {"Guests", 4, "slide_left", Move::Pull}, {"Games", 4, "slide_left", Move::Push},
                  {"Gifts", 4, "slide_left", Move::Left}, {"Cake", 8, "zoom_in", Move::Push}, {"Group photo", 8, nullptr, Move::Pull}});
         b.text("occasion_birthday", "Happy Birthday Mia!", 0.5, 7.5, {0.0f, 0.28f}, 130.0f);
         b.sticker("anim_balloons", 0.5, 7.5, {-0.38f, -0.14f}, 1.6f);
         b.sticker("anim_balloons", 1.0, 7.0, {0.38f, -0.14f}, 1.6f);
         b.sticker("gift_box", 16.4, 3.4, {0.38f, 0.28f}, 0.9f);
         b.text("social_big_words", "MAKE A WISH!", 20.5, 7, {0.0f, -0.34f}, 110.0f);
         b.sticker("anim_confetti", 28, 8, {-0.28f, -0.15f}, 2.6f);
         b.sticker("anim_confetti", 28.7, 7.3, {0.28f, -0.10f}, 2.6f);
         b.text("title_main", "Thank you all\nBEST PARTY EVER", 29, 7, {0.0f, 0.28f}, 110.0f);
     }},
    {{"birthday_story", "Birthday Story", "Birthday", "A vertical greeting for a friend", "vertical wishes friend story",
      H, W, "music_happy_hop", 120, 10.8},
     [](Builder& b) {
         b.look("vivid_pop", 0.6f);
         b.shots({{"Funny photo", 6, "spin_cw", Move::Push}, {"You two", 6, "slide_up", Move::Pull}, {"Old photo", 6, "slide_up", Move::Push},
                  {"Best photo", 10, nullptr, Move::Push}});
         b.text("social_hook", "GUESS WHAT DAY IT IS", 0.4, 5.6, {0.0f, -0.30f}, 44.0f);
         b.text("social_question", "Best friend since 2010", 6.4, 5.2, {0.0f, 0.32f}, 40.0f);
         b.text("social_question", "Still the same", 12.4, 5.2, {0.0f, 0.32f}, 48.0f);
         b.text("occasion_birthday", "Happy\nBirthday!", 18.5, 9.5, {0.0f, 0.26f}, 120.0f);
         b.sticker("birthday_cake", 19, 9, {0.0f, -0.32f}, 1.0f);
         b.sticker("anim_confetti", 18.2, 9.8, {0.0f, -0.10f}, 2.6f);
     }},
    {{"birthday_countdown", "Through the Years", "Birthday", "One picture for each part of life", "slideshow family age milestone",
      W, H, "music_photo_album", 90},
     [](Builder& b) {
         b.look("instant_photo", 0.6f);
         b.shots({{"As a baby", 6, "cross_dissolve", Move::Push}, {"At school", 6, "cross_dissolve", Move::Left}, {"Growing up", 6, "cross_dissolve", Move::Push},
                  {"Big moment", 6, "cross_dissolve", Move::Right}, {"Today", 10, nullptr, Move::Push}});
         b.text("three_d_gold", "50 YEARS", 0.5, 5.2, {0.0f, 0.0f}, 180.0f);
         b.text("social_question", "First day at school", 6.6, 5.0, {0.0f, 0.36f}, 46.0f);
         b.text("social_question", "Those were the days", 12.6, 5.0, {0.0f, 0.36f}, 46.0f);
         b.text("social_question", "A big step", 18.6, 5.0, {0.0f, 0.36f}, 46.0f);
         b.text("occasion_birthday", "Happy Birthday, Dad!", 24.8, 9.2, {0.0f, 0.30f}, 118.0f);
         b.sticker("crown", 25.5, 8.5, {0.0f, -0.34f}, 0.9f);
     }},
    {{"birthday_invitation", "Party Invitation", "Birthday", "A bright invitation with place and time", "invitation post square kids",
      H, H, "music_party_balloons", 126, 3.5},
     [](Builder& b) {
         b.background(0x6D28D9);
         b.panel(0xFDE047, 1.0f, {0.22f, 0.27f, 0.56f, 0.44f}, 0.5, 23.5, kMain, In::PopZoom);
         b.cell("Birthday child", 1, 23, {0.24f, 0.29f, 0.52f, 0.40f}, kCells, In::PopZoom);
         b.text("occasion_birthday", "Mia turns 7!", 1.5, 22.5, {0.0f, -0.36f}, 132.0f);
         b.sticker("party_hat", 2, 22, {-0.36f, 0.0f}, 0.9f, -14.0f);
         b.sticker("anim_balloons", 2.5, 21.5, {0.37f, 0.0f}, 1.1f);
         b.text("title_main", "Saturday at 3\nPARTY AT OUR HOUSE", 3, 21, {0.0f, 0.34f}, 84.0f);
         b.sticker("anim_confetti", 1.5, 22.5, {0.0f, -0.05f}, 4.4f);
     }},
};

constexpr std::array<std::string_view, 10> kCategories{"Reels", "YouTube Shorts", "TikTok", "Instagram", "Intro",
                                                       "Outro", "Slideshow", "Business", "Wedding", "Birthday"};

} // namespace

std::span<const VideoTemplateInfo> videoTemplates() noexcept {
    static const std::vector<VideoTemplateInfo> kInfos = [] {
        std::vector<VideoTemplateInfo> infos;
        for (const Entry& entry : kEntries) {
            infos.push_back(entry.info);
        }
        return infos;
    }();
    return kInfos;
}

const VideoTemplateInfo* findVideoTemplate(std::string_view id) noexcept {
    for (const VideoTemplateInfo& info : videoTemplates()) {
        if (info.id == id) {
            return &info;
        }
    }
    return nullptr;
}

Result<TemplatePackage> buildVideoTemplate(std::string_view id) {
    for (const Entry& entry : kEntries) {
        if (entry.info.id == id) {
            Builder builder(entry.info);
            entry.fill(builder);
            return builder.build();
        }
    }
    return Err(ErrorCode::NotFound, "Unknown template: " + std::string(id));
}

std::span<const std::string_view> videoTemplateCategories() noexcept {
    return kCategories;
}

std::string_view browserCategoryOf(const TemplateManifest& manifest) noexcept {
    for (const std::string_view category : kCategories) {
        if (manifest.category == category) {
            return category;
        }
    }
    if (manifest.category == "Social / Reels" || manifest.category == "Social") {
        return "Reels";
    }
    if (manifest.category == "YouTube" || manifest.category == "YouTube Intro") {
        return "Intro";
    }
    if (manifest.category.starts_with("Promo")) {
        return "Business";
    }
    return "Custom";
}

} // namespace cutpro::core
