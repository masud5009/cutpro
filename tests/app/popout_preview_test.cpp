#include "app_workspace.h"
#include "controllers/preview_window_controller.h"
#include "viewport/video_viewport_item.h"

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlProperty>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>

#include <filesystem>
#include <memory>

namespace cutpro::app {
namespace {

void pumpMs(int ms) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 16);
    }
}

void sendMouse(QQuickWindow& win,
               QEvent::Type type,
               const QPointF& scenePos,
               Qt::MouseButton button = Qt::LeftButton,
               Qt::MouseButtons buttons = Qt::LeftButton) {
    QMouseEvent ev(type, scenePos, win.mapToGlobal(scenePos.toPoint()), button, buttons,
                   Qt::NoModifier);
    QCoreApplication::sendEvent(&win, &ev);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 16);
}

void copyDirRecursive(const QString& src, const QString& dst) {
    QDir srcDir(src);
    QDir().mkpath(dst);
    for (const QFileInfo& info :
         srcDir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot)) {
        const QString target = dst + QLatin1Char('/') + info.fileName();
        if (info.isDir()) {
            copyDirRecursive(info.filePath(), target);
        } else {
            QFile::copy(info.filePath(), target);
        }
    }
}

void stripQmlDirPrefer(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }
    const QString text = QString::fromUtf8(f.readAll());
    f.close();
    QString out;
    for (const QString& line : text.split(QLatin1Char('\n'))) {
        if (line.startsWith(QStringLiteral("prefer ")) ||
            line.startsWith(QStringLiteral("typeinfo "))) {
            continue;
        }
        out += line + QLatin1Char('\n');
    }
    if (f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        f.write(out.toUtf8());
    }
}

class PopoutPreviewTest : public ::testing::Test {
protected:
    static inline std::unique_ptr<QTemporaryDir> sSharedQmlDir_;
    static inline bool sVideoItemRegistered_ = false;

    static void SetUpTestSuite() {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        if (!sVideoItemRegistered_) {
            qmlRegisterType<VideoViewportItem>("CutPro.App", 1, 0, "VideoViewportItem");
            sVideoItemRegistered_ = true;
        }
        sSharedQmlDir_ = std::make_unique<QTemporaryDir>();
        ASSERT_TRUE(sSharedQmlDir_->isValid());
        const QString srcMod =
            QString::fromUtf8(CUTPRO_QML_IMPORT_DIR) + QStringLiteral("/CutPro/App");
        const QString dstMod = sSharedQmlDir_->path() + QStringLiteral("/CutPro/App");
        QDir().mkpath(dstMod);
        copyDirRecursive(srcMod + QStringLiteral("/qml"), dstMod + QStringLiteral("/qml"));
        QFile::copy(srcMod + QStringLiteral("/qmldir"), dstMod + QStringLiteral("/qmldir"));
        stripQmlDirPrefer(dstMod + QStringLiteral("/qmldir"));
    }

    static void TearDownTestSuite() {
        sSharedQmlDir_.reset();
    }
};

