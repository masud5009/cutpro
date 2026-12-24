#include "controllers/preview_render_controller.h"

#include <cutpro/core/timeline/span_fingerprint.h>

#include <QMetaObject>
#include <QPointer>
#include <QVariantMap>

#include <algorithm>
#include <array>
#include <map>
#include <utility>

namespace cutpro::app {

namespace {

[[nodiscard]] bool hasSmallCopies(const core::Project& project) {
    return std::any_of(project.assets.begin(), project.assets.end(),
                       [](const auto& entry) { return entry.second.proxy.status == core::ProxyStatus::Ready; });
}

} // namespace

struct PreviewRenderController::Checked {
    std::uint64_t version = 0;
    core::Rational fps = core::kRate30;
    std::vector<core::FrameSpan> heavy;
    std::vector<export_engine::PreviewRender> valid;
    bool anyFiles = false;
};

PreviewRenderController::PreviewRenderController(ProjectController& project, PlaybackController& playback,
                                                 TimelineController& timeline, QObject* parent)
    : QObject(parent),
      project_(project),
      playback_(playback),
      timeline_(timeline),
      store_(std::make_shared<export_engine::PreviewRenderStore>(project.appDataRoot() / "renders", kMaxBytes)) {
    checks_.setMaxThreadCount(1);
    checks_.start([store = store_] { store->scan(); });

    // A drag changes the timeline many times in a row
    checkSoon_.setSingleShot(true);
    checkSoon_.setInterval(200);
    connect(&checkSoon_, &QTimer::timeout, this, &PreviewRenderController::check);
    const auto soon = [this] { checkSoon_.start(); };
    connect(&project_, &ProjectController::snapshotPublished, this, soon);
    connect(&playback_, &PlaybackController::proxiesEnabledChanged, this, soon);
    checkSoon_.start();

    resume_.setSingleShot(true);
    resume_.setInterval(800);
    connect(&resume_, &QTimer::timeout, this, &PreviewRenderController::startNext);
    connect(&playback_, &PlaybackController::playbackStateChanged, this, &PreviewRenderController::busyMayHaveChanged);
}

PreviewRenderController::~PreviewRenderController() {
    shutdown();
}

void PreviewRenderController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    checkSoon_.stop();
    resume_.stop();
    queue_.clear();
    worker_.request_stop();
    if (worker_.joinable()) {
        worker_.join();
    }
    checks_.clear();
    checks_.waitForDone();
}

bool PreviewRenderController::mustWait() const {
    return playback_.isPlaying() || (busy_ && busy_());
}

void PreviewRenderController::busyMayHaveChanged() {
    if (queue_.empty() || shutDown_) {
        return;
    }
    if (mustWait()) {
        resume_.stop();
        worker_.request_stop(); // The piece begins again later
    } else {
        resume_.start();
    }
    Q_EMIT stateChanged();
}

double PreviewRenderController::progress() const noexcept {
    if (queued_ == 0 || queue_.empty()) {
        return 0.0;
    }
    return (static_cast<double>(queued_ - queue_.size()) + pieceProgress_) / static_cast<double>(queued_);
}

QString PreviewRenderController::statusText() const {
    if (queue_.empty()) {
        return {};
    }
    if (mustWait()) {
        return playback_.isPlaying() ? QStringLiteral("Rendering waits while you play")
                                     : QStringLiteral("Rendering waits for the export");
    }
    return QStringLiteral("Rendering %1 of %2").arg(queued_ - queue_.size() + 1).arg(queued_);
}

