#include <cutpro/export/pipeline/cover_frame_exporter.h>

#include <cutpro/ai/imaging/image_pipeline.h>
#include <cutpro/ai/removal/object_removal_cache.h>
#include <cutpro/ai/segmentation/alpha_matte_cache.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/media/cache/frame_cache.h>
#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/media/proxy/media_source_resolver.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <QtCore/QFile>
#include <QtCore/QString>
#include <QtGui/QImage>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <stop_token>
#include <string>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace cutpro::export_engine {

namespace {

[[nodiscard]] QString toQStringPath(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

[[nodiscard]] std::string toLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

[[nodiscard]] const char* detectImageFormat(const std::filesystem::path& p) noexcept {
    const std::u8string extU8 = p.extension().u8string();
    std::string ext;
    ext.reserve(extU8.size());
    for (const char8_t c : extU8) {
        ext.push_back(static_cast<char>(c));
    }
    ext = toLowerAscii(std::move(ext));
    if (ext == ".png") return "PNG";
    if (ext == ".jpg" || ext == ".jpeg") return "JPG";
    return nullptr;
}

[[nodiscard]] bool atomicMoveReplaceFile(const std::filesystem::path& tempPath,
                                         const std::filesystem::path& finalPath) noexcept {
#ifdef _WIN32
    return MoveFileExW(tempPath.c_str(),
                       finalPath.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code ec;
    std::filesystem::rename(tempPath, finalPath, ec);
    return !ec;
#endif
}

} // namespace

core::Result<CoverExportReport> CoverFrameExporter::exportCoverImage(
    const core::SequenceSnapshot& snapshot,
    const CoverExportOptions& options) {
    if (options.outputPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Cover image output path cannot be empty");
    }

    const char* qtFormat = detectImageFormat(options.outputPath);
    if (qtFormat == nullptr) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Unsupported cover image extension (expected .png, .jpg, or .jpeg)");
    }

    const bool clear = options.transparentBackground;
    if (clear && std::string_view(qtFormat) != "PNG") {
        return core::Err(core::ErrorCode::InvalidArgument, "Only PNG pictures can have a transparent background");
    }

    const std::uint32_t outW =
        (options.targetWidth > 0) ? options.targetWidth : snapshot.width();
    const std::uint32_t outH =
        (options.targetHeight > 0) ? options.targetHeight : snapshot.height();
    if (outW < 2 || outH < 2 || outW > 7680 || outH > 7680) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Invalid cover image target resolution");
    }

    const core::Rational fps = snapshot.frameRate();
    core::RationalTime renderTime = options.timestampOverride.value_or(
        snapshot.coverFrameTimestamp().value_or(core::RationalTime{0, fps}));
    if (!renderTime.isValid() || renderTime.isNegative()) {
        renderTime = core::RationalTime{0, fps};
    }

    const core::RationalTime totalDur = snapshot.totalDuration();
    if (totalDur.value() > 0 && renderTime >= totalDur) {
        const core::RationalTime oneFrame{1, fps};
        renderTime = (totalDur > oneFrame)
                         ? (totalDur - oneFrame).rescaledTo(fps, core::RoundingMode::Floor)
                         : core::RationalTime{0, fps};
    }

    std::error_code ec;
    const auto parentDir = options.outputPath.parent_path();
    if (!parentDir.empty()) {
        std::filesystem::create_directories(parentDir, ec);
        if (ec) {
            return core::Err(core::ErrorCode::IoError,
                             "Failed to create cover export directory: " + ec.message());
        }
    }

    auto rhiRes = render::RhiContext::createOffscreen();
    if (!rhiRes) {
        return core::Err(rhiRes.error().code, rhiRes.error().message);
    }
    render::TexturePool texPool(rhiRes.value()->rhi(), 96ULL * 1024ULL * 1024ULL);
    render::Compositor compositor(*rhiRes.value(), texPool);

    media::DecoderPool decoderPool(4);
    media::FrameCache frameCache(64ULL * 1024ULL * 1024ULL);
    std::unique_ptr<ai::AlphaMatteCache> localMatteCache;
    ai::AlphaMatteCache* activeMatteCache = options.matteCache;
    if (activeMatteCache == nullptr) {
        localMatteCache = std::make_unique<ai::AlphaMatteCache>(
            std::filesystem::path{}, 32ULL * 1024ULL * 1024ULL, 0ULL);
        activeMatteCache = localMatteCache.get();
    }

    bool allResolvedOriginal = true;
    const std::stop_token neverStop{};
    const media::MediaSourceResolver sourceResolver;

    auto lookupFullResFrame =
        [&](const core::MediaAsset& asset,
            const core::RationalTime& sourcePts,
            bool reversePlaybackHint) -> std::shared_ptr<const media::VideoFrame> {
        // Mandatory `ResolveMode::Export` proxy bypass (`AGENTS.md` Rule 3)!
        const auto resolved = sourceResolver.resolve(
            asset, media::ResolveMode::Export, /*proxiesEnabled=*/true);
        if (resolved.isProxy) {
            allResolvedOriginal = false;
        }

        media::VideoDecoderOptions decOpts;
        decOpts.hwMode = media::HwAccelMode::Auto;
        decOpts.allowSoftwareFallback = true;

        auto decoded = decoderPool.decodeCachedFrame(frameCache,
                                                     asset.id,
                                                     resolved.path,
                                                     resolved.streamVariantTag,
                                                     sourcePts,
                                                     reversePlaybackHint,
                                                     decOpts,
                                                     neverStop);
        if (!decoded) {
            return nullptr;
        }
        return decoded.value();
    };

