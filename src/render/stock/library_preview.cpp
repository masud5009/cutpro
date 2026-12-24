#include <cutpro/render/stock/library_preview.h>

#include <cutpro/core/commands/template_commands.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/stock_catalog.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/model/video_fx_catalog.h>
#include <cutpro/core/model/video_template_catalog.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>
#include <cutpro/render/stock/stock_renderer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <list>
#include <string>
#include <utility>

namespace cutpro::render {

namespace {

constexpr std::string_view kSampleA = "img_ocean_dawn";
constexpr std::string_view kSampleB = "img_city_dusk";
constexpr std::int64_t kEffectFrames = 60;
constexpr std::string_view kSamplePrefix = "sample:";

[[nodiscard]] std::shared_ptr<const media::VideoFrame> toNv12(const ReadbackRgbaFrame& in) {
    auto out = std::make_shared<media::VideoFrame>();
    out->width = in.width;
    out->height = in.height;
    out->strideY = in.width;
    out->strideUV = in.width;
    out->colorSpace = core::ColorSpace::bt709Limited();
    out->planeY.resize(static_cast<std::size_t>(in.width) * in.height);
    out->planeUV.resize(static_cast<std::size_t>(in.width) * (in.height / 2U));
    const auto code = [](float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 255.0f) + 0.5f); };
    const auto pixel = [&](std::uint32_t x, std::uint32_t y) { return &in.pixels[static_cast<std::size_t>(y) * in.strideBytes + x * 4U]; };
    const auto luma = [](const float r, const float g, const float b) { return 0.2126f * r + 0.7152f * g + 0.0722f * b; };
    for (std::uint32_t y = 0; y < in.height; ++y) {
        for (std::uint32_t x = 0; x < in.width; ++x) {
            const std::uint8_t* p = pixel(x, y);
            out->planeY[static_cast<std::size_t>(y) * in.width + x] = code(16.0f + luma(p[0], p[1], p[2]) * 219.0f / 255.0f);
        }
    }
    for (std::uint32_t y = 0; y + 1 < in.height; y += 2) {
        for (std::uint32_t x = 0; x + 1 < in.width; x += 2) {
            std::array<float, 3> sum{};
            for (const std::uint8_t* p : {pixel(x, y), pixel(x + 1, y), pixel(x, y + 1), pixel(x + 1, y + 1)}) {
                for (std::size_t c = 0; c < 3; ++c) {
                    sum[c] += static_cast<float>(p[c]) * 0.25f;
                }
            }
            const float l = luma(sum[0], sum[1], sum[2]);
            std::uint8_t* uv = &out->planeUV[static_cast<std::size_t>(y / 2U) * in.width + x];
            uv[0] = code(128.0f + (sum[2] - l) / 1.8556f * 224.0f / 255.0f);
            uv[1] = code(128.0f + (sum[0] - l) / 1.5748f * 224.0f / 255.0f);
        }
    }
    return out;
}

[[nodiscard]] core::MediaAsset sampleAsset(std::string_view stockId, std::uint32_t width, std::uint32_t height) {
    core::MediaAsset asset;
    asset.id = core::AssetId{std::string(kSamplePrefix) + std::string(stockId)};
    asset.name = std::string(stockId);
    asset.kind = core::MediaKind::Video;
    asset.filePath = std::filesystem::path(std::string(stockId)); // Never opened; an empty path means "placeholder"
    asset.duration = core::RationalTime{36000, core::kRate30};
    asset.video = core::VideoStreamInfo{width, height, core::kRate30, false, "nv12", "stock", core::ColorSpace::bt709Limited()};
    return asset;
}

[[nodiscard]] core::Clip sampleClip(const char* id, const core::MediaAsset& asset, std::int64_t start, std::int64_t frames) {
    core::Clip clip;
    clip.id = core::ClipId{id};
    clip.source = core::MediaClipSource{asset.id};
    clip.timelineStart = core::RationalTime{start, core::kRate30};
    clip.duration = core::RationalTime{frames, core::kRate30};
    clip.sourceIn = core::RationalTime{300, core::kRate30}; // Room before and after for transitions
    return clip;
}

} // namespace

std::string_view sampleStockFor(std::string_view category, std::size_t index) noexcept {
    using List = std::array<std::string_view, 8>;
    static constexpr List kTravel{"img_ocean_dawn", "img_summer_sky", "img_green_valley", "img_city_dusk",
                                  "img_mountain_dawn", "img_evening_sky", "img_green_aurora", "img_winter_forest"};
    static constexpr List kLively{"img_candy_gradient", "img_city_dusk", "img_ocean_dawn", "img_evening_sky",
                                  "img_sunset_facets", "img_golden_lights", "img_dark_shapes", "img_green_aurora"};
    static constexpr List kBusiness{"img_city_night", "img_blue_facets", "img_ocean_gradient", "img_city_dusk",
                                    "img_midnight_gradient", "img_summer_sky", "img_brushed_metal", "img_mountain_night"};
    static constexpr List kLove{"img_pink_lights", "img_rose_watercolor", "img_golden_lights", "img_peach_gradient",
                                "img_evening_sky", "img_white_marble", "img_ocean_dawn", "img_pink_lights"};
    static constexpr List kParty{"img_party_shapes", "img_candy_gradient", "img_golden_lights", "img_comic_dots",
                                 "img_dark_shapes", "img_pink_lights", "img_sunset_facets", "img_evening_sky"};
    const List& list = category == "Business" || category == "Outro"                                   ? kBusiness
                       : category == "Wedding"                                                         ? kLove
                       : category == "Birthday"                                                        ? kParty
                       : category == "TikTok" || category == "YouTube Shorts" || category == "Instagram" ? kLively
                                                                                                       : kTravel;
    return list[index % list.size()];
}

