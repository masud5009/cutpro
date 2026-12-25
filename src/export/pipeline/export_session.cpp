#include <cutpro/export/pipeline/export_session.h>

#include <cutpro/ai/imaging/image_pipeline.h>
#include <cutpro/ai/removal/object_removal_cache.h>
#include <cutpro/ai/removal/video_object_remover.h>
#include <cutpro/ai/segmentation/alpha_matte_cache.h>
#include <cutpro/audio/mixer/multi_track_mixer.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/timeline/preview_detail.h>
#include <cutpro/export/encoders/hw_sw_encoder_selector.h>
#include <cutpro/export/presets/export_options.h>
#include <cutpro/media/cache/frame_cache.h>
#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/media/proxy/media_source_resolver.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include "mux_util.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <set>
#include <system_error>
#include <unordered_map>
#include <variant>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/mathematics.h>
#include <libswresample/swresample.h>
#include <libavutil/opt.h>
#include <libavutil/buffer.h>
#include <libswscale/swscale.h>
}

namespace cutpro::export_engine {

ExportSession::~ExportSession() {
    cancel();
    wait();
}

void ExportSession::cancel() noexcept {
    if (worker_.joinable()) {
        worker_.request_stop();
    }
}

void ExportSession::wait() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool ExportSession::startAsync(std::shared_ptr<const core::SequenceSnapshot> snapshot,
                               ExportSettings settings,
                               ExportProgressCallback onProgress,
                               ExportCompletionCallback onComplete,
                               ExportRuntimeHooks hooks) {
    if (running_.exchange(true, std::memory_order_acq_rel)) {
        return false;
    }
    wait();

    worker_ = std::jthread([this,
                            snap = std::move(snapshot),
                            cfg = std::move(settings),
                            progCb = std::move(onProgress),
                            doneCb = std::move(onComplete),
                            rtHooks = std::move(hooks)](std::stop_token st) mutable {
        core::Result<ExportResult> result =
            (snap != nullptr)
                ? ExportSession::run(*snap, cfg, progCb, st, rtHooks)
                : core::Err(core::ErrorCode::InvalidArgument, "Null SequenceSnapshot");
        running_.store(false, std::memory_order_release);
        if (doneCb) {
            doneCb(std::move(result));
        }
    });
    return true;
}

core::Result<ExportResult> ExportSession::run(const core::SequenceSnapshot& snapshot,
                                              const ExportSettings& settings,
                                              const ExportProgressCallback& onProgress,
                                              std::stop_token stopToken,
                                              const ExportRuntimeHooks& hooks) {
    if (settings.maxFileBytes == 0) {
        return runOnce(snapshot, settings, onProgress, stopToken, hooks, nullptr);
    }
    constexpr int kAttempts = 3;
    ExportSettings current = settings;
    for (int attempt = 1;; ++attempt) {
        std::uint64_t tooLarge = 0;
        const auto report = [&onProgress, attempt](const ExportProgress& p) {
            if (onProgress) {
                ExportProgress numbered = p;
                numbered.attempt = attempt;
                onProgress(numbered);
            }
        };
        auto result = runOnce(snapshot,
                              current,
                              report,
                              stopToken,
                              hooks,
                              attempt < kAttempts ? &tooLarge : nullptr);
        if (tooLarge == 0) {
            if (result) {
                result->withinMaxFileBytes = result->fileBytes <= settings.maxFileBytes;
            }
            return result;
        }
        const double ratio = static_cast<double>(settings.maxFileBytes) / static_cast<double>(tooLarge);
        current.videoBitrateBps =
            std::max<std::uint64_t>(80'000ULL, static_cast<std::uint64_t>(static_cast<double>(current.videoBitrateBps) * ratio * 0.9));
    }
}

namespace {

[[nodiscard]] std::optional<std::filesystem::path> findFirstMissingMediaFile(
    const core::SequenceSnapshot& rootSnapshot,
    const core::TimeRange& rootRange,
    bool doVideo,
    bool doAudio,
    const std::function<std::filesystem::path(const core::MediaAsset&)>& resolveOriginalPath) {
    std::set<core::SequenceId> visited;
    std::set<core::AssetId> checkedAssets;

    auto scanSeq = [&](auto& self,
                       const core::SequenceSnapshot& seq,
                       const std::optional<core::TimeRange>& activeSpan)
        -> std::optional<std::filesystem::path> {
        if (!visited.insert(seq.id()).second) {
            return std::nullopt;
        }
        const bool anySoloAudio = std::any_of(
            seq.tracks().begin(), seq.tracks().end(), [](const core::TrackSnapshot& t) {
                return t.solo();
            });

        for (const core::TrackSnapshot& track : seq.tracks()) {
            const bool trackUsedForVideo =
                doVideo && track.type() == core::TrackType::Video && track.visible();
            const bool trackAudible =
                !track.muted() && (!anySoloAudio || track.solo());
            const bool trackUsedForAudio = doAudio && trackAudible;
            if (!trackUsedForVideo && !trackUsedForAudio) {
                continue;
            }

            const auto checkClip = [&](const core::Clip& clip)
                -> std::optional<std::filesystem::path> {
                if (!clip.enabled) {
                    return std::nullopt;
                }
                if (const auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip.source)) {
                    if (!checkedAssets.insert(mediaSrc->assetId).second) {
                        return std::nullopt;
                    }
                    const core::MediaAsset* asset = seq.findAsset(mediaSrc->assetId);
                    if (asset == nullptr) {
                        return std::filesystem::path(mediaSrc->assetId.value());
                    }
                    const bool needsAsset =
                        (trackUsedForVideo && asset->video.has_value()) ||
                        (trackUsedForAudio && asset->audio.has_value());
                    if (!needsAsset) {
                        return std::nullopt;
                    }
                    const std::filesystem::path origPath = resolveOriginalPath(*asset);
                    std::error_code ec;
                    if (origPath.empty() || !std::filesystem::exists(origPath, ec)) {
                        return origPath.empty() ? asset->filePath : origPath;
                    }
                } else if (const auto* seqSrc =
                               std::get_if<core::SequenceClipSource>(&clip.source)) {
                    if (const auto nested = seq.findNestedSequence(seqSrc->sequenceId)) {
                        if (auto missing = self(self, *nested, std::nullopt)) {
                            return missing;
                        }
                    }
                }
                return std::nullopt;
            };

            if (activeSpan.has_value()) {
                for (const core::Clip* clip : track.activeClipsInRange(*activeSpan)) {
                    if (auto missing = checkClip(*clip)) {
                        return missing;
                    }
                }
            } else {
                for (const core::Clip& clip : track.clips()) {
                    if (auto missing = checkClip(clip)) {
                        return missing;
                    }
                }
            }
        }
        return std::nullopt;
    };

    return scanSeq(scanSeq, rootSnapshot, rootRange);
}

} // namespace

core::Result<ExportResult> ExportSession::runOnce(const core::SequenceSnapshot& snapshot,
                                                  const ExportSettings& settings,
                                                  const ExportProgressCallback& onProgress,
                                                  std::stop_token stopToken,
                                                  const ExportRuntimeHooks& hooks,
                                                  std::uint64_t* tooLargeBytes) {
    const auto tStart = std::chrono::steady_clock::now();
    auto elapsedSecNow = [&]() -> double {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count();
    };

    if (settings.outputPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Export outputPath is empty");
    }
    if (!settings.hasVideo() && !settings.hasAudio()) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "ExportSettings must enable at least video or audio");
    }
    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::InvalidState, "Export cancelled before start");
    }

    const core::Rational fps =
        (settings.frameRate.num > 0 && settings.frameRate.den > 0) ? settings.frameRate
                                                                   : snapshot.frameRate();
    const core::RationalTime exportStart = settings.exportRange.has_value()
                                               ? settings.exportRange->start()
                                               : core::RationalTime{0, fps};
    const core::RationalTime exportDuration = settings.exportRange.has_value()
                                                  ? settings.exportRange->duration()
                                                  : snapshot.totalDuration();
    if (!exportDuration.isValid() || exportDuration.isNegative() || exportDuration.isZero()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Export time range has zero duration");
    }

    const bool doVideo = settings.hasVideo();
    const bool doAudio = settings.hasAudio();

    const std::uint32_t outW =
        doVideo ? std::max<std::uint32_t>(2U, settings.width & ~1U) : 0U;
    const std::uint32_t outH =
        doVideo ? std::max<std::uint32_t>(2U, settings.height & ~1U) : 0U;
    const std::int64_t totalVideoFrames =
        doVideo ? std::max<std::int64_t>(1, exportDuration.toFrameIndex(fps, core::RoundingMode::Nearest))
                : 0;

    const std::uint32_t outSampleRate = std::max<std::uint32_t>(8000U, settings.sampleRate);
    const std::int64_t startAudioSample =
        exportStart.toSampleIndex(static_cast<std::int64_t>(outSampleRate), core::RoundingMode::Nearest);
    const std::int64_t totalAudioSamples =
        doAudio ? std::max<std::int64_t>(
                      1,
                      exportDuration.toSampleIndex(static_cast<std::int64_t>(outSampleRate),
                                                   core::RoundingMode::Nearest))
                : 0;

    if (onProgress) {
        onProgress(ExportProgress{ExportPhase::Initializing,
                                  0.0,
                                  0,
                                  static_cast<std::uint64_t>(totalVideoFrames),
                                  elapsedSecNow()});
    }

    if (!settings.allowOverwrite) {
        std::error_code existsEc;
        if (std::filesystem::exists(settings.outputPath, existsEc)) {
            return core::Err(core::ErrorCode::AlreadyExists,
                             "The output file already exists: " +
                                 toUtf8Path(settings.outputPath.filename()));
        }
    }

    std::error_code dirEc;
    if (const auto parent = settings.outputPath.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, dirEc);
        std::optional<std::uint64_t> availBytes;
        if (hooks.queryAvailableBytes) {
            availBytes = hooks.queryAvailableBytes(parent);
        } else {
            std::error_code spaceEc;
            const auto space = std::filesystem::space(parent, spaceEc);
            if (!spaceEc) {
                availBytes = space.available;
            }
        }
        const std::uint64_t needed = estimatedBytes(settings, exportDuration.toSecondsDouble());
        if (availBytes.has_value() && *availBytes < needed + needed / 10) {
            return core::Err(core::ErrorCode::IoError,
                             "Not enough free space: this export needs about " +
                                 std::to_string(needed / 1'000'000ULL + 1ULL) + " MB");
        }
    }

    // Mandatory Rule 3: Always resolve assets in `ResolveMode::Export`, bypassing proxies!
    media::MediaSourceResolver mediaResolver;
    bool allResolvedNonProxy = true;
    auto resolveOriginalMediaPath = [&](const core::MediaAsset& asset) -> std::filesystem::path {
        const auto resolved =
            mediaResolver.resolve(asset, media::ResolveMode::Export, /*proxiesEnabled=*/true);
        if (resolved.isProxy) {
            allResolvedNonProxy = false;
        }
        return resolved.path;
    };

    if (settings.failOnMissingMedia) {
        if (auto rangeRes = core::TimeRange::make(exportStart, exportDuration);
            rangeRes.hasValue()) {
            if (auto missing = findFirstMissingMediaFile(
                    snapshot, rangeRes.value(), doVideo, doAudio, resolveOriginalMediaPath)) {
                const std::string name = missing->has_filename()
                                             ? toUtf8Path(missing->filename())
                                             : toUtf8Path(*missing);
                return core::Err(core::ErrorCode::NotFound,
                                 "Missing media file: " + name);
            }
        }
    }

    auto maybeThrottleForPlayback = [&]() {
        if (hooks.shouldThrottle && hooks.shouldThrottle()) {
            const int totalMs = std::clamp(hooks.throttleSleepMs, 1, 200);
            for (int slept = 0; slept < totalMs && !stopToken.stop_requested(); slept += 5) {
                if (!hooks.shouldThrottle()) {
                    break;
                }
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(std::min(5, totalMs - slept)));
            }
        }
    };

    // Declare `tempGuard` BEFORE `outFmt` so Windows file handle closes prior to temp removal!
    const std::filesystem::path tempPath = makeTempSiblingPath(settings.outputPath);
    TempFileGuard tempGuard(tempPath);
    const std::string tempUrl = toUtf8Path(tempPath);

    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(
            &rawOut, nullptr, muxerFormatName(settings.container), tempUrl.c_str()) < 0 ||
        rawOut == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate export muxer context");
    }
    FormatOutputPtr outFmt(rawOut);

    // Optional video encoder & offscreen RHI compositor setup
    std::optional<SelectedVideoEncoder> videoEnc;
    AVStream* outVideoStream = nullptr;
    SwsContextPtr rgbaToYuvSws;
    FramePtr encVideoFrame;
    std::unique_ptr<render::RhiContext> rhiCtx;
    std::unique_ptr<render::TexturePool> texPool;
    std::unique_ptr<render::Compositor> compositor;
    std::unique_ptr<media::DecoderPool> decoderPool;
    std::unique_ptr<media::FrameCache> exportFrameCache;
    std::unique_ptr<ai::AlphaMatteCache> exportMatteCache;
    std::shared_ptr<ai::ObjectRemovalCache> exportObjectRemovalCache;
    std::filesystem::path installedLamaPath;
    std::unordered_map<std::string, core::ObjectRemovalSettings> preparedObjectRemovals;

    struct EphemeralDirGuard {
        std::filesystem::path dir;
        ~EphemeralDirGuard() {
            if (!dir.empty()) {
                std::error_code ec;
                std::filesystem::remove_all(dir, ec);
            }
        }
    } ephemeralObjDir;

    ExportSettings normalizedSettings = settings;
    normalizedSettings.width = outW;
    normalizedSettings.height = outH;
    normalizedSettings.frameRate = fps;
    normalizedSettings.sampleRate = outSampleRate;

    if (doVideo) {
        auto vEncRes =
            HwSwEncoderSelector::openVideoEncoder(normalizedSettings, outFmt->oformat->flags);
        if (!vEncRes) {
            return core::Err(vEncRes.error().code, vEncRes.error().message);
        }
        videoEnc = std::move(vEncRes.value());

        outVideoStream = avformat_new_stream(outFmt.get(), nullptr);
        if (outVideoStream == nullptr ||
            avcodec_parameters_from_context(outVideoStream->codecpar, videoEnc->context.get()) < 0) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to create export video stream");
        }
        HwSwEncoderSelector::applyColorSpaceToParameters(settings.colorSpace,
                                                         outVideoStream->codecpar);
        HwSwEncoderSelector::applyCodecTag(outVideoStream->codecpar);
        outVideoStream->time_base = videoEnc->context->time_base;
        outVideoStream->avg_frame_rate = videoEnc->context->framerate;
        outVideoStream->r_frame_rate = videoEnc->context->framerate;

        const auto dstPixFmt = static_cast<AVPixelFormat>(videoEnc->pixelFormat);
        rgbaToYuvSws.reset(sws_alloc_context());
        if (rgbaToYuvSws) {
            void* o = rgbaToYuvSws.get();
            (void)av_opt_set_int(o, "srcw", outW, 0);
            (void)av_opt_set_int(o, "srch", outH, 0);
            (void)av_opt_set_int(o, "src_format", AV_PIX_FMT_RGBA, 0);
            (void)av_opt_set_int(o, "dstw", outW, 0);
            (void)av_opt_set_int(o, "dsth", outH, 0);
            (void)av_opt_set_int(o, "dst_format", dstPixFmt, 0);
            (void)av_opt_set_int(o, "sws_flags", SWS_BILINEAR, 0);
            // Half of the processor: decoding goes on at the same time
            (void)av_opt_set_int(o, "threads", std::clamp<int>(static_cast<int>(std::thread::hardware_concurrency() / 2), 1, 8), 0);
        }
        if (!rgbaToYuvSws || sws_init_context(rgbaToYuvSws.get(), nullptr, nullptr) < 0) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to create RGBA->YUV SwsContext");
        }
        const int* csCoeffs = sws_getCoefficients(selectSwsMatrixTable(settings.colorSpace.matrix));
        const int dstFullFlag = (settings.colorSpace.range == core::ColorRange::Full) ? 1 : 0;
        (void)sws_setColorspaceDetails(
            rgbaToYuvSws.get(), csCoeffs, 1, csCoeffs, dstFullFlag, 0, 1 << 16, 1 << 16);

        encVideoFrame.reset(av_frame_alloc());
        encVideoFrame->format = dstPixFmt;
        encVideoFrame->width = static_cast<int>(outW);
        encVideoFrame->height = static_cast<int>(outH);
        encVideoFrame->color_primaries = outVideoStream->codecpar->color_primaries;
        encVideoFrame->color_trc = outVideoStream->codecpar->color_trc;
        encVideoFrame->colorspace = outVideoStream->codecpar->color_space;
        encVideoFrame->color_range = outVideoStream->codecpar->color_range;
        if (av_frame_get_buffer(encVideoFrame.get(), 32) < 0) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to allocate video encoder frame");
        }

        auto rhiRes = render::RhiContext::createOffscreen();
        if (!rhiRes) {
            return core::Err(rhiRes.error().code, rhiRes.error().message);
        }
        rhiCtx = std::move(rhiRes.value());
        constexpr std::size_t kTextureBytes = 128ULL * 1024ULL * 1024ULL;
        const std::size_t cacheBytes = (settings.forPreview ? 64ULL : 128ULL) * 1024ULL * 1024ULL;
        // Several 4K layers with noise reduction need more at once than is worth keeping
        texPool = std::make_unique<render::TexturePool>(rhiCtx->rhi(), 768ULL * 1024ULL * 1024ULL);
        texPool->setKeepBytes(kTextureBytes);
        compositor = std::make_unique<render::Compositor>(*rhiCtx, *texPool);
        decoderPool = std::make_unique<media::DecoderPool>(8);
        exportFrameCache = std::make_unique<media::FrameCache>(cacheBytes);
        exportMatteCache = std::make_unique<ai::AlphaMatteCache>(
            std::filesystem::path{}, 32ULL * 1024ULL * 1024ULL, 0ULL);

        std::filesystem::path effectiveAppDataRoot = settings.appDataRoot;
        if (effectiveAppDataRoot.empty() && settings.forPreview &&
            settings.outputPath.parent_path().filename() == "renders") {
            effectiveAppDataRoot = settings.outputPath.parent_path().parent_path();
        }
        std::filesystem::path objCacheDir;
        if (!effectiveAppDataRoot.empty()) {
            objCacheDir = effectiveAppDataRoot / "cache" / "object_removal";
            installedLamaPath =
                ai::findImageModels(ai::imageModelsDirectory(effectiveAppDataRoot)).removal;
        } else {
            static std::atomic<std::uint64_t> sEphemeralSeq{1};
            std::error_code tmpEc;
            const auto tmpBase = std::filesystem::temp_directory_path(tmpEc);
            objCacheDir =
                (tmpEc ? settings.outputPath.parent_path() : tmpBase) /
                ("cutpro_export_obj_" +
                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
                 std::to_string(sEphemeralSeq.fetch_add(1, std::memory_order_relaxed)));
            ephemeralObjDir.dir = objCacheDir;
        }
        exportObjectRemovalCache = std::make_shared<ai::ObjectRemovalCache>(
            objCacheDir, 32ULL * 1024ULL * 1024ULL, 512ULL * 1024ULL * 1024ULL);

        // Ensure full-resolution (`maxWorkingHeight = 0`) object removal patches exist on original media!
        if (!settings.forPreview) {
            struct RemovalTarget {
                std::string mapKey;
                core::Clip clip;
                std::filesystem::path origPath;
                core::TimeRange reqSpan;
            };
            std::vector<RemovalTarget> targets;
            std::set<core::SequenceId> visitedSeqs;
            const auto exportRangeOpt = core::TimeRange::make(exportStart, exportDuration);

            auto collectTargets = [&](auto& self,
                                      const core::SequenceSnapshot& seq,
                                      const std::optional<core::TimeRange>& activeSpan) -> void {
                if (!visitedSeqs.insert(seq.id()).second) {
                    return;
                }
                for (const core::TrackSnapshot& track : seq.tracks()) {
                    if (track.type() == core::TrackType::Audio || !track.visible() || track.muted()) {
                        continue;
                    }
                    auto inspectClip = [&](const core::Clip& clip) {
                        if (!clip.enabled) {
                            return;
                        }
                        if (const auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip.source)) {
                            if (!clip.objectRemoval.active()) {
                                return;
                            }
                            const core::MediaAsset* asset = seq.findAsset(mediaSrc->assetId);
                            if (asset == nullptr || asset->kind == core::MediaKind::Image ||
                                !asset->video.has_value()) {
                                return;
                            }
                            const std::filesystem::path origPath = resolveOriginalMediaPath(*asset);
                            std::error_code ec;
                            if (origPath.empty() || !std::filesystem::exists(origPath, ec) || ec) {
                                return;
                            }

                            core::TimeRange reqSpan = core::computeRequiredMatteSourceSpan(clip);
                            core::RationalTime handlePad{0, reqSpan.start().rate()};
                            for (const core::Transition& tr : track.transitions()) {
                                if (tr.fromClipId == clip.id || tr.toClipId == clip.id) {
                                    const core::RationalTime d =
                                        tr.duration.rescaledTo(reqSpan.start().rate(), core::RoundingMode::Ceil);
                                    if (d > handlePad) {
                                        handlePad = d;
                                    }
                                }
                            }
                            const core::Rational spanRate = reqSpan.start().rate();
                            const core::RationalTime zeroT{0, spanRate};
                            core::RationalTime sStart =
                                (reqSpan.start() > handlePad) ? (reqSpan.start() - handlePad) : zeroT;
                            core::RationalTime sEnd = reqSpan.end() + handlePad;
                            if (asset->duration.isValid() && asset->duration.value() > 0) {
                                const core::RationalTime maxEnd =
                                    asset->duration.rescaledTo(spanRate, core::RoundingMode::Floor);
                                if (maxEnd > zeroT && sEnd > maxEnd) {
                                    sEnd = maxEnd;
                                }
                                if (sStart >= sEnd) {
                                    sStart = (sEnd > core::RationalTime{1, spanRate})
                                                 ? (sEnd - core::RationalTime{1, spanRate})
                                                 : zeroT;
                                }
                            }
                            const core::RationalTime sDur =
                                (sEnd > sStart) ? (sEnd - sStart) : core::RationalTime{1, spanRate};
                            targets.push_back(RemovalTarget{
                                seq.id().value() + ":" + clip.id.value(),
                                clip,
                                origPath,
                                core::TimeRange{sStart, sDur},
                            });
                        } else if (const auto* seqSrc =
                                       std::get_if<core::SequenceClipSource>(&clip.source)) {
                            if (const auto nested = seq.findNestedSequence(seqSrc->sequenceId)) {
                                self(self, *nested, std::nullopt);
                            }
                        }
                    };

                    if (activeSpan.has_value()) {
                        for (const core::Clip* clip : track.activeClipsInRange(*activeSpan)) {
                            inspectClip(*clip);
                        }
                    } else {
                        for (const core::Clip& clip : track.clips()) {
                            inspectClip(clip);
                        }
                    }
                }
            };

            collectTargets(
                collectTargets,
                snapshot,
                exportRangeOpt.hasValue() ? std::optional<core::TimeRange>(exportRangeOpt.value())
                                          : std::nullopt);

            if (!targets.empty()) {
                ai::EphemeralModelManager modelManager;
                ai::VideoObjectRemover remover(modelManager, exportObjectRemovalCache);
                for (RemovalTarget& tgt : targets) {
                    if (stopToken.stop_requested()) {
                        return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
                    }
                    const auto [srcSize, srcTicks] = core::captureMediaFileSignature(tgt.origPath);
                    const std::filesystem::path emptyPath;
                    const std::filesystem::path& lamaRef =
                        tgt.clip.objectRemoval.useLamaModel ? installedLamaPath : emptyPath;

                    core::ObjectRemovalSettings effective = tgt.clip.objectRemoval;
                    core::sanitizeObjectRemovalSettings(effective);

                    bool needsBuild = effective.track.empty() && tgt.reqSpan.duration().toSecondsDouble() > 0.08;
                    if (!needsBuild) {
                        const std::string fullKey = ai::ObjectRemovalCache::computeCacheKey(
                            tgt.origPath, srcSize, srcTicks, effective, /*maxWorkingHeight=*/0, lamaRef);
                        const auto cov =
                            exportObjectRemovalCache->inspectCoverage(fullKey, srcSize, srcTicks, tgt.reqSpan);
                        needsBuild = !cov.coversRange;
                    }

                    if (needsBuild) {
                        ai::ObjectRemovalJobRequest remReq;
                        remReq.sourceMediaPath = tgt.origPath;
                        remReq.sourceRange = tgt.reqSpan;
                        remReq.settings = effective;
                        remReq.lamaModelPath = lamaRef;
                        remReq.maxWorkingHeight = 0; // Mandatory full original resolution!
                        remReq.pieceFrameCount = 8;

                        auto remRes = remover.run(
                            remReq,
                            [&](const ai::ObjectRemovalProgress&) {
                                remover.setPlaybackActive(hooks.shouldThrottle && hooks.shouldThrottle());
                                if (onProgress) {
                                    onProgress(ExportProgress{
                                        ExportPhase::Initializing,
                                        0.0,
                                        0,
                                        static_cast<std::uint64_t>(totalVideoFrames),
                                        elapsedSecNow()});
                                }
                            },
                            stopToken);
                        if (!remRes) {
                            if (stopToken.stop_requested() ||
                                remRes.error().code == core::ErrorCode::Cancelled) {
                                return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
                            }
                            return core::Err(remRes.error().code, remRes.error().message);
                        }
                        effective.track = std::move(remRes->resolvedTrack);
                    }
                    preparedObjectRemovals.emplace(tgt.mapKey, std::move(effective));
                }
            }
        }
    }

    // Optional audio encoder & bounded-chunk offline mixer setup
    std::optional<SelectedAudioEncoder> audioEnc;
    AVStream* outAudioStream = nullptr;
    SwrContextPtr floatToEncSwr;
    AudioFifoPtr audioFifo;
    std::unique_ptr<audio::MultiTrackMixer> audioMixer;

    if (doAudio) {
        auto aEncRes =
            HwSwEncoderSelector::openAudioEncoder(normalizedSettings, outFmt->oformat->flags);
        if (!aEncRes) {
            return core::Err(aEncRes.error().code, aEncRes.error().message);
        }
        audioEnc = std::move(aEncRes.value());

        outAudioStream = avformat_new_stream(outFmt.get(), nullptr);
        if (outAudioStream == nullptr ||
            avcodec_parameters_from_context(outAudioStream->codecpar, audioEnc->context.get()) < 0) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to create export audio stream");
        }
        outAudioStream->time_base = audioEnc->context->time_base;

        AVChannelLayout stereoLayout{};
        av_channel_layout_default(&stereoLayout, 2);
        SwrContext* rawSwr = nullptr;
        const int swrRc = swr_alloc_set_opts2(&rawSwr,
                                              &audioEnc->context->ch_layout,
                                              static_cast<AVSampleFormat>(audioEnc->sampleFormat),
                                              static_cast<int>(outSampleRate),
                                              &stereoLayout,
                                              AV_SAMPLE_FMT_FLT,
                                              static_cast<int>(outSampleRate),
                                              0,
                                              nullptr);
        av_channel_layout_uninit(&stereoLayout);
        if (swrRc < 0 || rawSwr == nullptr) {
            return core::Err(core::ErrorCode::InvalidState,
                             "Failed to allocate export audio SwrContext");
        }
        floatToEncSwr.reset(rawSwr);
        if (swr_init(floatToEncSwr.get()) < 0) {
            return core::Err(core::ErrorCode::InvalidState,
                             "Failed to initialize export audio SwrContext");
        }

        audioFifo.reset(av_audio_fifo_alloc(static_cast<AVSampleFormat>(audioEnc->sampleFormat),
                                            2,
                                            audioEnc->frameSize * 8));
        if (!audioFifo) {
            return core::Err(core::ErrorCode::InvalidState, "Failed to allocate export AVAudioFifo");
        }

        audioMixer = std::make_unique<audio::MultiTrackMixer>(12, resolveOriginalMediaPath);
    }

    if ((outFmt->oformat->flags & AVFMT_NOFILE) == 0) {
        if (const int rc = avio_open(&outFmt->pb, tempUrl.c_str(), AVIO_FLAG_WRITE); rc < 0) {
            return core::Err(core::ErrorCode::IoError,
                             "Failed to open export temp file: " + avErrorStr(rc));
        }
    }

    AvDictGuard muxDict;
    if (settings.fastStart &&
        settings.container != ExportContainer::Wav) {
        (void)av_dict_set(&muxDict.dict, "movflags", "+faststart", 0);
    }
    if (const int rc = avformat_write_header(outFmt.get(), &muxDict.dict); rc < 0) {
        return core::Err(core::ErrorCode::IoError,
                         "Failed to write export container header: " + avErrorStr(rc));
    }

    PacketPtr sharedPkt(av_packet_alloc());
    if (!sharedPkt) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate export AVPacket");
    }

    // Bounded 4800-frame (100 ms) audio mix buffer so RAM stays completely flat!
    constexpr std::size_t kAudioMixChunkFrames = 4800;
    std::vector<float> mixedAudioInterleaved(kAudioMixChunkFrames * 2U, 0.0f);
    std::int64_t mixedAudioFramesSoFar = 0;
    std::int64_t nextAudioEncoderPts = 0;

    auto pumpNextAudioChunkAndEncode = [&](bool flushAudio) -> bool {
        if (!doAudio) {
            return true;
        }
        const auto encSampleFmt = static_cast<AVSampleFormat>(audioEnc->sampleFormat);

        if (mixedAudioFramesSoFar < totalAudioSamples) {
            const auto remaining =
                static_cast<std::size_t>(totalAudioSamples - mixedAudioFramesSoFar);
            const std::size_t pullFrames = std::min(kAudioMixChunkFrames, remaining);
            audioMixer->mixRange(snapshot,
                                 startAudioSample + mixedAudioFramesSoFar,
                                 pullFrames,
                                 outSampleRate,
                                 mixedAudioInterleaved.data());
            mixedAudioFramesSoFar += static_cast<std::int64_t>(pullFrames);

            FramePtr convFrame(av_frame_alloc());
            convFrame->format = encSampleFmt;
            av_channel_layout_default(&convFrame->ch_layout, 2);
            convFrame->sample_rate = static_cast<int>(outSampleRate);
            convFrame->nb_samples = static_cast<int>(pullFrames) + 32;
            if (av_frame_get_buffer(convFrame.get(), 0) < 0) {
                return false;
            }

            const std::uint8_t* inPtrs[8] = {
                reinterpret_cast<const std::uint8_t*>(mixedAudioInterleaved.data()),
                nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
            const int converted = swr_convert(floatToEncSwr.get(),
                                              convFrame->extended_data,
                                              convFrame->nb_samples,
                                              inPtrs,
                                              static_cast<int>(pullFrames));
            if (converted < 0) {
                return false;
            }
            if (converted > 0) {
                if (av_audio_fifo_realloc(
                        audioFifo.get(), av_audio_fifo_size(audioFifo.get()) + converted) < 0 ||
                    av_audio_fifo_write(audioFifo.get(),
                                        reinterpret_cast<void**>(convFrame->extended_data),
                                        converted) < converted) {
                    return false;
                }
            }
        } else if (flushAudio) {
            FramePtr tailFrame(av_frame_alloc());
            tailFrame->format = encSampleFmt;
            av_channel_layout_default(&tailFrame->ch_layout, 2);
            tailFrame->sample_rate = static_cast<int>(outSampleRate);
            tailFrame->nb_samples = 64;
            if (av_frame_get_buffer(tailFrame.get(), 0) == 0) {
                const int flushed = swr_convert(
                    floatToEncSwr.get(), tailFrame->extended_data, 64, nullptr, 0);
                if (flushed > 0) {
                    (void)av_audio_fifo_realloc(
                        audioFifo.get(), av_audio_fifo_size(audioFifo.get()) + flushed);
                    (void)av_audio_fifo_write(audioFifo.get(),
                                              reinterpret_cast<void**>(tailFrame->extended_data),
                                              flushed);
                }
            }
        }

        while (av_audio_fifo_size(audioFifo.get()) >= audioEnc->frameSize ||
               (flushAudio && mixedAudioFramesSoFar >= totalAudioSamples &&
                av_audio_fifo_size(audioFifo.get()) > 0)) {
            const int avail = av_audio_fifo_size(audioFifo.get());
            const int chunk = std::min(avail, audioEnc->frameSize);
            const bool supportsSmallLast =
                (audioEnc->codec->capabilities & AV_CODEC_CAP_SMALL_LAST_FRAME) != 0 ||
                audioEnc->codec->id == AV_CODEC_ID_PCM_S16LE;
            const int allocSamples =
                (!supportsSmallLast && chunk < audioEnc->frameSize) ? audioEnc->frameSize : chunk;

            FramePtr aFrame(av_frame_alloc());
            aFrame->format = encSampleFmt;
            av_channel_layout_default(&aFrame->ch_layout, 2);
            aFrame->sample_rate = static_cast<int>(outSampleRate);
            aFrame->nb_samples = allocSamples;
            if (av_frame_get_buffer(aFrame.get(), 0) < 0) {
                return false;
            }
            if (allocSamples > chunk) {
                av_samples_set_silence(
                    aFrame->extended_data, 0, allocSamples, 2, encSampleFmt);
            }
            if (av_audio_fifo_read(
                    audioFifo.get(), reinterpret_cast<void**>(aFrame->extended_data), chunk) <
                chunk) {
                return false;
            }
            aFrame->pts = nextAudioEncoderPts;
            nextAudioEncoderPts += chunk;

            if (avcodec_send_frame(audioEnc->context.get(), aFrame.get()) < 0 ||
                !drainPacketsToMuxer(
                    outFmt.get(), audioEnc->context.get(), outAudioStream, sharedPkt.get())) {
                return false;
            }
        }

        if (flushAudio && mixedAudioFramesSoFar >= totalAudioSamples) {
            (void)avcodec_send_frame(audioEnc->context.get(), nullptr);
            if (!drainPacketsToMuxer(
                    outFmt.get(), audioEnc->context.get(), outAudioStream, sharedPkt.get())) {
                return false;
            }
        }
        return true;
    };

    // Main export encoding loop
    if (doVideo) {
        const auto shrinks = settings.forPreview ? core::previewShrinks(snapshot) : std::unordered_map<core::AssetId, int>{};
        auto lookupFullResVideoFrame =
            [&](const core::MediaAsset& asset,
                const core::RationalTime& sourcePts,
                bool reversePlaybackHint) -> std::shared_ptr<const media::VideoFrame> {
            const auto small = settings.forPreview && settings.previewFromProxies
                                   ? mediaResolver.resolve(asset, media::ResolveMode::Preview, /*proxiesEnabled=*/true)
                                   : media::ResolvedMediaSource{};
            const std::filesystem::path path = small.isProxy ? small.path : resolveOriginalMediaPath(asset);
            media::VideoDecoderOptions decOpts;
            decOpts.hwMode = media::HwAccelMode::Auto;
            decOpts.allowSoftwareFallback = true;
            if (const auto it = shrinks.find(asset.id); it != shrinks.end() && !small.isProxy) {
                decOpts.shrink = it->second;
            }

            auto decoded = decoderPool->decodeCachedFrame(*exportFrameCache,
                                                          asset.id,
                                                          path,
                                                          small.isProxy ? "proxy" : "original",
                                                          sourcePts,
                                                          reversePlaybackHint,
                                                          decOpts,
                                                          stopToken);
            if (!decoded) {
                return nullptr;
            }
            return decoded.value();
        };

        auto lookupAlphaMatte =
            [&](const core::Clip& clip,
                const core::MediaAsset& asset,
                const core::RationalTime& sourcePts) -> std::shared_ptr<const render::R8MattePlane> {
            if (!core::isMatteCacheValidForClip(clip, asset)) {
                return nullptr;
            }
            const auto mf = exportMatteCache->lookupFrame(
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

        auto patchExportVideoFrame =
            [&](const core::Clip& clip,
                const core::MediaAsset& asset,
                std::shared_ptr<const media::VideoFrame> frame)
            -> std::shared_ptr<const media::VideoFrame> {
            if (!exportObjectRemovalCache || !frame || !clip.objectRemoval.active()) {
                return frame;
            }
            const std::filesystem::path origPath = resolveOriginalMediaPath(asset);
            if (origPath.empty()) {
                return frame;
            }
            const core::ObjectRemovalSettings* settingsPtr = &clip.objectRemoval;
            for (const auto& [mapKey, prep] : preparedObjectRemovals) {
                if (mapKey.ends_with(":" + clip.id.value())) {
                    settingsPtr = &prep;
                    break;
                }
            }
            const std::filesystem::path emptyPath;
            const std::filesystem::path& lamaRef =
                settingsPtr->useLamaModel ? installedLamaPath : emptyPath;
            return exportObjectRemovalCache->applyCachedRemovalToFrame(
                *settingsPtr,
                origPath,
                std::move(frame),
                /*allowPreviewDraft=*/settings.forPreview,
                lamaRef);
        };

        for (std::int64_t frameIdx = 0; frameIdx < totalVideoFrames; ++frameIdx) {
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
            }
            maybeThrottleForPlayback();
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
            }

            const core::RationalTime timelineTime =
                exportStart + core::RationalTime{frameIdx, fps};

            render::RenderFrameDescriptor renderDesc =
                render::RenderGraphCompiler::compileForTargetSizeWithHints(
                    snapshot,
                    timelineTime,
                    outW,
                    outH,
                    lookupFullResVideoFrame,
                    core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
                    lookupAlphaMatte,
                    patchExportVideoFrame);
            renderDesc.outputColorSpace = settings.colorSpace;

            auto rgbaRes = compositor->renderToRgba8(renderDesc);
            if (!rgbaRes) {
                return core::Err(rgbaRes.error().code, rgbaRes.error().message);
            }

            if (av_frame_make_writable(encVideoFrame.get()) < 0) {
                return core::Err(core::ErrorCode::InvalidState, "encVideoFrame not writable");
            }

            // Only a view: the buffer frees nothing, and `rgbaRes` outlives it
            FramePtr picture(av_frame_alloc());
            picture->format = AV_PIX_FMT_RGBA;
            picture->width = static_cast<int>(outW);
            picture->height = static_cast<int>(outH);
            picture->data[0] = const_cast<std::uint8_t*>(rgbaRes->pixels.data());
            picture->linesize[0] = static_cast<int>(rgbaRes->strideBytes);
            picture->buf[0] = av_buffer_create(picture->data[0], rgbaRes->pixels.size(), [](void*, std::uint8_t*) {}, nullptr, AV_BUFFER_FLAG_READONLY);
            if (picture->buf[0] == nullptr || sws_scale_frame(rgbaToYuvSws.get(), encVideoFrame.get(), picture.get()) < 0) {
                return core::Err(core::ErrorCode::InvalidState, "RGBA->YUV sws_scale failed");
            }

            encVideoFrame->pts = frameIdx;
            encVideoFrame->duration = 1;

            if (avcodec_send_frame(videoEnc->context.get(), encVideoFrame.get()) < 0 ||
                !drainPacketsToMuxer(
                    outFmt.get(), videoEnc->context.get(), outVideoStream, sharedPkt.get(), 1)) {
                return core::Err(core::ErrorCode::InvalidState, "Video encode/mux failed");
            }

            // Interleave audio up to current video timestamp
            while (doAudio && mixedAudioFramesSoFar < totalAudioSamples &&
                   av_compare_ts(nextAudioEncoderPts,
                                 audioEnc->context->time_base,
                                 frameIdx + 1,
                                 videoEnc->context->time_base) <= 0) {
                if (stopToken.stop_requested()) {
                    return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
                }
                if (!pumpNextAudioChunkAndEncode(false)) {
                    return core::Err(core::ErrorCode::InvalidState, "Audio encode/mux failed");
                }
            }

            if (onProgress) {
                const double p = static_cast<double>(frameIdx + 1) /
                                 static_cast<double>(totalVideoFrames) * 0.98;
                onProgress(ExportProgress{ExportPhase::Encoding,
                                          p,
                                          static_cast<std::uint64_t>(frameIdx + 1),
                                          static_cast<std::uint64_t>(totalVideoFrames),
                                          elapsedSecNow()});
            }
        }

        // Flush video encoder
        (void)avcodec_send_frame(videoEnc->context.get(), nullptr);
        if (!drainPacketsToMuxer(
                outFmt.get(), videoEnc->context.get(), outVideoStream, sharedPkt.get(), 1)) {
            return core::Err(core::ErrorCode::InvalidState, "Video encoder flush failed");
        }
    }

    // Drain any remaining audio chunks + flush audio encoder
    if (doAudio) {
        while (mixedAudioFramesSoFar < totalAudioSamples) {
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
            }
            if (!doVideo) {
                maybeThrottleForPlayback();
                if (stopToken.stop_requested()) {
                    return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
                }
            }
            if (!pumpNextAudioChunkAndEncode(false)) {
                return core::Err(core::ErrorCode::InvalidState, "Audio encode/mux failed");
            }
            if (!doVideo && onProgress) {
                const double p = static_cast<double>(mixedAudioFramesSoFar) /
                                 static_cast<double>(totalAudioSamples) * 0.98;
                onProgress(
                    ExportProgress{ExportPhase::Encoding, p, 0, 0, elapsedSecNow()});
            }
        }
        if (!pumpNextAudioChunkAndEncode(true)) {
            return core::Err(core::ErrorCode::InvalidState, "Audio encoder flush failed");
        }
    }

    if (onProgress) {
        onProgress(ExportProgress{ExportPhase::Finalizing,
                                  0.99,
                                  static_cast<std::uint64_t>(totalVideoFrames),
                                  static_cast<std::uint64_t>(totalVideoFrames),
                                  elapsedSecNow()});
    }

    if (const int rc = av_write_trailer(outFmt.get()); rc < 0) {
        return core::Err(core::ErrorCode::IoError,
                         "Failed to write export container trailer: " + avErrorStr(rc));
    }

    // Close file handle BEFORE atomic replace or cancellation delete on Windows!
    outFmt.reset();

    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::InvalidState, "Export cancelled");
    }

    std::error_code sizeEc;
    const std::uint64_t fileBytes = std::filesystem::file_size(tempPath, sizeEc);
    if (!sizeEc && tooLargeBytes != nullptr && fileBytes > settings.maxFileBytes) {
        *tooLargeBytes = fileBytes;
        return core::Err(core::ErrorCode::InvalidState, "The file came out too large");
    }

    tempGuard.disarm();
    if (!atomicMoveReplace(tempPath, settings.outputPath, settings.allowOverwrite)) {
        std::error_code rmEc;
        std::filesystem::remove(tempPath, rmEc);
        std::error_code existsEc;
        if (!settings.allowOverwrite && std::filesystem::exists(settings.outputPath, existsEc)) {
            return core::Err(core::ErrorCode::AlreadyExists,
                             "The output file already exists: " +
                                 toUtf8Path(settings.outputPath.filename()));
        }
        return core::Err(core::ErrorCode::IoError,
                         "Atomic rename of exported temp file to outputPath failed");
    }

    const double elapsedMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tStart)
            .count();

    if (onProgress) {
        onProgress(ExportProgress{ExportPhase::Completed,
                                  1.0,
                                  static_cast<std::uint64_t>(totalVideoFrames),
                                  static_cast<std::uint64_t>(totalVideoFrames),
                                  elapsedMs / 1000.0});
    }

    ExportResult finalRes;
    finalRes.outputPath = settings.outputPath;
    finalRes.videoEncoderName = videoEnc.has_value() ? videoEnc->encoderName : "none";
    finalRes.audioEncoderName = audioEnc.has_value() ? audioEnc->encoderName : "none";
    finalRes.encodedVideoFrames = static_cast<std::uint64_t>(totalVideoFrames);
    finalRes.encodedAudioSamples = static_cast<std::uint64_t>(mixedAudioFramesSoFar);
    finalRes.elapsedMs = elapsedMs;
    finalRes.bypassedProxies = allResolvedNonProxy;
    finalRes.fileBytes = sizeEc ? 0 : fileBytes;
    finalRes.width = outW;
    finalRes.height = outH;
    finalRes.videoBitrateBps = doVideo ? settings.videoBitrateBps : 0;
    return finalRes;
}

} // namespace cutpro::export_engine
