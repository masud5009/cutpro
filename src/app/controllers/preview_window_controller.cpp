#include "controllers/preview_window_controller.h"

#include <QGuiApplication>
#include <QJsonObject>
#include <QScreen>

#include <algorithm>

namespace cutpro::app {

namespace {

[[nodiscard]] QRect clampCenteredRect(const QRect& avail, int desiredW, int desiredH) {
    const int safeAvailW = std::max(1, avail.width());
    const int safeAvailH = std::max(1, avail.height());
    const int minW = std::min(PreviewWindowController::kMinWidth, safeAvailW);
    const int minH = std::min(PreviewWindowController::kMinHeight, safeAvailH);
    const int w = std::clamp(desiredW > 0 ? desiredW : PreviewWindowController::kDefaultWidth,
                             minW, safeAvailW);
    const int h = std::clamp(desiredH > 0 ? desiredH : PreviewWindowController::kDefaultHeight,
                             minH, safeAvailH);
    const int x = avail.left() + (safeAvailW - w) / 2;
    const int y = avail.top() + (safeAvailH - h) / 2;
    return QRect(x, y, w, h);
}

[[nodiscard]] QRect clampRectToArea(const QRect& avail, const QRect& rect) {
    const int safeAvailW = std::max(1, avail.width());
    const int safeAvailH = std::max(1, avail.height());
    const int minW = std::min(PreviewWindowController::kMinWidth, safeAvailW);
    const int minH = std::min(PreviewWindowController::kMinHeight, safeAvailH);
    const int w = std::clamp(rect.width() > 0 ? rect.width() : PreviewWindowController::kDefaultWidth,
                             minW, safeAvailW);
    const int h = std::clamp(rect.height() > 0 ? rect.height() : PreviewWindowController::kDefaultHeight,
                             minH, safeAvailH);
    const int maxX = avail.left() + safeAvailW - w;
    const int maxY = avail.top() + safeAvailH - h;
    const int x = std::clamp(rect.x(), avail.left(), maxX);
    const int y = std::clamp(rect.y(), avail.top(), maxY);
    return QRect(x, y, w, h);
}

[[nodiscard]] const PreviewWindowController::ScreenArea* findScreenByName(
    const std::vector<PreviewWindowController::ScreenArea>& screens,
    const QString& name) {
    if (name.isEmpty()) {
        return nullptr;
    }
    for (const auto& s : screens) {
        if (s.name == name && s.availableGeometry.isValid()) {
            return &s;
        }
    }
    return nullptr;
}

[[nodiscard]] const PreviewWindowController::ScreenArea* findScreenContaining(
    const std::vector<PreviewWindowController::ScreenArea>& screens,
    const QPoint& pt) {
    for (const auto& s : screens) {
        if (s.availableGeometry.isValid() && s.availableGeometry.contains(pt)) {
            return &s;
        }
    }
    return nullptr;
}

} // namespace

PreviewWindowController::PreviewWindowController(const std::filesystem::path& appDataRoot,
                                                 QObject* parent)
    : QObject(parent),
      file_(appDataRoot / "preview_window.json") {
    resolved_.rect = QRect(100, 100, kDefaultWidth, kDefaultHeight);

    saveDebounce_.setSingleShot(true);
    saveDebounce_.setInterval(300);
    connect(&saveDebounce_, &QTimer::timeout, this, &PreviewWindowController::flushGeometry);

    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::screenRemoved, this, [this](QScreen*) {
            if (!shutDown_) {
                QTimer::singleShot(0, this, &PreviewWindowController::handleScreensChanged);
            }
        });
        connect(app, &QGuiApplication::primaryScreenChanged, this, [this](QScreen*) {
            if (!shutDown_) {
                QTimer::singleShot(0, this, &PreviewWindowController::handleScreensChanged);
            }
        });
    }

    file_.load([this](const QJsonObject& obj) {
        if (shutDown_ || obj.isEmpty()) {
            return;
        }
        const int w = obj.value(QStringLiteral("width")).toInt(0);
        const int h = obj.value(QStringLiteral("height")).toInt(0);
        const int x = obj.value(QStringLiteral("x")).toInt(0);
        const int y = obj.value(QStringLiteral("y")).toInt(0);
        const QString screen = obj.value(QStringLiteral("screenName")).toString();
        const bool maxState = obj.value(QStringLiteral("maximized")).toBool(false);

        if (w > 0 && h > 0) {
            saved_.screenName = screen;
            saved_.rect = QRect(x, y, w, h);
            saved_.maximized = maxState;
            saved_.hasGeometry = true;
            if (!detached_) {
                applyResolvedFromCurrentScreens();
            }
        }
    });
}

PreviewWindowController::~PreviewWindowController() {
    shutdown();
}

