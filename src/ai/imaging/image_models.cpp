#include <cutpro/ai/imaging/image_pipeline.h>

#include <cutpro/ai/runtime/onnx_session_factory.h>
#include <cutpro/ai/segmentation/matting_backend.h>

#include <onnxruntime_cxx_api.h>

#include <array>
#include <cctype>
#include <cmath>
#include <utility>

namespace cutpro::ai {

namespace {

using Pref = ExecutionProviderPreference;

[[nodiscard]] std::string nameOf(const Ort::Session& s, std::size_t i, bool input) {
    Ort::AllocatorWithDefaultOptions allocator;
    return input ? s.GetInputNameAllocated(i, allocator).get() : s.GetOutputNameAllocated(i, allocator).get();
}

[[nodiscard]] core::Unexpected failed(const Ort::Exception& e) {
    return core::Err(core::ErrorCode::DecodeError, std::string("The picture model failed: ") + e.what());
}

// RGB as three planes in 0..1
[[nodiscard]] std::vector<float> toPlanes(const Picture& p) {
    const std::size_t n = static_cast<std::size_t>(p.width) * p.height;
    std::vector<float> out(n * 3);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t c = 0; c < 3; ++c) out[c * n + i] = static_cast<float>(p.rgba[i * 4 + c]) / 255.0f;
    }
    return out;
}

} // namespace

std::filesystem::path imageModelsDirectory(const std::filesystem::path& appDataRoot) {
    return appDataRoot / "models" / "images";
}

ImageModels findImageModels(const std::filesystem::path& folder) {
    ImageModels out;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".onnx") continue;
        std::string name;
        for (const char8_t c : entry.path().stem().u8string()) name.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        std::filesystem::path* slot = name.find("lama") != std::string::npos     ? &out.removal
                                      : name.find("esrgan") != std::string::npos ? &out.enlarge
                                                                                 : nullptr;
        if (slot != nullptr && (slot->empty() || entry.path() < *slot)) *slot = entry.path();
    }
    return out;
}

