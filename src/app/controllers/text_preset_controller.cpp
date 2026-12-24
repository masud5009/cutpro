#include "controllers/text_preset_controller.h"

#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/serialization/subtitle_io.h>
#include <cutpro/core/serialization/text_preset_serializer.h>
#include <cutpro/render/passes/text_rasterizer.h>

#include <QImage>
#include <QMetaObject>
#include <QQuickImageProvider>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <cstring>
#include <string>
#include <system_error>
#include <utility>

namespace cutpro::app {

namespace {

namespace fs = std::filesystem;

const QString kCustomPrefix = QStringLiteral("custom:");

[[nodiscard]] fs::path qStringToFsPath(const QString& str) {
    const QByteArray u8 = str.toUtf8();
    return fs::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] std::string fsPathToUtf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

[[nodiscard]] std::vector<core::TextPreset> scanLibrary(const fs::path& dir) {
    std::vector<core::TextPreset> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != core::kTextPresetExtension) {
            continue;
        }
        if (auto loaded = core::loadTextPresetFromFile(it->path())) {
            loaded->id = fsPathToUtf8(it->path().stem()); // Unique, whatever the file says
            out.push_back(std::move(loaded.value()));
        }
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.name != b.name ? a.name < b.name : a.id < b.id;
    });
    return out;
}

[[nodiscard]] core::Result<void> addToLibrary(core::TextPreset preset, const fs::path& dir) {
    const std::string base = core::makeTextPresetId(preset.name);
    fs::path file;
    std::error_code ec;
    for (int n = 1;; ++n) {
        preset.id = n == 1 ? base : base + "_" + std::to_string(n);
        file = dir / (preset.id + std::string(core::kTextPresetExtension));
        if (!fs::exists(file, ec)) {
            break;
        }
    }
    return core::saveTextPresetToFile(preset, file);
}

// Draws one preset so that it fills the requested card size.
class PreviewProvider final : public QQuickImageProvider {
public:
    explicit PreviewProvider(std::shared_ptr<TextPresetController::SharedLibrary> library)
        : QQuickImageProvider(QQuickImageProvider::Image,
                              QQuickImageProvider::ForceAsynchronousImageLoading),
          library_(std::move(library)) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override {
        const QSize card = requestedSize.isValid() && !requestedSize.isEmpty()
                               ? requestedSize.boundedTo(QSize(800, 800))
                               : QSize(160, 56);
        QImage image(card, QImage::Format_RGBA8888_Premultiplied);
        image.fill(Qt::transparent);
        if (size != nullptr) {
            *size = card;
        }

        core::TextClipSource source;
        if (!lookUp(QUrl::fromPercentEncoding(id.section(QLatin1Char('?'), 0, 0).toUtf8()), source)) {
            return image;
        }
        std::optional<core::RationalTime> time;
        if (source.style.wordHighlightEnabled) { // Shows one spoken word lit up
            const core::RationalTime cue{100, core::Rational{100, 1}};
            source.captionData = core::CaptionSegment{
                source.text, core::SubtitleIo::buildProportionalTimedWords(source.text, cue), source.style};
            time = core::RationalTime{70, core::Rational{100, 1}};
        }

        // First pass finds the text size, second pass draws it sharp at the size that fits
        const auto probe = rasterizer_.rasterize(source, 1.0f, 640, 360, time);
        if (!probe) {
            return image;
        }
        const double fit = std::min({3.0,
                                     static_cast<double>(card.width()) / probe->width,
                                     static_cast<double>(card.height()) / probe->height});
        const auto frame = rasterizer_.rasterize(source,
                                                 1.0f,
                                                 static_cast<std::uint32_t>(std::max(16.0, 640.0 * fit)),
                                                 static_cast<std::uint32_t>(std::max(9.0, 360.0 * fit)),
                                                 time);
        if (!frame) {
            return image;
        }
        const int offX = (card.width() - static_cast<int>(frame->width)) / 2;
        const int offY = (card.height() - static_cast<int>(frame->height)) / 2;
        for (int y = std::max(0, offY);
             y < std::min(card.height(), offY + static_cast<int>(frame->height));
             ++y) {
            const int x0 = std::max(0, offX);
            const int x1 = std::min(card.width(), offX + static_cast<int>(frame->width));
            std::memcpy(image.scanLine(y) + static_cast<std::ptrdiff_t>(x0) * 4,
                        frame->premulRgbaPixels.data() +
                            static_cast<std::size_t>(y - offY) * frame->strideBytes +
                            static_cast<std::size_t>(x0 - offX) * 4U,
                        static_cast<std::size_t>(std::max(0, x1 - x0)) * 4U);
        }
        return image;
    }

private:
    [[nodiscard]] bool lookUp(const QString& id, core::TextClipSource& out) const {
        if (!id.startsWith(kCustomPrefix)) {
            const auto* p = core::TextPresetCatalog::find(id.toStdString());
            if (p == nullptr) {
                return false;
            }
            out = p->source;
            if (p->category == core::TextPresetCategory::Caption) {
                out.text = "Your caption"; // Short enough to read on a small card
            }
            return true;
        }
        const std::string stem = id.mid(kCustomPrefix.size()).toStdString();
        std::scoped_lock lock(library_->mutex);
        for (const core::TextPreset& p : library_->presets) {
            if (p.id == stem) {
                out = p.source;
                return true;
            }
        }
        return false;
    }

