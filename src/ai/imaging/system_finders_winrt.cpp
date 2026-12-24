#include <cutpro/ai/imaging/finders.h>

#pragma warning(push, 0)
#include <combaseapi.h>
#undef small // Defined by the Windows headers
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.FaceAnalysis.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#pragma warning(pop)

#include <cmath>
#include <optional>
#include <thread>

namespace cutpro::ai {

namespace {

namespace imaging = winrt::Windows::Graphics::Imaging;
using Boxes = std::vector<PictureRect>;

// Waiting for WinRT is only allowed in the multithreaded apartment, so it gets a thread of its own
template <typename Work>
[[nodiscard]] core::Result<Boxes> onComThread(Work work) {
    std::optional<core::Result<Boxes>> result;
    std::thread([&] {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            result.emplace(work());
        } catch (const winrt::hresult_error& e) {
            result.emplace(core::Err(core::ErrorCode::InvalidState, "Windows image analysis failed: " + winrt::to_string(e.message())));
        } catch (const std::exception& e) {
            result.emplace(core::Err(core::ErrorCode::InternalError, e.what()));
        }
        winrt::clear_factory_cache();
        winrt::uninit_apartment();
    }).join();
    return std::move(*result);
}

[[nodiscard]] imaging::SoftwareBitmap toBitmap(const Picture& p, imaging::BitmapPixelFormat format) {
    const bool gray = format == imaging::BitmapPixelFormat::Gray8;
    winrt::Windows::Storage::Streams::Buffer buffer(p.width * p.height * (gray ? 1U : 4U));
    buffer.Length(buffer.Capacity());
    std::uint8_t* out = buffer.data();
    for (std::size_t i = 0; i < p.rgba.size(); i += 4) {
        const std::uint8_t* s = p.rgba.data() + i;
        if (gray) {
            *out++ = static_cast<std::uint8_t>(0.299f * s[0] + 0.587f * s[1] + 0.114f * s[2] + 0.5f);
        } else {
            *out++ = s[2];
            *out++ = s[1];
            *out++ = s[0];
            *out++ = 255;
        }
    }
    const auto w = static_cast<std::int32_t>(p.width);
    const auto h = static_cast<std::int32_t>(p.height);
    return gray ? imaging::SoftwareBitmap::CreateCopyFromBuffer(buffer, format, w, h)
                : imaging::SoftwareBitmap::CreateCopyFromBuffer(buffer, format, w, h, imaging::BitmapAlphaMode::Ignore);
}

// The picture with its longer side at most `side`
[[nodiscard]] Picture limited(const Picture& p, double side, double& scale) {
    scale = std::min(1.0, side / std::max(p.width, p.height));
    const auto size = [scale](std::uint32_t v) { return static_cast<std::uint32_t>(std::max(1L, std::lround(v * scale))); };
    return resizePicture(p, size(p.width), size(p.height));
}

[[nodiscard]] PictureRect original(double x, double y, double w, double h, double scale) {
    return PictureRect{static_cast<int>(std::floor(x / scale)), static_cast<int>(std::floor(y / scale)),
                       static_cast<int>(std::ceil(w / scale)), static_cast<int>(std::ceil(h / scale))};
}

class FaceFinder final : public IFaceFinder {
public:
    // Keeps COM running between the calls, so that the detector can be used for a whole video
    FaceFinder() { keeps_ = SUCCEEDED(CoIncrementMTAUsage(&com_)); }
    ~FaceFinder() override {
        detector_ = nullptr;
        if (keeps_) CoDecrementMTAUsage(com_);
    }
    FaceFinder(const FaceFinder&) = delete;
    FaceFinder& operator=(const FaceFinder&) = delete;

    core::Result<Boxes> find(const Picture& picture) override {
        double scale = 1.0;
        const Picture small = limited(picture, 1280.0, scale);
        return onComThread([&]() -> core::Result<Boxes> {
            namespace face = winrt::Windows::Media::FaceAnalysis;
            if (!face::FaceDetector::IsSupported()) {
                return core::Err(core::ErrorCode::InvalidState, "This version of Windows cannot find faces");
            }
            auto detector = detector_;
            if (detector == nullptr) {
                detector = face::FaceDetector::CreateAsync().get();
                if (keeps_) detector_ = detector;
            }
            Boxes out;
            for (const auto& f : detector.DetectFacesAsync(toBitmap(small, imaging::BitmapPixelFormat::Gray8)).get()) {
                const auto b = f.FaceBox();
                out.push_back(original(b.X, b.Y, b.Width, b.Height, scale));
            }
            return out;
        });
    }

private:
    CO_MTA_USAGE_COOKIE com_ = nullptr;
    bool keeps_ = false;
    winrt::Windows::Media::FaceAnalysis::FaceDetector detector_{nullptr};
};

class TextFinder final : public ITextFinder {
public:
    core::Result<Boxes> find(const Picture& picture) override {
        return onComThread([&]() -> core::Result<Boxes> {
            namespace ocr = winrt::Windows::Media::Ocr;
            const ocr::OcrEngine engine = ocr::OcrEngine::TryCreateFromUserProfileLanguages();
            if (engine == nullptr) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Windows has no text recognition for your languages. Paint over the text with the brush instead.");
            }
            double scale = 1.0;
            const Picture small = limited(picture, std::min(2600.0, static_cast<double>(ocr::OcrEngine::MaxImageDimension())), scale);
            const auto result = engine.RecognizeAsync(toBitmap(small, imaging::BitmapPixelFormat::Bgra8)).get();
            // Boxes are given for the picture turned upright by `angle` around its centre
            const double angle = result.TextAngle() != nullptr ? result.TextAngle().Value() * 3.14159265358979 / 180.0 : 0.0;
            const double cx = small.width / 2.0;
            const double cy = small.height / 2.0;
            Boxes out;
            for (const auto& line : result.Lines()) {
                for (const auto& word : line.Words()) {
                    const auto b = word.BoundingRect();
                    double x0 = 1e9;
                    double y0 = 1e9;
                    double x1 = -1e9;
                    double y1 = -1e9;
                    for (const auto& [px, py] : {std::pair{b.X, b.Y}, {b.X + b.Width, b.Y}, {b.X, b.Y + b.Height}, {b.X + b.Width, b.Y + b.Height}}) {
                        const double x = cx + (px - cx) * std::cos(angle) - (py - cy) * std::sin(angle);
                        const double y = cy + (px - cx) * std::sin(angle) + (py - cy) * std::cos(angle);
                        x0 = std::min(x0, x);
                        x1 = std::max(x1, x);
                        y0 = std::min(y0, y);
                        y1 = std::max(y1, y);
                    }
                    out.push_back(original(x0, y0, x1 - x0, y1 - y0, scale));
                }
            }
            return out;
        });
    }
};

} // namespace

std::unique_ptr<IFaceFinder> makeSystemFaceFinder() {
    return std::make_unique<FaceFinder>();
}

std::unique_ptr<ITextFinder> makeSystemTextFinder() {
    return std::make_unique<TextFinder>();
}

} // namespace cutpro::ai
