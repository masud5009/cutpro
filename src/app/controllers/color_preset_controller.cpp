#include "controllers/color_preset_controller.h"

#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/serialization/color_preset_serializer.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/clip_edit_ops.h>
#include <cutpro/render/passes/cube_lut_cache.h>

#include <QMetaObject>
#include <QVariantMap>

#include <algorithm>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

namespace cutpro::app {

namespace {

namespace fs = std::filesystem;

const QString kCustomPrefix = QStringLiteral("custom:");

[[nodiscard]] fs::path toPath(const QString& text) {
    return fs::path(text.toStdU16String());
}

[[nodiscard]] std::string toUtf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

[[nodiscard]] fs::path presetFile(const fs::path& dir, const std::string& id) {
    return dir / (id + std::string(core::kColorPresetExtension));
}

[[nodiscard]] QVariantMap card(const QString& id, const core::ColorPreset& preset, int revision) {
    return {{QStringLiteral("id"), id},
            {QStringLiteral("name"), QString::fromStdString(preset.name)},
            {QStringLiteral("revision"), revision}};
}

[[nodiscard]] std::vector<core::ColorPreset> scanLibrary(const fs::path& dir) {
    std::vector<core::ColorPreset> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != core::kColorPresetExtension) {
            continue;
        }
        if (auto loaded = core::loadColorPresetFromFile(it->path())) {
            loaded->preset.id = toUtf8(it->path().stem()); // Unique, whatever the name says
            out.push_back(std::move(loaded->preset));
        }
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.name != b.name ? a.name < b.name : a.id < b.id;
    });
    return out;
}

// The LUT of a deleted preset stays on disk because projects may still use it, so a new preset must
// not take over its name either.
[[nodiscard]] core::Result<core::ColorPreset> addToLibrary(core::ColorPreset preset, const fs::path& dir) {
    const std::string base = core::makeColorPresetId(preset.name);
    std::error_code ec;
    for (int n = 1;; ++n) {
        preset.id = n == 1 ? base : base + "_" + std::to_string(n);
        if (!fs::exists(presetFile(dir, preset.id), ec) && !fs::exists(dir / (preset.id + ".lut.cube"), ec)) {
            return core::saveColorPresetToFile(preset, presetFile(dir, preset.id));
        }
    }
}

} // namespace