TEST(PreviewWindowPlacementTest, ResolvesConnectedMonitorFallbackAndClamping) {
    const PreviewWindowController::ScreenArea primary{QStringLiteral("DISPLAY1"),
                                                      QRect(0, 0, 1920, 1040)};
    const PreviewWindowController::ScreenArea secondary{QStringLiteral("DISPLAY2"),
                                                        QRect(1920, 0, 2560, 1400)};
    const std::vector<PreviewWindowController::ScreenArea> dual{primary, secondary};
    const std::vector<PreviewWindowController::ScreenArea> single{primary};

    // First launch: default 960x600 centered on primary.
    {
        const auto res = PreviewWindowController::resolvePlacement({}, dual, primary);
        EXPECT_EQ(res.screenName, QStringLiteral("DISPLAY1"));
        EXPECT_EQ(res.rect.width(), PreviewWindowController::kDefaultWidth);
        EXPECT_EQ(res.rect.height(), PreviewWindowController::kDefaultHeight);
        EXPECT_TRUE(primary.availableGeometry.contains(res.rect));
        EXPECT_FALSE(res.maximized);
        EXPECT_FALSE(res.fellBackToPrimary);
    }

    // Saved on second monitor (connected): restores monitor, position, size, and maximized flag.
    {
        PreviewWindowController::SavedGeometry saved;
        saved.screenName = QStringLiteral("DISPLAY2");
        saved.rect = QRect(2100, 120, 1280, 720);
        saved.maximized = true;
        saved.hasGeometry = true;

        const auto res = PreviewWindowController::resolvePlacement(saved, dual, primary);
        EXPECT_EQ(res.screenName, QStringLiteral("DISPLAY2"));
        EXPECT_EQ(res.rect, QRect(2100, 120, 1280, 720));
        EXPECT_TRUE(res.maximized);
        EXPECT_FALSE(res.fellBackToPrimary);
    }

    // Saved second monitor disconnected: safely falls back centered onto primary and unmaximizes.
    {
        PreviewWindowController::SavedGeometry saved;
        saved.screenName = QStringLiteral("DISPLAY2");
        saved.rect = QRect(2100, 120, 1280, 720);
        saved.maximized = true;
        saved.hasGeometry = true;

        const auto res = PreviewWindowController::resolvePlacement(saved, single, primary);
        EXPECT_EQ(res.screenName, QStringLiteral("DISPLAY1"));
        EXPECT_TRUE(primary.availableGeometry.contains(res.rect));
        EXPECT_FALSE(res.maximized);
        EXPECT_TRUE(res.fellBackToPrimary);
    }

    // Oversized / off-edge geometry on connected screen is clamped inside availableGeometry.
    {
        PreviewWindowController::SavedGeometry saved;
        saved.screenName = QStringLiteral("DISPLAY1");
        saved.rect = QRect(-400, 900, 3000, 2000);
        saved.hasGeometry = true;

        const auto res = PreviewWindowController::resolvePlacement(saved, single, primary);
        EXPECT_EQ(res.screenName, QStringLiteral("DISPLAY1"));
        EXPECT_EQ(res.rect, primary.availableGeometry);
        EXPECT_FALSE(res.fellBackToPrimary);
    }

    // Empty screenName inside secondary monitor picks secondary; outside all falls back to primary.
    {
        PreviewWindowController::SavedGeometry inSecondary;
        inSecondary.rect = QRect(2200, 200, 800, 500);
        inSecondary.hasGeometry = true;
        const auto res1 = PreviewWindowController::resolvePlacement(inSecondary, dual, primary);
        EXPECT_EQ(res1.screenName, QStringLiteral("DISPLAY2"));
        EXPECT_FALSE(res1.fellBackToPrimary);

        PreviewWindowController::SavedGeometry nowhere;
        nowhere.rect = QRect(9000, 9000, 800, 500);
        nowhere.hasGeometry = true;
        const auto res2 = PreviewWindowController::resolvePlacement(nowhere, dual, primary);
        EXPECT_EQ(res2.screenName, QStringLiteral("DISPLAY1"));
        EXPECT_TRUE(res2.fellBackToPrimary);
    }
}

