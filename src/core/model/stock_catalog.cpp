#include <cutpro/core/model/stock_catalog.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>

namespace cutpro::core {

namespace {

using enum StockShader;
constexpr StockKind V = StockKind::Video;
constexpr StockKind I = StockKind::Image;

constexpr StockItem kItems[] = {
    // ---- Looping videos -------------------------------------------------------------------------
    {"vid_sunset_clouds", "Sunset Clouds", V, "Nature", "sky evening orange warm travel", Nature, 0,
     {0x2B2E5F, 0x8C4A7B, 0xF0805A, 0xFFC27A}, 3.0f, 1.0f, 1.0f, 8.0},
    {"vid_drifting_clouds", "Drifting Clouds", V, "Nature", "sky blue day white air", Nature, 0,
     {0x2F74C8, 0x5B9BE0, 0x9CC8F2, 0xDCEEFB}, 11.0f, 1.0f, 0.12f, 8.0},
    {"vid_ocean_sunset", "Ocean at Sunset", V, "Nature", "sea water waves beach evening travel", Nature, 3,
     {0x1B2547, 0x7A3F63, 0xF0885C, 0xFFC978}, 2.0f, 1.0f, 1.0f, 8.0},
    {"vid_blue_ocean", "Blue Ocean", V, "Nature", "sea water waves day calm travel", Nature, 3,
     {0x0B4F86, 0x3E93C9, 0xA9DAF0, 0xFFF6DC}, 5.0f, 1.0f, 0.55f, 8.0},
    {"vid_misty_mountains", "Misty Mountains", V, "Nature", "hills fog morning landscape travel", Nature, 4,
     {0x16303A, 0x8FB4BD, 0x4F7F8B, 0xF6E3C8}, 4.0f, 1.0f, 0.8f, 10.0},
    {"vid_snowfall", "Snowfall", V, "Nature", "snow winter christmas holiday trees", Nature, 5,
     {0x1E3354, 0x2C4A66, 0x93AECB, 0xF4F8FF}, 6.0f, 1.0f, 1.0f, 8.0},
    {"vid_under_water", "Under Water", V, "Nature", "sea ocean bubbles diving blue", Nature, 6,
     {0x02233F, 0x0B5C86, 0x1D93B5, 0xC6F7F4}, 7.0f, 1.0f, 1.0f, 8.0},
    {"vid_starry_night", "Starry Night", V, "Sky & Space", "stars milky way galaxy space dark", Nature, 1,
     {0x050816, 0x10183A, 0x5C4B9A, 0xE7A7B4}, 8.0f, 1.0f, 1.0f, 8.0},
    {"vid_northern_lights", "Northern Lights", V, "Sky & Space", "aurora night green stars", Nature, 2,
     {0x040B1C, 0x0B2140, 0x2BE39B, 0x7A5CF0}, 2.0f, 1.0f, 1.0f, 10.0},
    {"vid_soft_gradient", "Soft Gradient", V, "Backgrounds", "calm business clean blue purple", Abstract, 0,
     {0x4338CA, 0x7C3AED, 0x2563EB, 0x22D3EE}, 2.0f, 1.0f, 1.0f, 8.0},
    {"vid_warm_gradient", "Warm Gradient", V, "Backgrounds", "calm pink peach orange beauty", Abstract, 0,
     {0xF97316, 0xFB7185, 0xFDBA74, 0xF9A8D4}, 9.0f, 1.0f, 1.0f, 8.0},
    {"vid_blue_silk", "Blue Silk", V, "Backgrounds", "waves cloth elegant luxury", Abstract, 1,
     {0x0B1B4D, 0x1D4ED8, 0x3B82F6, 0xBFDBFE}, 1.0f, 1.0f, 1.0f, 8.0},
    {"vid_rose_silk", "Rose Silk", V, "Backgrounds", "waves cloth elegant wedding pink", Abstract, 1,
     {0x9D4B62, 0xD48A9C, 0xEFC1C9, 0xFFF1EE}, 6.0f, 0.9f, 1.0f, 8.0},
    {"vid_ink_flow", "Ink Flow", V, "Backgrounds", "smoke liquid art purple", Abstract, 2,
     {0x12062B, 0x6D28D9, 0xDB2777, 0xFDBA74}, 3.0f, 1.0f, 1.0f, 10.0},
    {"vid_pop_dots", "Pop Dots", V, "Backgrounds", "halftone comic fun yellow", Abstract, 8,
     {0xFDE047, 0xFACC15, 0xF97316, 0xFFFFFF}, 1.0f, 1.0f, 1.0f, 6.0},
    {"vid_sun_rays", "Sun Rays", V, "Backgrounds", "sunburst retro fun kids", Abstract, 11,
     {0xF59E0B, 0xFBBF24, 0xFEF3C7, 0xFFFFFF}, 1.0f, 1.0f, 1.0f, 6.0},
    {"vid_neon_waves", "Neon Waves", V, "Technology", "lines music glow purple blue", Abstract, 3,
     {0x070B1F, 0x22D3EE, 0x8B5CF6, 0xF472B6}, 1.0f, 1.0f, 1.0f, 8.0},
    {"vid_neon_grid", "Neon Grid", V, "Technology", "synthwave retro gaming eighties sun", Abstract, 4,
     {0x0B0524, 0x4C1D95, 0xF43F9E, 0xFDE047}, 3.0f, 1.0f, 1.0f, 6.0},
    {"vid_hexagon_tech", "Hexagon Tech", V, "Technology", "science digital data blue", Abstract, 5,
     {0x04101F, 0x0B2B4A, 0x0EA5E9, 0x67E8F9}, 4.0f, 1.0f, 1.0f, 8.0},
    {"vid_data_field", "Data Field", V, "Technology", "dots digital network business blue", Abstract, 6,
     {0x030712, 0x0B2A55, 0x2563EB, 0x5EEAD4}, 2.0f, 1.0f, 1.0f, 8.0},
    {"vid_light_tunnel", "Light Tunnel", V, "Technology", "speed warp space gaming", Abstract, 7,
     {0x030410, 0x3B82F6, 0xA855F7, 0xE0F2FE}, 5.0f, 1.0f, 1.0f, 6.0},
    {"vid_city_skyline", "City Skyline", V, "City", "night buildings windows urban water", Light, 1,
     {0x0A1030, 0x2A2A66, 0x9A4C8C, 0xFFD27A}, 3.0f, 1.0f, 1.0f, 8.0},
    {"vid_city_bokeh", "City Bokeh", V, "City", "lights night blurred street", Light, 0,
     {0x070B1C, 0x141B3C, 0x38BDF8, 0xFB923C}, 6.0f, 1.0f, 1.0f, 8.0},
    {"vid_stage_lights", "Stage Lights", V, "City", "concert music party show crowd", Light, 6,
     {0x080616, 0x1C1147, 0x7C3AED, 0x22D3EE}, 2.0f, 1.0f, 1.0f, 8.0},
    {"vid_golden_bokeh", "Golden Bokeh", V, "Celebration", "lights wedding party gold elegant", Light, 0,
     {0x1C1206, 0x3B2508, 0xF59E0B, 0xFDE68A}, 2.0f, 1.0f, 1.0f, 8.0},
    {"vid_confetti", "Confetti", V, "Celebration", "party birthday new year fun", Light, 2,
     {0x4338CA, 0x22D3EE, 0xF472B6, 0xFDE047}, 5.0f, 1.0f, 1.0f, 8.0},
    {"vid_fireworks", "Fireworks", V, "Celebration", "new year party night festival", Light, 3,
     {0x050714, 0x151A3F, 0xF472B6, 0xFDE68A}, 4.0f, 1.0f, 1.0f, 8.0, false, 0.62f},
    {"vid_floating_hearts", "Floating Hearts", V, "Celebration", "love valentine wedding pink", Light, 4,
     {0xFDA4AF, 0xE11D62, 0xFB7185, 0xFFE4E6}, 3.0f, 1.0f, 1.0f, 8.0},
    {"vid_gold_dust", "Gold Dust", V, "Celebration", "glitter particles luxury awards", Light, 5,
     {0x0B0805, 0x2A1B07, 0xD69E2E, 0xFFF3C4}, 7.0f, 1.0f, 1.0f, 8.0},
    {"ovl_light_leak", "Light Leak", V, "Overlays", "film warm flare retro", Light, 7,
     {0x000000, 0xB91C1C, 0xF97316, 0xFDE68A}, 2.0f, 1.0f, 1.0f, 8.0, true, 0.15f},
    {"ovl_film_dust", "Film Dust", V, "Overlays", "old movie scratches vintage retro", Light, 8,
     {0x000000, 0x000000, 0xFFFFFF, 0xFFE9C4}, 3.0f, 1.0f, 1.0f, 8.0, true, 0.30f},
    {"ovl_sparkles", "Sparkles", V, "Overlays", "glitter stars magic beauty", Light, 9,
     {0x000000, 0x000000, 0xFDE68A, 0xFFFFFF}, 4.0f, 1.0f, 1.0f, 6.0, true, 0.40f},
    {"ovl_snow", "Falling Snow", V, "Overlays", "winter christmas holiday", Nature, 5,
     {0x000000, 0x000000, 0xFFFFFF, 0xFFFFFF}, 9.0f, 1.0f, 1.0f, 8.0, true, 0.0f},
    {"ovl_bokeh", "Bokeh Lights", V, "Overlays", "dreamy soft wedding lights", Light, 0,
     {0x000000, 0x000000, 0xF9A8D4, 0xFDE68A}, 12.0f, 1.0f, 1.0f, 8.0, true, 0.0f},

    // ---- Pictures -------------------------------------------------------------------------------
    {"img_mountain_dawn", "Mountain Dawn", I, "Landscapes", "hills morning mist travel", Nature, 4,
     {0x2A2145, 0xE7A08C, 0x8A5A86, 0xFFE3B8}, 14.0f},
    {"img_mountain_night", "Mountain Night", I, "Landscapes", "hills moon blue dark", Nature, 4,
     {0x050B1E, 0x2B4A7E, 0x16305C, 0xC9DBF5}, 21.0f, 1.0f, 0.9f},
    {"img_green_valley", "Green Valley", I, "Landscapes", "hills forest nature spring", Nature, 4,
     {0x123524, 0xA9CFA4, 0x3F7D56, 0xFDF4CF}, 33.0f, 1.0f, 0.7f},
    {"img_ocean_dawn", "Ocean Dawn", I, "Landscapes", "sea water sunrise beach travel", Nature, 3,
     {0x28355E, 0xB5657F, 0xF7B08A, 0xFFE0A6}, 8.0f},
    {"img_evening_sky", "Evening Sky", I, "Landscapes", "clouds sunset pink", Nature, 0,
     {0x35336E, 0xA0548D, 0xF38C82, 0xFFD39B}, 24.0f},
    {"img_summer_sky", "Summer Sky", I, "Landscapes", "clouds blue day", Nature, 0,
     {0x1E6FC9, 0x4C98E3, 0x96C9F5, 0xE4F3FD}, 42.0f, 0.9f, 0.1f},
    {"img_winter_forest", "Winter Forest", I, "Landscapes", "snow trees christmas", Nature, 5,
     {0x24406B, 0x274B5E, 0xA8C1DC, 0xFBFDFF}, 15.0f},
    {"img_milky_way", "Milky Way", I, "Landscapes", "stars space galaxy night", Nature, 1,
     {0x03050F, 0x0C1433, 0x3F62B8, 0xF0B48C}, 17.0f},
    {"img_green_aurora", "Green Aurora", I, "Landscapes", "northern lights night sky", Nature, 2,
     {0x030A17, 0x09263A, 0x34E5A5, 0x2DA8E0}, 9.0f},
    {"img_city_night", "City at Night", I, "Landscapes", "skyline buildings windows urban", Light, 1,
     {0x070C22, 0x1E2C5C, 0x4A6FB0, 0xFFE0A0}, 12.0f},
    {"img_city_dusk", "City at Dusk", I, "Landscapes", "skyline buildings sunset urban", Light, 1,
     {0x2A1B4E, 0x8B3F78, 0xF2795C, 0xFFD58A}, 19.0f},
    {"img_peach_gradient", "Peach Gradient", I, "Gradients", "soft warm beauty", Abstract, 0,
     {0xFDBA9B, 0xFDE0C5, 0xF79AA5, 0xFFF1E0}, 3.0f},
    {"img_ocean_gradient", "Ocean Gradient", I, "Gradients", "blue business clean", Abstract, 0,
     {0x0C4A6E, 0x0EA5E9, 0x155E9C, 0x67E8F9}, 5.0f},
    {"img_mint_gradient", "Mint Gradient", I, "Gradients", "green fresh health", Abstract, 0,
     {0x6EE7B7, 0xD1FAE5, 0x34D3B0, 0xECFDF5}, 8.0f},
    {"img_candy_gradient", "Candy Gradient", I, "Gradients", "pink purple fun", Abstract, 0,
     {0xF472B6, 0xA78BFA, 0x60A5FA, 0xFBCFE8}, 12.0f},
    {"img_midnight_gradient", "Midnight Gradient", I, "Gradients", "dark navy business", Abstract, 0,
     {0x020617, 0x1E1B4B, 0x0F172A, 0x334CA8}, 15.0f},
    {"img_blue_facets", "Blue Facets", I, "Patterns", "low poly triangles business", Abstract, 9,
     {0x0B1E4F, 0x1D4ED8, 0x38A3F5, 0xC7E6FF}, 2.0f},
    {"img_sunset_facets", "Sunset Facets", I, "Patterns", "low poly triangles warm", Abstract, 9,
     {0x4C1D65, 0xBE185D, 0xF97316, 0xFDE68A}, 7.0f},
    {"img_party_shapes", "Party Shapes", I, "Patterns", "memphis birthday fun kids", Abstract, 10,
     {0xFFF7ED, 0xF472B6, 0x22B8CF, 0xFBBF24}, 4.0f},
    {"img_dark_shapes", "Night Shapes", I, "Patterns", "memphis bold fun", Abstract, 10,
     {0x1E1B4B, 0xF43F9E, 0x22D3EE, 0xFDE047}, 9.0f},
    {"img_red_rays", "Red Rays", I, "Patterns", "sunburst retro sale", Abstract, 11,
     {0xDC2626, 0xEF4444, 0xFCA5A5, 0xFFFFFF}, 1.0f},
    {"img_comic_dots", "Comic Dots", I, "Patterns", "halftone pop blue", Abstract, 8,
     {0x7DD3FC, 0x38BDF8, 0x0369A1, 0xFFFFFF}, 1.0f},
    {"img_golden_lights", "Golden Lights", I, "Patterns", "bokeh wedding party elegant", Light, 0,
     {0x241505, 0x51330C, 0xFBBF24, 0xFFF3C4}, 21.0f},
    {"img_pink_lights", "Pink Lights", I, "Patterns", "bokeh love wedding valentine", Light, 0,
     {0x4A1230, 0x8C2A55, 0xF9A8D4, 0xFFE4E6}, 26.0f},
    {"img_white_paper", "White Paper", I, "Textures", "clean plain sheet", Texture, 0,
     {0xF6F3EC, 0xE9E4D8, 0xB9B0A0, 0xFFFFFF}, 2.0f, 1.0f, 0.10f},
    {"img_craft_paper", "Craft Paper", I, "Textures", "brown cardboard handmade", Texture, 0,
     {0xC79B6B, 0xB38655, 0x7E5A35, 0xFFFFFF}, 6.0f, 1.0f, 0.55f},
    {"img_oak_wood", "Oak Wood", I, "Textures", "table planks warm food", Texture, 1,
     {0x7A4E2A, 0xA8743F, 0xC8965B, 0xE3BD87}, 3.0f},
    {"img_dark_wood", "Dark Wood", I, "Textures", "table planks walnut food", Texture, 1,
     {0x21130B, 0x3C2415, 0x5A3820, 0x7B5233}, 8.0f},
    {"img_white_marble", "White Marble", I, "Textures", "stone luxury clean beauty", Texture, 2,
     {0xF4F3F1, 0xDFDDDA, 0x8D8A88, 0xC9A35B}, 3.0f, 1.0f, 0.45f},
    {"img_black_marble", "Black Marble", I, "Textures", "stone luxury gold dark", Texture, 2,
     {0x0E0F12, 0x24262C, 0xA9A6A0, 0xD6A94A}, 11.0f, 1.0f, 0.8f},
    {"img_concrete", "Concrete", I, "Textures", "wall grey urban industrial", Texture, 3,
     {0x8E9092, 0xBDBEBD, 0x000000, 0xFFFFFF}, 4.0f},
    {"img_linen", "Linen", I, "Textures", "cloth fabric natural", Texture, 4,
     {0xCBBFA9, 0xEAE2D2, 0x000000, 0xFFFFFF}, 5.0f},
    {"img_brushed_metal", "Brushed Metal", I, "Textures", "steel silver industrial", Texture, 5,
     {0x6B7078, 0xB4BAC2, 0xF3F5F8, 0xFFFFFF}, 0.2f},
    {"img_terrazzo", "Terrazzo", I, "Textures", "stone floor modern", Texture, 6,
     {0xF3EEE6, 0xD98E73, 0x5E7F8C, 0xE3B95B}, 3.0f},
    {"img_rose_watercolor", "Rose Watercolor", I, "Textures", "paint wedding soft pink art", Texture, 7,
     {0xF5A3B7, 0xF9C9B6, 0xD9A5D6, 0xFBD5DD}, 4.0f},
    {"img_blue_watercolor", "Blue Watercolor", I, "Textures", "paint art sea soft", Texture, 7,
     {0x7DB9E8, 0x8FD3D1, 0x9BA8E8, 0xBFE3F5}, 9.0f},
    {"img_chalkboard", "Chalkboard", I, "Textures", "school education menu black", Texture, 8,
     {0x1C2A26, 0x2F433D, 0x000000, 0xFFFFFF}, 5.0f},
};

[[nodiscard]] char lower(char c) noexcept {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

[[nodiscard]] bool containsNoCase(std::string_view text, std::string_view word) noexcept {
    return std::search(text.begin(), text.end(), word.begin(), word.end(),
                       [](char a, char b) { return lower(a) == lower(b); }) != text.end();
}

} // namespace

bool matchesAllWords(std::string_view query, std::span<const std::string_view> fields) {
    std::size_t at = 0;
    while (at < query.size()) {
        const std::size_t from = query.find_first_not_of(" \t", at);
        if (from == std::string_view::npos) {
            break;
        }
        const std::size_t to = std::min(query.find_first_of(" \t", from), query.size());
        const std::string_view word = query.substr(from, to - from);
        if (std::none_of(fields.begin(), fields.end(), [&](std::string_view f) { return containsNoCase(f, word); })) {
            return false;
        }
        at = to;
    }
    return true;
}

std::span<const StockItem> stockLibrary() noexcept {
    return kItems;
}

const StockItem* findStockItem(std::string_view id) noexcept {
    const auto it = std::find_if(std::begin(kItems), std::end(kItems), [&](const StockItem& s) { return s.id == id; });
    return it != std::end(kItems) ? &*it : nullptr;
}

std::vector<std::string_view> stockCategories(StockKind kind) {
    std::vector<std::string_view> out;
    for (const StockItem& s : kItems) {
        if (s.kind == kind && std::find(out.begin(), out.end(), s.category) == out.end()) {
            out.push_back(s.category);
        }
    }
    return out;
}

std::vector<const StockItem*> searchStock(StockKind kind, std::string_view category, std::string_view query) {
    std::vector<const StockItem*> out;
    for (const StockItem& s : kItems) {
        const std::array<std::string_view, 3> fields{s.name, s.category, s.keywords};
        if (s.kind == kind && (category.empty() || category == "All" || category == s.category) &&
            matchesAllWords(query, fields)) {
            out.push_back(&s);
        }
    }
    return out;
}

StockShape stockShapeFor(std::uint32_t canvasWidth, std::uint32_t canvasHeight) noexcept {
    if (canvasWidth == 0 || canvasHeight == 0) {
        return StockShape::Landscape;
    }
    const double ratio = static_cast<double>(canvasWidth) / canvasHeight;
    return ratio > 1.25 ? StockShape::Landscape : ratio < 0.7 ? StockShape::Portrait : StockShape::Square;
}

StockSize stockSize(StockShape shape) noexcept {
    switch (shape) {
        case StockShape::Portrait: return {1080, 1920};
        case StockShape::Square: return {1440, 1440};
        case StockShape::Landscape: break;
    }
    return {1920, 1080};
}

std::string_view stockShapeName(StockShape shape) noexcept {
    switch (shape) {
        case StockShape::Portrait: return "portrait";
        case StockShape::Square: return "square";
        case StockShape::Landscape: break;
    }
    return "landscape";
}

namespace {

[[nodiscard]] bool isFree(const Track& track, const TimeRange& range) {
    return std::none_of(track.clips.begin(), track.clips.end(), [&](const Clip& c) { return c.timelineRange().overlaps(range); });
}

TrackId insertInto(Track& track, Clip clip) {
    const auto at = std::upper_bound(track.clips.begin(), track.clips.end(), clip,
                                     [](const Clip& a, const Clip& b) { return a.timelineStart < b.timelineStart; });
    track.clips.insert(at, std::move(clip));
    return track.id;
}

} // namespace

Result<TrackId> placeClipOnTop(Sequence& sequence, Clip clip) {
    if (clip.duration.value() <= 0 || clip.timelineStart.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "The clip needs a length and a valid start");
    }
    const TimeRange range = clip.timelineRange();
    std::size_t above = 0; // First track over everything that plays at the same time
    std::size_t lastVideo = 0;
    std::size_t videoTracks = 0;
    for (std::size_t i = 0; i < sequence.tracks.size(); ++i) {
        if (sequence.tracks[i].type != TrackType::Video) {
            continue;
        }
        ++videoTracks;
        lastVideo = i + 1;
        if (!isFree(sequence.tracks[i], range)) {
            above = i + 1;
        }
    }
    for (std::size_t i = above; i < sequence.tracks.size(); ++i) {
        if (sequence.tracks[i].type == TrackType::Video && !sequence.tracks[i].locked) {
            return insertInto(sequence.tracks[i], std::move(clip));
        }
    }
    Track track;
    track.type = TrackType::Video;
    for (std::size_t n = videoTracks + 1; track.id.empty(); ++n) {
        const TrackId candidate{"v" + std::to_string(n)};
        if (std::none_of(sequence.tracks.begin(), sequence.tracks.end(), [&](const Track& t) { return t.id == candidate; })) {
            track.id = candidate;
            track.name = "V" + std::to_string(n) + "  \xE2\x80\xA2  Overlay";
        }
    }
    const auto at = sequence.tracks.insert(sequence.tracks.begin() + static_cast<std::ptrdiff_t>(lastVideo), std::move(track));
    return insertInto(*at, std::move(clip));
}

Result<TrackId> placeClipAtEnd(Sequence& sequence, Clip clip) {
    for (Track& track : sequence.tracks) {
        if (track.type != TrackType::Video || track.locked) {
            continue;
        }
        RationalTime end{0, sequence.frameRate};
        for (const Clip& c : track.clips) {
            end = std::max(end, c.timelineRange().end().rescaledTo(sequence.frameRate, RoundingMode::Ceil));
        }
        clip.timelineStart = end;
        return insertInto(track, std::move(clip));
    }
    return Err(ErrorCode::InvalidState, "Every video track is locked");
}

} // namespace cutpro::core
