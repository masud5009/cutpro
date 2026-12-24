#pragma once

#include <cutpro/core/model/color_preset.h>
#include <cutpro/core/serialization/template_serializer.h>

#include <QImage>
#include <QString>

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

class QQuickImageProvider;

namespace cutpro::render {
class LibraryPreviewRenderer;
}

namespace cutpro::app {

class PreviewResponse;

// Draws `image://library/<still|motion>/<kind>/<id>` on one thread of its own. `motion` pictures hold
// the frames of a short preview below each other. The GPU context is given back after some idle time.
class LibraryPreviews {
public:
    static constexpr const char* kImageProviderId = "library";
    static constexpr int kMotionFrames = 20;

    LibraryPreviews() = default;
    ~LibraryPreviews();
    LibraryPreviews(const LibraryPreviews&) = delete;
    LibraryPreviews& operator=(const LibraryPreviews&) = delete;

    // Templates that are not part of the built-in catalog
    void setTemplates(std::vector<core::TemplatePackage> packages);
    // The user's own color presets, with the ids that the cards use
    void setColorPresets(std::vector<core::ColorPreset> presets);
    void request(PreviewResponse* response);
    void shutdown();

    // The QML engine takes ownership.
    [[nodiscard]] static QQuickImageProvider* createImageProvider(std::shared_ptr<LibraryPreviews> previews);

private:
    void run(std::stop_token stop);
    [[nodiscard]] QImage draw(render::LibraryPreviewRenderer& renderer, const PreviewResponse& response);

    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::deque<PreviewResponse*> waiting_; // Each stays alive until it reports that it is finished
    std::vector<core::TemplatePackage> templates_;
    std::vector<core::ColorPreset> colorPresets_;
    bool stopped_ = false;
    std::jthread thread_;
};

} // namespace cutpro::app
