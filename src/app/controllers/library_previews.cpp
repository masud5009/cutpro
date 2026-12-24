#include "controllers/library_previews.h"

#include <cutpro/core/model/stock_catalog.h>
#include <cutpro/core/model/video_template_catalog.h>
#include <cutpro/render/stock/library_preview.h>

#include <QQuickAsyncImageProvider>
#include <QQuickTextureFactory>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

namespace cutpro::app {

class PreviewResponse final : public QQuickImageResponse {
public:
    explicit PreviewResponse(const QString& path) {
        const QString clean = path.section(QLatin1Char('?'), 0, 0);
        motion = clean.section(QLatin1Char('/'), 0, 0) == QStringLiteral("motion");
        kind = clean.section(QLatin1Char('/'), 1, 1).toStdString();
        id = QUrl::fromPercentEncoding(clean.section(QLatin1Char('/'), 2).toUtf8()).toStdString();
    }

    [[nodiscard]] QQuickTextureFactory* textureFactory() const override {
        return QQuickTextureFactory::textureFactoryForImage(image_);
    }
    [[nodiscard]] QString errorString() const override {
        return image_.isNull() && !cancelled ? QStringLiteral("No preview") : QString();
    }
    void cancel() override { cancelled = true; }

    // The last call on this object: its owner may delete it at once
    void deliver(QImage image) {
        image_ = std::move(image);
        Q_EMIT finished();
    }

    std::string kind;
    std::string id;
    bool motion = false;
    std::atomic<bool> cancelled = false;

private:
    QImage image_;
};

namespace {

class PreviewProvider final : public QQuickAsyncImageProvider {
public:
    explicit PreviewProvider(std::shared_ptr<LibraryPreviews> previews) : previews_(std::move(previews)) {}

    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& requestedSize) override {
        (void)requestedSize; // Every card of a kind has the same size
        auto* response = std::make_unique<PreviewResponse>(id).release();
        previews_->request(response);
        return response;
    }

private:
    std::shared_ptr<LibraryPreviews> previews_;
};

constexpr std::uint32_t kWide = 256;
constexpr std::uint32_t kLow = 144;

[[nodiscard]] std::uint32_t templateWidth(const core::Project& project) {
    if (!project.activeSequenceId.has_value()) {
        return kWide;
    }
    const auto it = project.sequences.find(*project.activeSequenceId);
    if (it == project.sequences.end() || it->second.height == 0) {
        return kWide;
    }
    const double aspect = static_cast<double>(it->second.width) / it->second.height;
    return aspect > 1.2 ? kWide : aspect > 0.7 ? 200U : 160U;
}

} // namespace

LibraryPreviews::~LibraryPreviews() {
    shutdown();
}

QQuickImageProvider* LibraryPreviews::createImageProvider(std::shared_ptr<LibraryPreviews> previews) {
    return std::make_unique<PreviewProvider>(std::move(previews)).release();
}

void LibraryPreviews::setTemplates(std::vector<core::TemplatePackage> packages) {
    std::scoped_lock lock(mutex_);
    templates_ = std::move(packages);
}

void LibraryPreviews::setColorPresets(std::vector<core::ColorPreset> presets) {
    std::scoped_lock lock(mutex_);
    colorPresets_ = std::move(presets);
}

void LibraryPreviews::request(PreviewResponse* response) {
    {
        std::scoped_lock lock(mutex_);
        if (!stopped_) {
            if (!thread_.joinable()) {
                thread_ = std::jthread([this](std::stop_token stop) { run(stop); });
            }
            // What the pointer is on comes first
            waiting_.insert(response->motion ? waiting_.begin() : waiting_.end(), response);
            wake_.notify_one();
            return;
        }
    }
    response->deliver({});
}

void LibraryPreviews::shutdown() {
    std::deque<PreviewResponse*> rest;
    {
        std::scoped_lock lock(mutex_);
        stopped_ = true;
        rest.swap(waiting_);
    }
    if (thread_.joinable()) {
        thread_.request_stop();
        thread_.join();
    }
    for (PreviewResponse* response : rest) {
        response->deliver({});
    }
}