    auto lookupMatte =
        [&](const core::Clip& clip,
            const core::MediaAsset& asset,
            const core::RationalTime& sourcePts) -> std::shared_ptr<const render::R8MattePlane> {
        if (activeMatteCache == nullptr || !core::isMatteCacheValidForClip(clip, asset)) {
            return nullptr;
        }
        const auto mf = activeMatteCache->lookupFrame(
            clip.backgroundRemoval.matteCacheKey,
            clip.backgroundRemoval.matteCachePath,
            sourcePts);
        if (!mf || mf->byteSize() == 0) {
            return nullptr;
        }
        auto plane = std::make_shared<render::R8MattePlane>();
        plane->width = mf->width;
        plane->height = mf->height;
        plane->strideBytes = mf->strideBytes;
        plane->externalData = mf->r8Pixels.data();
        plane->externalByteSize = mf->byteSize();
        plane->ownerKeepAlive = mf;
        return plane;
    };

    std::unique_ptr<ai::ObjectRemovalCache> localObjCache;
    ai::ObjectRemovalCache* activeObjCache = options.objectRemovalCache;
    if (activeObjCache == nullptr && !options.appDataRoot.empty()) {
        localObjCache = std::make_unique<ai::ObjectRemovalCache>(
            options.appDataRoot / "cache" / "object_removal",
            32ULL * 1024ULL * 1024ULL,
            512ULL * 1024ULL * 1024ULL);
        activeObjCache = localObjCache.get();
    }
    const std::filesystem::path installedLamaPath =
        options.appDataRoot.empty()
            ? std::filesystem::path{}
            : ai::findImageModels(ai::imageModelsDirectory(options.appDataRoot)).removal;

    auto patchCoverFrame =
        [&](const core::Clip& clip,
            const core::MediaAsset& asset,
            std::shared_ptr<const media::VideoFrame> frame)
        -> std::shared_ptr<const media::VideoFrame> {
        if (activeObjCache == nullptr || !frame || !clip.objectRemoval.active()) {
            return frame;
        }
        const auto resolved = sourceResolver.resolve(
            asset, media::ResolveMode::Export, /*proxiesEnabled=*/true);
        if (resolved.path.empty()) {
            return frame;
        }
        const std::filesystem::path emptyPath;
        const std::filesystem::path& lamaRef =
            clip.objectRemoval.useLamaModel ? installedLamaPath : emptyPath;
        return activeObjCache->applyCachedRemovalToFrame(
            clip.objectRemoval, resolved.path, std::move(frame), /*allowPreviewDraft=*/false, lamaRef);
    };

    render::RenderFrameDescriptor desc =
        render::RenderGraphCompiler::compileForTargetSizeWithHints(
            snapshot,
            renderTime,
            outW,
            outH,
            lookupFullResFrame,
            core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
            lookupMatte,
            patchCoverFrame);

    if (clear) {
        desc.clearColor = core::ColorRGBA{0.0f, 0.0f, 0.0f, 0.0f};
        std::erase_if(desc.layers, [](const render::LayerRenderItem& l) { return l.isBlurBackdrop; });
    }
    auto readbackRes = compositor.renderToRgba8(desc);
    if (!readbackRes) {
        return core::Err(readbackRes.error().code, readbackRes.error().message);
    }

    const QImage rgbaImg(readbackRes->pixels.data(),
                         static_cast<int>(readbackRes->width),
                         static_cast<int>(readbackRes->height),
                         static_cast<qsizetype>(readbackRes->strideBytes),
                         clear ? QImage::Format_RGBA8888_Premultiplied : QImage::Format_RGBA8888);

    const bool isJpg = (std::string_view(qtFormat) == "JPG");
    const QImage imgToSave = isJpg   ? rgbaImg.convertedTo(QImage::Format_RGB888)
                             : clear ? rgbaImg.convertedTo(QImage::Format_RGBA8888)
                                     : rgbaImg;

    static std::atomic<std::uint64_t> sTempSeq{1};
    const auto id = sTempSeq.fetch_add(1, std::memory_order_relaxed);
    std::u8string tempU8 = options.outputPath.u8string();
    const std::string suffix = ".tmp." + std::to_string(id);
    tempU8.append(suffix.begin(), suffix.end());
    const std::filesystem::path tempPath(tempU8);

    {
        QFile tmpFile(toQStringPath(tempPath));
        if (!tmpFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return core::Err(core::ErrorCode::IoError,
                             "Failed to open temporary file for cover image export");
        }
        const int quality = isJpg ? std::clamp(options.jpegQuality, 1, 100) : -1;
        if (!imgToSave.save(&tmpFile, qtFormat, quality) || !tmpFile.flush()) {
            tmpFile.close();
            std::filesystem::remove(tempPath, ec);
            return core::Err(core::ErrorCode::IoError,
                             "Failed to encode cover image to temporary file");
        }
        tmpFile.close();
    }

    if (!atomicMoveReplaceFile(tempPath, options.outputPath)) {
        std::filesystem::remove(tempPath, ec);
        return core::Err(core::ErrorCode::IoError,
                         "Atomic rename failed while saving cover image");
    }

    return CoverExportReport{
        options.outputPath,
        readbackRes->width,
        readbackRes->height,
        renderTime,
        allResolvedOriginal,
    };
}

} // namespace cutpro::export_engine
