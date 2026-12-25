#include "controllers/clip_tools_controller.h"

#include <cutpro/core/timeline/audio_ops.h>

#include <QStringList>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace cutpro::app {

namespace {

struct AttributeName {
    core::ClipAttribute attribute;
    const char* label;
};
constexpr AttributeName kAttributeNames[] = {
    {core::ClipAttribute::Transform, "Position, size and rotation"},
    {core::ClipAttribute::Blend, "Opacity and blend mode"},
    {core::ClipAttribute::Color, "Color"},
    {core::ClipAttribute::Effects, "Effects and filter"},
    {core::ClipAttribute::Masks, "Masks"},
    {core::ClipAttribute::Animation, "Animation"},
    {core::ClipAttribute::Speed, "Speed"},
    {core::ClipAttribute::Audio, "Volume and sound"},
    {core::ClipAttribute::TextStyle, "Text style"},
    {core::ClipAttribute::Beauty, "Face, body and makeup"},
};

[[nodiscard]] QString shortDuration(double seconds) {
    const int whole = static_cast<int>(std::floor(seconds));
    return QStringLiteral("%1:%2").arg(whole / 60).arg(whole % 60, 2, 10, QLatin1Char('0'));
}

} // namespace

ClipToolsController::ClipToolsController(ProjectController& projectController,
                                         MediaBinModel& mediaBinModel,
                                         TimelineController& timelineController,
                                         QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      timelineController_(timelineController) {
    connect(&timelineController_, &TimelineController::selectionChanged, this, &ClipToolsController::stateChanged);
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        attributes_.reset(); // It may refer to media of the old project
        Q_EMIT stateChanged();
    });
}

ClipToolsController::Selected ClipToolsController::selected() const {
    const core::Sequence* seq = projectController_.activeSequence();
    const std::string id = timelineController_.selectedClipId().toStdString();
    if (seq != nullptr && !id.empty()) {
        for (const core::Track& t : seq->tracks) {
            for (const core::Clip& c : t.clips) {
                if (c.id.value() == id) {
                    return {&t, &c};
                }
            }
        }
    }
    return {};
}

bool ClipToolsController::canReplace() const {
    const Selected at = selected();
    return at.clip != nullptr && !at.track->locked && std::holds_alternative<core::MediaClipSource>(at.clip->source);
}

QString ClipToolsController::clipName() const {
    const Selected at = selected();
    return at.clip != nullptr ? QString::fromStdString(at.clip->name) : QString();
}

double ClipToolsController::clipSeconds() const {
    const Selected at = selected();
    return at.clip != nullptr ? at.clip->timeRemap.effectiveSourceSpan(at.clip->duration).toSecondsDouble() : 0.0;
}

QVariantList ClipToolsController::replacements() const {
    QVariantList out;
    const Selected at = selected();
    if (at.clip == nullptr) {
        return out;
    }
    const auto* source = std::get_if<core::MediaClipSource>(&at.clip->source);
    const bool wantsPicture = at.track->type == core::TrackType::Video;
    const auto& assets = projectController_.project().assets;
    for (const core::AssetId& id : mediaBinModel_.assetIds()) {
        const auto it = assets.find(id);
        if (source == nullptr || it == assets.end() || it->second.filePath.empty()) {
            continue;
        }
        const core::MediaAsset& a = it->second;
        const bool picture = a.kind == core::MediaKind::Image || a.video.has_value();
        if (wantsPicture ? !picture : !a.audio.has_value()) {
            continue;
        }
        const double seconds = a.kind == core::MediaKind::Image ? 0.0 : a.duration.toSecondsDouble();
        out.push_back(QVariantMap{
            {QStringLiteral("id"), QString::fromStdString(id.value())},
            {QStringLiteral("name"), QString::fromStdString(a.name)},
            {QStringLiteral("durationText"),
             a.kind == core::MediaKind::Image ? QStringLiteral("Picture") : shortDuration(seconds)},
            {QStringLiteral("seconds"), seconds},
            {QStringLiteral("thumbnailUrl"), mediaBinModel_.thumbnailUrlForAsset(id.value())},
            {QStringLiteral("isCurrent"), id == source->assetId}});
    }
    return out;
}

std::unique_ptr<core::ICommand> ClipToolsController::makeReplace(
    const core::ClipId& clip,
    const core::AssetId& asset,
    const core::ReplaceClipOptions& options,
    std::shared_ptr<core::ReplaceClipOutcome> outcome) const {
    const core::SequenceId seq = projectController_.activeSequenceId();
    return std::make_unique<core::EditTracksCommand>(
        seq, "Replace Clip", [=](core::Project& p) -> core::Result<void> {
            auto done = core::replaceClipMedia(p, seq, clip, asset, options);
            if (!done) {
                return core::Err(done.error().code, done.error().message);
            }
            *outcome = std::move(done.value());
            return {};
        });
}

