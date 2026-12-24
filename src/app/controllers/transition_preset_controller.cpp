#include "controllers/transition_preset_controller.h"

#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/serialization/transition_preset_serializer.h>
#include <cutpro/render/passes/luma_matte_cache.h>

#include <QMetaObject>
#include <QVariantMap>

#include <algorithm>
#include <string>
#include <system_error>
#include <utility>

namespace cutpro::app {

namespace {

namespace fs = std::filesystem;

const QString kPresetIdPrefix = QStringLiteral("custom:");

[[nodiscard]] fs::path qStringToFsPath(const QString& str) {
    const QByteArray u8 = str.toUtf8();
    return fs::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] std::string fsPathToUtf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

[[nodiscard]] fs::path presetDestination(const QUrl& url) {
    fs::path p = qStringToFsPath(url.toLocalFile());
    if (!p.empty() && p.extension() != core::kTransitionPresetExtension) {
        p += core::kTransitionPresetExtension;
    }
    return p;
}

[[nodiscard]] std::vector<core::CustomTransitionPreset> scanLibrary(const fs::path& dir) {
    std::vector<core::CustomTransitionPreset> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != core::kTransitionPresetExtension) {
            continue;
        }
        auto loaded = core::loadTransitionPresetFromFile(it->path());
        if (loaded) {
            loaded->preset.id = fsPathToUtf8(it->path().stem()); // Unique, whatever the file says
            out.push_back(std::move(loaded->preset));
        }
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.name != b.name ? a.name < b.name : a.id < b.id;
    });
    return out;
}

// A stem used by neither a preset nor a matte image. Mattes of deleted presets stay on disk because
// projects may still point at them, so their names must not be reused either.
[[nodiscard]] std::string uniqueStem(const fs::path& dir, const std::string& base) {
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        names.push_back(fsPathToUtf8(it->path().filename()));
    }
    for (int n = 1;; ++n) {
        const std::string stem = (n == 1) ? base : base + "_" + std::to_string(n);
        const bool taken = std::any_of(names.begin(), names.end(), [&](const std::string& f) {
            return f.starts_with(stem + ".");
        });
        if (!taken) {
            return stem;
        }
    }
}

[[nodiscard]] core::Result<core::CustomTransitionPreset> addToLibrary(
    core::CustomTransitionPreset preset,
    const fs::path& dir) {
    preset.id = uniqueStem(dir, core::makeTransitionPresetId(preset.name));
    return core::saveTransitionPresetToFile(
        preset, dir / (preset.id + std::string(core::kTransitionPresetExtension)));
}

} // namespace

TransitionPresetController::TransitionPresetController(ProjectController& projectController,
                                                       TimelineController& timelineController,
                                                       QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      timelineController_(timelineController) {
    worker_.setMaxThreadCount(1);
    rebuildTransitions();
    enqueue([] { return JobResult{}; }); // Loads the library
}

TransitionPresetController::~TransitionPresetController() {
    shutdown();
}

void TransitionPresetController::shutdown() {
    worker_.waitForDone();
}

QStringList TransitionPresetController::categories() const {
    QStringList list{QStringLiteral("All")};
    for (const core::TransitionCategory cat : core::TransitionCatalog::allCategories()) {
        list.push_back(QString::fromStdString(core::TransitionCatalog::categoryName(cat)));
    }
    return list;
}

void TransitionPresetController::setCategoryFilter(const QString& category) {
    const QString clean = category.trimmed().isEmpty() ? QStringLiteral("All") : category.trimmed();
    if (categoryFilter_ != clean) {
        categoryFilter_ = clean;
        rebuildTransitions();
    }
}

void TransitionPresetController::setSearchQuery(const QString& query) {
    if (searchQuery_ != query) {
        searchQuery_ = query;
        rebuildTransitions();
    }
}

std::filesystem::path TransitionPresetController::userPresetsDirectory() const {
    return projectController_.appDataRoot() / "transitions";
}

void TransitionPresetController::rebuildTransitions() {
    const std::string category = categoryFilter_.toStdString();
    const std::string query = searchQuery_.toStdString();
    QVariantList list;
    const auto append = [&list](const QString& id,
                                const std::string& name,
                                const std::string& cat,
                                const core::RationalTime& duration,
                                const QString& presetBaseName,
                                const std::string& builtInId) {
        list.push_back(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), QString::fromStdString(name)},
            {QStringLiteral("category"), QString::fromStdString(cat)},
            {QStringLiteral("defaultDurationSec"), duration.toSecondsDouble()},
            {QStringLiteral("isPreset"), !presetBaseName.isEmpty()},
            {QStringLiteral("baseName"), presetBaseName},
            {QStringLiteral("previewId"), QString::fromStdString(builtInId)},
        });
    };

    for (const auto* spec : core::TransitionCatalog::filterTransitions(category, query)) {
        append(QString::fromStdString(spec->id),
               spec->displayName,
               core::TransitionCatalog::categoryName(spec->category),
               spec->defaultDuration,
               QString(),
               spec->id);
    }
    const std::string custom =
        core::TransitionCatalog::categoryName(core::TransitionCategory::Custom);
    for (const core::CustomTransitionPreset& p : presets_) {
        const auto* base = core::TransitionCatalog::findTransition(p.baseTransitionId);
        if (base == nullptr) {
            continue;
        }
        const std::string haystack =
            p.name + " " + custom + " preset " + base->displayName + " " + base->id;
        if (core::TransitionCatalog::matchesFilter(custom, haystack, category, query)) {
            append(kPresetIdPrefix + QString::fromStdString(p.id),
                   p.name,
                   custom,
                   p.duration,
                   QString::fromStdString(base->displayName),
                   base->id);
        }
    }
    transitions_ = std::move(list);
    Q_EMIT transitionsChanged();
}