core::Result<void> removeAreaWithModel(Picture& picture, const Plane& mask, const std::filesystem::path& model, EphemeralModelManager& manager,
                                       std::stop_token stop) {
    const int w = static_cast<int>(picture.width);
    const int h = static_cast<int>(picture.height);
    if (mask.width != w || mask.height != h) {
        return core::Err(core::ErrorCode::InvalidArgument, "The mask does not have the size of the picture");
    }
    int x0 = w;
    int y0 = h;
    int x1 = -1;
    int y1 = -1;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (mask.at(x, y) > 0.5f) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y);
            }
        }
    }
    if (x1 < 0) return core::Result<void>::ok();
    // A square around the area with as much of the surroundings again, at the size of the model
    const int side = std::max({x1 - x0 + 1, y1 - y0 + 1, 128}) * 2;
    const auto start = [side](int a, int b, int limit) { return std::clamp((a + b) / 2 - side / 2, 0, std::max(0, limit - side)); };
    const PictureRect area{start(x0, x1, w), start(y0, y1, h), std::min(side, w), std::min(side, h)};

    // The common export has a fixed size and operations that DirectML does not have
    auto session = OnnxSessionFactory::acquireSession(model, Pref::ForceCpu, manager);
    if (!session) return core::Err(session.error().code, session.error().message);
    try {
        Ort::Session& s = *session->get()->session;
        if (s.GetInputCount() != 2) return core::Err(core::ErrorCode::InvalidArgument, "The removal model needs a picture and a mask as inputs");
        std::array<std::string, 2> names{nameOf(s, 0, true), nameOf(s, 1, true)};
        const std::vector<std::int64_t> wanted = s.GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
        const std::uint32_t size = wanted.size() == 4 && wanted[2] > 0 ? static_cast<std::uint32_t>(wanted[2]) : 512U;
        std::vector<float> image = toPlanes(resizePicture(cropPicture(picture, area), size, size));
        Plane cut(area.width, area.height);
        for (int y = 0; y < area.height; ++y) {
            for (int x = 0; x < area.width; ++x) cut.at(x, y) = mask.at(area.x + x, area.y + y) > 0.5f ? 1.0f : 0.0f;
        }
        Plane hole = resizePlane(cut, static_cast<int>(size), static_cast<int>(size));
        for (float& v : hole.v) v = v > 0.01f ? 1.0f : 0.0f;

        const Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        const std::array<std::int64_t, 4> imageShape{1, 3, size, size};
        const std::array<std::int64_t, 4> maskShape{1, 1, size, size};
        std::array<Ort::Value, 2> inputs{Ort::Value::CreateTensor<float>(memory, image.data(), image.size(), imageShape.data(), 4),
                                         Ort::Value::CreateTensor<float>(memory, hole.v.data(), hole.v.size(), maskShape.data(), 4)};
        const std::string outName = nameOf(s, 0, false);
        const std::array<const char*, 2> inNames{names[0].c_str(), names[1].c_str()};
        const char* outNames = outName.c_str();
        const auto result = s.Run(Ort::RunOptions{nullptr}, inNames.data(), inputs.data(), 2, &outNames, 1);
        const std::size_t n = static_cast<std::size_t>(size) * size;
        if (result[0].GetTensorTypeAndShapeInfo().GetElementCount() != 3 * n) {
            return core::Err(core::ErrorCode::DecodeError, "The removal model gave a picture of another size");
        }
        const float* values = result[0].GetTensorData<float>();
        const float scale = *std::max_element(values, values + 3 * n) > 2.0f ? 1.0f : 255.0f; // Exports differ
        Picture filled(size, size);
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t c = 0; c < 3; ++c) filled.rgba[i * 4 + c] = static_cast<std::uint8_t>(std::clamp(values[c * n + i] * scale, 0.0f, 255.0f) + 0.5f);
        }
        filled = resizePicture(filled, static_cast<std::uint32_t>(area.width), static_cast<std::uint32_t>(area.height));
        if (stop.stop_requested()) return core::Err(core::ErrorCode::Cancelled, "Removal cancelled");
        for (int y = 0; y < area.height; ++y) {
            std::uint8_t* d = picture.row(static_cast<std::uint32_t>(area.y + y)) + static_cast<std::size_t>(area.x) * 4U;
            const std::uint8_t* f = filled.row(static_cast<std::uint32_t>(y));
            for (int x = 0; x < area.width; ++x, d += 4, f += 4) {
                if (cut.at(x, y) > 0.5f) std::copy(f, f + 3, d);
            }
        }
    } catch (const Ort::Exception& e) {
        return failed(e);
    }
    return core::Result<void>::ok();
}

core::Result<Plane> findSubjectWithModel(const Picture& picture, const std::filesystem::path& model, EphemeralModelManager& manager,
                                         std::stop_token stop) {
    if (const auto ok = checkPicture(picture); !ok) return core::Err(ok.error().code, ok.error().message);
    // The models look at small pictures anyway
    const double shrink = std::min(1.0, 1024.0 / std::max(picture.width, picture.height));
    const auto even = [shrink](std::uint32_t v) { return std::max(2U, 2U * static_cast<std::uint32_t>(std::lround(v * shrink / 2.0))); };
    const Picture small = resizePicture(picture, even(picture.width), even(picture.height));
    auto frame = std::make_shared<media::VideoFrame>();
    frame->width = frame->strideY = frame->strideUV = small.width;
    frame->height = small.height;
    frame->colorSpace.matrix = core::MatrixCoefficients::BT709;
    frame->colorSpace.range = core::ColorRange::Full;
    frame->planeY.resize(static_cast<std::size_t>(small.width) * small.height);
    frame->planeUV.resize(frame->planeY.size() / 2);
    const auto byte = [](float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 255.0f) + 0.5f); };
    for (std::uint32_t y = 0; y < small.height; ++y) {
        const std::uint8_t* s = small.row(y);
        for (std::uint32_t x = 0; x < small.width; ++x, s += 4) {
            const float luma = 0.2126f * s[0] + 0.7152f * s[1] + 0.0722f * s[2];
            frame->planeY[static_cast<std::size_t>(y) * small.width + x] = byte(luma);
            if (x % 2 == 0 && y % 2 == 0) {
                std::uint8_t* uv = &frame->planeUV[static_cast<std::size_t>(y / 2) * small.width + x];
                uv[0] = byte(128.0f + (s[2] - luma) / 1.8556f);
                uv[1] = byte(128.0f + (s[0] - luma) / 1.5748f);
            }
        }
    }
    bool given = false;
    std::shared_ptr<const AlphaMatteFrame> found;
    OnnxMattingBackend backend;
    const auto done = backend.processStream(
        model, Pref::Auto, manager,
        [&](std::stop_token) -> core::Result<std::shared_ptr<const media::VideoFrame>> { return std::exchange(given, true) ? nullptr : frame; },
        [&](std::shared_ptr<const AlphaMatteFrame> matte, std::size_t) {
            found = std::move(matte);
            return true;
        },
        1024, stop);
    if (!done) return core::Err(done.error().code, done.error().message);
    if (stop.stop_requested()) return core::Err(core::ErrorCode::Cancelled, "Cutout cancelled");
    if (found == nullptr || found->width == 0) return core::Err(core::ErrorCode::DecodeError, "The matting model gave no result");
    Plane out(static_cast<int>(found->width), static_cast<int>(found->height));
    for (std::uint32_t y = 0; y < found->height; ++y) {
        for (std::uint32_t x = 0; x < found->width; ++x) {
            out.at(static_cast<int>(x), static_cast<int>(y)) = static_cast<float>(found->r8Pixels[static_cast<std::size_t>(y) * found->strideBytes + x]) / 255.0f;
        }
    }
    return out;
}

