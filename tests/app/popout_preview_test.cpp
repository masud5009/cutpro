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
#include <QKeyEvent>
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

TEST_F(PopoutPreviewTest, DoubleClickTextBoxEditsInlineOnViewport) {
    QTemporaryDir dataDir;
    ASSERT_TRUE(dataDir.isValid());
    auto workspace = std::make_unique<AppWorkspace>(std::filesystem::path(dataDir.path().toStdWString()));
    auto* tl = workspace->timeline();
    auto* insp = workspace->inspector();
    auto* proj = workspace->project();
    auto* pb = workspace->playback();

    ASSERT_TRUE(tl->addTextClip(QStringLiteral("Initial Title"), 0.0, 3.0));
    const QString textClipId = tl->selectedClipId();
    ASSERT_FALSE(textClipId.isEmpty());
    ASSERT_TRUE(tl->addTextClip(QStringLiteral("Other Title"), 4.0, 2.0));
    const QString otherClipId = tl->selectedClipId();
    ASSERT_FALSE(otherClipId.isEmpty());
    tl->selectClip(textClipId);
    pb->seekSeconds(0.5);
    EXPECT_EQ(insp->textContent(), QStringLiteral("Initial Title"));

    auto engine = std::make_unique<QQmlApplicationEngine>();
    engine->addImportPath(sSharedQmlDir_->path());

    const QString hostQml = QStringLiteral(R"(
import QtQuick
import QtQuick.Window
import CutPro.App

Window {
    id: host
    required property var workspace
    width: 960
    height: 600
    visible: true
    color: "#111318"

    ViewportPanel {
        objectName: "viewportPanel"
        anchors.fill: parent
        workspace: host.workspace
    }
}
)");

    const QString hostPath = sSharedQmlDir_->path() + QStringLiteral("/host_inline_text.qml");
    QFile hostFile(hostPath);
    ASSERT_TRUE(hostFile.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate));
    hostFile.write(hostQml.toUtf8());
    hostFile.close();

    QStringList qmlWarnings;
    QObject::connect(engine.get(), &QQmlEngine::warnings, engine.get(),
                     [&](const QList<QQmlError>& warnings) {
                         for (const auto& w : warnings) {
                             qmlWarnings.push_back(w.toString());
                         }
                     });

    engine->setInitialProperties({{QStringLiteral("workspace"), QVariant::fromValue(workspace.get())}});
    engine->load(QUrl::fromLocalFile(hostPath));
    ASSERT_FALSE(engine->rootObjects().isEmpty()) << qmlWarnings.join('\n').toStdString();

    std::unique_ptr<QQuickWindow> win(qobject_cast<QQuickWindow*>(engine->rootObjects().first()));
    ASSERT_NE(win, nullptr);
    pumpMs(120);

    auto* viewportPanel = win->findChild<QQuickItem*>(QStringLiteral("viewportPanel"));
    auto* inlineOverlay = win->findChild<QQuickItem*>(QStringLiteral("inlineTextOverlay"));
    auto* inlineEdit = win->findChild<QQuickItem*>(QStringLiteral("inlineTextEdit"));
    ASSERT_NE(viewportPanel, nullptr);
    ASSERT_NE(inlineOverlay, nullptr);
    ASSERT_NE(inlineEdit, nullptr);
    EXPECT_FALSE(inlineOverlay->isVisible());

    // Find the stage area dimensions (`gizmoCanvas` / `inlineTextOverlay` fills `stageContainer`)
    const double stageW = inlineOverlay->width();
    const double stageH = inlineOverlay->height();
    ASSERT_GT(stageW, 100.0);
    ASSERT_GT(stageH, 100.0);

    const QVariantMap gizmo = insp->computeViewportGizmo(stageW, stageH, 16.0);
    ASSERT_TRUE(gizmo.value(QStringLiteral("visible")).toBool());
    const double cx = 0.25 * (gizmo.value(QStringLiteral("tlX")).toDouble() +
                              gizmo.value(QStringLiteral("trX")).toDouble() +
                              gizmo.value(QStringLiteral("brX")).toDouble() +
                              gizmo.value(QStringLiteral("blX")).toDouble());
    const double cy = 0.25 * (gizmo.value(QStringLiteral("tlY")).toDouble() +
                              gizmo.value(QStringLiteral("trY")).toDouble() +
                              gizmo.value(QStringLiteral("brY")).toDouble() +
                              gizmo.value(QStringLiteral("blY")).toDouble());
    const QPointF boxCenter = inlineOverlay->mapToScene(QPointF(cx, cy));

    auto doubleClickAt = [&](const QPointF& pt) {
        sendMouse(*win, QEvent::MouseButtonPress, pt);
        sendMouse(*win, QEvent::MouseButtonRelease, pt, Qt::LeftButton, Qt::NoButton);
        sendMouse(*win, QEvent::MouseButtonPress, pt);
        sendMouse(*win, QEvent::MouseButtonDblClick, pt);
        sendMouse(*win, QEvent::MouseButtonRelease, pt, Qt::LeftButton, Qt::NoButton);
        pumpMs(40);
    };

    auto sendKey = [&](QEvent::Type type, int key, Qt::KeyboardModifiers mods,
                       const QString& text = {}) {
        QKeyEvent ev(type, key, mods, text);
        QCoreApplication::sendEvent(win.get(), &ev);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 16);
    };

    // Double-clicking outside the text box does not open inline editing.
    doubleClickAt(inlineOverlay->mapToScene(QPointF(12.0, 12.0)));
    EXPECT_FALSE(inlineOverlay->isVisible());

    // Re-select and double-click directly on the text box center.
    tl->selectClip(textClipId);
    pumpMs(40);
    doubleClickAt(boxCenter);
    ASSERT_TRUE(inlineOverlay->isVisible());
    EXPECT_TRUE(inlineEdit->property("activeFocus").toBool());
    EXPECT_EQ(inlineEdit->property("text").toString(), QStringLiteral("Initial Title"));

    const QString outDir = qEnvironmentVariable("CUTPRO_SAVE_POPOUT_DIR");
    if (!outDir.isEmpty()) {
        QDir().mkpath(outDir);
        pumpMs(80);
        EXPECT_TRUE(win->grabWindow().save(outDir + QStringLiteral("/inline_text_editor.png")));
    }

    // Type replacement text with a newline (selected text is replaced immediately).
    sendKey(QEvent::KeyPress, Qt::Key_H, Qt::NoModifier, QStringLiteral("H"));
    sendKey(QEvent::KeyRelease, Qt::Key_H, Qt::NoModifier, QStringLiteral("H"));
    sendKey(QEvent::KeyPress, Qt::Key_I, Qt::NoModifier, QStringLiteral("i"));
    sendKey(QEvent::KeyRelease, Qt::Key_I, Qt::NoModifier, QStringLiteral("i"));
    sendKey(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
    sendKey(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
    sendKey(QEvent::KeyPress, Qt::Key_B, Qt::NoModifier, QStringLiteral("B"));
    sendKey(QEvent::KeyRelease, Qt::Key_B, Qt::NoModifier, QStringLiteral("B"));
    sendKey(QEvent::KeyPress, Qt::Key_D, Qt::NoModifier, QStringLiteral("d"));
    sendKey(QEvent::KeyRelease, Qt::Key_D, Qt::NoModifier, QStringLiteral("d"));
    pumpMs(40);
    EXPECT_EQ(insp->textContent(), QStringLiteral("Hi\nBd"));

    // Escape finishes editing and keeps the updated text.
    sendKey(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    sendKey(QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier);
    pumpMs(40);
    EXPECT_FALSE(inlineOverlay->isVisible());
    EXPECT_FALSE(inlineEdit->property("activeFocus").toBool());
    EXPECT_EQ(insp->textContent(), QStringLiteral("Hi\nBd"));

    // One undo reverts the inline edit cleanly.
    proj->undo();
    pumpMs(40);
    EXPECT_EQ(insp->textContent(), QStringLiteral("Initial Title"));

    // Clicking outside the box while editing closes it.
    doubleClickAt(boxCenter);
    ASSERT_TRUE(inlineOverlay->isVisible());
    const QPointF outsidePt = inlineOverlay->mapToScene(QPointF(12.0, 12.0));
    sendMouse(*win, QEvent::MouseButtonPress, outsidePt);
    sendMouse(*win, QEvent::MouseButtonRelease, outsidePt, Qt::LeftButton, Qt::NoButton);
    pumpMs(40);
    EXPECT_FALSE(inlineOverlay->isVisible());

    // Selecting another clip while editing closes it.
    doubleClickAt(boxCenter);
    ASSERT_TRUE(inlineOverlay->isVisible());
    tl->selectClip(otherClipId);
    pumpMs(40);
    EXPECT_FALSE(inlineOverlay->isVisible());

    EXPECT_TRUE(qmlWarnings.isEmpty()) << qmlWarnings.join('\n').toStdString();

    win.reset();
    engine.reset();
    workspace->shutdown();
}

} // namespace
} // namespace cutpro::app