    std::shared_ptr<TextPresetController::SharedLibrary> library_;
    render::TextRasterizer rasterizer_{2ULL * 1024ULL * 1024ULL};
};

} // namespace

TextPresetController::TextPresetController(ProjectController& projectController,
                                           TimelineController& timelineController,
                                           InspectorModel& inspectorModel,
                                           QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      timelineController_(timelineController),
      inspectorModel_(inspectorModel) {
    worker_.setMaxThreadCount(1);
    rebuildCards();
    enqueue([] { return JobResult{}; }); // Loads the library
}

TextPresetController::~TextPresetController() {
    shutdown();
}

void TextPresetController::shutdown() {
    worker_.waitForDone();
}

QQuickImageProvider* TextPresetController::createImageProvider() const {
    return std::make_unique<PreviewProvider>(shared_).release();
}

QStringList TextPresetController::categories() const {
    QStringList list{QStringLiteral("All")};
    for (const core::TextPresetCategory c : core::TextPresetCatalog::allCategories()) {
        list.push_back(QString::fromStdString(core::TextPresetCatalog::categoryName(c)));
    }
    return list;
}

void TextPresetController::setCategoryFilter(const QString& category) {
    const QString clean = category.trimmed().isEmpty() ? QStringLiteral("All") : category.trimmed();
    if (categoryFilter_ != clean) {
        categoryFilter_ = clean;
        rebuildCards();
    }
}

void TextPresetController::setSearchQuery(const QString& query) {
    if (searchQuery_ != query) {
        searchQuery_ = query;
        rebuildCards();
    }
}

std::filesystem::path TextPresetController::userPresetsDirectory() const {
    return projectController_.appDataRoot() / "text_presets";
}

QVariantMap TextPresetController::makeCard(const core::TextPreset& preset) const {
    const bool isCustom = preset.category == core::TextPresetCategory::Custom;
    const QString id = (isCustom ? kCustomPrefix : QString()) + QString::fromStdString(preset.id);
    QString source = QStringLiteral("image://%1/%2")
                         .arg(QLatin1String(kImageProviderId),
                              QString::fromLatin1(QUrl::toPercentEncoding(id)));
    if (isCustom) {
        source += QStringLiteral("?rev=%1").arg(libraryRevision_);
    }
    return QVariantMap{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), QString::fromStdString(preset.name)},
        {QStringLiteral("category"),
         QString::fromStdString(core::TextPresetCatalog::categoryName(preset.category))},
        {QStringLiteral("sampleText"), QString::fromStdString(preset.source.text)},
        {QStringLiteral("isCustom"), isCustom},
        {QStringLiteral("previewSource"), source},
    };
}

QVariantList TextPresetController::captionPresets() const {
    QVariantList list;
    for (const core::TextPreset& p : core::TextPresetCatalog::builtInPresets()) {
        if (p.category == core::TextPresetCategory::Caption) {
            list.push_back(makeCard(p));
        }
    }
    return list;
}

void TextPresetController::rebuildCards() {
    const std::string category = categoryFilter_.toStdString();
    const std::string query = searchQuery_.toStdString();
    QVariantList list;
    const auto appendMatching = [&](const std::vector<core::TextPreset>& source) {
        for (const core::TextPreset& p : source) {
            const std::string cat = core::TextPresetCatalog::categoryName(p.category);
            if (core::TransitionCatalog::matchesFilter(
                    cat, p.name + " " + cat + " " + p.id, category, query)) {
                list.push_back(makeCard(p));
            }
        }
    };
    appendMatching(core::TextPresetCatalog::builtInPresets());
    appendMatching(custom_);
    cards_ = std::move(list);
    Q_EMIT presetsChanged();
}

const core::TextPreset* TextPresetController::findPreset(const QString& presetId) const {
    if (!presetId.startsWith(kCustomPrefix)) {
        return core::TextPresetCatalog::find(presetId.toStdString());
    }
    const std::string id = presetId.mid(kCustomPrefix.size()).toStdString();
    const auto it =
        std::find_if(custom_.begin(), custom_.end(), [&id](const auto& p) { return p.id == id; });
    return it != custom_.end() ? &*it : nullptr;
}