core::Result<Picture> enlargeWithModel(const Picture& picture, const std::filesystem::path& model, EphemeralModelManager& manager,
                                       std::stop_token stop, const PictureProgress& onProgress) {
    if (const auto ok = checkPicture(picture); !ok) return core::Err(ok.error().code, ok.error().message);
    auto session = OnnxSessionFactory::acquireSession(model, Pref::Auto, manager);
    if (!session) return core::Err(session.error().code, session.error().message);
    constexpr int kTile = 192;
    constexpr int kBorder = 12; // Seen by the model but not used
    const int w = static_cast<int>(picture.width);
    const int h = static_cast<int>(picture.height);
    Picture out;
    int factor = 0;
    try {
        Ort::Session& s = *session->get()->session;
        const std::string inName = nameOf(s, 0, true);
        const std::string outName = nameOf(s, 0, false);
        const char* in = inName.c_str();
        const char* result = outName.c_str();
        const Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        constexpr int kSide = kTile + 2 * kBorder;
        const std::array<std::int64_t, 4> shape{1, 3, kSide, kSide};
        const int columns = (w + kTile - 1) / kTile;
        const int rows = (h + kTile - 1) / kTile;
        for (int t = 0; t < columns * rows; ++t) {
            if (stop.stop_requested()) return core::Err(core::ErrorCode::Cancelled, "Upscaling cancelled");
            const int tx = (t % columns) * kTile;
            const int ty = (t / columns) * kTile;
            // Every tile has the same size, so the graphics card prepares only once
            Picture tile(kSide, kSide);
            for (int y = 0; y < kSide; ++y) {
                const std::uint8_t* src = picture.row(static_cast<std::uint32_t>(std::clamp(ty - kBorder + y, 0, h - 1)));
                std::uint8_t* d = tile.row(static_cast<std::uint32_t>(y));
                for (int x = 0; x < kSide; ++x, d += 4) {
                    const std::uint8_t* p = src + static_cast<std::size_t>(std::clamp(tx - kBorder + x, 0, w - 1)) * 4U;
                    std::copy(p, p + 4, d);
                }
            }
            std::vector<float> planes = toPlanes(tile);
            Ort::Value input = Ort::Value::CreateTensor<float>(memory, planes.data(), planes.size(), shape.data(), 4);
            const auto large = s.Run(Ort::RunOptions{nullptr}, &in, &input, 1, &result, 1);
            const auto size = large[0].GetTensorTypeAndShapeInfo().GetShape();
            const int scale = size.size() == 4 && size[1] == 3 && size[2] == size[3] ? static_cast<int>(size[2] / kSide) : 0;
            if (scale < 1 || scale > 8 || (factor != 0 && scale != factor)) {
                return core::Err(core::ErrorCode::DecodeError, "The upscaling model gave a picture of an unexpected size");
            }
            if (factor == 0) {
                factor = scale;
                if (static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) * static_cast<std::uint64_t>(scale * scale) > Picture::kMaxPixels) {
                    return core::Err(core::ErrorCode::OutOfRange, "The picture is too large for the upscaling model");
                }
                out = Picture(picture.width * static_cast<std::uint32_t>(scale), picture.height * static_cast<std::uint32_t>(scale));
            }
            const float* values = large[0].GetTensorData<float>();
            const auto side = static_cast<std::size_t>(kSide * scale);
            for (int y = 0; y < std::min(kTile, h - ty) * scale; ++y) {
                std::uint8_t* d = out.row(static_cast<std::uint32_t>(ty * scale + y)) + static_cast<std::size_t>(tx * scale) * 4U;
                for (int x = 0; x < std::min(kTile, w - tx) * scale; ++x, d += 4) {
                    const std::size_t i = static_cast<std::size_t>(kBorder * scale + y) * side + static_cast<std::size_t>(kBorder * scale + x);
                    for (std::size_t c = 0; c < 3; ++c) d[c] = static_cast<std::uint8_t>(std::clamp(values[c * side * side + i], 0.0f, 1.0f) * 255.0f + 0.5f);
                }
            }
            if (onProgress) onProgress(static_cast<double>(t + 1) / (columns * rows));
        }
    } catch (const Ort::Exception& e) {
        return failed(e);
    }
    if (picture.hasTransparency()) { // The model only knows colours
        const Picture edge = resizePicture(picture, out.width, out.height);
        for (std::size_t i = 3; i < out.rgba.size(); i += 4) out.rgba[i] = edge.rgba[i];
    }
    return out;
}