QVariantList PreviewRenderController::parts() const {
    const double seconds = 1.0 / std::max(1.0, fps_.toDouble());
    struct Part {
        core::FrameSpan span;
        bool done;
    };
    std::vector<Part> all;
    for (const core::FrameSpan& span : left_) {
        all.push_back({span, false});
    }
    for (const core::FrameSpan& span : done_) {
        all.push_back({span, true});
    }
    std::sort(all.begin(), all.end(), [](const Part& a, const Part& b) { return a.span.first < b.span.first; });
    std::vector<Part> joined;
    for (const Part& part : all) {
        if (!joined.empty() && joined.back().done == part.done && part.span.first <= joined.back().span.end()) {
            core::FrameSpan& last = joined.back().span;
            last.count = std::max(last.end(), part.span.end()) - last.first;
        } else {
            joined.push_back(part);
        }
    }
    QVariantList out;
    for (const Part& part : joined) {
        out.push_back(QVariantMap{{QStringLiteral("start"), static_cast<double>(part.span.first) * seconds},
                                  {QStringLiteral("end"), static_cast<double>(part.span.end()) * seconds},
                                  {QStringLiteral("done"), part.done}});
    }
    return out;
}

void PreviewRenderController::renderHeavyParts() {
    enqueue(left_);
}

