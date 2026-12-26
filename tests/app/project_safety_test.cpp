#include "app_workspace.h"

#include <cutpro/core/commands/sequence_settings_commands.h>

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

std::string readBytes(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
}

QString toQStr(const fs::path& p) {
    return QString::fromStdU16String(p.u16string());
}

void pumpMs(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
}

bool pumpUntil(const std::function<bool()>& pred, int timeoutMs = 5000) {
    QElapsedTimer t;
    t.start();
    while (!pred() && t.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    return pred();
}

void makeDirtyEdit(ProjectController& pc, int coverFrame) {
    core::SequenceSettingsPatch patch;
    patch.updateCoverFrame = true;
    patch.coverFrameTimestamp = core::RationalTime{coverFrame, core::kRate30};
    ASSERT_TRUE(pc.executeCommand(std::make_unique<core::ModifySequenceSettingsCommand>(
        pc.activeSequenceId(),
        std::move(patch),
        std::string{},
        "Safety Test Edit")));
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

TEST(ProjectSafetyTest, OldRecoveryFileSurvivesNewOpenTemplateAndUnrelatedSaveUntilRecoveredOrDiscarded) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const fs::path root = tmp.path().toStdWString();
    const fs::path appData = root / "app";

    std::string originalRecoveryBytes;
    fs::path recPath;

    // Session 1: make unsaved edit and autosave into recovery_latest.cutpro
    {
        AppWorkspace ws1(appData);
        ws1.project()->setProjectName(QStringLiteral("Old Crashed Session"));
        makeDirtyEdit(*ws1.project(), 45);
        ASSERT_TRUE(ws1.project()->isDirty());
        ws1.project()->triggerAutosave(true);
        recPath = ws1.project()->autosaveFilePath();
        ASSERT_TRUE(fs::exists(recPath));
        originalRecoveryBytes = readBytes(recPath);
        ASSERT_FALSE(originalRecoveryBytes.empty());
        ws1.shutdown();
    }

    // Session 2: relaunch with old unresolved recovery file waiting on banner
    {
        AppWorkspace ws2(appData);
        ProjectController* pc = ws2.project();
        EXPECT_TRUE(pc->hasRecoveryAvailable());

        // New edit + autosave MUST write to session_latest.cutpro and NEVER touch recovery_latest.cutpro
        pc->setProjectName(QStringLiteral("Different New Session"));
        makeDirtyEdit(*pc, 90);
        pc->triggerAutosave(true);
        EXPECT_TRUE(fs::exists(pc->sessionAutosaveBackupPath(0)));
        EXPECT_EQ(readBytes(recPath), originalRecoveryBytes);
        EXPECT_TRUE(pc->hasRecoveryAvailable());

        // New Project MUST NOT delete recovery_latest.cutpro
        pc->newProject(QStringLiteral("Brand New"));
        EXPECT_TRUE(fs::exists(recPath));
        EXPECT_EQ(readBytes(recPath), originalRecoveryBytes);
        EXPECT_TRUE(pc->hasRecoveryAvailable());

        // Saving this unrelated project MUST NOT delete the old unresolved recovery file
        const fs::path unrelated = root / "unrelated.cutpro";
        ASSERT_TRUE(pc->saveProjectAsPath(toQStr(unrelated)));
        EXPECT_TRUE(fs::exists(recPath));
        EXPECT_EQ(readBytes(recPath), originalRecoveryBytes);
        EXPECT_TRUE(pc->hasRecoveryAvailable());
        EXPECT_FALSE(fs::exists(pc->sessionAutosaveBackupPath(0)));

        // Template load MUST NOT delete the old unresolved recovery file
        core::Project tmplProj;
        tmplProj.schemaVersion = 1;
        tmplProj.name = "Template Project";
        pc->loadInstantiatedProject(std::move(tmplProj), QStringLiteral("Applied template"));
        EXPECT_TRUE(fs::exists(recPath));
        EXPECT_EQ(readBytes(recPath), originalRecoveryBytes);

        // Opening another project MUST NOT delete the old unresolved recovery file
        ASSERT_TRUE(pc->openProjectPath(toQStr(unrelated)));
        EXPECT_TRUE(fs::exists(recPath));
        EXPECT_EQ(readBytes(recPath), originalRecoveryBytes);
        EXPECT_TRUE(pc->hasRecoveryAvailable());

        // Recovering MUST mark project dirty and KEEP the recovery file until saved!
        ASSERT_TRUE(pc->recoverFromAutosave());
        EXPECT_EQ(pc->projectName(), QStringLiteral("Old Crashed Session"));
        EXPECT_TRUE(pc->isDirty());
        EXPECT_TRUE(fs::exists(recPath));
        EXPECT_EQ(readBytes(recPath), originalRecoveryBytes);
        EXPECT_FALSE(pc->hasRecoveryAvailable()); // Banner hides once recovered into active editor

        // Saving the recovered session clears dirty AND now removes recovery_latest.cutpro
        const fs::path recoveredOut = root / "recovered.cutpro";
        ASSERT_TRUE(pc->saveProjectAsPath(toQStr(recoveredOut)));
        EXPECT_FALSE(pc->isDirty());
        EXPECT_FALSE(fs::exists(recPath));
        EXPECT_FALSE(pc->hasRecoveryAvailable());

        ws2.shutdown();
    }
}

TEST(ProjectSafetyTest, ExplicitDiscardRemovesRecoveryFiles) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const fs::path root = tmp.path().toStdWString();
    const fs::path appData = root / "app";

    fs::path recPath;
    {
        AppWorkspace ws1(appData);
        makeDirtyEdit(*ws1.project(), 15);
        ws1.project()->triggerAutosave(true);
        recPath = ws1.project()->autosaveFilePath();
        ASSERT_TRUE(fs::exists(recPath));
        ws1.shutdown();
    }

    AppWorkspace ws2(appData);
    ASSERT_TRUE(ws2.project()->hasRecoveryAvailable());
    ws2.project()->discardRecovery();
    EXPECT_FALSE(ws2.project()->hasRecoveryAvailable());
    EXPECT_FALSE(fs::exists(recPath));
    ws2.shutdown();
}

