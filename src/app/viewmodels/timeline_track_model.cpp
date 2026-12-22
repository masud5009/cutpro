#include "viewmodels/timeline_track_model.h"

#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <variant>

namespace cutpro::app {

namespace {

[[nodiscard]] QVariantList sliceWaveformBars(const QVariantList& fullBars,
                                             double assetDurationSec,
                                             double sourceInSec,
                                             double clipDurationSec,
                                             int maxUiBars = 96) {
    if (fullBars.isEmpty() || assetDurationSec <= 1e-4 || clipDurationSec <= 1e-4) {
        return fullBars;
    }

    const int total = static_cast<int>(fullBars.size());
    const double normStart = std::clamp(sourceInSec / assetDurationSec, 0.0, 1.0);
    const double normEnd =
        std::clamp((sourceInSec + clipDurationSec) / assetDurationSec, normStart, 1.0);

    const int firstIdx = std::clamp(static_cast<int>(std::floor(normStart * total)), 0, total - 1);
    const int lastIdx = std::clamp(static_cast<int>(std::ceil(normEnd * total)), firstIdx + 1, total);
    const int span = std::max(1, lastIdx - firstIdx);
    const int outCount = std::min(span, maxUiBars);

    QVariantList sliced;
    sliced.reserve(outCount);
    for (int i = 0; i < outCount; ++i) {
        const int src0 = firstIdx + (i * span) / outCount;
        const int src1 = std::max(src0 + 1, firstIdx + ((i + 1) * span) / outCount);
        double peak = 0.02;
        for (int k = src0; k < std::min(src1, total); ++k) {
            peak = std::max(peak, fullBars[k].toDouble());
        }
        sliced.push_back(peak);
    }
    return sliced;
}

} // namespace

TimelineTrackModel::TimelineTrackModel(ProjectController& projectController,
                                       const MediaBinModel& mediaBinModel,
                                       QObject* parent)
    : QAbstractListModel(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel) {
    connect(&projectController_,
            &ProjectController::projectReset,
            this,
            &TimelineTrackModel::rebuildTrackOrder);
    connect(&projectController_,
            &ProjectController::projectMutated,
            this,
            &TimelineTrackModel::notifyClipsUpdated);
    connect(&mediaBinModel_,
            &MediaBinModel::assetImported,
            this,
            [this](const QString&, const QString&) { notifyClipsUpdated(); });

    rebuildTrackOrder();
}

int TimelineTrackModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(displayTrackOrder_.size());
}

QString TimelineTrackModel::trackIdAtRow(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= displayTrackOrder_.size()) {
        return {};
    }
    return QString::fromStdString(displayTrackOrder_[static_cast<std::size_t>(row)].value());
}

void TimelineTrackModel::rebuildTrackOrder() {
    std::vector<core::TrackId> newOrder;
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        // Video & Caption tracks top-down (highest layer first), then Audio tracks in order
        for (auto it = seq->tracks.rbegin(); it != seq->tracks.rend(); ++it) {
            if (it->type != core::TrackType::Audio) {
                newOrder.push_back(it->id);
            }
        }
        for (const core::Track& t : seq->tracks) {
            if (t.type == core::TrackType::Audio) {
                newOrder.push_back(t.id);
            }
        }
    }

    beginResetModel();
    displayTrackOrder_ = std::move(newOrder);
    endResetModel();
    Q_EMIT tracksChanged();
}

void TimelineTrackModel::notifyClipsUpdated() {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        rebuildTrackOrder();
        return;
    }
    if (seq->tracks.size() != displayTrackOrder_.size()) {
        rebuildTrackOrder();
        return;
    }
    if (!displayTrackOrder_.empty()) {
        Q_EMIT dataChanged(index(0, 0),
                           index(static_cast<int>(displayTrackOrder_.size()) - 1, 0));
    }
}

void TimelineTrackModel::setViewportRange(double startSec, double endSec) {
    const double clampedStart = std::max(0.0, startSec);
    const double clampedEnd = std::max(clampedStart + 1.0, endSec);
    if (std::abs(clampedStart - viewportStartSec_) < 0.25 &&
        std::abs(clampedEnd - viewportEndSec_) < 0.25) {
        return;
    }
    viewportStartSec_ = clampedStart;
    viewportEndSec_ = clampedEnd;
    if (!displayTrackOrder_.empty()) {
        Q_EMIT dataChanged(index(0, 0),
                           index(static_cast<int>(displayTrackOrder_.size()) - 1, 0),
                           {VisibleClipsRole});
    }
}

