#pragma once

#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/core/timeline/clip_edit_ops.h>

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>

#include <memory>
#include <optional>

namespace cutpro::app {

// Replaces the media of the selected clip while its edits stay, and copies settings from one clip
// to others.
class ClipToolsController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool canReplace READ canReplace NOTIFY stateChanged)
    Q_PROPERTY(QString clipName READ clipName NOTIFY stateChanged)
    // Media of the project that fits the clip: `{id, name, durationText, seconds, thumbnailUrl, isCurrent}`
    Q_PROPERTY(QVariantList replacements READ replacements NOTIFY stateChanged)
    Q_PROPERTY(double clipSeconds READ clipSeconds NOTIFY stateChanged)

    Q_PROPERTY(bool canCopyAttributes READ canCopyAttributes NOTIFY stateChanged)
    Q_PROPERTY(bool canPasteAttributes READ canPasteAttributes NOTIFY stateChanged)
    // Clip that the settings were copied from
    Q_PROPERTY(QString attributesFrom READ attributesFrom NOTIFY stateChanged)
    // What was copied: `{bit, label, isChanged}`. `isChanged`: differs from an untouched clip
    Q_PROPERTY(QVariantList attributeChoices READ attributeChoices NOTIFY stateChanged)

public:
    ClipToolsController(ProjectController& projectController,
                        MediaBinModel& mediaBinModel,
                        TimelineController& timelineController,
                        QObject* parent = nullptr);

    [[nodiscard]] bool canReplace() const;
    [[nodiscard]] QString clipName() const;
    [[nodiscard]] QVariantList replacements() const;
    [[nodiscard]] double clipSeconds() const;
    [[nodiscard]] bool canCopyAttributes() const { return selected().clip != nullptr; }
    [[nodiscard]] bool canPasteAttributes() const {
        return attributes_.has_value() && timelineController_.selectedClipCount() > 0;
    }
    [[nodiscard]] QString attributesFrom() const;
    [[nodiscard]] QVariantList attributeChoices() const;

    // `startSeconds`: where the new media starts playing. `slowDown`: play media that is too short
    // slower, instead of making the clip shorter.
    Q_INVOKABLE bool replaceWith(const QString& assetId, double startSeconds, bool slowDown);
    // Adds the file to the project first, in the same undo step.
    Q_INVOKABLE bool replaceWithFile(const QUrl& file, bool slowDown);

    Q_INVOKABLE bool copyAttributes();
    // `bits`: the sum of the chosen `attributeChoices`
    Q_INVOKABLE bool pasteAttributes(int bits);

Q_SIGNALS:
    void stateChanged();

private:
    struct Selected {
        const core::Track* track = nullptr;
        const core::Clip* clip = nullptr;
    };
    [[nodiscard]] Selected selected() const;
    [[nodiscard]] std::unique_ptr<core::ICommand> makeReplace(const core::ClipId& clip,
                                                              const core::AssetId& asset,
                                                              const core::ReplaceClipOptions& options,
                                                              std::shared_ptr<core::ReplaceClipOutcome> outcome) const;
    void reportReplaced(const core::ReplaceClipOutcome& outcome);

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    TimelineController& timelineController_;
    std::optional<core::ClipAttributes> attributes_;
};

} // namespace cutpro::app