const core::CustomTransitionPreset* TransitionPresetController::findPreset(
    const QString& presetId) const {
    if (!presetId.startsWith(kPresetIdPrefix)) {
        return nullptr;
    }
    const std::string id = presetId.mid(kPresetIdPrefix.size()).toStdString();
    const auto it = std::find_if(
        presets_.begin(), presets_.end(), [&id](const auto& p) { return p.id == id; });
    return it != presets_.end() ? &*it : nullptr;
}

bool TransitionPresetController::applyTransition(const QString& transitionOrPresetId) {
    if (transitionOrPresetId.startsWith(kPresetIdPrefix)) {
        const auto* preset = findPreset(transitionOrPresetId);
        return preset != nullptr && timelineController_.applyTransitionPresetToSelection(*preset);
    }
    return timelineController_.applyTransitionToSelection(transitionOrPresetId, -1.0);
}

std::optional<core::CustomTransitionPreset> TransitionPresetController::presetFromSelection(
    const QString& name) {
    const core::Transition* selected = timelineController_.selectedTransition();
    if (selected == nullptr) {
        setStatus(QStringLiteral("Select a transition on the timeline first"), true);
        return std::nullopt;
    }
    auto preset = core::makePresetFromTransition(*selected, name.toStdString());
    if (!preset) {
        setStatus(QString::fromStdString(preset.error().message), true);
        return std::nullopt;
    }
    return std::move(preset.value());
}

bool TransitionPresetController::saveSelectedAsPreset(const QString& name) {
    auto preset = presetFromSelection(name);
    if (!preset) {
        return false;
    }
    enqueue([preset = std::move(*preset), dir = userPresetsDirectory()] {
        const auto saved = addToLibrary(preset, dir);
        if (!saved) {
            return JobResult{QString::fromStdString(saved.error().message), true, {}};
        }
        return JobResult{
            QStringLiteral("Saved \"%1\" to Custom").arg(QString::fromStdString(saved->name)),
            false,
            {}};
    });
    return true;
}

bool TransitionPresetController::exportSelectedToUrl(const QString& name, const QUrl& fileUrl) {
    const fs::path dest = presetDestination(fileUrl);
    auto preset = dest.empty() ? std::nullopt : presetFromSelection(name);
    if (!preset) {
        return false;
    }
    enqueue([preset = std::move(*preset), dest] {
        const auto saved = core::saveTransitionPresetToFile(preset, dest);
        return saved ? JobResult{QStringLiteral("Exported \"%1\"")
                                     .arg(QString::fromStdString(preset.name)),
                                 false,
                                 {}}
                     : JobResult{QString::fromStdString(saved.error().message), true, {}};
    });
    return true;
}