struct VideoUpscaleModelRunner::Impl {
    std::filesystem::path modelPath;
    EphemeralModelManager* manager = nullptr;
    TiledUpscaleModelOptions options;
    std::optional<OnnxSessionLease> session;
    std::size_t attemptIndex = 0;

    struct Attempt {
        Pref pref;
        int tile;
    };
    std::vector<Attempt> ladder;

    Impl(std::filesystem::path path, EphemeralModelManager& mgr, TiledUpscaleModelOptions opts)
        : modelPath(std::move(path)), manager(&mgr), options(opts) {
        const int baseTile = std::clamp(options.preferredTileSize, 64, 256);
        if (options.forceCpu) {
            ladder = {{Pref::ForceCpu, std::min(baseTile, 128)}, {Pref::ForceCpu, 96}};
        } else {
            const Pref gpuPref = options.simulateDmlFailure ? Pref::SimulateDmlFailureForTest : Pref::Auto;
            ladder = {
                {gpuPref, baseTile},
                {gpuPref, 128},
                {gpuPref, 96},
                {Pref::ForceCpu, 128},
                {Pref::ForceCpu, 96},
            };
        }
    }

    void unload() noexcept {
        session.reset();
    }
};

VideoUpscaleModelRunner::VideoUpscaleModelRunner(std::filesystem::path modelPath,
                                                 EphemeralModelManager& manager,
                                                 TiledUpscaleModelOptions options)
    : impl_(std::make_unique<Impl>(std::move(modelPath), manager, options)) {}

VideoUpscaleModelRunner::~VideoUpscaleModelRunner() {
    unload();
}

void VideoUpscaleModelRunner::unload() noexcept {
    if (impl_) {
        impl_->unload();
    }
}