TEST(ProjectSafetyTest, AsyncOpenAndSaveKeepAtomicityAndHandleFailuresWithoutDataLoss) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const fs::path root = tmp.path().toStdWString();

    AppWorkspace ws(root / "app");
    ProjectController* pc = ws.project();

    QString lastOp;
    bool lastOk = false;
    QString lastErr;
    int doneCount = 0;
    int busySeenCount = 0;
    QObject::connect(pc, &ProjectController::fileIoStateChanged, [&]() {
        if (pc->isFileIoBusy()) {
            ++busySeenCount;
        }
    });
    QObject::connect(pc, &ProjectController::fileIoFinished,
                     [&](const QString& op, bool ok, const QString& err) {
                         lastOp = op;
                         lastOk = ok;
                         lastErr = err;
                         ++doneCount;
                     });

    pc->setProjectName(QStringLiteral("Async Project"));
    makeDirtyEdit(*pc, 30);
    pc->triggerAutosave(true);
    const fs::path recPath = pc->autosaveFilePath();
    ASSERT_TRUE(fs::exists(recPath));

    const fs::path savePath = root / "saved_async.cutpro";
    ASSERT_TRUE(pc->saveProjectAsAsync(toQStr(savePath)));
    EXPECT_TRUE(pc->isFileIoBusy());
    EXPECT_FALSE(pc->saveProjectAsAsync(toQStr(savePath))); // Rejects concurrent op cleanly
    ASSERT_TRUE(pumpUntil([&]() { return doneCount == 1; }));
    EXPECT_FALSE(pc->isFileIoBusy());
    EXPECT_GT(busySeenCount, 0);
    EXPECT_EQ(lastOp, QStringLiteral("save"));
    EXPECT_TRUE(lastOk) << lastErr.toStdString();
    EXPECT_FALSE(pc->isDirty());
    EXPECT_EQ(pc->currentFilePath(), toQStr(savePath));
    EXPECT_TRUE(fs::exists(savePath));
    EXPECT_FALSE(fs::exists(recPath));

    // Dirty edit + failing async save MUST NOT clear dirty, change current path, or fail silently
    makeDirtyEdit(*pc, 60);
    pc->triggerAutosave(true);
    ASSERT_TRUE(fs::exists(recPath));
    const fs::path badPath(L"Z:\\cutpro_invalid_drive_xyz\\cannot_save.cutpro");
    ASSERT_TRUE(pc->saveProjectAsAsync(toQStr(badPath)));
    ASSERT_TRUE(pumpUntil([&]() { return doneCount == 2; }));
    EXPECT_EQ(lastOp, QStringLiteral("save"));
    EXPECT_FALSE(lastOk);
    EXPECT_FALSE(lastErr.isEmpty());
    EXPECT_TRUE(pc->isDirty());
    EXPECT_EQ(pc->currentFilePath(), toQStr(savePath));
    EXPECT_TRUE(fs::exists(recPath));

    // Failing async open leaves current project completely untouched
    ASSERT_TRUE(pc->openProjectAsync(toQStr(root / "missing_file_xyz.cutpro")));
    ASSERT_TRUE(pumpUntil([&]() { return doneCount == 3; }));
    EXPECT_EQ(lastOp, QStringLiteral("open"));
    EXPECT_FALSE(lastOk);
    EXPECT_EQ(pc->projectName(), QStringLiteral("Async Project"));
    EXPECT_TRUE(pc->isDirty());

    // Valid async open succeeds and clears dirty
    ASSERT_TRUE(pc->openProjectAsync(toQStr(savePath)));
    ASSERT_TRUE(pumpUntil([&]() { return doneCount == 4; }));
    EXPECT_EQ(lastOp, QStringLiteral("open"));
    EXPECT_TRUE(lastOk);
    EXPECT_FALSE(pc->isDirty());
    EXPECT_EQ(pc->projectName(), QStringLiteral("Async Project"));

    ws.shutdown();
}

