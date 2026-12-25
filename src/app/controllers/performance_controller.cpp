#include "controllers/performance_controller.h"

#include <QJsonObject>

#include <algorithm>
#include <chrono>

namespace cutpro::app {

namespace {

constexpr int kCheckEveryMs = 1000;

[[nodiscard]] QString gigabytes(std::uint64_t bytes) {
    return QString::number(static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0), 'f', 1);
}

} // namespace

PerformanceController::PerformanceController(ProjectController& project, MediaBinModel& mediaBin,
                                             PlaybackController& playback,
                                             std::shared_ptr<ai::AlphaMatteCache> matteCache,
                                             std::shared_ptr<ai::ObjectRemovalCache> objectRemovalCache,
                                             QObject* parent)
    : QObject(parent),
      mediaBin_(mediaBin),
      playback_(playback),
      matteCache_(std::move(matteCache)),
      matteBytes_(matteCache_ ? matteCache_->maxMemoryBytes() : 0),
      objectRemovalCache_(std::move(objectRemovalCache)),
      objectRemovalBytes_(objectRemovalCache_ ? objectRemovalCache_->maxMemoryBytes() : 0),
      ceilingBytes_(project.memoryBudgetManager().currentBudgets().workingSetCeilingBytes),
      governor_(project.memoryBudgetManager().currentBudgets()),
      gpu_(render::createGpuMemoryMeter()),
      file_(project.appDataRoot() / "performance.json") {
    cacheWorker_.setMaxThreadCount(1);
    reader_ = [this] {
        core::MemoryReading reading = core::readSystemMemory();
        reading.ownBytes += gpu_->usedBytes();
        return reading;
    };
    connect(&mediaBin_, &MediaBinModel::proxyModeChanged, this, &PerformanceController::save);
    connect(&playback_, &PlaybackController::previewScaleChanged, this, &PerformanceController::save);
    file_.load([this](const QJsonObject& saved) { apply(saved); });

    timer_.setInterval(kCheckEveryMs);
    connect(&timer_, &QTimer::timeout, this, [this] {
        checkMemory(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
    });
    timer_.start();
}

void PerformanceController::apply(const QJsonObject& saved) {
    // Only what the file holds, and before saving begins
    if (saved.contains(QStringLiteral("smallCopies"))) {
        mediaBin_.setProxyMode(saved.value(QStringLiteral("smallCopies")).toInt());
    }
    if (saved.contains(QStringLiteral("previewQuality"))) {
        playback_.setQualityChoice(saved.value(QStringLiteral("previewQuality")).toInt());
    }
    loaded_ = true;
}

void PerformanceController::save() {
    if (!loaded_) {
        return;
    }
    const QJsonObject content{{QStringLiteral("version"), 1},
                              {QStringLiteral("smallCopies"), mediaBin_.proxyMode()},
                              {QStringLiteral("previewQuality"), playback_.qualityChoice()}};
    if (content != saved_) {
        saved_ = content;
        file_.save(content);
    }
}

void PerformanceController::setMakingRoom(bool on) {
    if (makingRoom_ == on) {
        return;
    }
    makingRoom_ = on;
    applyLimits();
    Q_EMIT memoryChanged();
    if (on) {
        playback_.closeUnusedFiles(std::chrono::milliseconds(0));
    }
}

void PerformanceController::applyLimits() {
    const core::MemoryLevel level = makingRoom_ ? core::MemoryLevel::Critical : governor_.level();
    const core::MemoryBudgets budgets = governor_.budgetsFor(level);
    playback_.setMemoryLimits(budgets.frameCacheMaxBytes, budgets.gpuTexturePoolMaxBytes);
    const std::size_t divisor = level == core::MemoryLevel::Critical ? 4 : level == core::MemoryLevel::Tight ? 2 : 1;
    if (matteCache_) {
        matteCache_->setMaxMemoryBytes(matteBytes_ / divisor);
    }
    if (objectRemovalCache_) {
        objectRemovalCache_->setMaxMemoryBytes(objectRemovalBytes_ / divisor);
    }
}

void PerformanceController::checkMemory(double nowSeconds) {
    reading_ = reader_();
    const core::MemoryLevel before = governor_.level();
    const core::MemoryLevel now = governor_.update(reading_, nowSeconds);
    if (now != before) {
        applyLimits();
    }
    if (now != core::MemoryLevel::Normal) {
        playback_.closeUnusedFiles(std::chrono::seconds(4));
    }
    Q_EMIT memoryChanged();
    if (watching_) {
        sampleCaches();
    }
}

void PerformanceController::watchCaches(bool watch) {
    watching_ = watch;
    if (watch) {
        sampleCaches();
    }
}

void PerformanceController::clearPreviewCaches() {
    if (!clearing_ && !makingRoom_ && !playback_.isPlaying() && !cacheStop_.stop_requested()) {
        clearing_ = true;
        Q_EMIT cacheChanged();
        // If a read is in progress its completion will start the clear.
        if (!sampling_) {
            sampleCaches(true);
        }
    }
}

void PerformanceController::sampleCaches(bool clear) {
    if (sampling_ || cacheStop_.stop_requested()) {
        return;
    }
    sampling_ = true;
    cacheWorker_.start([this, clear, stop = cacheStop_.get_token()] {
        if (stop.stop_requested()) {
            return;
        }
        if (clear && !playback_.isPlaying()) {
            playback_.clearCachedFrames();
            if (matteCache_) {
                matteCache_->clearMemory();
            }
            if (objectRemovalCache_) {
                objectRemovalCache_->clearMemory();
            }
        }
        QVariantList rows;
        const auto add = [&rows](const QString& label, std::size_t used, std::size_t limit) {
            rows.append(QVariantMap{{QStringLiteral("label"), label},
                                    {QStringLiteral("used"), static_cast<double>(used)},
                                    {QStringLiteral("limit"), static_cast<double>(limit)}});
        };
        add(QStringLiteral("Decoded frames"), playback_.cachedFrameBytes(), playback_.frameCacheLimit());
        if (matteCache_) {
            add(QStringLiteral("Background mattes"), matteCache_->usedMemoryBytes(), matteCache_->maxMemoryBytes());
        }
        if (objectRemovalCache_) {
            add(QStringLiteral("Object removal"), objectRemovalCache_->usedMemoryBytes(),
                objectRemovalCache_->maxMemoryBytes());
        }
        QMetaObject::invokeMethod(this, [this, clear, rows = std::move(rows)] {
            sampling_ = false;
            if (cacheStop_.stop_requested()) {
                return;
            }
            if (clearing_ && !clear && !makingRoom_ && !playback_.isPlaying()) {
                sampleCaches(true);
                return;
            }
            if (clearing_ || rows != cacheRows_) {
                clearing_ = false;
                cacheRows_ = rows;
                Q_EMIT cacheChanged();
            }
        }, Qt::QueuedConnection);
    });
}

QString PerformanceController::memoryText() const {
    if (reading_.ownBytes == 0) {
        return {};
    }
    QString text = QStringLiteral("Using %1 GB of at most %2 GB").arg(gigabytes(reading_.ownBytes), gigabytes(ceilingBytes_));
    if (governor_.level() == core::MemoryLevel::Critical) {
        text += QStringLiteral(". Memory is short, so less is kept ready");
    }
    return text;
}

void PerformanceController::shutdown() {
    timer_.stop();
    cacheStop_.request_stop();
    file_.finish();
}

} // namespace cutpro::app