bool TransitionPresetController::exportPresetToUrl(const QString& presetId, const QUrl& fileUrl) {
    const fs::path dest = presetDestination(fileUrl);
    const auto* found = findPreset(presetId);
    if (found == nullptr || dest.empty()) {
        return false;
    }
    enqueue([preset = *found, dest] {
        const auto saved = core::saveTransitionPresetToFile(preset, dest);
        return saved ? JobResult{QStringLiteral("Exported \"%1\"")
                                     .arg(QString::fromStdString(preset.name)),
                                 false,
                                 {}}
                     : JobResult{QString::fromStdString(saved.error().message), true, {}};
    });
    return true;
}

bool TransitionPresetController::importPresetUrl(const QUrl& fileUrl, bool applyToSelected) {
    const fs::path source = qStringToFsPath(fileUrl.toLocalFile());
    if (source.empty()) {
        return false;
    }
    enqueue(
        [source, dir = userPresetsDirectory()] {
            auto loaded = core::loadTransitionPresetFromFile(source);
            if (!loaded) {
                return JobResult{QString::fromStdString(loaded.error().message), true, {}};
            }
            // Decode here so a broken image is reported now and the first preview frame is ready
            if (!loaded->preset.lumaMattePath.empty()) {
                const auto matte = render::sharedLumaMatteCache().getOrLoad(
                    qStringToFsPath(QString::fromStdString(loaded->preset.lumaMattePath)));
                if (!matte) {
                    return JobResult{QString::fromStdString(matte.error().message), true, {}};
                }
            }
            auto saved = addToLibrary(loaded->preset, dir);
            if (!saved) {
                return JobResult{QString::fromStdString(saved.error().message), true, {}};
            }
            const QString name = QString::fromStdString(saved->name);
            const QString message =
                loaded->missingLumaMatteFile.empty()
                    ? QStringLiteral("Imported \"%1\"").arg(name)
                    : QStringLiteral("Imported \"%1\" without its matte image (%2 not found)")
                          .arg(name, QString::fromStdString(loaded->missingLumaMatteFile));
            return JobResult{message, false, std::move(saved.value())};
        },
        applyToSelected ? timelineController_.selectedTransitionId() : QString());
    return true;
}

bool TransitionPresetController::deletePreset(const QString& presetId) {
    const auto* found = findPreset(presetId);
    if (found == nullptr) {
        return false;
    }
    enqueue([name = QString::fromStdString(found->name),
             file = userPresetsDirectory() /
                    qStringToFsPath(QString::fromStdString(found->id) +
                                    QString::fromUtf8(core::kTransitionPresetExtension))] {
        std::error_code ec;
        fs::remove(file, ec);
        return ec ? JobResult{QStringLiteral("Could not delete \"%1\"").arg(name), true, {}}
                  : JobResult{QStringLiteral("Deleted \"%1\"").arg(name), false, {}};
    });
    return true;
}

void TransitionPresetController::clearStatus() {
    setStatus(QString(), false);
}

void TransitionPresetController::setStatus(const QString& text, bool isError) {
    if (statusText_ != text || statusIsError_ != isError) {
        statusText_ = text;
        statusIsError_ = isError;
        Q_EMIT statusChanged();
    }
}

void TransitionPresetController::enqueue(std::function<JobResult()> work,
                                         const QString& applyToTransitionId) {
    ++pendingJobs_;
    Q_EMIT statusChanged();
    // `this` outlives the job: the destructor waits for the worker, and a queued call to a destroyed
    // receiver is dropped by Qt.
    worker_.start([this, work = std::move(work), applyToTransitionId, dir = userPresetsDirectory()] {
        JobResult result = work();
        std::vector<core::CustomTransitionPreset> presets = scanLibrary(dir);
        QMetaObject::invokeMethod(
            this,
            [this,
             result = std::move(result),
             presets = std::move(presets),
             applyToTransitionId]() mutable {
                finishJob(std::move(result), std::move(presets), applyToTransitionId);
            },
            Qt::QueuedConnection);
    });
}

void TransitionPresetController::finishJob(JobResult result,
                                           std::vector<core::CustomTransitionPreset> presets,
                                           const QString& applyToTransitionId) {
    --pendingJobs_;
    if (presets != presets_) {
        presets_ = std::move(presets);
        rebuildTransitions();
    }
    if (result.presetToApply && !applyToTransitionId.isEmpty() &&
        timelineController_.selectedTransitionId() == applyToTransitionId) {
        timelineController_.applyTransitionPresetToSelection(*result.presetToApply);
    }
    if (!result.message.isEmpty()) {
        setStatus(result.message, result.isError);
    }
    Q_EMIT statusChanged(); // `busy`
}

} // namespace cutpro::app