ColorPresetController::ColorPresetController(ProjectController& projectController,
                                             TimelineController& timelineController,
                                             std::function<core::RationalTime()> playhead,
                                             QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      timelineController_(timelineController),
      playhead_(std::move(playhead)) {
    worker_.setMaxThreadCount(1);
    connect(&timelineController_, &TimelineController::selectionChanged, this, [this] {
        clearStatus();
        updateActivePreset();
    });
    connect(&projectController_, &ProjectController::projectMutated, this, &ColorPresetController::updateActivePreset);
    connect(&projectController_, &ProjectController::projectReset, this, &ColorPresetController::updateActivePreset);
    enqueue([] { return JobResult{}; }); // Loads the library
}

ColorPresetController::~ColorPresetController() {
    shutdown();
}

void ColorPresetController::shutdown() {
    worker_.waitForDone();
}

fs::path ColorPresetController::userPresetsDirectory() const {
    return projectController_.appDataRoot() / "color_presets";
}

QVariantList ColorPresetController::builtInPresets() const {
    QVariantList list;
    for (const core::ColorPreset& p : core::ColorPresetCatalog::builtInPresets()) {
        list.push_back(card(QString::fromStdString(p.id), p, 0));
    }
    return list;
}

QVariantList ColorPresetController::customPresets() const {
    QVariantList list;
    for (const core::ColorPreset& p : custom_) {
        list.push_back(card(kCustomPrefix + QString::fromStdString(p.id), p, revision_));
    }
    return list;
}

std::vector<core::ColorPreset> ColorPresetController::presetsForPreview() const {
    std::vector<core::ColorPreset> out = custom_;
    for (core::ColorPreset& p : out) {
        p.id = kCustomPrefix.toStdString() + p.id;
    }
    return out;
}

const core::ColorPreset* ColorPresetController::find(const QString& presetId) const {
    if (!presetId.startsWith(kCustomPrefix)) {
        return core::ColorPresetCatalog::find(presetId.toStdString());
    }
    const std::string id = presetId.mid(kCustomPrefix.size()).toStdString();
    const auto it = std::find_if(custom_.begin(), custom_.end(), [&id](const auto& p) { return p.id == id; });
    return it != custom_.end() ? &*it : nullptr;
}

const core::Clip* ColorPresetController::visualClip(const QString& clipId) const {
    const core::Sequence* seq = projectController_.activeSequence();
    const std::string id = clipId.toStdString();
    if (seq != nullptr && !id.empty()) {
        for (const core::Track& t : seq->tracks) {
            for (const core::Clip& c : t.clips) {
                if (c.id.value() == id) {
                    return t.type == core::TrackType::Audio ? nullptr : &c;
                }
            }
        }
    }
    return nullptr;
}

void ColorPresetController::updateActivePreset() {
    QString active;
    const core::Clip* clip = visualClip(timelineController_.selectedClipId());
    if (clip != nullptr && !core::isColorGradeIdentity(clip->colorGrade)) {
        for (const core::ColorPreset& p : core::ColorPresetCatalog::builtInPresets()) {
            if (p.grade == clip->colorGrade) active = QString::fromStdString(p.id);
        }
        for (const core::ColorPreset& p : custom_) {
            if (p.grade == clip->colorGrade) active = kCustomPrefix + QString::fromStdString(p.id);
        }
    }
    if (activePresetId_ != active) {
        activePresetId_ = active;
        Q_EMIT activePresetChanged();
    }
}

bool ColorPresetController::apply(const QString& presetId) {
    const core::ColorPreset* preset = find(presetId);
    if (preset == nullptr) {
        return false;
    }
    std::vector<core::ClipId> targets;
    bool anyVisual = false;
    for (const QString& id : timelineController_.selectedClipIds()) {
        if (const core::Clip* clip = visualClip(id)) {
            anyVisual = true;
            if (clip->colorGrade != preset->grade) {
                targets.push_back(clip->id);
            }
        }
    }
    if (!anyVisual) {
        setStatus(QStringLiteral("Select a clip on the timeline first"), true);
        return false;
    }
    clearStatus();
    if (targets.empty()) {
        return true; // It looks like this already
    }
    core::ClipAttributes look;
    look.clip.colorGrade = preset->grade;
    look.available = core::bit(core::ClipAttribute::Color);
    const core::SequenceId seq = projectController_.activeSequenceId();
    const bool done = projectController_.executeCommand(std::make_unique<core::EditTracksCommand>(
        seq, "Apply Color Preset", [seq, targets, look](core::Project& p) -> core::Result<void> {
            const auto pasted = core::pasteClipAttributes(p, seq, targets, look, look.available);
            if (!pasted) {
                return core::Err(pasted.error().code, pasted.error().message);
            }
            return {};
        }));
    if (!done) {
        setStatus(projectController_.statusMessage(), true);
    }
    return done;
}

bool ColorPresetController::saveSelected(const QString& name) {
    const core::Clip* clip = visualClip(timelineController_.selectedClipId());
    if (clip == nullptr) {
        setStatus(QStringLiteral("Select a clip on the timeline first"), true);
        return false;
    }
    const core::RationalTime zero{0, clip->duration.rate()};
    const core::RationalTime local = std::clamp(playhead_() - clip->timelineStart, zero, clip->duration);
    auto preset = core::makeColorPreset(clip->colorGrade, name.toStdString(), local);
    if (!preset) {
        setStatus(QString::fromStdString(preset.error().message), true);
        return false;
    }
    enqueue([preset = std::move(preset.value()), dir = userPresetsDirectory()] {
        const auto saved = addToLibrary(preset, dir);
        return saved ? JobResult{QStringLiteral("Saved \"%1\"").arg(QString::fromStdString(saved->name))}
                     : JobResult{QString::fromStdString(saved.error().message), true};
    });
    return true;
}

bool ColorPresetController::importUrl(const QUrl& fileUrl) {
    const fs::path source = toPath(fileUrl.toLocalFile());
    if (source.empty()) {
        return false;
    }
    enqueue([source, dir = userPresetsDirectory()] {
        const auto loaded = core::loadColorPresetFromFile(source);
        if (!loaded) {
            return JobResult{QString::fromStdString(loaded.error().message), true};
        }
        const QString missing = QString::fromStdString(loaded->missingLutFile);
        const core::ColorGrade& grade = loaded->preset.grade;
        if (!missing.isEmpty() && core::isColorGradeIdentity(grade)) {
            return JobResult{QStringLiteral("This preset needs %1 next to it").arg(missing), true};
        }
        if (!grade.lut.lutPath.empty()) { // A broken LUT is reported now, not when it is used
            if (const auto lut = render::sharedCubeLutCache().getOrLoad(grade.lut.lutPath); !lut) {
                return JobResult{QString::fromStdString(lut.error().message), true};
            }
        }
        const auto saved = addToLibrary(loaded->preset, dir);
        if (!saved) {
            return JobResult{QString::fromStdString(saved.error().message), true};
        }
        const QString name = QString::fromStdString(saved->name);
        return missing.isEmpty()
                   ? JobResult{QStringLiteral("Imported \"%1\"").arg(name)}
                   : JobResult{QStringLiteral("Imported \"%1\" without its LUT (%2 was not found)").arg(name, missing), true};
    });
    return true;
}

bool ColorPresetController::exportToUrl(const QString& presetId, const QUrl& fileUrl) {
    const core::ColorPreset* found = find(presetId);
    fs::path dest = toPath(fileUrl.toLocalFile());
    if (found == nullptr || dest.empty()) {
        return false;
    }
    if (dest.extension() != core::kColorPresetExtension) {
        dest += core::kColorPresetExtension;
    }
    enqueue([preset = *found, dest] {
        const auto saved = core::saveColorPresetToFile(preset, dest);
        if (!saved) {
            return JobResult{QString::fromStdString(saved.error().message), true};
        }
        const QString name = QString::fromStdString(saved->name);
        const fs::path lut = saved->grade.lut.lutPath.filename();
        return lut.empty() ? JobResult{QStringLiteral("Exported \"%1\"").arg(name)}
                           : JobResult{QStringLiteral("Exported \"%1\". Share it together with %2.")
                                           .arg(name, QString::fromStdString(toUtf8(lut)))};
    });
    return true;
}

bool ColorPresetController::remove(const QString& presetId) {
    const core::ColorPreset* found = find(presetId);
    if (found == nullptr || !presetId.startsWith(kCustomPrefix)) {
        return false;
    }
    enqueue([name = QString::fromStdString(found->name),
             file = userPresetsDirectory() / toPath(presetId.mid(kCustomPrefix.size()) +
                                                    QString::fromUtf8(core::kColorPresetExtension))] {
        std::error_code ec;
        fs::remove(file, ec);
        return ec ? JobResult{QStringLiteral("Could not delete \"%1\"").arg(name), true}
                  : JobResult{QStringLiteral("Deleted \"%1\"").arg(name)};
    });
    return true;
}

void ColorPresetController::setStatus(const QString& text, bool isError) {
    if (statusText_ != text || statusIsError_ != isError) {
        statusText_ = text;
        statusIsError_ = isError;
        Q_EMIT statusChanged();
    }
}

void ColorPresetController::enqueue(std::function<JobResult()> work) {
    ++pendingJobs_;
    Q_EMIT statusChanged();
    // `this` outlives the job: the destructor waits for the worker, and a queued call to a destroyed
    // receiver is dropped by Qt.
    worker_.start([this, work = std::move(work), dir = userPresetsDirectory()] {
        const JobResult result = work();
        QMetaObject::invokeMethod(
            this,
            [this, result, custom = scanLibrary(dir)]() mutable { finishJob(result, std::move(custom)); },
            Qt::QueuedConnection);
    });
}

void ColorPresetController::finishJob(const JobResult& result, std::vector<core::ColorPreset> custom) {
    --pendingJobs_;
    if (custom != custom_) {
        custom_ = std::move(custom);
        ++revision_;
        Q_EMIT previewsChanged();
        Q_EMIT presetsChanged();
        updateActivePreset();
    }
    if (!result.message.isEmpty()) {
        setStatus(result.message, result.isError);
    }
    Q_EMIT statusChanged(); // `busy`
}

} // namespace cutpro::app
