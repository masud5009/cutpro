#include "app_workspace.h"

#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/jobs/memory_budget_manager.h>
#include <cutpro/core/jobs/memory_pressure.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/export/pipeline/export_session.h>
#include <cutpro/export/pipeline/video_upscaler.h>
#include <cutpro/media/proxy/proxy_generator.h>
#include <cutpro/render/rhi/gpu_memory.h>
#include <cutpro/render/rhi/rhi_context.h>

#include <QGuiApplication>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#endif

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct ProcessMetrics {
    double elapsedSec = 0.0;
    double privateMb = 0.0;
    double workingSetMb = 0.0;
    double gpuMb = 0.0;
    double totalMb = 0.0;
    std::uint64_t handles = 0;
    std::uint64_t threads = 0;
    std::uint64_t droppedFrames = 0;
};

[[nodiscard]] std::uint64_t countCurrentProcessThreads() noexcept {
#ifdef _WIN32
    const DWORD pid = ::GetCurrentProcessId();
    HANDLE snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    std::uint64_t count = 0;
    if (::Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID == pid) ++count;
        } while (::Thread32Next(snap, &te));
    }
    ::CloseHandle(snap);
    return count;
#else
    return 0;
#endif
}

[[nodiscard]] ProcessMetrics sampleMetrics(double elapsedSec,
                                           cutpro::render::GpuMemoryMeter* gpu,
                                           std::uint64_t droppedFrames) noexcept {
    ProcessMetrics m;
    m.elapsedSec = elapsedSec;
    m.droppedFrames = droppedFrames;
#ifdef _WIN32
    HANDLE proc = ::GetCurrentProcess();
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (::GetProcessMemoryInfo(proc, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        m.privateMb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
        m.workingSetMb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
    }
    DWORD handleCount = 0;
    if (::GetProcessHandleCount(proc, &handleCount)) {
        m.handles = handleCount;
    }
    m.threads = countCurrentProcessThreads();
#endif
    if (gpu != nullptr) {
        m.gpuMb = static_cast<double>(gpu->usedBytes()) / (1024.0 * 1024.0);
    }
    m.totalMb = m.privateMb + m.gpuMb;
    return m;
}

// Writes a compact valid H.264/FFV1 test MKV clip without external media assets.
bool generateTestMkv(const fs::path& path, int width, int height, int frames, int seedOffset) {
    AVFormatContext* rawOut = nullptr;
    const std::string utf8 = reinterpret_cast<const char*>(path.u8string().c_str());
    if (avformat_alloc_output_context2(&rawOut, nullptr, "matroska", utf8.c_str()) < 0 || rawOut == nullptr) {
        return false;
    }
    std::unique_ptr<AVFormatContext, void (*)(AVFormatContext*)> fmt(rawOut, [](AVFormatContext* c) {
        if (c && c->pb && !(c->oformat->flags & AVFMT_NOFILE)) avio_closep(&c->pb);
        avformat_free_context(c);
    });
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_FFV1);
    if (!codec) return false;
    AVStream* st = avformat_new_stream(fmt.get(), codec);
    if (!st) return false;
    AVCodecContext* rawEnc = avcodec_alloc_context3(codec);
    std::unique_ptr<AVCodecContext, void (*)(AVCodecContext*)> enc(rawEnc, [](AVCodecContext* c) {
        avcodec_free_context(&c);
    });
    enc->width = width;
    enc->height = height;
    enc->pix_fmt = AV_PIX_FMT_YUV420P;
    enc->time_base = AVRational{1, 30};
    enc->framerate = AVRational{30, 1};
    enc->level = 3;
    if (avcodec_open2(enc.get(), codec, nullptr) < 0) return false;
    if (avcodec_parameters_from_context(st->codecpar, enc.get()) < 0) return false;
    st->time_base = enc->time_base;
    if (!(fmt->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&fmt->pb, utf8.c_str(), AVIO_FLAG_WRITE) < 0) return false;
    }
    if (avformat_write_header(fmt.get(), nullptr) < 0) return false;

    AVFrame* rawFrame = av_frame_alloc();
    std::unique_ptr<AVFrame, void (*)(AVFrame*)> fr(rawFrame, [](AVFrame* f) { av_frame_free(&f); });
    fr->format = enc->pix_fmt;
    fr->width = width;
    fr->height = height;
    if (av_frame_get_buffer(fr.get(), 32) < 0) return false;

    AVPacket* rawPkt = av_packet_alloc();
    std::unique_ptr<AVPacket, void (*)(AVPacket*)> pkt(rawPkt, [](AVPacket* p) { av_packet_free(&p); });

    for (int i = 0; i < frames; ++i) {
        av_frame_make_writable(fr.get());
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                fr->data[0][y * fr->linesize[0] + x] =
                    static_cast<std::uint8_t>((x + y + i * 5 + seedOffset * 29) & 0xFF);
            }
        }
        for (int y = 0; y < height / 2; ++y) {
            for (int x = 0; x < width / 2; ++x) {
                fr->data[1][y * fr->linesize[1] + x] = static_cast<std::uint8_t>((100 + i * 3 + seedOffset * 7) & 0xFF);
                fr->data[2][y * fr->linesize[2] + x] = static_cast<std::uint8_t>((150 - i * 2 + seedOffset * 11) & 0xFF);
            }
        }
        fr->pts = i;
        if (avcodec_send_frame(enc.get(), fr.get()) >= 0) {
            while (avcodec_receive_packet(enc.get(), pkt.get()) >= 0) {
                av_packet_rescale_ts(pkt.get(), enc->time_base, st->time_base);
                pkt->stream_index = st->index;
                av_interleaved_write_frame(fmt.get(), pkt.get());
            }
        }
    }
    avcodec_send_frame(enc.get(), nullptr);
    while (avcodec_receive_packet(enc.get(), pkt.get()) >= 0) {
        av_packet_rescale_ts(pkt.get(), enc->time_base, st->time_base);
        pkt->stream_index = st->index;
        av_interleaved_write_frame(fmt.get(), pkt.get());
    }
    av_write_trailer(fmt.get());
    return true;
}