core::Result<Picture> VideoUpscaleModelRunner::upscaleFrame(const Picture& picture,
                                                            std::stop_token stop,
                                                            const PictureProgress& onProgress) {
    if (const auto ok = checkPicture(picture); !ok) return core::Err(ok.error().code, ok.error().message);
    if (impl_->modelPath.empty() || !std::filesystem::exists(impl_->modelPath)) {
        return core::Err(core::ErrorCode::NotFound,
                         "Real-ESRGAN model not found. Place an .onnx file containing 'esrgan' in the models/images folder.");
    }

    const int w = static_cast<int>(picture.width);
    const int h = static_cast<int>(picture.height);
    const int border = std::clamp(impl_->options.overlapBorder, 4, 32);
    std::string lastErr;

    while (impl_->attemptIndex < impl_->ladder.size()) {
        if (stop.stop_requested()) return core::Err(core::ErrorCode::Cancelled, "Upscaling cancelled");
        const auto& att = impl_->ladder[impl_->attemptIndex];

        if (!impl_->session.has_value()) {
            auto lease = OnnxSessionFactory::acquireSession(impl_->modelPath, att.pref, *impl_->manager);
            if (!lease) {
                lastErr = lease.error().message;
                ++impl_->attemptIndex;
                continue;
            }
            impl_->session = std::move(lease.value());
            activeTile_ = att.tile;
            activeProvider_ = (*impl_->session)->activeProvider;
        }

        try {
            Ort::Session& s = *(*impl_->session)->session;
            const std::string inName = nameOf(s, 0, true);
            const std::string outName = nameOf(s, 0, false);
            const char* in = inName.c_str();
            const char* result = outName.c_str();
            const Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
            const int sidePx = att.tile + 2 * border;
            const std::array<std::int64_t, 4> shape{1, 3, sidePx, sidePx};
            const int columns = (w + att.tile - 1) / att.tile;
            const int rows = (h + att.tile - 1) / att.tile;
            Picture out;
            int factor = 0;

            for (int t = 0; t < columns * rows; ++t) {
                if (stop.stop_requested()) return core::Err(core::ErrorCode::Cancelled, "Upscaling cancelled");
                const int tx = (t % columns) * att.tile;
                const int ty = (t / columns) * att.tile;
                Picture tile(static_cast<std::uint32_t>(sidePx), static_cast<std::uint32_t>(sidePx));
                for (int y = 0; y < sidePx; ++y) {
                    const std::uint8_t* src = picture.row(static_cast<std::uint32_t>(std::clamp(ty - border + y, 0, h - 1)));
                    std::uint8_t* d = tile.row(static_cast<std::uint32_t>(y));
                    for (int x = 0; x < sidePx; ++x, d += 4) {
                        const std::uint8_t* p = src + static_cast<std::size_t>(std::clamp(tx - border + x, 0, w - 1)) * 4U;
                        std::copy(p, p + 4, d);
                    }
                }
                std::vector<float> planes = toPlanes(tile);
                Ort::Value input = Ort::Value::CreateTensor<float>(memory, planes.data(), planes.size(), shape.data(), 4);
                const auto large = s.Run(Ort::RunOptions{nullptr}, &in, &input, 1, &result, 1);
                const auto size = large[0].GetTensorTypeAndShapeInfo().GetShape();
                const int scale = size.size() == 4 && size[1] == 3 && size[2] == size[3]
                                      ? static_cast<int>(size[2] / sidePx)
                                      : 0;
                if (scale < 1 || scale > 8 || (factor != 0 && scale != factor)) {
                    return core::Err(core::ErrorCode::DecodeError, "The upscaling model gave a picture of an unexpected size");
                }
                if (factor == 0) {
                    factor = scale;
                    if (static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) *
                            static_cast<std::uint64_t>(scale * scale) >
                        Picture::kMaxPixels) {
                        return core::Err(core::ErrorCode::OutOfRange, "The picture is too large for the upscaling model");
                    }
                    out = Picture(picture.width * static_cast<std::uint32_t>(scale),
                                  picture.height * static_cast<std::uint32_t>(scale));
                }
                const float* values = large[0].GetTensorData<float>();
                const auto outSide = static_cast<std::size_t>(sidePx * scale);
                for (int y = 0; y < std::min(att.tile, h - ty) * scale; ++y) {
                    std::uint8_t* d = out.row(static_cast<std::uint32_t>(ty * scale + y)) +
                                      static_cast<std::size_t>(tx * scale) * 4U;
                    for (int x = 0; x < std::min(att.tile, w - tx) * scale; ++x, d += 4) {
                        const std::size_t i = static_cast<std::size_t>(border * scale + y) * outSide +
                                              static_cast<std::size_t>(border * scale + x);
                        for (std::size_t c = 0; c < 3; ++c) {
                            d[c] = static_cast<std::uint8_t>(
                                std::clamp(values[c * outSide * outSide + i], 0.0f, 1.0f) * 255.0f + 0.5f);
                        }
                    }
                }
                if (onProgress) onProgress(static_cast<double>(t + 1) / static_cast<double>(columns * rows));
            }
            return out;
        } catch (const Ort::Exception& e) {
            lastErr = e.what();
            impl_->unload();
            ++impl_->attemptIndex;
        }
    }
    return core::Err(core::ErrorCode::DecodeError,
                     lastErr.empty() ? "The upscaling model failed" : ("The picture model failed: " + lastErr));
}

} // namespace cutpro::ai