bool TextPresetController::insertPreset(const QString& presetId, double atSeconds) {
    const auto* preset = findPreset(presetId);
    return preset != nullptr && timelineController_.addTextPresetClip(*preset, atSeconds);
}

bool TextPresetController::applyPresetToSelection(const QString& presetId) {
    const auto* preset = findPreset(presetId);
    if (preset == nullptr) {
        return false;
    }
    if (!inspectorModel_.isTextClip()) {
        setStatus(QStringLiteral("Select a text clip on the timeline first"), true);
        return false;
    }
    clearStatus();
    return inspectorModel_.applyTextPreset(*preset);
}

bool TextPresetController::saveSelectedAsPreset(const QString& name) {
    auto preset = inspectorModel_.textPresetFromSelection(name);
    if (!preset) {
        setStatus(QString::fromStdString(preset.error().message), true);
        return false;
    }
    enqueue([preset = std::move(preset.value()), dir = userPresetsDirectory()] {
        const auto saved = addToLibrary(preset, dir);
        return saved ? JobResult{QStringLiteral("Saved \"%1\" to My Presets")
                                     .arg(QString::fromStdString(preset.name))}
                     : JobResult{QString::fromStdString(saved.error().message), true};
    });
    return true;
}

bool TextPresetController::exportPresetToUrl(const QString& presetId, const QUrl& fileUrl) {
    const auto* found = findPreset(presetId);
    fs::path dest = qStringToFsPath(fileUrl.toLocalFile());
    if (found == nullptr || dest.empty()) {
        return false;
    }
    if (dest.extension() != core::kTextPresetExtension) {
        dest += core::kTextPresetExtension;
    }
    enqueue([preset = *found, dest] {
        const auto saved = core::saveTextPresetToFile(preset, dest);
        return saved ? JobResult{QStringLiteral("Exported \"%1\"")
                                     .arg(QString::fromStdString(preset.name))}
                     : JobResult{QString::fromStdString(saved.error().message), true};
    });
    return true;
}

bool TextPresetController::importPresetUrl(const QUrl& fileUrl) {
    const fs::path source = qStringToFsPath(fileUrl.toLocalFile());
    if (source.empty()) {
        return false;
    }
    enqueue([source, dir = userPresetsDirectory()] {
        const auto loaded = core::loadTextPresetFromFile(source);
        if (!loaded) {
            return JobResult{QString::fromStdString(loaded.error().message), true};
        }
        const auto saved = addToLibrary(loaded.value(), dir);
        return saved ? JobResult{QStringLiteral("Imported \"%1\"")
                                     .arg(QString::fromStdString(loaded->name))}
                     : JobResult{QString::fromStdString(saved.error().message), true};
    });
    return true;
}

bool TextPresetController::deletePreset(const QString& presetId) {
    const auto* found = findPreset(presetId);
    if (found == nullptr || found->category != core::TextPresetCategory::Custom) {
        return false;
    }
    enqueue([name = QString::fromStdString(found->name),
             file = userPresetsDirectory() /
                    qStringToFsPath(QString::fromStdString(found->id) +
                                    QString::fromUtf8(core::kTextPresetExtension))] {
        std::error_code ec;
        fs::remove(file, ec);
        return ec ? JobResult{QStringLiteral("Could not delete \"%1\"").arg(name), true}
                  : JobResult{QStringLiteral("Deleted \"%1\"").arg(name)};
    });
    return true;
}

void TextPresetController::clearStatus() {
    setStatus(QString(), false);
}

void TextPresetController::setStatus(const QString& text, bool isError) {
    if (statusText_ != text || statusIsError_ != isError) {
        statusText_ = text;
        statusIsError_ = isError;
        Q_EMIT statusChanged();
    }
}

void TextPresetController::enqueue(std::function<JobResult()> work) {
    ++pendingJobs_;
    Q_EMIT statusChanged();
    // `this` outlives the job: the destructor waits for the worker, and a queued call to a destroyed
    // receiver is dropped by Qt.
    worker_.start([this, work = std::move(work), dir = userPresetsDirectory()] {
        const JobResult result = work();
        std::vector<core::TextPreset> custom = scanLibrary(dir);
        QMetaObject::invokeMethod(
            this,
            [this, result, custom = std::move(custom)]() mutable {
                finishJob(result, std::move(custom));
            },
            Qt::QueuedConnection);
    });
}

void TextPresetController::finishJob(const JobResult& result, std::vector<core::TextPreset> custom) {
    --pendingJobs_;
    if (custom != custom_) {
        custom_ = std::move(custom);
        {
            std::scoped_lock lock(shared_->mutex);
            shared_->presets = custom_;
        }
        ++libraryRevision_;
        rebuildCards();
    }
    if (!result.message.isEmpty()) {
        setStatus(result.message, result.isError);
    }
    Q_EMIT statusChanged(); // `busy`
}

} // namespace cutpro::app
