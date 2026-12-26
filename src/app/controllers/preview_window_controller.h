#pragma once

#include "support/json_settings_file.h"

#include <QObject>
#include <QRect>
#include <QString>
#include <QTimer>

#include <filesystem>
#include <vector>

namespace cutpro::app {

// Manages the pop-out dual-monitor preview window state and persists its monitor/geometry
// asynchronously in `<appData>/preview_window.json`. If the saved monitor is disconnected,
// placement falls back safely onto the primary screen.
class PreviewWindowController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool detached READ detached WRITE setDetached NOTIFY detachedChanged)
    Q_PROPERTY(QString screenName READ screenName NOTIFY placementChanged)
    Q_PROPERTY(int windowX READ windowX NOTIFY placementChanged)
    Q_PROPERTY(int windowY READ windowY NOTIFY placementChanged)
    Q_PROPERTY(int windowWidth READ windowWidth NOTIFY placementChanged)
    Q_PROPERTY(int windowHeight READ windowHeight NOTIFY placementChanged)
    Q_PROPERTY(bool windowMaximized READ windowMaximized NOTIFY placementChanged)
    Q_PROPERTY(bool windowFullScreen READ windowFullScreen WRITE setWindowFullScreen NOTIFY fullScreenChanged)

public:
    static constexpr int kDefaultWidth = 960;
    static constexpr int kDefaultHeight = 600;
    static constexpr int kMinWidth = 480;
    static constexpr int kMinHeight = 320;

    struct ScreenArea {
        QString name;
        QRect availableGeometry;
    };

    struct SavedGeometry {
        QString screenName;
        QRect rect;
        bool maximized = false;
        bool hasGeometry = false;
    };

    struct ResolvedPlacement {
        QString screenName;
        QRect rect;
        bool maximized = false;
        bool fellBackToPrimary = false;
    };

    explicit PreviewWindowController(const std::filesystem::path& appDataRoot,
                                     QObject* parent = nullptr);
    ~PreviewWindowController() override;

    // Pure geometry placement helper exposed for deterministic multi-monitor unit tests.
    [[nodiscard]] static ResolvedPlacement resolvePlacement(
        const SavedGeometry& saved,
        const std::vector<ScreenArea>& screens,
        const ScreenArea& primary);

    [[nodiscard]] bool detached() const noexcept { return detached_; }
    void setDetached(bool detached);

    [[nodiscard]] QString screenName() const noexcept { return resolved_.screenName; }
    [[nodiscard]] int windowX() const noexcept { return resolved_.rect.x(); }
    [[nodiscard]] int windowY() const noexcept { return resolved_.rect.y(); }
    [[nodiscard]] int windowWidth() const noexcept { return resolved_.rect.width(); }
    [[nodiscard]] int windowHeight() const noexcept { return resolved_.rect.height(); }
    [[nodiscard]] bool windowMaximized() const noexcept { return resolved_.maximized; }
    [[nodiscard]] bool windowFullScreen() const noexcept { return fullScreen_; }
    void setWindowFullScreen(bool fullScreen);

    Q_INVOKABLE void detach();
    Q_INVOKABLE void dock();
    Q_INVOKABLE void toggleDetached();
    Q_INVOKABLE void toggleFullScreen();
    Q_INVOKABLE void saveGeometry(const QString& screenName,
                                  int x,
                                  int y,
                                  int width,
                                  int height,
                                  bool maximized);
    Q_INVOKABLE void flushGeometry();

    void shutdown();

Q_SIGNALS:
    void detachedChanged();
    void placementChanged();
    void fullScreenChanged();

private:
    void applyResolvedFromCurrentScreens();
    void handleScreensChanged();
    void writeSavedToDisk();

    JsonSettingsFile file_;
    SavedGeometry saved_;
    ResolvedPlacement resolved_;
    QTimer saveDebounce_;
    bool pendingSave_ = false;
    bool detached_ = false;
    bool fullScreen_ = false;
    bool shutDown_ = false;
};

} // namespace cutpro::app
