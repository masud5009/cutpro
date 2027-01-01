#pragma once

#include "support/json_settings_file.h"

#include <QObject>
#include <QSet>
#include <QString>
#include <QThreadPool>
#include <QVariantList>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace cutpro::core {
class SequenceSnapshot;
} // namespace cutpro::core

namespace cutpro::app {

// Tracks recently opened or saved CutPro projects (bounded cap, persisted off the UI thread
// via `JsonSettingsFile`). File existence checks and preview thumbnail generation run on
// dedicated single-thread background pools so the Home screen never blocks.
class RecentProjectsController : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantList items READ items NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed)
    Q_PROPERTY(int missingCount READ missingCount NOTIFY changed)
    Q_PROPERTY(bool loaded READ loaded NOTIFY changed)

public:
    static constexpr int kMaxRecentProjects = 20;

    explicit RecentProjectsController(const std::filesystem::path& appDataRoot,
                                      QObject* parent = nullptr);
    ~RecentProjectsController() override;

    [[nodiscard]] QVariantList items() const;
    [[nodiscard]] int count() const noexcept { return static_cast<int>(entries_.size()); }
    [[nodiscard]] int missingCount() const noexcept;
    [[nodiscard]] bool loaded() const noexcept { return loaded_; }

    Q_INVOKABLE void recordProject(const QString& filePath,
                                   const QString& name,
                                   int width,
                                   int height,
                                   const QString& aspectLabel,
                                   double durationSeconds);
    void recordProjectWithSnapshot(const QString& filePath,
                                   const QString& name,
                                   int width,
                                   int height,
                                   const QString& aspectLabel,
                                   double durationSeconds,
                                   std::shared_ptr<const core::SequenceSnapshot> snapshot);
    Q_INVOKABLE void remove(const QString& filePath);
    Q_INVOKABLE int removeMissing();
    Q_INVOKABLE void clearAll();
    Q_INVOKABLE void refresh();

    void flush();
    void shutdown();

Q_SIGNALS:
    void changed();

private:
    struct Entry {
        QString path;
        QString canonicalKey;
        QString name;
        qint64 lastOpenedMs = 0;
        int width = 1920;
        int height = 1080;
        QString aspectLabel;
        double durationSeconds = 0.0;
        bool exists = true;
        bool hasThumbnail = false;
        qint64 thumbnailMtimeMs = 0;
        qint64 thumbnailRevision = 0;
    };

    void applyLoaded(const QJsonObject& obj);
    void save();
    void startExistenceCheck();
    void queueThumbnailRender(const QString& canonicalKey,
                              const QString& filePath,
                              std::shared_ptr<const core::SequenceSnapshot> snapshot,
                              qint64 sourceMtimeMs);
    [[nodiscard]] std::filesystem::path thumbnailPathForKey(const QString& canonicalKey) const;
    void removeThumbnailFile(const QString& canonicalKey) const;
    void pruneOrphanThumbnails() const;
    [[nodiscard]] static QString normalizeKey(const QString& path);
    [[nodiscard]] static QString formatRelativeTime(qint64 epochMs);
    [[nodiscard]] static QString formatDuration(double seconds);
    [[nodiscard]] static QString folderDisplay(const QString& filePath);

    std::filesystem::path appDataRoot_;
    std::filesystem::path thumbDir_;
    JsonSettingsFile file_;
    QThreadPool probePool_;
    QThreadPool thumbPool_;
    std::vector<Entry> entries_;
    QSet<QString> inFlightThumbs_;
    bool loaded_ = false;
    bool shutDown_ = false;
    std::uint64_t probeSerial_ = 0;
    std::atomic<std::uint64_t> activeProbeSerial_{0};
    std::atomic<std::uint64_t> activeThumbSerial_{0};
};

} // namespace cutpro::app
