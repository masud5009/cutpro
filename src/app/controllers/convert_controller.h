#pragma once

#include "controllers/export_options_model.h"

#include <cutpro/core/model/media_asset.h>

#include <QList>
#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QUrl>
#include <QVariantList>

#include <cstdint>
#include <functional>
#include <stop_token>
#include <vector>

namespace cutpro::app {

// Converts and compresses files without a project, one after the other in the background. The
// originals are never changed.
class ConvertController : public QObject {
    Q_OBJECT

    // `{id, name, details, state, progress, text, outputPath}`; state: reading, ready, waiting,
    // working, done or failed
    Q_PROPERTY(QVariantList items READ items NOTIFY itemsChanged)
    Q_PROPERTY(int readyCount READ readyCount NOTIFY itemsChanged)
    Q_PROPERTY(cutpro::app::ExportOptionsModel* options READ options CONSTANT)
    // Files that already have the right content only get the new wrapping
    Q_PROPERTY(bool keepQuality READ keepQuality WRITE setKeepQuality NOTIFY itemsChanged)
    Q_PROPERTY(bool canKeepQuality READ canKeepQuality NOTIFY itemsChanged)
    Q_PROPERTY(QString outputFolder READ outputFolder NOTIFY outputFolderChanged) // Empty: next to each original
    Q_PROPERTY(bool isConverting READ isConverting NOTIFY stateChanged)
    Q_PROPERTY(double progress READ progress NOTIFY itemsChanged)
    Q_PROPERTY(QString message READ message NOTIFY stateChanged)

public:
    static constexpr int kMaxFiles = 200;

    explicit ConvertController(QObject* parent = nullptr);
    ~ConvertController() override;

    [[nodiscard]] QVariantList items() const;
    [[nodiscard]] int readyCount() const;
    [[nodiscard]] ExportOptionsModel* options() noexcept { return &options_; }
    [[nodiscard]] bool keepQuality() const noexcept { return keepQuality_; }
    void setKeepQuality(bool on);
    [[nodiscard]] bool canKeepQuality() const;
    [[nodiscard]] const QString& outputFolder() const noexcept { return outputFolder_; }
    [[nodiscard]] bool isConverting() const noexcept { return converting_; }
    [[nodiscard]] double progress() const;
    [[nodiscard]] const QString& message() const noexcept { return message_; }

    // Another job that needs the encoder, and what has to stop before the work starts
    void setBusyCheck(std::function<bool()> busy) { otherJob_ = std::move(busy); }
    void setBeforeStart(std::function<void()> before) { beforeStart_ = std::move(before); }

    Q_INVOKABLE void openWindow();
    Q_INVOKABLE void closeWindow() { options_.setActive(false); }
    Q_INVOKABLE void addFiles(const QList<QUrl>& files);
    Q_INVOKABLE void removeItem(int id);
    Q_INVOKABLE void clear();
    Q_INVOKABLE void setOutputFolderUrl(const QUrl& folder);
    Q_INVOKABLE bool start();
    Q_INVOKABLE void cancel();

    void shutdown();

Q_SIGNALS:
    void itemsChanged();
    void outputFolderChanged();
    void stateChanged();

private:
    enum class State { Reading, Ready, Waiting, Working, Done, Failed };
    struct Item {
        int id = 0;
        QString path;
        State state = State::Reading;
        core::MediaAsset asset;
        std::uint64_t bytes = 0;
        export_engine::ExportSource source;
        double progress = 0.0;
        QString text; // Result or problem
        QString outputPath;
        bool readable = false;
    };

    [[nodiscard]] Item* find(int id);
    [[nodiscard]] bool copies(const Item& item) const;
    [[nodiscard]] QString planOf(const Item& item) const;
    void runNext();
    void finish(const QString& message);
    void say(const QString& message);
    void updateSource();

    ExportOptionsModel options_{QStringLiteral("Same as original"), true};
    export_engine::ExportOptions lastOptions_; // That the results belong to
    std::vector<Item> items_;
    int nextId_ = 1;
    bool keepQuality_ = false;
    bool converting_ = false;
    bool shutDown_ = false;
    QString outputFolder_;
    QString message_;
    std::function<bool()> otherJob_;
    std::function<void()> beforeStart_;
    std::stop_source reading_;
    std::stop_source working_;
    QThreadPool reader_; // Single thread
    QThreadPool worker_; // Single thread
};

} // namespace cutpro::app