PreviewWindowController::ResolvedPlacement PreviewWindowController::resolvePlacement(
    const SavedGeometry& saved,
    const std::vector<ScreenArea>& screens,
    const ScreenArea& primary) {
    ResolvedPlacement out;
    const QRect fallbackAvail = primary.availableGeometry.isValid()
                                    ? primary.availableGeometry
                                    : QRect(0, 0, 1280, 720);

    if (!saved.hasGeometry) {
        out.screenName = primary.name;
        out.rect = clampCenteredRect(fallbackAvail, kDefaultWidth, kDefaultHeight);
        out.maximized = false;
        out.fellBackToPrimary = false;
        return out;
    }

    if (!saved.screenName.isEmpty()) {
        if (const ScreenArea* target = findScreenByName(screens, saved.screenName)) {
            out.screenName = target->name;
            out.rect = clampRectToArea(target->availableGeometry, saved.rect);
            out.maximized = saved.maximized;
            out.fellBackToPrimary = false;
            return out;
        }
        // Saved monitor is disconnected: open safely centered on the primary screen.
        out.screenName = primary.name;
        out.rect = clampCenteredRect(fallbackAvail, saved.rect.width(), saved.rect.height());
        out.maximized = false;
        out.fellBackToPrimary = true;
        return out;
    }

    if (const ScreenArea* containing = findScreenContaining(screens, saved.rect.center())) {
        out.screenName = containing->name;
        out.rect = clampRectToArea(containing->availableGeometry, saved.rect);
        out.maximized = saved.maximized;
        out.fellBackToPrimary = false;
        return out;
    }

    out.screenName = primary.name;
    out.rect = clampCenteredRect(fallbackAvail, saved.rect.width(), saved.rect.height());
    out.maximized = false;
    out.fellBackToPrimary = true;
    return out;
}

void PreviewWindowController::setDetached(bool detached) {
    if (detached) {
        detach();
    } else {
        dock();
    }
}

void PreviewWindowController::detach() {
    if (shutDown_ || detached_) {
        return;
    }
    applyResolvedFromCurrentScreens();
    fullScreen_ = false;
    detached_ = true;
    Q_EMIT fullScreenChanged();
    Q_EMIT detachedChanged();
}

void PreviewWindowController::dock() {
    if (!detached_) {
        return;
    }
    flushGeometry();
    const bool wasFullScreen = fullScreen_;
    fullScreen_ = false;
    detached_ = false;
    if (wasFullScreen) {
        Q_EMIT fullScreenChanged();
    }
    Q_EMIT detachedChanged();
}

void PreviewWindowController::toggleDetached() {
    if (detached_) {
        dock();
    } else {
        detach();
    }
}

void PreviewWindowController::setWindowFullScreen(bool fullScreen) {
    const bool next = detached_ && fullScreen;
    if (fullScreen_ == next) {
        return;
    }
    fullScreen_ = next;
    Q_EMIT fullScreenChanged();
}

void PreviewWindowController::toggleFullScreen() {
    if (!detached_) {
        return;
    }
    setWindowFullScreen(!fullScreen_);
}

void PreviewWindowController::saveGeometry(const QString& screenName,
                                           int x,
                                           int y,
                                           int width,
                                           int height,
                                           bool maximized) {
    if (shutDown_ || fullScreen_) {
        return;
    }
    if (width < 200 || height < 150) {
        return;
    }
    if (!screenName.isEmpty()) {
        saved_.screenName = screenName;
    }
    if (!maximized) {
        saved_.rect = QRect(x, y, width, height);
    } else if (!saved_.hasGeometry) {
        saved_.rect = QRect(x, y, width, height);
    }
    saved_.maximized = maximized;
    saved_.hasGeometry = true;
    pendingSave_ = true;
    saveDebounce_.start();
}

void PreviewWindowController::flushGeometry() {
    saveDebounce_.stop();
    if (!pendingSave_) {
        return;
    }
    pendingSave_ = false;
    writeSavedToDisk();
}

void PreviewWindowController::writeSavedToDisk() {
    if (!saved_.hasGeometry) {
        return;
    }
    file_.save(QJsonObject{
        {QStringLiteral("version"), 1},
        {QStringLiteral("screenName"), saved_.screenName},
        {QStringLiteral("x"), saved_.rect.x()},
        {QStringLiteral("y"), saved_.rect.y()},
        {QStringLiteral("width"), saved_.rect.width()},
        {QStringLiteral("height"), saved_.rect.height()},
        {QStringLiteral("maximized"), saved_.maximized},
    });
}

void PreviewWindowController::applyResolvedFromCurrentScreens() {
    std::vector<ScreenArea> screens;
    ScreenArea primary;
    if (const QList<QScreen*> qtScreens = QGuiApplication::screens(); !qtScreens.isEmpty()) {
        screens.reserve(static_cast<std::size_t>(qtScreens.size()));
        for (QScreen* s : qtScreens) {
            if (s) {
                screens.push_back({s->name(), s->availableGeometry()});
            }
        }
    }
    if (QScreen* p = QGuiApplication::primaryScreen()) {
        primary = {p->name(), p->availableGeometry()};
    } else if (!screens.empty()) {
        primary = screens.front();
    } else {
        primary = {QString(), QRect(0, 0, 1280, 720)};
    }

    const ResolvedPlacement next = resolvePlacement(saved_, screens, primary);
    if (next.screenName != resolved_.screenName ||
        next.rect != resolved_.rect ||
        next.maximized != resolved_.maximized) {
        resolved_ = next;
        Q_EMIT placementChanged();
    }
}

void PreviewWindowController::handleScreensChanged() {
    if (!detached_) {
        return;
    }
    applyResolvedFromCurrentScreens();
}

void PreviewWindowController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    flushGeometry();
    file_.finish();
}

} // namespace cutpro::app