struct LibraryPreviewRenderer::Impl {
    std::unique_ptr<RhiContext> context;
    std::unique_ptr<TexturePool> pool;
    std::unique_ptr<StockRenderer> stockRenderer;
    std::unique_ptr<Compositor> compositor;
    struct Sample {
        std::string id;
        std::shared_ptr<const media::VideoFrame> frame;
    };
    std::list<Sample> samples; // Most recently used first, 16 at most: about 5 MB

    [[nodiscard]] std::shared_ptr<const media::VideoFrame> sample(const core::MediaAsset& asset) {
        const std::string& id = asset.id.value();
        if (!id.starts_with(kSamplePrefix) || !asset.video.has_value()) {
            return nullptr;
        }
        const std::string key = id + "@" + std::to_string(asset.video->width) + "x" + std::to_string(asset.video->height);
        for (auto it = samples.begin(); it != samples.end(); ++it) {
            if (it->id == key) {
                samples.splice(samples.begin(), samples, it);
                return samples.front().frame;
            }
        }
        const core::StockItem* item = core::findStockItem(std::string_view(id).substr(kSamplePrefix.size()));
        if (item == nullptr) {
            return nullptr;
        }
        const auto drawn = stockRenderer->render(*item, asset.video->width, asset.video->height, item->still);
        if (!drawn) {
            return nullptr;
        }
        samples.push_front({key, toNv12(drawn.value())});
        if (samples.size() > 16) {
            samples.pop_back();
        }
        return samples.front().frame;
    }

    [[nodiscard]] Frame compose(const core::Project& project, const core::SequenceId& id, std::int64_t frame,
                                std::uint32_t width, std::uint32_t height) {
        const auto snapshot = core::SequenceSnapshot::create(project, id, 1);
        if (!snapshot) {
            return core::Err(snapshot.error().code, snapshot.error().message);
        }
        const RenderFrameDescriptor desc = RenderGraphCompiler::compileForTargetSizeWithHints(
            **snapshot, core::RationalTime{frame, core::kRate30}, width, height,
            [this](const core::MediaAsset& asset, const core::RationalTime&, bool) { return sample(asset); });
        return compositor->renderToRgba8(desc);
    }

    // One sequence with the given clips on its only track
    [[nodiscard]] Frame composeTrack(std::vector<core::MediaAsset> assets, core::Track track, std::int64_t frame,
                                     std::uint32_t width, std::uint32_t height) {
        core::Project project;
        for (core::MediaAsset& asset : assets) {
            project.assets.emplace(asset.id, asset);
        }
        core::Sequence sequence;
        sequence.id = core::SequenceId{"preview"};
        sequence.width = width;
        sequence.height = height;
        track.id = core::TrackId{"v1"};
        track.type = core::TrackType::Video;
        sequence.tracks.push_back(std::move(track));
        project.activeSequenceId = sequence.id;
        project.sequences.emplace(sequence.id, sequence);
        return compose(project, sequence.id, frame, width, height);
    }
};

LibraryPreviewRenderer::LibraryPreviewRenderer() : impl_(std::make_unique<Impl>()) {}
LibraryPreviewRenderer::~LibraryPreviewRenderer() = default;

core::Result<std::unique_ptr<LibraryPreviewRenderer>> LibraryPreviewRenderer::create() {
    auto context = RhiContext::createOffscreen();
    if (!context) {
        return core::Err(context.error().code, context.error().message);
    }
    std::unique_ptr<LibraryPreviewRenderer> self(new LibraryPreviewRenderer());
    Impl& impl = *self->impl_;
    impl.context = std::move(context.value());
    impl.pool = std::make_unique<TexturePool>(impl.context->rhi(), 24ULL * 1024ULL * 1024ULL);
    impl.stockRenderer = std::make_unique<StockRenderer>(*impl.context, *impl.pool);
    impl.compositor = std::make_unique<Compositor>(*impl.context, *impl.pool);
    return self;
}

LibraryPreviewRenderer::Frame LibraryPreviewRenderer::stock(std::string_view id, std::uint32_t width, std::uint32_t height, double position) {
    const core::StockItem* item = core::findStockItem(id);
    if (item == nullptr) {
        return core::Err(core::ErrorCode::NotFound, "Unknown stock item");
    }
    return impl_->stockRenderer->render(*item, width, height, item->still + position);
}

