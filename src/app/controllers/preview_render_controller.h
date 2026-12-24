#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"

#include <cutpro/core/jobs/preview_load.h>
#include <cutpro/export/pipeline/preview_render.h>

#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QTimer>
#include <QVariantList>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <stop_token>
#include <thread>
#include <vector>

namespace cutpro::app {

// Renders parts of the timeline that are too slow to play into small videos, piece by piece in the
// background, and lets playback show those instead. The files stay in `<appData>/renders` with a
// limit on their size. A change to a part makes its rendering count no longer; undoing the change
// makes it count again. Exports never use them.
class PreviewRenderController : public QObject {
    Q_OBJECT

    // For the bar over the ruler: maps with "start" and "end" in seconds, and "done"
    Q_PROPERTY(QVariantList parts READ parts NOTIFY partsChanged)
    Q_PROPERTY(bool hasHeavyParts READ hasHeavyParts NOTIFY partsChanged)
    Q_PROPERTY(bool hasRenders READ hasRenders NOTIFY partsChanged)
    Q_PROPERTY(bool rendering READ rendering NOTIFY stateChanged)
    Q_PROPERTY(double progress READ progress NOTIFY stateChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)

public:
    static constexpr int kPieceSeconds = 10;
    static constexpr std::uint64_t kMaxBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;

    PreviewRenderController(ProjectController& project, PlaybackController& playback, TimelineController& timeline,
                            QObject* parent = nullptr);
    ~PreviewRenderController() override;

    [[nodiscard]] QVariantList parts() const;
    [[nodiscard]] bool hasHeavyParts() const noexcept { return !left_.empty(); }
    [[nodiscard]] bool hasRenders() const noexcept { return anyFiles_; }
    [[nodiscard]] bool rendering() const noexcept { return !queue_.empty(); }
    // Not while it waits
    [[nodiscard]] bool working() const noexcept { return pieceInWork_; }
    [[nodiscard]] double progress() const noexcept;
    [[nodiscard]] QString statusText() const;

    Q_INVOKABLE void renderHeavyParts();
    // What the selected clips cover, heavy or not
    Q_INVOKABLE void renderSelection();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void deleteRenders();

    // Rendering waits while this is true, as it does while something plays
    void setBusyCheck(std::function<bool()> busy) { busy_ = std::move(busy); }
    // Call it when the answer of the busy check may have changed
    void busyMayHaveChanged();

    void shutdown();

Q_SIGNALS:
    void partsChanged();
    void stateChanged();
    void failed(const QString& message);

private:
    struct Checked;

    [[nodiscard]] bool mustWait() const;
    void enqueue(const std::vector<core::FrameSpan>& spans);
    void startNext();
    void pieceFinished(bool ok, bool stopped, const QString& error);
    void check();
    void checked(Checked result);

    ProjectController& project_;
    PlaybackController& playback_;
    TimelineController& timeline_;
    std::shared_ptr<export_engine::PreviewRenderStore> store_;
    std::function<bool()> busy_;

    core::Rational fps_ = core::kRate30;
    std::vector<core::FrameSpan> left_; // Heavy and not rendered
    std::vector<core::FrameSpan> done_;
    bool anyFiles_ = false;

    std::deque<core::FrameSpan> queue_; // The first one is in work
    std::size_t queued_ = 0;            // Since the start, for the progress
    double pieceProgress_ = 0.0;
    bool pieceInWork_ = false;
    core::FrameSpan inWork_;
    std::jthread worker_;
    QTimer resume_;

    QThreadPool checks_;
    QTimer checkSoon_;
    bool checkRunning_ = false;
    bool checkAgain_ = false;
    bool shutDown_ = false;
};

} // namespace cutpro::app
