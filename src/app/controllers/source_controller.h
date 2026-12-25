#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/core/timeline/source_edit.h>

#include <QObject>
#include <QString>
#include <QVariantList>

#include <map>
#include <memory>
#include <optional>

namespace cutpro::app {

// The source monitor: shows one file of the media panel, marks the part of it that is wanted, and
// puts that part on the target tracks at the playhead. The player itself is `PlaybackController`.
class SourceController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool isOpen READ isOpen NOTIFY sourceChanged)
    Q_PROPERTY(QString assetId READ assetId NOTIFY sourceChanged)
    Q_PROPERTY(QString name READ name NOTIFY sourceChanged)
    Q_PROPERTY(bool hasPicture READ hasPicture NOTIFY sourceChanged)
    Q_PROPERTY(bool hasSound READ hasSound NOTIFY sourceChanged)
    Q_PROPERTY(double lengthSeconds READ lengthSeconds NOTIFY sourceChanged)
    Q_PROPERTY(QVariantList waveform READ waveform NOTIFY waveformChanged)
    // The marks. Without them the whole file is used.
    Q_PROPERTY(bool hasIn READ hasIn NOTIFY marksChanged)
    Q_PROPERTY(bool hasOut READ hasOut NOTIFY marksChanged)
    Q_PROPERTY(double fromSeconds READ fromSeconds NOTIFY marksChanged)
    Q_PROPERTY(double toSeconds READ toSeconds NOTIFY marksChanged)
    Q_PROPERTY(QString markedText READ markedText NOTIFY marksChanged)

public:
    SourceController(ProjectController& projectController,
                     MediaBinModel& mediaBinModel,
                     PlaybackController& playbackController,
                     TimelineController& timelineController,
                     QObject* parent = nullptr);

    [[nodiscard]] bool isOpen() const noexcept { return asset_.has_value(); }
    [[nodiscard]] QString assetId() const;
    [[nodiscard]] QString name() const;
    [[nodiscard]] bool hasPicture() const noexcept;
    [[nodiscard]] bool hasSound() const noexcept;
    [[nodiscard]] double lengthSeconds() const;
    [[nodiscard]] QVariantList waveform() const;
    [[nodiscard]] bool hasIn() const noexcept { return asset_ && asset_->markIn.has_value(); }
    [[nodiscard]] bool hasOut() const noexcept { return asset_ && asset_->markOut.has_value(); }
    [[nodiscard]] double fromSeconds() const;
    [[nodiscard]] double toSeconds() const;
    [[nodiscard]] QString markedText() const;

    // Shows a file. It opens where it was left, or at its in mark.
    Q_INVOKABLE bool open(const QString& assetId);
    // Shows the file that is selected in the media panel
    Q_INVOKABLE bool openSelected();
    Q_INVOKABLE void close();
    // Between the source and the timeline
    Q_INVOKABLE void switchSide();

    Q_INVOKABLE void seek(double seconds);
    // Both take the frame that is shown into the part
    Q_INVOKABLE void markIn();
    Q_INVOKABLE void markOut();
    Q_INVOKABLE void clearMarks();
    Q_INVOKABLE void goToIn();
    Q_INVOKABLE void goToOut();

    // Without an open source these use the file that is selected in the media panel. Afterwards the
    // playhead stands behind the new clip, ready for the next one.
    Q_INVOKABLE bool insert();
    Q_INVOKABLE bool overwrite();
    // Inserts this file without opening it
    Q_INVOKABLE bool insertFile(const QString& assetId);

Q_SIGNALS:
    void sourceChanged();
    void marksChanged();
    void waveformChanged();

private:
    void onProjectChanged();
    void remember();
    [[nodiscard]] core::Rational rate() const;
    [[nodiscard]] std::int64_t shownFrame() const;
    void setMarks(std::optional<core::RationalTime> in, std::optional<core::RationalTime> out);
    [[nodiscard]] core::AssetId wanted() const;
    bool place(const core::AssetId& id, core::SourceEditMode mode);
    [[nodiscard]] std::shared_ptr<const core::SequenceSnapshot> makeSequence() const;

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    PlaybackController& playbackController_;
    TimelineController& timelineController_;

    std::optional<core::MediaAsset> asset_; // As it was last seen in the project
    std::map<core::AssetId, core::RationalTime> places_;
};

} // namespace cutpro::app