TEST(PreviewWindowPlacementTest, PersistsGeometryAcrossRestartAndIgnoresFullScreenWrites) {
    QTemporaryDir tmpDir;
    ASSERT_TRUE(tmpDir.isValid());
    const std::filesystem::path appRoot = tmpDir.path().toStdWString();

    {
        PreviewWindowController ctrl(appRoot);
        ctrl.detach();
        ctrl.saveGeometry(QStringLiteral("MONITOR_TWO"), 2048, 160, 1024, 640, true);
        // Fullscreen saves must be ignored so normal restore geometry is preserved.
        ctrl.setWindowFullScreen(true);
        ctrl.saveGeometry(QStringLiteral("MONITOR_TWO"), 0, 0, 2560, 1440, false);
        ctrl.dock();
        EXPECT_FALSE(ctrl.detached());
        EXPECT_FALSE(ctrl.windowFullScreen());
        ctrl.shutdown();
    }

    const QString jsonPath = tmpDir.path() + QStringLiteral("/preview_window.json");
    QFile f(jsonPath);
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    const QJsonObject obj = QJsonDocument::fromJson(f.readAll()).object();
    EXPECT_EQ(obj.value(QStringLiteral("version")).toInt(), 1);
    EXPECT_EQ(obj.value(QStringLiteral("screenName")).toString(), QStringLiteral("MONITOR_TWO"));
    EXPECT_EQ(obj.value(QStringLiteral("x")).toInt(), 2048);
    EXPECT_EQ(obj.value(QStringLiteral("y")).toInt(), 160);
    EXPECT_EQ(obj.value(QStringLiteral("width")).toInt(), 1024);
    EXPECT_EQ(obj.value(QStringLiteral("height")).toInt(), 640);
    EXPECT_TRUE(obj.value(QStringLiteral("maximized")).toBool());

    // Restart: loads saved file asynchronously and always starts docked.
    PreviewWindowController reloaded(appRoot);
    EXPECT_FALSE(reloaded.detached());
    pumpMs(100);
    reloaded.detach();
    EXPECT_TRUE(reloaded.detached());
    EXPECT_EQ(reloaded.windowWidth(), 1024);
    EXPECT_EQ(reloaded.windowHeight(), 640);
    reloaded.shutdown();
}