double computeSlope(const std::vector<ProcessMetrics>& samples, std::size_t startIdx) {
    if (samples.size() <= startIdx + 2) return 0.0;
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    const std::size_t n = samples.size() - startIdx;
    for (std::size_t i = startIdx; i < samples.size(); ++i) {
        const double x = samples[i].elapsedSec / 60.0; // minutes
        const double y = samples[i].totalMb;
        sx += x; sy += y; sxx += x * x; sxy += x * y;
    }
    const double denom = static_cast<double>(n) * sxx - sx * sx;
    return denom > 1e-9 ? (static_cast<double>(n) * sxy - sx * sy) / denom : 0.0;
}

bool pumpForMs(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        QGuiApplication::processEvents(QEventLoop::AllEvents, 5);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    std::cerr << std::unitbuf;
    std::cout << std::unitbuf;
    cutpro::render::ensureRenderShadersRegistered();
    QGuiApplication app(argc, argv);

    double durationSec = 60.0; // Default short mode: 1 minute
    fs::path csvPath;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--short") durationSec = 60.0;
        else if (arg == "--long") durationSec = 3600.0;
        else if (arg == "--duration" && i + 1 < argc) durationSec = std::max(5.0, std::stod(argv[++i]));
        else if (arg == "--csv" && i + 1 < argc) csvPath = argv[++i];
    }

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = fs::temp_directory_path() / ("cutpro_soak_" + std::to_string(stamp));
    fs::create_directories(root / "app");
    fs::create_directories(root / "media");
    fs::create_directories(root / "exports");

    std::cout << std::unitbuf;
    std::cout << "CutPro Stress Soak (" << durationSec << " s, 8 GB profile ceiling = 1536 MB)\n";
    std::cout << "Generating synthetic test media...\n";

    std::vector<fs::path> mediaFiles;
    for (int i = 0; i < 4; ++i) {
        const fs::path mp = root / "media" / ("clip_" + std::to_string(i) + ".mkv");
        if (!generateTestMkv(mp, 640, 360, 45, i)) {
            std::cerr << "Failed to generate synthetic test media\n";
            return 2;
        }
        mediaFiles.push_back(mp);
    }
    std::cout << "Creating AppWorkspace...\n";

    auto ws = std::make_unique<cutpro::app::AppWorkspace>(root / "app");
    std::cout << "AppWorkspace ready, creating GPU meter...\n";
    auto gpuMeter = cutpro::render::createGpuMemoryMeter();

    std::cout << "Importing synthetic media...\n";
    QStringList importList;
    for (const auto& mp : mediaFiles) {
        importList.push_back(QString::fromStdU16String(mp.u16string()));
    }
    ws->mediaBin()->importFilePaths(importList);
    for (int i = 0; i < 100 && ws->mediaBin()->busyImporting(); ++i) {
        pumpForMs(50);
    }

    // Build a long multi-track timeline (120 clips across 4 tracks)
    std::cout << "Building timeline...\n";
    const auto& proj = ws->project()->project();
    std::vector<QString> assetIds;
    for (const auto& [aid, _] : proj.assets) {
        assetIds.push_back(QString::fromStdString(aid.value()));
    }
    if (assetIds.empty()) {
        std::cerr << "Media import failed in soak setup\n";
        return 2;
    }
    for (int i = 0; i < 60; ++i) {
        ws->timeline()->addAssetToTimeline(assetIds[i % assetIds.size()], QString(), static_cast<double>(i) * 1.4);
    }
    const fs::path savedProjPath = root / "soak_project.cutpro";
    ws->project()->saveProjectAsPath(QString::fromStdU16String(savedProjPath.u16string()));
    std::cout << "Starting soak loop...\n";

    // Background proxy + export churn threads
    std::atomic<bool> stopBg{false};
    std::atomic<std::uint64_t> exportsDone{0};
    std::atomic<std::uint64_t> proxiesDone{0};

    std::jthread bgProxy([&](std::stop_token st) {
        auto pcache = std::make_shared<cutpro::media::ProxyDiskCache>(
            root / "app" / "proxies", 128ULL * 1024ULL * 1024ULL);
        cutpro::media::ProxyGenerator gen(pcache);
        std::size_t idx = 0;
        while (!st.stop_requested() && !stopBg.load()) {
            const std::size_t i = idx++ % mediaFiles.size();
            cutpro::media::ProxyJobOptions opts;
            opts.profile = cutpro::media::ProxyProfile::standard540p();
            opts.reuseCachedProxyIfValid = false;
            (void)gen.generateBlocking(
                cutpro::core::AssetId{"soak_asset_" + std::to_string(i)}, mediaFiles[i], opts, {}, st);
            proxiesDone.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
    });

    std::jthread bgExport([&](std::stop_token st) {
        std::size_t idx = 0;
        while (!st.stop_requested() && !stopBg.load()) {
            const auto snap = ws->project()->snapshotPublisher().acquire();
            if (!snap) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }
            const fs::path outMp4 = root / "exports" / ("soak_" + std::to_string(idx++ % 2) + ".mp4");
            cutpro::export_engine::ExportSettings s;
            s.outputPath = outMp4;
            s.width = 640;
            s.height = 360;
            s.frameRate = cutpro::core::kRate30;
            s.includeAudio = false;
            s.exportRange = cutpro::core::TimeRange{
                cutpro::core::RationalTime{0, cutpro::core::kRate30},
                cutpro::core::RationalTime{30, cutpro::core::kRate30},
            };
            (void)cutpro::export_engine::ExportSession::run(*snap, s, {}, st);
            exportsDone.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    });

    std::mt19937 rng(42);
    std::uniform_real_distribution<double> scrubDist(0.0, 45.0);

    std::vector<ProcessMetrics> samples;
    std::uint64_t scrubs = 0, edits = 0, undos = 0, projectCycles = 0;
    const auto tStart = std::chrono::steady_clock::now();
    auto nextSample = tStart;
    std::size_t iter = 0;

    std::ofstream csv;
    if (!csvPath.empty()) {
        csv.open(csvPath, std::ios::trunc);
        csv << "elapsed_sec,private_mb,working_set_mb,gpu_mb,total_mb,handles,threads,dropped_frames\n";
    }

    while (true) {
        const auto now = std::chrono::steady_clock::now();
        const double elapsed = std::chrono::duration<double>(now - tStart).count();
        if (elapsed >= durationSec) break;

        // Fast scrubbing storm
        for (int s = 0; s < 5; ++s) {
            ws->playback()->seekSeconds(scrubDist(rng));
            ++scrubs;
        }
        // Brief playback toggle
        if (iter % 4 == 0) {
            ws->playback()->play();
            pumpForMs(120);
            ws->playback()->pause();
        } else {
            pumpForMs(80);
        }
        // Edit + undo/redo churn
        ws->timeline()->addAssetToTimeline(assetIds[iter % assetIds.size()], QString(), 60.0 + (iter % 20));
        ++edits;
        ws->project()->undo();
        ws->project()->redo();
        ws->project()->undo();
        undos += 2;

        // Periodic autosave & project reload cycle
        if (iter > 0 && iter % 25 == 0) {
            ws->project()->triggerAutosave(true);
            ws->project()->openProjectPath(QString::fromStdU16String(savedProjPath.u16string()));
            ++projectCycles;
        }

        if (now >= nextSample) {
            const ProcessMetrics m = sampleMetrics(elapsed, gpuMeter.get(), 0);
            samples.push_back(m);
            std::cout << std::fixed << std::setprecision(1)
                      << "t=" << m.elapsedSec << "s"
                      << " priv=" << m.privateMb << "MB"
                      << " ws=" << m.workingSetMb << "MB"
                      << " gpu=" << m.gpuMb << "MB"
                      << " total=" << m.totalMb << "MB"
                      << " handles=" << m.handles
                      << " threads=" << m.threads
                      << " proxies=" << proxiesDone.load()
                      << " exports=" << exportsDone.load()
                      << "\n";
            if (csv.is_open()) {
                csv << m.elapsedSec << "," << m.privateMb << "," << m.workingSetMb << ","
                    << m.gpuMb << "," << m.totalMb << "," << m.handles << "," << m.threads
                    << "," << m.droppedFrames << "\n";
                csv.flush();
            }
            nextSample = now + std::chrono::seconds(5);
        }
        ++iter;
    }

    stopBg.store(true);
    bgProxy.request_stop();
    bgExport.request_stop();
    bgProxy.join();
    bgExport.join();

    ws->shutdown();
    ws.reset();

    double peakTotal = 0.0;
    for (const auto& m : samples) peakTotal = std::max(peakTotal, m.totalMb);
    const std::size_t warmupIdx = samples.size() > 4 ? (samples.size() / 4) : 0;
    const double slopeMbPerMin = computeSlope(samples, warmupIdx);

    std::cout << "\n=== SOAK SUMMARY ===\n"
              << "Duration: " << durationSec << " s | Samples: " << samples.size() << "\n"
              << "Scrubs: " << scrubs << " | Edits: " << edits << " | Undos: " << undos
              << " | Project reloads: " << projectCycles
              << " | Proxies: " << proxiesDone.load() << " | Exports: " << exportsDone.load() << "\n"
              << "Peak Private+GPU: " << peakTotal << " MB (ceiling: 1536.0 MB)\n"
              << "Post-warmup slope: " << slopeMbPerMin << " MB/min\n";

    std::error_code ec;
    fs::remove_all(root, ec);

    constexpr double kCeilingMb = 1536.0;
    constexpr double kMaxLeakSlopeMbPerMin = 15.0; // Strictly catch steady leaks after warmup
    if (peakTotal > kCeilingMb) {
        std::cerr << "FAIL: Peak Private+GPU (" << peakTotal << " MB) exceeded 1536 MB ceiling!\n";
        return 1;
    }
    if (samples.size() >= 6 && slopeMbPerMin > kMaxLeakSlopeMbPerMin) {
        std::cerr << "FAIL: Memory kept growing after warm-up (" << slopeMbPerMin << " MB/min)!\n";
        return 1;
    }
    std::cout << "PASS: Stayed within 8 GB profile ceiling with bounded memory.\n";
    return 0;
}