LibraryPreviewRenderer::Frame LibraryPreviewRenderer::filter(std::string_view id, std::uint32_t width, std::uint32_t height) {
    const core::MediaAsset asset = sampleAsset(kSampleA, width, height);
    core::Track track;
    track.clips.push_back(sampleClip("a", asset, 0, kEffectFrames));
    if (!core::FilterPresetCatalog::setOrUpdateClipFilter(track.clips.front(), id, 1.0f, true)) {
        return core::Err(core::ErrorCode::NotFound, "Unknown filter");
    }
    return impl_->composeTrack({asset}, std::move(track), 0, width, height);
}

LibraryPreviewRenderer::Frame LibraryPreviewRenderer::colorGrade(const core::ColorGrade& grade, std::uint32_t width, std::uint32_t height) {
    const core::MediaAsset asset = sampleAsset(kSampleA, width, height);
    core::Track track;
    track.clips.push_back(sampleClip("a", asset, 0, kEffectFrames));
    track.clips.front().colorGrade = grade;
    return impl_->composeTrack({asset}, std::move(track), 0, width, height);
}

LibraryPreviewRenderer::Frame LibraryPreviewRenderer::effect(std::string_view id, std::uint32_t width, std::uint32_t height, double position) {
    const core::MediaAsset asset = sampleAsset(kSampleB, width, height);
    core::Track track;
    track.clips.push_back(sampleClip("a", asset, 0, kEffectFrames));
    if (!core::VideoFxCatalog::addClipVideoFx(track.clips.front(), id).has_value()) {
        return core::Err(core::ErrorCode::NotFound, "Unknown effect");
    }
    const auto frame = std::clamp<std::int64_t>(std::llround(position * static_cast<double>(kEffectFrames)), 0, kEffectFrames - 1);
    return impl_->composeTrack({asset}, std::move(track), frame, width, height);
}

LibraryPreviewRenderer::Frame LibraryPreviewRenderer::transition(std::string_view id, std::uint32_t width, std::uint32_t height, double position) {
    const core::TransitionSpec* spec = core::TransitionCatalog::findTransition(id);
    if (spec == nullptr) {
        return core::Err(core::ErrorCode::NotFound, "Unknown transition");
    }
    const core::MediaAsset a = sampleAsset(kSampleA, width, height);
    const core::MediaAsset b = sampleAsset(kSampleB, width, height);
    core::Track track;
    track.clips = {sampleClip("a", a, 0, 60), sampleClip("b", b, 60, 60)};
    core::Transition t;
    t.id = core::TransitionId{"t"};
    t.fromClipId = track.clips[0].id;
    t.toClipId = track.clips[1].id;
    t.alignment = core::CutAlignment::Center;
    t.duration = core::RationalTime{30, core::kRate30};
    core::TransitionCatalog::applyDefaultParameters(t, *spec);
    track.transitions.push_back(std::move(t));
    const auto frame = static_cast<std::int64_t>(std::llround(43.0 + 34.0 * std::clamp(position, 0.0, 1.0)));
    return impl_->composeTrack({a, b}, std::move(track), frame, width, height);
}

LibraryPreviewRenderer::Frame LibraryPreviewRenderer::videoTemplate(const core::TemplatePackage& package, std::uint32_t width, double position) {
    auto instance = core::instantiateTemplate(package);
    if (!instance) {
        return core::Err(instance.error().code, instance.error().message);
    }
    core::Project& project = instance.value();
    if (!project.activeSequenceId.has_value() || !project.sequences.contains(*project.activeSequenceId)) {
        return core::Err(core::ErrorCode::InvalidState, "The template has no sequence");
    }
    const core::SequenceId id = *project.activeSequenceId;
    const core::Sequence& sequence = project.sequences.at(id);
    const double shape = static_cast<double>(sequence.height) / std::max(1U, sequence.width);
    const auto height = std::clamp(static_cast<std::uint32_t>(std::lround(width * shape / 2.0)) * 2U, 16U, 4096U);
    const std::string_view category = core::browserCategoryOf(package.manifest);
    std::size_t index = 0;
    for (const core::PlaceholderSlot& slot : package.manifest.placeholders) {
        const double ratio = slot.aspectRatioHint.toDouble();
        const std::uint32_t h = 200;
        const auto w = std::clamp(static_cast<std::uint32_t>(std::lround(h * ratio / 2.0)) * 2U, 64U, 640U);
        core::ReplacePlaceholderMediaCommand fill(slot.id, sampleAsset(sampleStockFor(category, index++), w, h));
        (void)fill.execute(project); // A slot for sound stays empty
    }
    const auto end = std::max<std::int64_t>(1, std::llround(package.manifest.totalDuration.toSecondsDouble() * 30.0));
    const auto frame = std::clamp<std::int64_t>(std::llround(position * static_cast<double>(end)), 0, end - 1);
    return impl_->compose(project, id, frame, width, height);
}

} // namespace cutpro::render