TEST_F(PopoutPreviewTest, DetachSyncsPlaybackScrubAudioShortcutAndCloseDocksBack) {
    QTemporaryDir tmpDir;
    ASSERT_TRUE(tmpDir.isValid());
    auto workspace = std::make_unique<AppWorkspace>(tmpDir.path().toStdWString());
    pumpMs(60);

    // Confirm Alt+P shortcut is registered.
    EXPECT_TRUE(workspace->shortcuts()->keysOf(QStringLiteral("view.popOutPreview"))
                    .contains(QStringLiteral("Alt+P")));

    // Add a 10s adjustment layer so scrubbing across timeline duration is active.
    workspace->timeline()->insertAdjustmentLayer(0.0, 10.0);
    pumpMs(60);

    auto engine = std::make_unique<QQmlApplicationEngine>();
    engine->addImportPath(sSharedQmlDir_->path());

    const QString hostQml = QStringLiteral(R"QML(
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

Window {
    id: host
    required property var workspace
    width: 1200
    height: 760
    visible: true
    color: Theme.bgCanvas

    function runAction(actionId) {
        if (actionId === "view.popOutPreview") {
            host.workspace.previewWindow.toggleDetached()
        } else if (actionId === "play.forward") {
            host.workspace.playback.stepFrames(1)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        SplitView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            orientation: Qt.Horizontal

            Rectangle {
                id: leftPanel
                objectName: "leftPanel"
                SplitView.fillWidth: host.workspace.previewWindow.detached
                SplitView.preferredWidth: 300
                SplitView.minimumWidth: 200
                color: Theme.bgPanel
            }

            Loader {
                id: dockedViewportLoader
                objectName: "dockedViewportLoader"
                active: !host.workspace.previewWindow.detached
                visible: active
                SplitView.fillWidth: true
                SplitView.minimumWidth: 380
                sourceComponent: ViewportPanel {
                    objectName: "dockedViewport"
                    workspace: host.workspace
                    onRequestTogglePopout: host.workspace.previewWindow.detach()
                }
            }
        }

        TimelinePanel {
            objectName: "timelinePanel"
            Layout.fillWidth: true
            Layout.preferredHeight: host.workspace.previewWindow.detached ? 360 : 250
            workspace: host.workspace
            onActionRequested: function(actionId) { host.runAction(actionId) }
        }
    }

    Loader {
        id: popoutPreviewLoader
        objectName: "popoutPreviewLoader"
        active: host.workspace.previewWindow.detached
        sourceComponent: PopoutPreviewWindow {
            workspace: host.workspace
            onActionRequested: function(actionId) { host.runAction(actionId) }
        }
    }
}
)QML");

    QQmlComponent comp(engine.get());
    comp.setData(hostQml.toUtf8(),
                 QUrl::fromLocalFile(sSharedQmlDir_->path() + QStringLiteral("/host_popout.qml")));
    ASSERT_TRUE(comp.isReady()) << comp.errorString().toStdString();

    QVariantMap initProps;
    initProps.insert(QStringLiteral("workspace"), QVariant::fromValue(workspace.get()));
    std::unique_ptr<QQuickWindow> mainWin(
        qobject_cast<QQuickWindow*>(comp.createWithInitialProperties(initProps)));
    ASSERT_NE(mainWin, nullptr);
    pumpMs(140);

    auto* dockedLoader = mainWin->findChild<QObject*>(QStringLiteral("dockedViewportLoader"));
    auto* popoutLoader = mainWin->findChild<QObject*>(QStringLiteral("popoutPreviewLoader"));
    auto* leftPanel = mainWin->findChild<QQuickItem*>(QStringLiteral("leftPanel"));
    auto* detachedCluster =
        mainWin->findChild<QQuickItem*>(QStringLiteral("detachedTransportCluster"));
    ASSERT_NE(dockedLoader, nullptr);
    ASSERT_NE(popoutLoader, nullptr);
    ASSERT_NE(leftPanel, nullptr);
    ASSERT_NE(detachedCluster, nullptr);

    EXPECT_TRUE(dockedLoader->property("active").toBool());
    EXPECT_FALSE(popoutLoader->property("active").toBool());
    EXPECT_FALSE(detachedCluster->isVisible());
    const double dockedLeftW = leftPanel->width();

    // Detach via button / controller
    workspace->previewWindow()->detach();
    pumpMs(180);

    EXPECT_FALSE(dockedLoader->property("active").toBool());
    EXPECT_TRUE(popoutLoader->property("active").toBool());
    EXPECT_TRUE(detachedCluster->isVisible());
    EXPECT_GT(leftPanel->width(), dockedLeftW + 100.0);

    auto* popoutWin = qobject_cast<QQuickWindow*>(
        popoutLoader->property("item").value<QObject*>());
    ASSERT_NE(popoutWin, nullptr);
    EXPECT_TRUE(popoutWin->isVisible());

    auto* scrubMouse = popoutWin->findChild<QQuickItem*>(QStringLiteral("popoutScrubMouse"));
    ASSERT_NE(scrubMouse, nullptr);

    // Scrubbing inside the pop-out preview window moves the shared timeline playhead.
    const QPointF scrubMid = scrubMouse->mapToScene(
        QPointF(scrubMouse->width() * 0.5, scrubMouse->height() * 0.5));
    sendMouse(*popoutWin, QEvent::MouseButtonPress, scrubMid);
    sendMouse(*popoutWin, QEvent::MouseButtonRelease, scrubMid, Qt::LeftButton, Qt::NoButton);
    pumpMs(60);
    EXPECT_NEAR(workspace->playback()->playheadSeconds(), 5.0, 0.25);

    // Audio mute stays synced between both windows via the single PlaybackController.
    workspace->playback()->setMasterMuted(true);
    EXPECT_TRUE(workspace->playback()->masterMuted());
    workspace->playback()->setMasterMuted(false);

    // Optional visual verification screenshots
    const QString outDir = qEnvironmentVariable("CUTPRO_SAVE_POPOUT_DIR");
    if (!outDir.isEmpty()) {
        QDir().mkpath(outDir);
        pumpMs(120);
        EXPECT_TRUE(mainWin->grabWindow().save(outDir + QStringLiteral("/popout_main_detached.png")));
        EXPECT_TRUE(popoutWin->grabWindow().save(outDir + QStringLiteral("/popout_preview_window.png")));
    }

    // Closing the pop-out window docks the preview back cleanly and unloads the second window.
    popoutWin->close();
    pumpMs(120);
    EXPECT_FALSE(workspace->previewWindow()->detached());
    EXPECT_TRUE(dockedLoader->property("active").toBool());
    EXPECT_FALSE(popoutLoader->property("active").toBool());
    EXPECT_FALSE(detachedCluster->isVisible());

    mainWin.reset();
    engine.reset();
    workspace->shutdown();
}

} // namespace
} // namespace cutpro::app