void LibraryPreviews::run(std::stop_token stop) {
    std::unique_ptr<render::LibraryPreviewRenderer> renderer;
    while (!stop.stop_requested()) {
        PreviewResponse* next = nullptr;
        {
            std::unique_lock lock(mutex_);
            if (!wake_.wait_for(lock, stop, std::chrono::seconds(20), [this] { return !waiting_.empty(); })) {
                lock.unlock();
                renderer.reset();
                lock.lock();
                wake_.wait(lock, stop, [this] { return !waiting_.empty(); });
            }
            if (stop.stop_requested() || waiting_.empty()) {
                continue;
            }
            next = waiting_.front();
            waiting_.pop_front();
        }
        QImage image;
        if (!next->cancelled) {
            if (renderer == nullptr) {
                if (auto made = render::LibraryPreviewRenderer::create()) {
                    renderer = std::move(made.value());
                }
            }
            if (renderer != nullptr) {
                image = draw(*renderer, *next);
            }
        }
        next->deliver(std::move(image));
    }
}

QImage LibraryPreviews::draw(render::LibraryPreviewRenderer& renderer, const PreviewResponse& response) {
    std::optional<core::TemplatePackage> package;
    std::optional<core::ColorGrade> grade;
    double still = 0.4;
    std::uint32_t width = kWide;
    if (response.kind == "template") {
        if (const core::VideoTemplateInfo* info = core::findVideoTemplate(response.id)) {
            if (auto built = core::buildVideoTemplate(response.id)) {
                package = std::move(built.value());
                still = info->stillSeconds / std::max(0.1, package->manifest.totalDuration.toSecondsDouble());
            }
        } else {
            std::scoped_lock lock(mutex_);
            const auto it = std::find_if(templates_.begin(), templates_.end(), [&](const core::TemplatePackage& p) {
                return p.manifest.templateId == response.id;
            });
            if (it != templates_.end()) {
                package = *it;
                still = 0.15;
            }
        }
        if (!package.has_value()) {
            return {};
        }
        width = templateWidth(package->templateProject);
    } else if (response.kind == "color") {
        if (const core::ColorPreset* builtIn = core::ColorPresetCatalog::find(response.id)) {
            grade = builtIn->grade;
        } else {
            std::scoped_lock lock(mutex_);
            const auto it = std::find_if(colorPresets_.begin(), colorPresets_.end(), [&](const core::ColorPreset& p) {
                return p.id == response.id;
            });
            if (it == colorPresets_.end()) {
                return {};
            }
            grade = it->grade;
        }
    } else if (response.kind == "stock") {
        still = 0.0; // Counts from the item's own still
    }

    const auto frame = [&](double at) -> render::LibraryPreviewRenderer::Frame {
        if (package.has_value()) return renderer.videoTemplate(*package, width, at);
        if (grade.has_value()) return renderer.colorGrade(*grade, kWide, kLow);
        if (response.kind == "stock") return renderer.stock(response.id, kWide, kLow, at);
        if (response.kind == "filter") return renderer.filter(response.id, kWide, kLow);
        if (response.kind == "effect") return renderer.effect(response.id, kWide, kLow, at);
        if (response.kind == "transition") return renderer.transition(response.id, kWide, kLow, at);
        return core::Err(core::ErrorCode::NotFound, "Unknown kind of preview");
    };

    const int count = response.motion ? kMotionFrames : 1;
    QImage out;
    for (int i = 0; i < count; ++i) {
        if (response.cancelled) {
            return {};
        }
        const auto drawn = frame(response.motion ? (i + 0.5) / count : still);
        if (!drawn) {
            return {};
        }
        const auto w = static_cast<int>(drawn->width);
        const auto h = static_cast<int>(drawn->height);
        if (out.isNull()) {
            out = QImage(w, h * count, QImage::Format_RGBA8888);
        }
        for (int y = 0; y < h; ++y) {
            std::memcpy(out.scanLine(i * h + y), drawn->pixels.data() + static_cast<std::size_t>(y) * drawn->strideBytes,
                        static_cast<std::size_t>(w) * 4U);
        }
    }
    return out;
}

} // namespace cutpro::app