void ClipToolsController::reportReplaced(const core::ReplaceClipOutcome& outcome) {
    QStringList notes;
    if (outcome.shortened) {
        notes << QStringLiteral("it is shorter because the new media ends earlier");
    }
    if (outcome.stretched) {
        notes << QStringLiteral("it plays slower to fill the same time");
    }
    if (outcome.soundRemoved) {
        notes << QStringLiteral("the new media has no sound");
    }
    for (const std::string& what : outcome.dropped) {
        notes << QStringLiteral("%1 has to be made again").arg(QString::fromStdString(what));
    }
    projectController_.setStatusMessage(notes.isEmpty()
                                            ? QStringLiteral("Clip replaced")
                                            : QStringLiteral("Clip replaced: ") + notes.join(QStringLiteral(", ")));
    Q_EMIT stateChanged();
}

bool ClipToolsController::replaceWith(const QString& assetId, double startSeconds, bool slowDown) {
    const Selected at = selected();
    const core::Sequence* seq = projectController_.activeSequence();
    if (at.clip == nullptr || seq == nullptr) {
        return false;
    }
    core::ReplaceClipOptions options;
    options.sourceStart = core::RationalTime{
        std::llround(std::max(0.0, startSeconds) * seq->frameRate.toDouble()), seq->frameRate};
    options.stretchShortMedia = slowDown;
    const auto outcome = std::make_shared<core::ReplaceClipOutcome>();
    if (!projectController_.executeCommand(
            makeReplace(at.clip->id, core::AssetId{assetId.toStdString()}, options, outcome))) {
        return false;
    }
    reportReplaced(*outcome);
    return true;
}

bool ClipToolsController::replaceWithFile(const QUrl& file, bool slowDown) {
    const Selected at = selected();
    if (!canReplace() || !file.isLocalFile()) {
        return false;
    }
    core::ReplaceClipOptions options;
    options.stretchShortMedia = slowDown;
    const auto outcome = std::make_shared<core::ReplaceClipOutcome>();
    MediaBinModel::ImportRequest request;
    request.path = std::filesystem::path(file.toLocalFile().toStdU16String());
    request.place = [this, clip = at.clip->id, options, outcome](const core::MediaAsset& asset) {
        return makeReplace(clip, asset.id, options, outcome);
    };
    request.done = [this, outcome](const QString& error) {
        if (error.isEmpty()) {
            reportReplaced(*outcome);
        } else {
            projectController_.setStatusMessage(QStringLiteral("Clip not replaced: ") + error);
        }
    };
    mediaBinModel_.importFile(std::move(request));
    return true;
}

bool ClipToolsController::copyAttributes() {
    const Selected at = selected();
    if (at.clip == nullptr) {
        return false;
    }
    auto copied = core::copyClipAttributes(projectController_.project(), projectController_.activeSequenceId(), at.clip->id);
    if (!copied) {
        projectController_.setStatusMessage(QString::fromStdString(copied.error().message));
        return false;
    }
    attributes_ = std::move(copied.value());
    projectController_.setStatusMessage(QStringLiteral("Copied the attributes of %1").arg(attributesFrom()));
    Q_EMIT stateChanged();
    return true;
}

QString ClipToolsController::attributesFrom() const {
    return attributes_.has_value() ? QString::fromStdString(attributes_->clip.name) : QString();
}

QVariantList ClipToolsController::attributeChoices() const {
    QVariantList out;
    if (!attributes_.has_value()) {
        return out;
    }
    for (const AttributeName& entry : kAttributeNames) {
        const core::ClipAttributeSet b = core::bit(entry.attribute);
        if ((attributes_->available & b) != 0U) {
            out.push_back(QVariantMap{{QStringLiteral("bit"), static_cast<int>(b)},
                                      {QStringLiteral("label"), QString::fromLatin1(entry.label)},
                                      {QStringLiteral("isChanged"), (attributes_->changed & b) != 0U}});
        }
    }
    return out;
}

bool ClipToolsController::pasteAttributes(int bits) {
    if (!canPasteAttributes() || bits <= 0) {
        return false;
    }
    std::vector<core::ClipId> targets;
    for (const QString& id : timelineController_.selectedClipIds()) {
        targets.emplace_back(id.toStdString());
    }
    const core::SequenceId seq = projectController_.activeSequenceId();
    const auto count = std::make_shared<std::size_t>(0);
    const bool done = projectController_.executeCommand(std::make_unique<core::EditTracksCommand>(
        seq, "Paste Attributes",
        [seq, targets, count, from = *attributes_, chosen = static_cast<core::ClipAttributeSet>(bits)](
            core::Project& p) -> core::Result<void> {
            const auto pasted = core::pasteClipAttributes(p, seq, targets, from, chosen);
            if (!pasted) {
                return core::Err(pasted.error().code, pasted.error().message);
            }
            if (pasted.value() == 0) {
                return core::Err(core::ErrorCode::InvalidArgument, "The selected clips have none of these settings");
            }
            *count = pasted.value();
            return {};
        }));
    if (done) {
        projectController_.setStatusMessage(*count == 1 ? QStringLiteral("Pasted the attributes to 1 clip")
                                                        : QStringLiteral("Pasted the attributes to %1 clips").arg(*count));
    }
    return done;
}

} // namespace cutpro::app
