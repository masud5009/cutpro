#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "support/json_settings_file.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/ai/removal/object_removal_cache.h>
#include <cutpro/ai/segmentation/alpha_matte_cache.h>
#include <cutpro/core/jobs/memory_pressure.h>
#include <cutpro/render/rhi/gpu_memory.h>

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QThreadPool>
#include <QVariantList>

#include <stop_token>

#include <functional>
#include <memory>

namespace cutpro::app {

// Keeps the app small on a computer that also runs other programs: watches the memory and lets the
// caches give some back when it gets short. Also remembers the choices that decide how much work a
// preview is, in `<appData>/performance.json`.
class PerformanceController : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantList cacheRows READ cacheRows NOTIFY cacheChanged)
    Q_PROPERTY(bool clearing READ clearing NOTIFY cacheChanged)
    Q_PROPERTY(bool makingRoom READ makingRoom NOTIFY memoryChanged)
    Q_PROPERTY(double usedBytes READ usedBytes NOTIFY memoryChanged)
    Q_PROPERTY(double ceilingBytes READ ceilingBytes CONSTANT)
    Q_PROPERTY(double textureBudget READ textureBudget NOTIFY memoryChanged)
    Q_PROPERTY(QString memoryText READ memoryText NOTIFY memoryChanged)
    // 0 = normal, 1 = tight, 2 = critical
    Q_PROPERTY(int memoryLevel READ memoryLevel NOTIFY memoryChanged)

public:
    PerformanceController(ProjectController& project, MediaBinModel& mediaBin, PlaybackController& playback,
                          std::shared_ptr<ai::AlphaMatteCache> matteCache,
                          std::shared_ptr<ai::ObjectRemovalCache> objectRemovalCache = nullptr,
                          QObject* parent = nullptr);

    [[nodiscard]] QString memoryText() const;
    [[nodiscard]] int memoryLevel() const noexcept { return static_cast<int>(governor_.level()); }

    [[nodiscard]] QVariantList cacheRows() const { return cacheRows_; }
    [[nodiscard]] bool clearing() const noexcept { return clearing_; }
    [[nodiscard]] bool makingRoom() const noexcept { return makingRoom_; }
    [[nodiscard]] double usedBytes() const noexcept { return static_cast<double>(reading_.ownBytes); }
    [[nodiscard]] double ceilingBytes() const noexcept { return static_cast<double>(ceilingBytes_); }
    [[nodiscard]] double textureBudget() const noexcept {
        return static_cast<double>(playback_.gpuTextureBudgetBytes());
    }
    Q_INVOKABLE void watchCaches(bool watch);
    Q_INVOKABLE void clearPreviewCaches();

    // While something else needs the memory and the preview stands still, like an export
    void setMakingRoom(bool on);

    void shutdown();

    using Reader = std::function<core::MemoryReading()>;
    void setReaderForTesting(Reader reader) { reader_ = std::move(reader); }
    void checkMemory(double nowSeconds);

Q_SIGNALS:
    void memoryChanged();
    void cacheChanged();

private:
    void sampleCaches(bool clear = false);
    void applyLimits();
    void apply(const QJsonObject& saved);
    void save();

    MediaBinModel& mediaBin_;
    PlaybackController& playback_;
    std::shared_ptr<ai::AlphaMatteCache> matteCache_;
    std::size_t matteBytes_ = 0;
    std::shared_ptr<ai::ObjectRemovalCache> objectRemovalCache_;
    std::size_t objectRemovalBytes_ = 0;
    std::uint64_t ceilingBytes_ = 0;
    core::MemoryGovernor governor_;
    core::MemoryReading reading_;
    bool makingRoom_ = false;
    std::unique_ptr<render::GpuMemoryMeter> gpu_;
    Reader reader_;
    QTimer timer_;
    bool loaded_ = false; // Until then nothing is saved, so the file is never overwritten unread
    QJsonObject saved_;
    JsonSettingsFile file_;
    QVariantList cacheRows_;
    bool watching_ = false;
    bool sampling_ = false;
    bool clearing_ = false;
    std::stop_source cacheStop_;
    QThreadPool cacheWorker_;
};

} // namespace cutpro::app