TEST(ProjectSafetyTest, UnsavedPromptScreenshotsAndProgressBannerRenderCleanly) {
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QTemporaryDir qmlDir;
    ASSERT_TRUE(qmlDir.isValid());
    const QString srcMod =
        QString::fromUtf8(CUTPRO_QML_IMPORT_DIR) + QStringLiteral("/CutPro/App");
    const QString dstMod = qmlDir.path() + QStringLiteral("/CutPro/App");
    QDir().mkpath(dstMod);
    copyDirRecursive(srcMod + QStringLiteral("/qml"), dstMod + QStringLiteral("/qml"));
    QFile::copy(srcMod + QStringLiteral("/qmldir"), dstMod + QStringLiteral("/qmldir"));
    stripQmlDirPrefer(dstMod + QStringLiteral("/qmldir"));

    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    AppWorkspace ws(tmp.path().toStdWString());
    ws.project()->setProjectName(QStringLiteral("Summer Edit"));
    makeDirtyEdit(*ws.project(), 20);

    QQmlApplicationEngine engine;
    engine.addImportPath(qmlDir.path());

    const QString qml = QStringLiteral(R"QML(
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

Window {
    id: win
    required property var workspace
    width: 900
    height: 460
    visible: true
    color: Theme.bgCanvas

    function openPrompt() { dlg.open() }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            objectName: "progressBanner"
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            color: Theme.accentSubtle
            border.color: Theme.accentBorder
            border.width: 1
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 10
                Rectangle {
                    implicitWidth: 92
                    implicitHeight: 4
                    radius: 2
                    color: Theme.bgRecessed
                    Rectangle { x: 24; width: 34; height: 4; radius: 2; color: Theme.accent }
                }
                Text {
                    text: "Saving Summer Edit.cutpro..."
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                }
                Item { Layout.fillWidth: true }
            }
        }

        Item { Layout.fillWidth: true; Layout.fillHeight: true }
    }

    StudioDialog {
        id: dlg
        objectName: "unsavedDlg"
        title: "Save Changes?"
        iconName: "warning"
        subtitle: "Your project '" + win.workspace.project.projectName + "' has unsaved edits. Save before closing CutPro?"
        width: 470
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            StudioButton { text: "Cancel"; controlHeight: 30 }
            StudioButton { text: "Don't Save"; danger: true; controlHeight: 30 }
            StudioButton { text: "Save"; primary: true; controlHeight: 30 }
        }
    }
}
)QML");

    QQmlComponent comp(&engine);
    comp.setData(qml.toUtf8(), QUrl::fromLocalFile(qmlDir.path() + QStringLiteral("/safety_ui.qml")));
    ASSERT_TRUE(comp.isReady()) << comp.errorString().toStdString();

    QVariantMap props;
    props.insert(QStringLiteral("workspace"), QVariant::fromValue(&ws));
    std::unique_ptr<QQuickWindow> win(
        qobject_cast<QQuickWindow*>(comp.createWithInitialProperties(props)));
    ASSERT_NE(win, nullptr);
    QMetaObject::invokeMethod(win.get(), "openPrompt");
    pumpMs(140);

    const QString outDir = qEnvironmentVariable("CUTPRO_SAVE_SAFETY_DIR");
    if (!outDir.isEmpty()) {
        QDir().mkpath(outDir);
        EXPECT_TRUE(win->grabWindow().save(outDir + QStringLiteral("/unsaved_prompt_and_progress.png")));
    }

    win.reset();
    ws.shutdown();
}

} // namespace
} // namespace cutpro::app