void PreviewRenderController::renderSelection() {
    const auto snapshot = project_.snapshotPublisher().acquire();
    if (!snapshot) {
        return;
    }
    const core::Rational fps = snapshot->frameRate();
    std::vector<core::FrameSpan> spans;
    for (const QString& id : timeline_.selectedClipIds()) {
        const auto found = snapshot->findClip(core::ClipId{id.toStdString()});
        if (!found.has_value() || found->track->type() == core::TrackType::Audio) {
            continue;
        }
        const core::TimeRange range = found->clip->timelineRange();
        const std::int64_t first = range.start().toFrameIndex(fps, core::RoundingMode::Nearest);
        const std::int64_t end = range.end().toFrameIndex(fps, core::RoundingMode::Nearest);
        if (end > first) {
            spans.push_back({first, end - first});
        }
    }
    std::sort(spans.begin(), spans.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<core::FrameSpan> joined;
    for (const core::FrameSpan& span : spans) {
        if (!joined.empty() && span.first <= joined.back().end()) {
            joined.back().count = std::max(joined.back().end(), span.end()) - joined.back().first;
        } else {
            joined.push_back(span);
        }
    }
    enqueue(joined);
}

void PreviewRenderController::enqueue(const std::vector<core::FrameSpan>& spans) {
    if (!queue_.empty() || shutDown_) {
        return;
    }
    const auto perPiece = std::max<std::int64_t>(1, static_cast<std::int64_t>(fps_.toDouble() * kPieceSeconds));
    const auto pieces = export_engine::piecesToRender(spans, done_, perPiece);
    queue_.assign(pieces.begin(), pieces.end());
    queued_ = queue_.size();
    pieceProgress_ = 0.0;
    startNext();
    Q_EMIT stateChanged();
}

void PreviewRenderController::startNext() {
    if (queue_.empty() || pieceInWork_ || mustWait() || shutDown_) {
        return;
    }
    const auto snapshot = project_.snapshotPublisher().acquire();
    if (!snapshot) {
        queue_.clear();
        return;
    }
    pieceInWork_ = true;
    inWork_ = queue_.front();
    pieceProgress_ = 0.0;
    // What the preview reads is good enough for a rendering of it, and needs far less memory
    const bool fromProxies = playback_.proxiesEnabled() && hasSmallCopies(project_.project());
    QPointer<PreviewRenderController> self(this);
    worker_ = std::jthread([this, self, snapshot, span = queue_.front(), store = store_,
                            fromProxies](std::stop_token stop) {
        QString error;
        const std::string fingerprint = core::spanFingerprint(*snapshot, span, fromProxies);
        if (fingerprint.empty()) {
            error = QStringLiteral("This part of the timeline cannot be rendered.");
        } else if (!store->has(span, fingerprint)) {
            int lastPercent = -1;
            const auto progress = [this, self, &lastPercent](const export_engine::ExportProgress& p) {
                const int percent = static_cast<int>(p.progress01 * 100.0);
                if (percent != lastPercent) {
                    lastPercent = percent;
                    QMetaObject::invokeMethod(this, [self, value = p.progress01] {
                        if (self) {
                            self->pieceProgress_ = value;
                            Q_EMIT self->stateChanged();
                        }
                    }, Qt::QueuedConnection);
                }
            };
            auto made = export_engine::renderPreview(*snapshot, span, fingerprint, store->fileFor(span, fingerprint),
                                                     progress, stop, fromProxies);
            if (made) {
                store->add(std::move(made.value()));
            } else {
                error = QString::fromStdString(made.error().message);
            }
        }
        QMetaObject::invokeMethod(this, [self, error, stopped = stop.stop_requested()] {
            if (self) {
                self->pieceFinished(error.isEmpty(), stopped, error);
            }
        }, Qt::QueuedConnection);
    });
    Q_EMIT stateChanged();
}

void PreviewRenderController::pieceFinished(bool ok, bool stopped, const QString& error) {
    pieceInWork_ = false;
    pieceProgress_ = 0.0;
    if (ok) {
        if (!queue_.empty() && queue_.front() == inWork_) {
            queue_.pop_front();
        }
        checkSoon_.start();
    } else if (!stopped) {
        queue_.clear();
        project_.setStatusMessage(QStringLiteral("Rendering failed: ") + error);
        Q_EMIT failed(error);
    }
    if (!mustWait()) {
        startNext();
    }
    Q_EMIT stateChanged();
}

void PreviewRenderController::stop() {
    queue_.clear();
    resume_.stop();
    worker_.request_stop();
    Q_EMIT stateChanged();
}

void PreviewRenderController::deleteRenders() {
    stop();
    playback_.pause();
    playback_.releaseRenderedFiles();
    checks_.start([store = store_] { store->clear(); });
    check();
}

void PreviewRenderController::check() {
    if (shutDown_) {
        return;
    }
    if (checkRunning_) {
        checkAgain_ = true;
        return;
    }
    const auto snapshot = project_.snapshotPublisher().acquire();
    if (!snapshot) {
        return;
    }
    checkRunning_ = true;
    QPointer<PreviewRenderController> self(this);
    checks_.start([this, self, snapshot, store = store_, useProxies = playback_.proxiesEnabled()] {
        Checked out;
        out.version = snapshot->version();
        out.fps = snapshot->frameRate();
        out.heavy = core::heavySpans(*snapshot, useProxies);
        const std::int64_t end = snapshot->totalDuration().toFrameIndex(out.fps, core::RoundingMode::Ceil);
        // A rendering of the originals is always good enough, one of the copies while they are in use
        std::map<std::pair<std::int64_t, std::int64_t>, std::array<std::string, 2>> known;
        for (export_engine::PreviewRender& render : store->all()) {
            out.anyFiles = true;
            if (render.span.end() > end) {
                continue;
            }
            auto& now = known[{render.span.first, render.span.count}];
            if (now[0].empty()) {
                now = {core::spanFingerprint(*snapshot, render.span), core::spanFingerprint(*snapshot, render.span, true)};
            }
            if (now[0] == render.fingerprint || (useProxies && now[1] == render.fingerprint)) {
                out.valid.push_back(std::move(render));
            }
        }
        QMetaObject::invokeMethod(this, [self, out = std::move(out)]() mutable {
            if (self) {
                self->checked(std::move(out));
            }
        }, Qt::QueuedConnection);
    });
}

void PreviewRenderController::checked(Checked result) {
    checkRunning_ = false;
    fps_ = result.fps;
    done_.clear();
    PlaybackController::RenderedSpans rendered;
    rendered.version = result.version;
    for (const export_engine::PreviewRender& render : result.valid) {
        done_.push_back(render.span);
        rendered.spans.push_back({render.span, render.fingerprint, render.file});
    }
    left_ = export_engine::piecesToRender(result.heavy, done_, std::int64_t{1} << 40);
    anyFiles_ = result.anyFiles;
    playback_.setRenderedSpans(std::move(rendered));
    Q_EMIT partsChanged();
    if (std::exchange(checkAgain_, false)) {
        checkSoon_.start();
    }
}

} // namespace cutpro::app