void TimelineTrackModel::setSelectedClipId(const QString& clipId) {
    if (selectedClipId_ == clipId) {
        return;
    }
    selectedClipId_ = clipId;
    if (!displayTrackOrder_.empty()) {
        Q_EMIT dataChanged(index(0, 0),
                           index(static_cast<int>(displayTrackOrder_.size()) - 1, 0),
                           {VisibleClipsRole});
    }
}

QVariant TimelineTrackModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<std::size_t>(index.row()) >= displayTrackOrder_.size()) {
        return {};
    }

    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return {};
    }

    const core::TrackId& targetId = displayTrackOrder_[static_cast<std::size_t>(index.row())];
    const core::Track* track = nullptr;
    for (const core::Track& t : seq->tracks) {
        if (t.id == targetId) {
            track = &t;
            break;
        }
    }
    if (track == nullptr) {
        return {};
    }

    switch (role) {
        case TrackIdRole:
            return QString::fromStdString(track->id.value());
        case TrackNameRole:
        case Qt::DisplayRole:
            return QString::fromStdString(track->name);
        case TrackTypeStringRole:
            if (track->type == core::TrackType::Audio) return QStringLiteral("audio");
            if (track->type == core::TrackType::Caption) return QStringLiteral("caption");
            return QStringLiteral("video");
        case IsVideoTrackRole:
            return track->type != core::TrackType::Audio;
        case MutedRole:
            return track->muted;
        case SoloRole:
            return track->solo;
        case LockedRole:
            return track->locked;
        case SyncLockRole:
            return track->syncLock;
        case MagneticRole:
            return track->magnetic;
        case ClipCountRole:
            return static_cast<int>(track->clips.size());
        case VisibleClipsRole: {
            constexpr double kOverscanSec = 4.0;
            const double winStart = std::max(0.0, viewportStartSec_ - kOverscanSec);
            const double winEnd = viewportEndSec_ + kOverscanSec;

            QVariantList visible;
            for (const core::Clip& clip : track->clips) {
                const QString qClipId = QString::fromStdString(clip.id.value());
                const double cStart = clip.timelineStart.toSecondsDouble();
                const double cDur = clip.duration.toSecondsDouble();
                const double cEnd = cStart + cDur;
                const bool isSelected = (qClipId == selectedClipId_);

                if (!isSelected && (cEnd < winStart || cStart > winEnd)) {
                    continue; // Strictly virtualized outside viewport window
                }

                QVariantMap m;
                m.insert(QStringLiteral("clipId"), qClipId);
                m.insert(QStringLiteral("trackId"), QString::fromStdString(track->id.value()));
                m.insert(QStringLiteral("name"), QString::fromStdString(clip.name));
                m.insert(QStringLiteral("startSec"), cStart);
                m.insert(QStringLiteral("durationSec"), cDur);
                m.insert(QStringLiteral("sourceInSec"), clip.sourceIn.toSecondsDouble());
                m.insert(QStringLiteral("selected"), isSelected);
                m.insert(QStringLiteral("isVideo"), track->type != core::TrackType::Audio);
                m.insert(QStringLiteral("linked"), clip.linkGroupId.has_value());
                m.insert(QStringLiteral("clipMuted"), clip.audioSettings.muted);

                QString thumbUrl;
                QVariantList peaks;
                if (const auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip.source)) {
                    const std::string& aid = mediaSrc->assetId.value();
                    thumbUrl = mediaBinModel_.thumbnailUrlForAsset(aid);
                    double assetDur = cDur;
                    if (const auto aIt = projectController_.project().assets.find(mediaSrc->assetId);
                        aIt != projectController_.project().assets.end()) {
                        assetDur = aIt->second.duration.toSecondsDouble();
                    }
                    peaks = sliceWaveformBars(mediaBinModel_.waveformPeaksForAsset(aid),
                                              assetDur,
                                              clip.sourceIn.toSecondsDouble(),
                                              cDur);
                }
                m.insert(QStringLiteral("thumbnailUrl"), thumbUrl);
                m.insert(QStringLiteral("waveformPeaks"), peaks);
                visible.push_back(std::move(m));
            }
            return visible;
        }
        default:
            return {};
    }
}

QHash<int, QByteArray> TimelineTrackModel::roleNames() const {
    return {
        {TrackIdRole, "trackId"},
        {TrackNameRole, "trackName"},
        {TrackTypeStringRole, "trackType"},
        {IsVideoTrackRole, "isVideoTrack"},
        {MutedRole, "muted"},
        {SoloRole, "solo"},
        {LockedRole, "locked"},
        {SyncLockRole, "syncLock"},
        {MagneticRole, "magnetic"},
        {ClipCountRole, "clipCount"},
        {VisibleClipsRole, "visibleClips"},
    };
}

} // namespace cutpro::app
