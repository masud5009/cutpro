#include <cutpro/core/model/project.h>
#include <cutpro/export/encoders/encoder_support.h>
#include <cutpro/export/encoders/hw_sw_encoder_selector.h>
#include <cutpro/export/pipeline/file_converter.h>
#include <cutpro/export/presets/export_preset_registry.h>
#include <cutpro/media/decode/video_decoder.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/rhi/rhi_context.h>

#include "../media/synthetic_media_builder.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace cutpro::export_engine {
namespace {

namespace fs = std::filesystem;
using Codec = VideoCodecPreference;
using Box = ExportContainer;

// ---- Choices ------------------------------------------------------------------------------------

TEST(ExportOptionsTest, SizesKeepTheShapeOfTheProject) {
    EXPECT_EQ(scaledSize(1920, 1080, 720), (PictureSize{1280, 720}));
    EXPECT_EQ(scaledSize(1280, 720, 1080), (PictureSize{1920, 1080}));
    EXPECT_EQ(scaledSize(1920, 1080, 1440), (PictureSize{2560, 1440}));
    EXPECT_EQ(scaledSize(1920, 1080, 2160), (PictureSize{3840, 2160}));
    EXPECT_EQ(scaledSize(1080, 1920, 720), (PictureSize{720, 1280}));
    EXPECT_EQ(scaledSize(1080, 1080, 2160), (PictureSize{2160, 2160}));
    EXPECT_EQ(scaledSize(1080, 1350, 1080), (PictureSize{1080, 1350}));
    EXPECT_EQ(scaledSize(1081, 721, 0), (PictureSize{1082, 722})); // Encoders need even sides
    EXPECT_EQ(scaledSize(1920, 1080, 480), (PictureSize{854, 480}));
}

TEST(ExportOptionsTest, ContainersOnlyHoldCodecsThatPlay) {
    ExportOptions o;
    o.container = Box::Mov;
    o.videoCodec = Codec::Av1;
    EXPECT_EQ(normalized(o).videoCodec, Codec::H264);
    o.videoCodec = Codec::ProRes;
    o.rateMode = RateMode::FileSize; // ProRes has its own rate
    EXPECT_EQ(normalized(o).videoCodec, Codec::ProRes);
    EXPECT_EQ(normalized(o).rateMode, RateMode::Quality);
    o.container = Box::Mp4;
    EXPECT_EQ(normalized(o).videoCodec, Codec::H264);
    o.container = Box::Wav;
    o.includeAudio = false;
    EXPECT_EQ(normalized(o).videoCodec, Codec::None);
    EXPECT_TRUE(normalized(o).includeAudio);
    o.quality = 900;
    o.bitrateMbps = std::nan("");
    o.audioKbps = 1;
    EXPECT_EQ(normalized(o).quality, 100);
    EXPECT_DOUBLE_EQ(normalized(o).bitrateMbps, 12.0);
    EXPECT_EQ(normalized(o).audioKbps, 48U);
}

TEST(ExportOptionsTest, FrameRateFollowsTheSourceOrTheChoice) {
    ExportSource source;
    source.frameRate = core::Rational{24, 1};
    source.seconds = 10.0;
    ExportOptions o;
    EXPECT_EQ(resolveExport(o, source)->frameRate, (core::Rational{24, 1}));
    for (const core::Rational& rate : kFrameRates) {
        o.frameRate = rate;
        const auto s = resolveExport(o, source);
        ASSERT_TRUE(s.hasValue());
        EXPECT_EQ(s->frameRate, rate);
        EXPECT_NEAR(s->gopSize, 2.0 * rate.toDouble(), 0.6);
    }
    EXPECT_EQ(usualFrameRate(core::Rational{2987, 100}), (core::Rational{30000, 1001})); // A phone
    EXPECT_EQ(usualFrameRate(core::Rational{15, 1}), (core::Rational{15, 1}));
    EXPECT_EQ(usualFrameRate(core::Rational{240, 1}), (core::Rational{120, 1}));
    EXPECT_EQ(usualFrameRate(core::Rational{0, 1}), core::kRate30);
}

TEST(ExportOptionsTest, QualityBitrateAndSizeDecideTheFile) {
    const PictureSize hd{1920, 1080};
    EXPECT_NEAR(static_cast<double>(bitrateForQuality(Codec::H264, hd, core::kRate30, 60)), 12e6, 1.0);
    EXPECT_LT(bitrateForQuality(Codec::Hevc, hd, core::kRate30, 60), bitrateForQuality(Codec::H264, hd, core::kRate30, 60));
    for (int q = 0; q < 100; q += 10) {
        EXPECT_LT(bitrateForQuality(Codec::H264, hd, core::kRate30, q), bitrateForQuality(Codec::H264, hd, core::kRate30, q + 10));
    }

    ExportSource source;
    source.seconds = 60.0;
    ExportOptions o;
    o.rateMode = RateMode::Bitrate;
    o.bitrateMbps = 7.5;
    EXPECT_EQ(resolveExport(o, source)->videoBitrateBps, 7'500'000U);

    o.rateMode = RateMode::FileSize;
    o.fileMegabytes = 100.0;
    auto s = resolveExport(o, source);
    ASSERT_TRUE(s.hasValue());
    EXPECT_EQ(s->width, 1920U);
    EXPECT_LT(estimatedBytes(s.value(), 60.0), 100'000'000U);
    EXPECT_GT(estimatedBytes(s.value(), 60.0), 85'000'000U);
    o.fileMegabytes = 5.0; // Less than a megabit per second: smaller picture, thinner sound
    s = resolveExport(o, source);
    ASSERT_TRUE(s.hasValue());
    EXPECT_LT(s->height, 720U);
    EXPECT_LT(s->audioBitrateBps, 192'000U);
    EXPECT_EQ(s->maxFileBytes, 5'000'000U);
    source.seconds = 3600.0;
    s = resolveExport(o, source);
    ASSERT_FALSE(s.hasValue());
    EXPECT_NE(s.error().message.find("at least"), std::string::npos);

    // More bits than a file had cannot make it look better
    source.seconds = 60.0;
    source.videoBitrateBps = 2'000'000;
    o.rateMode = RateMode::Quality;
    o.quality = 100;
    EXPECT_LE(resolveExport(o, source)->videoBitrateBps, 2'200'000U);
}

TEST(ExportOptionsTest, PresetsAreUsableAndDistinct) {
    const ExportPresetRegistry registry;
    for (const ExportPreset& p : registry.presets()) {
        EXPECT_EQ(p.options, normalized(p.options)) << p.id;
        EXPECT_TRUE(p.settings.hasVideo() || p.settings.hasAudio()) << p.id;
        EXPECT_EQ(p.recommendedExtension, extensionOf(p.options.container)) << p.id;
        for (const ExportPreset& other : registry.presets()) {
            if (&other != &p) {
                EXPECT_NE(other.id, p.id);
            }
        }
    }
}

// ---- Files --------------------------------------------------------------------------------------

class ExportSuiteTest : public ::testing::Test {
protected:
    void SetUp() override {
        render::ensureGuiPlatformInitialized();
        folder_ = fs::temp_directory_path() /
                  (std::string("cutpro_export_suite_") + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(folder_);
        fs::create_directories(folder_);
    }
    void TearDown() override {
        std::error_code ec;
        fs::remove_all(folder_, ec);
    }

    // `busy` is a picture that is new on every frame, so that the bitrate matters
    [[nodiscard]] core::MediaAsset video(int width, int height, int frames, bool busy, bool sound = true, int rotation = 0) const {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = width;
        cfg.height = height;
        cfg.timeBase = AVRational{1, 30};
        cfg.rotationDegrees = rotation;
        cfg.includeStereoAudio = sound;
        cfg.totalAudioSamples = frames * 1600;
        if (busy) {
            cfg.customLumaGenerator = [](std::size_t frame, int w, int h, std::uint8_t* y, int stride) {
                std::uint32_t state = 77U + static_cast<std::uint32_t>(frame) * 7919U;
                for (int row = 0; row < h; ++row) {
                    for (int x = 0; x < w; ++x) {
                        state = state * 1664525U + 1013904223U;
                        y[row * stride + x] = static_cast<std::uint8_t>(90U + (state >> 26U));
                    }
                }
            };
        }
        std::vector<media::test::SyntheticFrameSpec> list;
        for (int i = 0; i < frames; ++i) list.push_back({i, 1, 120, 100, 160, false});
        const fs::path path = folder_ / "source.mkv";
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(path, cfg, list));
        auto asset = probeForConversion(path);
        EXPECT_TRUE(asset.hasValue());
        return asset.value();
    }

    [[nodiscard]] static core::MediaAsset probe(const fs::path& file) {
        auto info = media::MediaProber::probeFile(file, core::AssetId{"out"});
        EXPECT_TRUE(info.hasValue()) << file.string();
        return info ? info->asset : core::MediaAsset{};
    }

    // Average brightness of a frame, and the largest distance of any pixel from it
    struct Look {
        double mean = 0.0;
        double worst = 0.0;
    };
    [[nodiscard]] static Look lookAt(const fs::path& file, double seconds) {
        auto decoder = media::VideoDecoder::open(file, media::VideoDecoderOptions{media::HwAccelMode::ForceSoftware, true});
        EXPECT_TRUE(decoder.hasValue());
        const auto frame = decoder.value()->decodeFrameAt(core::RationalTime{std::llround(seconds * 1000.0), core::Rational{1000, 1}});
        EXPECT_TRUE(frame.hasValue());
        const media::VideoFrame& f = *frame.value();
        const bool deep = f.format == media::VideoPixelFormat::P010LE;
        const auto at = [&](std::uint32_t x, std::uint32_t y) -> double {
            const std::uint8_t* row = f.planeY.data() + static_cast<std::size_t>(y) * f.strideY;
            return deep ? row[x * 2U + 1U] : row[x];
        };
        Look look;
        for (std::uint32_t y = 0; y < f.height; ++y) {
            for (std::uint32_t x = 0; x < f.width; ++x) look.mean += at(x, y);
        }
        look.mean /= static_cast<double>(f.width) * f.height;
        for (std::uint32_t y = 0; y < f.height; ++y) {
            for (std::uint32_t x = 0; x < f.width; ++x) look.worst = std::max(look.worst, std::abs(at(x, y) - look.mean));
        }
        return look;
    }

    [[nodiscard]] static bool contains(const fs::path& file, std::string_view tag) {
        std::ifstream in(file, std::ios::binary);
        const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return all.find(tag) != std::string::npos;
    }
    [[nodiscard]] int fileCount() const {
        return static_cast<int>(std::distance(fs::directory_iterator(folder_), fs::directory_iterator{}));
    }

    fs::path folder_;
};

TEST_F(ExportSuiteTest, EveryFormatAndCodecMakesAPlayableFileWithoutAMark) {
    const core::MediaAsset source = video(640, 360, 30, false);
    for (const Box box : {Box::Mp4, Box::Mov}) {
        for (const Codec codec : codecsOf(box)) {
            const std::string name = std::string(extensionOf(box)) + " " + std::string(codecName(codec));
            SCOPED_TRACE(name);
            ExportOptions o;
            o.container = box;
            o.videoCodec = codec;
            const std::string encoder = findEncoder({codec, {640, 360}, core::kRate30});
            const fs::path out = folder_ / ("out" + std::to_string(static_cast<int>(codec)) + std::string(extensionOf(box)));
            const auto result = convertFile(source, out, o);
            if (encoder.empty()) {
                ASSERT_FALSE(result.hasValue());
                EXPECT_NE(result.error().message.find("cannot encode"), std::string::npos);
                std::cout << "[ not on this computer ] " << name << "\n";
                continue;
            }
            ASSERT_TRUE(result.hasValue()) << result.error().message;
            std::cout << "[ encoder ] " << name << ": " << result->videoEncoderName << ", " << result->fileBytes << " bytes\n";
            EXPECT_EQ(result->fileBytes, fs::file_size(out));
            const core::MediaAsset made = probe(out);
            ASSERT_TRUE(made.video.has_value() && made.audio.has_value());
            EXPECT_EQ(made.video->width, 640U);
            EXPECT_EQ(made.video->height, 360U);
            EXPECT_EQ(made.video->nominalFps, core::kRate30);
            EXPECT_NEAR(made.duration.toSecondsDouble(), 1.0, 0.08);
            EXPECT_EQ(made.audio->codecName, codec == Codec::ProRes ? "pcm_s16le" : "aac");
            EXPECT_EQ(contains(out, "ftypqt"), box == Box::Mov);
            if (codec == Codec::Hevc) {
                EXPECT_TRUE(contains(out, "hvc1")); // Or Apple's players refuse it
            }
            if (codec == Codec::Av1) continue; // Only some computers can decode it here
            // One flat color goes in and nothing but that color comes out
            const Look look = lookAt(out, 0.5);
            EXPECT_NEAR(look.mean, 120.0, 3.0);
            EXPECT_LE(look.worst, 4.0) << "Something was drawn over the picture";
        }
    }
}

TEST_F(ExportSuiteTest, FrameRatesAreExactAndKeepTheLength) {
    const core::MediaAsset source = video(320, 180, 60, false);
    for (const core::Rational& rate : kFrameRates) {
        SCOPED_TRACE(rate.toDouble());
        ExportOptions o;
        o.frameRate = rate;
        const fs::path out = folder_ / "rate.mp4";
        const auto result = convertFile(source, out, o);
        ASSERT_TRUE(result.hasValue()) << result.error().message;
        EXPECT_NEAR(static_cast<double>(result->encodedVideoFrames), 2.0 * rate.toDouble(), 1.0);
        const core::MediaAsset made = probe(out);
        EXPECT_EQ(made.video->nominalFps, rate);
        EXPECT_FALSE(made.video->isVfr);
        EXPECT_NEAR(made.duration.toSecondsDouble(), 2.0, 0.08);
    }
}

TEST_F(ExportSuiteTest, SizesUpTo4KInBothDirections) {
    for (const bool upright : {false, true}) {
        const core::MediaAsset source = upright ? video(360, 640, 4, false) : video(640, 360, 4, false);
        for (const std::uint32_t side : kShortSides) {
            const PictureSize size = scaledSize(upright ? 360 : 640, upright ? 640 : 360, side);
            SCOPED_TRACE(std::to_string(size.width) + " x " + std::to_string(size.height));
            const std::string encoder = findEncoder({Codec::H264, size, core::kRate30});
            std::cout << "[ encoder ] " << size.width << " x " << size.height << ": " << (encoder.empty() ? "none" : encoder) << "\n";
            ExportOptions o;
            o.shortSide = side;
            const fs::path out = folder_ / "size.mp4";
            const auto result = convertFile(source, out, o);
            ASSERT_EQ(result.hasValue(), !encoder.empty());
            if (side <= 1080) {
                ASSERT_TRUE(result.hasValue()) << result.error().message;
            }
            if (!result) continue;
            const core::MediaAsset made = probe(out);
            EXPECT_EQ(made.video->width, size.width);
            EXPECT_EQ(made.video->height, size.height);
            const Look look = lookAt(out, 0.05);
            EXPECT_NEAR(look.mean, 120.0, 3.0);
            EXPECT_LE(look.worst, 5.0); // The picture reaches every edge
        }
    }
}

TEST_F(ExportSuiteTest, BitrateAndQualityChangeTheFile) {
    const core::MediaAsset source = video(640, 360, 90, true);
    const auto bytes = [&](const ExportOptions& o) -> double {
        const auto r = convertFile(source, folder_ / "rate.mp4", o);
        EXPECT_TRUE(r.hasValue());
        return r ? static_cast<double>(r->fileBytes) : 0.0;
    };
    ExportOptions o;
    o.rateMode = RateMode::Bitrate;
    for (const double mbps : {1.5, 6.0}) {
        o.bitrateMbps = mbps;
        const double measured = bytes(o) * 8.0 / 3.0 / 1e6 - 0.19;
        std::cout << "[ asked ] " << mbps << " Mbps, measured " << measured << "\n";
        EXPECT_GT(measured, 0.6 * mbps);
        EXPECT_LT(measured, 1.5 * mbps);
    }
    o.rateMode = RateMode::Quality;
    o.quality = 20;
    const double low = bytes(o);
    o.quality = 90;
    EXPECT_GT(bytes(o), 2.5 * low);
}

TEST_F(ExportSuiteTest, CompressionStaysBelowTheSize) {
    const core::MediaAsset source = video(1280, 720, 150, true);
    ExportOptions o;
    o.rateMode = RateMode::FileSize;
    for (const double megabytes : {1.0, 3.0}) {
        o.fileMegabytes = megabytes;
        int attempts = 0;
        const auto r = convertFile(source, folder_ / "small.mp4", o, [&](const ExportProgress& p) { attempts = std::max(attempts, p.attempt); });
        ASSERT_TRUE(r.hasValue()) << r.error().message;
        std::cout << "[ limit ] " << megabytes << " MB: " << r->fileBytes << " bytes, " << r->width << " x " << r->height << ", attempts "
                  << attempts << "\n";
        EXPECT_TRUE(r->withinMaxFileBytes);
        EXPECT_LE(r->fileBytes, static_cast<std::uint64_t>(megabytes * 1e6));
        EXPECT_GT(r->fileBytes, static_cast<std::uint64_t>(megabytes * 0.4e6));
        EXPECT_NEAR(probe(folder_ / "small.mp4").duration.toSecondsDouble(), 5.0, 0.1);
    }
}

TEST_F(ExportSuiteTest, FileThatComesOutTooLargeIsMadeAgain) {
    const core::MediaAsset source = video(640, 360, 60, true, false);
    core::Project project;
    project.assets.emplace(source.id, source);
    core::Clip clip;
    clip.id = core::ClipId{"c"};
    clip.source = core::MediaClipSource{source.id};
    clip.timelineStart = clip.sourceIn = core::RationalTime{0, core::kRate30};
    clip.duration = core::RationalTime{60, core::kRate30};
    core::Track track;
    track.id = core::TrackId{"v"};
    track.type = core::TrackType::Video;
    track.clips.push_back(clip);
    core::Sequence seq;
    seq.id = core::SequenceId{"s"};
    seq.tracks.push_back(track);
    project.activeSequenceId = seq.id;
    project.sequences.emplace(seq.id, seq);
    const auto snapshot = core::SequenceSnapshot::create(project, seq.id, 1);
    ASSERT_TRUE(snapshot.hasValue());

    ExportSettings s;
    s.outputPath = folder_ / "again.mp4";
    s.width = 640;
    s.height = 360;
    s.includeAudio = false;
    s.videoBitrateBps = 8'000'000; // About 2 MB
    s.maxFileBytes = 700'000;
    int attempts = 0;
    const auto r = ExportSession::run(*snapshot.value(), s, [&](const ExportProgress& p) { attempts = std::max(attempts, p.attempt); });
    ASSERT_TRUE(r.hasValue()) << r.error().message;
    std::cout << "[ limit ] 700000: " << r->fileBytes << " after " << attempts << " attempts\n";
    EXPECT_GE(attempts, 2);
    EXPECT_TRUE(r->withinMaxFileBytes);
    EXPECT_LE(r->fileBytes, 700'000U);

    s.maxFileBytes = 2'000; // Impossible: the smallest one is kept and marked
    const auto smallest = ExportSession::run(*snapshot.value(), s);
    ASSERT_TRUE(smallest.hasValue());
    EXPECT_FALSE(smallest->withinMaxFileBytes);
    EXPECT_EQ(fileCount(), 2);
}

// Which encoder runs depends on the computer. Those that open here all have to follow the bitrate.
TEST_F(ExportSuiteTest, EachEncoderFollowsTheBitrate) {
    int opened = 0;
    for (const Codec codec : {Codec::H264, Codec::Hevc}) {
        // The encoder of Windows behaves differently from its second use on
        for (const auto kind : {HwEncoderPreference::ForceQSV, HwEncoderPreference::ForceAMF, HwEncoderPreference::ForceMF, HwEncoderPreference::ForceMF}) {
            ExportSettings s;
            s.width = 640;
            s.height = 360;
            s.videoCodec = codec;
            s.videoBitrateBps = 3'000'000;
            s.hwPreference = kind;
            auto encoder = HwSwEncoderSelector::openVideoEncoder(s, 0);
            if (!encoder) continue;
            ++opened;
            AVCodecContext* c = encoder->context.get();
            media::ffmpeg::FramePtr frame(av_frame_alloc());
            media::ffmpeg::PacketPtr packet(av_packet_alloc());
            frame->format = c->pix_fmt;
            frame->width = 640;
            frame->height = 360;
            ASSERT_GE(av_frame_get_buffer(frame.get(), 32), 0);
            std::uint64_t bytes = 0;
            const auto drain = [&] {
                while (avcodec_receive_packet(c, packet.get()) == 0) {
                    bytes += static_cast<std::uint64_t>(packet->size);
                    av_packet_unref(packet.get());
                }
            };
            std::uint32_t state = 5;
            for (int i = 0; i < 60; ++i) {
                ASSERT_GE(av_frame_make_writable(frame.get()), 0);
                for (int p = 0; p < 3 && frame->data[p] != nullptr; ++p) {
                    for (int y = 0; y < (p == 0 ? 360 : 180); ++y) {
                        for (int x = 0; x < frame->linesize[p]; ++x) {
                            state = state * 1664525U + 1013904223U;
                            frame->data[p][y * frame->linesize[p] + x] = static_cast<std::uint8_t>(p == 0 ? 90U + (state >> 29U) : 128U); // Light grain
                        }
                    }
                }
                frame->pts = i;
                ASSERT_EQ(avcodec_send_frame(c, frame.get()), 0) << encoder->encoderName;
                drain();
            }
            ASSERT_EQ(avcodec_send_frame(c, nullptr), 0);
            drain();
            const double mbps = static_cast<double>(bytes) * 8.0 / 2.0 / 1e6;
            std::cout << "[ encoder ] " << encoder->encoderName << ": asked 3 Mbps, measured " << mbps << "\n";
            EXPECT_GT(mbps, 1.8);
            EXPECT_LT(mbps, 4.8);
        }
    }
    EXPECT_GT(opened, 0);
}

TEST_F(ExportSuiteTest, ChangingOnlyTheWrappingKeepsEveryFrame) {
    const core::MediaAsset source = video(640, 360, 30, true, true);
    EXPECT_FALSE(canCopyStreams(source, Box::Mp4)); // FFV1
    const fs::path mp4 = folder_ / "a.mp4";
    ASSERT_TRUE(convertFile(source, mp4, {}).hasValue());
    const core::MediaAsset first = probe(mp4);
    ASSERT_TRUE(canCopyStreams(first, Box::Mov));
    EXPECT_FALSE(canCopyStreams(first, Box::Wav));
    const fs::path mov = folder_ / fs::path(u8"b \u00e9.mov");
    const auto copied = copyStreams(mp4, mov, Box::Mov);
    ASSERT_TRUE(copied.hasValue()) << copied.error().message;
    EXPECT_EQ(copied->encodedVideoFrames, 30U);
    const core::MediaAsset second = probe(mov);
    EXPECT_EQ(second.video->codecName, first.video->codecName);
    EXPECT_NEAR(second.duration.toSecondsDouble(), first.duration.toSecondsDouble(), 0.05);
    EXPECT_TRUE(contains(mov, "ftypqt"));
    for (const double at : {0.0, 0.5, 0.9}) {
        const Look a = lookAt(mp4, at);
        const Look b = lookAt(mov, at);
        EXPECT_EQ(a.mean, b.mean);
        EXPECT_EQ(a.worst, b.worst);
    }
    // Uncompressed sound has no place in an MP4
    ExportOptions master;
    master.container = Box::Mov;
    master.videoCodec = Codec::ProRes;
    ASSERT_TRUE(convertFile(first, folder_ / "c.mov", master).hasValue());
    EXPECT_FALSE(canCopyStreams(probe(folder_ / "c.mov"), Box::Mp4));
}

TEST_F(ExportSuiteTest, UprightPhoneVideosAndSoundFiles) {
    const core::MediaAsset phone = video(640, 360, 15, false, true, 90);
    ASSERT_EQ(std::abs(phone.video->rotationDegrees % 180), 90);
    ASSERT_TRUE(convertFile(phone, folder_ / "up.mp4", {}).hasValue());
    const core::MediaAsset up = probe(folder_ / "up.mp4");
    EXPECT_EQ(up.video->width, 360U);
    EXPECT_EQ(up.video->height, 640U);
    EXPECT_EQ(up.video->rotationDegrees, 0);
    EXPECT_LE(lookAt(folder_ / "up.mp4", 0.2).worst, 5.0); // No bars

    ExportOptions sound;
    for (const Box box : {Box::M4a, Box::Wav}) {
        sound.container = box;
        const fs::path out = folder_ / (std::string("sound") + std::string(extensionOf(box)));
        ASSERT_TRUE(convertFile(phone, out, sound).hasValue());
        const core::MediaAsset made = probe(out);
        EXPECT_FALSE(made.video.has_value());
        EXPECT_NEAR(made.duration.toSecondsDouble(), 0.5, 0.08);
        // Sound alone converts again, but not into a video
        const auto asset = probeForConversion(out);
        ASSERT_TRUE(asset.hasValue());
        EXPECT_FALSE(convertFile(asset.value(), folder_ / "no.mp4", {}).hasValue());
    }
}

TEST_F(ExportSuiteTest, ProblemsLeaveTheFilesAlone) {
    const core::MediaAsset silent = video(320, 180, 60, true, false);
    const auto before = fs::file_size(silent.filePath);
    EXPECT_FALSE(convertFile(silent, silent.filePath, {}).hasValue()); // Onto itself
    EXPECT_FALSE(copyStreams(silent.filePath, silent.filePath, Box::Mov).hasValue());
    ExportOptions sound;
    sound.container = Box::M4a;
    EXPECT_FALSE(convertFile(silent, folder_ / "x.m4a", sound).hasValue());
    std::stop_source stop;
    const auto cancelled = convertFile(silent, folder_ / "x.mp4", {}, [&](const ExportProgress& p) {
        if (p.currentFrame == 5) stop.request_stop();
    }, stop.get_token());
    EXPECT_FALSE(cancelled.hasValue());
    EXPECT_FALSE(probeForConversion(folder_ / "missing.mp4").hasValue());
    std::ofstream(folder_ / "note.txt") << "not a video";
    EXPECT_FALSE(probeForConversion(folder_ / "note.txt").hasValue());
    EXPECT_EQ(fileCount(), 2); // The source and the note
    EXPECT_EQ(fs::file_size(silent.filePath), before);
    // Without sound in the source there is none in the result
    ASSERT_TRUE(convertFile(silent, folder_ / "x.mp4", {}).hasValue());
    EXPECT_FALSE(probe(folder_ / "x.mp4").audio.has_value());
}

TEST(EncoderAdviceTest, SuggestsActualSupportedCodecAndHandlesNoneGracefully) {
    {
        const auto adv = adviseUnsupportedEncoder(
            Codec::Av1, Box::Mp4, {1920, 1080}, core::kRate30, {Codec::Hevc, Codec::H264});
        EXPECT_NE(adv.message.find("cannot encode AV1"), std::string::npos);
        EXPECT_NE(adv.message.find("H.264"), std::string::npos);
        EXPECT_NE(adv.message.find("H.265"), std::string::npos);
        ASSERT_TRUE(adv.suggestedCodec.has_value());
        EXPECT_EQ(*adv.suggestedCodec, Codec::H264);
        ASSERT_TRUE(adv.suggestedContainer.has_value());
        EXPECT_EQ(*adv.suggestedContainer, Box::Mp4);
    }

    {
        const auto adv = adviseUnsupportedEncoder(
            Codec::H264, Box::Mp4, {3840, 2160}, core::kRate60, {Codec::ProRes});
        EXPECT_NE(adv.message.find("cannot encode H.264"), std::string::npos);
        EXPECT_NE(adv.message.find("ProRes (MOV)"), std::string::npos);
        ASSERT_TRUE(adv.suggestedCodec.has_value());
        EXPECT_EQ(*adv.suggestedCodec, Codec::ProRes);
        ASSERT_TRUE(adv.suggestedContainer.has_value());
        EXPECT_EQ(*adv.suggestedContainer, Box::Mov);
    }

    {
        const auto adv = adviseUnsupportedEncoder(
            Codec::Hevc, Box::Mp4, {7680, 4320}, core::kRate60, {});
        EXPECT_NE(adv.message.find("cannot encode H.265"), std::string::npos);
        EXPECT_NE(adv.message.find("smaller resolution"), std::string::npos);
        EXPECT_FALSE(adv.suggestedCodec.has_value());
        EXPECT_EQ(adv.message.find("x264"), std::string::npos);
        EXPECT_EQ(adv.message.find("x265"), std::string::npos);
    }
}

} // namespace
} // namespace cutpro::export_engine
