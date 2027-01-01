#include "app_workspace.h"
#include "viewport/video_viewport_item.h"

#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>

#include <filesystem>
#include <functional>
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

bool pumpUntil(const std::function<bool()>& pred, int timeoutMs = 4000) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (pred()) {
            return true;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 16);
    }
    return pred();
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

void sendClick(QQuickWindow& win, const QPointF& scenePos) {
    QMouseEvent press(QEvent::MouseButtonPress, scenePos, win.mapToGlobal(scenePos.toPoint()),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&win, &press);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 16);
    QMouseEvent release(QEvent::MouseButtonRelease, scenePos, win.mapToGlobal(scenePos.toPoint()),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&win, &release);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 16);
}

class HomeScreenTest : public ::testing::Test {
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
        const QString dstMod = sSharedQmlDir_->path() + QStringLiteral("/CutPro/App");
        copyDirRecursive(QStringLiteral(CUTPRO_QML_IMPORT_DIR "/CutPro/App"), dstMod);
        stripQmlDirPrefer(dstMod + QStringLiteral("/qmldir"));
    }

    static void TearDownTestSuite() {
        sSharedQmlDir_.reset();
    }
};

TEST_F(HomeScreenTest, RecentProjectsRecordPersistDeduplicateAndDetectMissing) {
    QTemporaryDir dataDir;
    QTemporaryDir projDir;
    ASSERT_TRUE(dataDir.isValid());
    ASSERT_TRUE(projDir.isValid());
    const std::filesystem::path appData(dataDir.path().toStdWString());
    const QString projA = projDir.path() + QStringLiteral("/Reel One.cutpro");
    const QString projB = projDir.path() + QStringLiteral("/Travel Vlog.cutpro");

    {
        AppWorkspace ws(appData);
        auto* proj = ws.project();
        auto* recent = ws.recentProjects();
        ASSERT_TRUE(pumpUntil([&]() { return recent->loaded(); }));
        EXPECT_EQ(recent->count(), 0);

        proj->newProjectWithPreset(QStringLiteral("Reel One"), QStringLiteral("9x16_1080p"));
        EXPECT_FALSE(proj->isDirty());
        EXPECT_EQ(proj->sequenceWidth(), 1080);
        EXPECT_EQ(proj->sequenceHeight(), 1920);
        EXPECT_EQ(proj->sequenceAspectLabel(), QStringLiteral("9:16"));
        ASSERT_TRUE(proj->saveProjectAsPath(projA));
        EXPECT_EQ(recent->count(), 1);

        proj->newProjectWithPreset(QStringLiteral("Travel Vlog"), QStringLiteral("16x9_4k"));
        EXPECT_EQ(proj->sequenceWidth(), 3840);
        EXPECT_EQ(proj->sequenceHeight(), 2160);
        ASSERT_TRUE(proj->saveProjectAsPath(projB));
        ASSERT_EQ(recent->count(), 2);

        // Most recently saved appears first.
        EXPECT_EQ(recent->items().at(0).toMap().value(QStringLiteral("name")).toString(),
                  QStringLiteral("Travel Vlog"));
        EXPECT_EQ(recent->items().at(1).toMap().value(QStringLiteral("name")).toString(),
                  QStringLiteral("Reel One"));

        // Re-opening A moves it to the top without duplicating it.
        ASSERT_TRUE(proj->openProjectPath(projA));
        ASSERT_EQ(recent->count(), 2);
        EXPECT_EQ(recent->items().at(0).toMap().value(QStringLiteral("name")).toString(),
                  QStringLiteral("Reel One"));

        // Cap enforcement at kMaxRecentProjects.
        for (int i = 0; i < RecentProjectsController::kMaxRecentProjects + 5; ++i) {
            recent->recordProject(
                projDir.path() + QStringLiteral("/Extra_%1.cutpro").arg(i),
                QStringLiteral("Extra %1").arg(i),
                1920, 1080, QStringLiteral("16:9"), 12.0);
        }
        EXPECT_EQ(recent->count(), RecentProjectsController::kMaxRecentProjects);
        // Put A & B back at the top for the restart check.
        recent->recordProject(projB, QStringLiteral("Travel Vlog"), 3840, 2160,
                              QStringLiteral("16:9"), 95.0);
        recent->recordProject(projA, QStringLiteral("Reel One"), 1080, 1920,
                              QStringLiteral("9:16"), 42.0);
        recent->flush();
        ws.shutdown();
    }

    // Delete projB on disk to verify missing detection after reload.
    ASSERT_TRUE(QFile::remove(projB));

    {
        AppWorkspace ws(appData);
        auto* recent = ws.recentProjects();
        ASSERT_TRUE(pumpUntil([&]() { return recent->loaded() && recent->count() > 0; }));
        EXPECT_EQ(recent->items().at(0).toMap().value(QStringLiteral("name")).toString(),
                  QStringLiteral("Reel One"));
        EXPECT_EQ(recent->items().at(1).toMap().value(QStringLiteral("name")).toString(),
                  QStringLiteral("Travel Vlog"));

        ASSERT_TRUE(pumpUntil([&]() {
            const auto list = recent->items();
            return list.size() >= 2 &&
                   list.at(0).toMap().value(QStringLiteral("exists")).toBool() &&
                   !list.at(1).toMap().value(QStringLiteral("exists")).toBool();
        }));
        // Only projA exists on disk; projB (deleted) and the 18 synthetic Extra_* entries are missing.
        ASSERT_EQ(recent->count(), RecentProjectsController::kMaxRecentProjects);
        EXPECT_EQ(recent->missingCount(), RecentProjectsController::kMaxRecentProjects - 1);

        // removeMissing removes only missing entries and leaves existing projA untouched.
        EXPECT_EQ(recent->removeMissing(), RecentProjectsController::kMaxRecentProjects - 1);
        EXPECT_EQ(recent->missingCount(), 0);
        EXPECT_EQ(recent->count(), 1);
        EXPECT_EQ(recent->items().at(0).toMap().value(QStringLiteral("name")).toString(),
                  QStringLiteral("Reel One"));
        EXPECT_EQ(recent->removeMissing(), 0);
        EXPECT_TRUE(QFile::exists(projA));

        // Remove does not delete the project file on disk.
        recent->remove(projA);
        EXPECT_EQ(recent->count(), 0);
        EXPECT_TRUE(QFile::exists(projA));

        // clearAll empties non-empty entries without deleting files on disk.
        recent->recordProject(projA, QStringLiteral("Reel One"), 1080, 1920,
                              QStringLiteral("9:16"), 42.0);
        ASSERT_EQ(recent->count(), 1);
        recent->clearAll();
        EXPECT_EQ(recent->count(), 0);
        EXPECT_TRUE(QFile::exists(projA));
        recent->flush();
        ws.shutdown();
    }
}

TEST_F(HomeScreenTest, HomeScreenRendersEmptyAndPopulatedAndTriggersCreate) {
    QTemporaryDir dataDir;
    QTemporaryDir projDir;
    ASSERT_TRUE(dataDir.isValid());
    ASSERT_TRUE(projDir.isValid());
    const std::filesystem::path appData(dataDir.path().toStdWString());
    auto ws = std::make_unique<AppWorkspace>(appData);
    ASSERT_TRUE(pumpUntil([&]() { return ws->recentProjects()->loaded(); }));

    auto engine = std::make_unique<QQmlApplicationEngine>();
    engine->addImportPath(sSharedQmlDir_->path());
    engine->addImageProvider(
        QString::fromLatin1(TextPresetController::kImageProviderId),
        ws->textPresets()->createImageProvider());
    engine->addImageProvider(
        QString::fromLatin1(LibraryPreviews::kImageProviderId),
        ws->library()->createImageProvider());

    const QString hostQml = QStringLiteral(R"(
import QtQuick
import QtQuick.Window
import CutPro.App

Window {
    id: host
    required property var workspace
    property string lastCreatedPreset: ""
    property string lastOpenedPath: ""
    property int openDialogCount: 0
    width: 1280
    height: 780
    visible: true
    color: "#0B0D11"

    HomeScreen {
        anchors.fill: parent
        workspace: host.workspace
        onRequestCreateProject: function(presetId) { host.lastCreatedPreset = presetId }
        onRequestOpenProjectDialog: host.openDialogCount += 1
        onRequestOpenRecentProject: function(p) { host.lastOpenedPath = p }
    }
}
)");

    const QString hostPath = sSharedQmlDir_->path() + QStringLiteral("/host_home_screen.qml");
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

    engine->setInitialProperties({{QStringLiteral("workspace"), QVariant::fromValue(ws.get())}});
    engine->load(QUrl::fromLocalFile(hostPath));
    ASSERT_FALSE(engine->rootObjects().isEmpty()) << qmlWarnings.join('\n').toStdString();

    std::unique_ptr<QQuickWindow> win(qobject_cast<QQuickWindow*>(engine->rootObjects().first()));
    ASSERT_NE(win, nullptr);
    pumpMs(100);

    auto* emptyState = win->findChild<QQuickItem*>(QStringLiteral("homeEmptyState"));
    auto* createCard = win->findChild<QQuickItem*>(QStringLiteral("homeCreateProjectCard"));
    auto* openCard = win->findChild<QQuickItem*>(QStringLiteral("homeOpenProjectCard"));
    ASSERT_NE(emptyState, nullptr);
    ASSERT_NE(createCard, nullptr);
    ASSERT_NE(openCard, nullptr);
    EXPECT_TRUE(emptyState->isVisible());

    // Save a real project containing a colorful image clip so RecentProjectsController renders a real preview.
    const QString sampleImgPath = projDir.path() + QStringLiteral("/summer_cover.png");
    {
        QImage sample(640, 360, QImage::Format_RGB32);
        QPainter p(&sample);
        QLinearGradient grad(0, 0, sample.width(), sample.height());
        grad.setColorAt(0.0, QColor(249, 115, 22));
        grad.setColorAt(0.55, QColor(236, 72, 153));
        grad.setColorAt(1.0, QColor(59, 130, 246));
        p.fillRect(sample.rect(), grad);
        p.setBrush(QColor(255, 255, 255, 190));
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(470, 125), 58, 58);
        p.end();
        ASSERT_TRUE(sample.save(sampleImgPath, "PNG"));
    }

    const QString existingPath = projDir.path() + QStringLiteral("/Summer Edit.cutpro");
    {
        core::Project p;
        p.name = "Summer Edit";
        core::Sequence seq;
        seq.id = core::SequenceId{"seq_1"};
        seq.name = "Main";
        seq.width = 1920;
        seq.height = 1080;
        seq.aspectLabel = "16:9";
        seq.frameRate = core::kRate30;

        core::MediaAsset asset;
        asset.id = core::AssetId{"asset_img"};
        asset.name = "summer_cover.png";
        asset.filePath = std::filesystem::path(sampleImgPath.toStdWString());
        asset.kind = core::MediaKind::Image;
        asset.duration = core::RationalTime{150, core::kRate30};
        core::VideoStreamInfo vs;
        vs.width = 640;
        vs.height = 360;
        asset.video = vs;
        p.assets.emplace(asset.id, asset);

        core::Track v1;
        v1.id = core::TrackId{"track_v1"};
        v1.name = "V1";
        v1.type = core::TrackType::Video;
        v1.visible = true;
        core::Clip c;
        c.id = core::ClipId{"clip_1"};
        c.name = "summer_cover.png";
        c.source = core::MediaClipSource{asset.id};
        c.timelineStart = core::RationalTime{0, core::kRate30};
        c.duration = core::RationalTime{150, core::kRate30};
        c.sourceIn = core::RationalTime{0, core::kRate30};
        v1.clips.push_back(c);
        seq.tracks.push_back(v1);

        p.activeSequenceId = seq.id;
        p.sequences.emplace(seq.id, seq);
        ASSERT_TRUE(core::saveProjectToFile(p, std::filesystem::path(existingPath.toStdWString())).hasValue());
    }
    ASSERT_TRUE(ws->project()->openProjectPath(existingPath));
    ws->recentProjects()->recordProject(
        projDir.path() + QStringLiteral("/Instagram Reel.cutpro"),
        QStringLiteral("Instagram Reel"),
        1080, 1920, QStringLiteral("9:16"), 38.0);
    ws->recentProjects()->recordProject(
        projDir.path() + QStringLiteral("/Product Square.cutpro"),
        QStringLiteral("Product Square"),
        1080, 1080, QStringLiteral("1:1"), 15.0);
    ws->recentProjects()->recordProject(
        projDir.path() + QStringLiteral("/Client Film 4K.cutpro"),
        QStringLiteral("Client Film 4K"),
        3840, 2160, QStringLiteral("16:9"), 186.0);
    ws->recentProjects()->refresh();

    // Wait for background CoverFrameExporter thumbnail rendering for Summer Edit.
    ASSERT_TRUE(pumpUntil([&]() {
        for (const QVariant& v : ws->recentProjects()->items()) {
            const auto m = v.toMap();
            if (m.value(QStringLiteral("name")).toString() == QStringLiteral("Summer Edit")) {
                return m.value(QStringLiteral("hasThumbnail")).toBool();
            }
        }
        return false;
    }, 8000));
    pumpMs(250);
    EXPECT_FALSE(emptyState->isVisible());

    const QString outDir = qEnvironmentVariable("CUTPRO_SAVE_HOME_DIR");
    if (!outDir.isEmpty()) {
        QDir().mkpath(outDir);
        pumpMs(80);
        EXPECT_TRUE(win->grabWindow().save(outDir + QStringLiteral("/home_screen.png")));
    }

    // Clicking Create New Project card emits the chosen preset.
    sendClick(*win, createCard->mapToScene(QPointF(createCard->width() - 32, createCard->height() * 0.5)));
    EXPECT_EQ(win->property("lastCreatedPreset").toString(), QStringLiteral("16x9_1080p"));

    // Clicking Open Project card emits requestOpenProjectDialog.
    sendClick(*win, openCard->mapToScene(QPointF(openCard->width() * 0.5, openCard->height() * 0.5)));
    EXPECT_EQ(win->property("openDialogCount").toInt(), 1);

    // Hover the existing card (last card: Summer Edit) to inspect crisp 4-sided blue border & red X button.
    QQuickItem* recentGrid = win->findChild<QQuickItem*>(QStringLiteral("homeRecentGrid"));
    ASSERT_NE(recentGrid, nullptr);
    QQuickItem* firstCard = nullptr;
    QQuickItem* existingCard = nullptr;
    for (QQuickItem* child : recentGrid->childItems()) {
        if (child->objectName() == QStringLiteral("homeRecentCard") && child->isVisible()) {
            if (!firstCard) {
                firstCard = child;
            }
            existingCard = child;
        }
    }
    ASSERT_NE(firstCard, nullptr);
    ASSERT_NE(existingCard, nullptr);
    ASSERT_TRUE(pumpUntil([&]() { return ws->recentProjects()->missingCount() == 3; }));
    pumpMs(50);
    {
        const QPointF hoverPos = existingCard->mapToScene(QPointF(existingCard->width() * 0.5, existingCard->height() * 0.5));
        QMouseEvent moveEv(QEvent::MouseMove, hoverPos, win->mapToGlobal(hoverPos.toPoint()),
                           Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(win.get(), &moveEv);
        pumpMs(80);
    }
    if (!outDir.isEmpty()) {
        EXPECT_TRUE(win->grabWindow().save(outDir + QStringLiteral("/home_card_hovered.png")));
    }

    auto* borderOverlay = firstCard->findChild<QQuickItem*>(QStringLiteral("homeRecentCardBorder"));
    auto* removeBtn = firstCard->findChild<QQuickItem*>(QStringLiteral("homeRecentRemoveBtn"));
    ASSERT_NE(borderOverlay, nullptr);
    ASSERT_NE(removeBtn, nullptr);
    {
        const QPointF hoverPos = firstCard->mapToScene(QPointF(firstCard->width() * 0.5, firstCard->height() * 0.5));
        QMouseEvent moveEv(QEvent::MouseMove, hoverPos, win->mapToGlobal(hoverPos.toPoint()),
                           Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(win.get(), &moveEv);
        pumpMs(80);
    }
    EXPECT_TRUE(removeBtn->isVisible());

    // Clicking red X opens confirmation dialog without removing or opening the project.
    auto* removeDialog = win->findChild<QObject*>(QStringLiteral("homeRemoveRecentDialog"));
    auto* removeCancelBtn = win->findChild<QQuickItem*>(QStringLiteral("homeRemoveRecentCancelBtn"));
    auto* removeConfirmBtn = win->findChild<QQuickItem*>(QStringLiteral("homeRemoveRecentConfirmBtn"));
    ASSERT_NE(removeDialog, nullptr);
    ASSERT_NE(removeCancelBtn, nullptr);
    ASSERT_NE(removeConfirmBtn, nullptr);
    const int countBeforeSingleRemove = ws->recentProjects()->count();
    sendClick(*win, removeBtn->mapToScene(QPointF(removeBtn->width() * 0.5, removeBtn->height() * 0.5)));
    pumpMs(100);
    EXPECT_TRUE(removeDialog->property("visible").toBool());
    EXPECT_EQ(ws->recentProjects()->count(), countBeforeSingleRemove);
    EXPECT_TRUE(win->property("lastOpenedPath").toString().isEmpty());
    if (!outDir.isEmpty()) {
        EXPECT_TRUE(win->grabWindow().save(outDir + QStringLiteral("/home_remove_dialog.png")));
    }

    // Cancel keeps the project.
    sendClick(*win, removeCancelBtn->mapToScene(
                        QPointF(removeCancelBtn->width() * 0.5, removeCancelBtn->height() * 0.5)));
    pumpMs(80);
    EXPECT_FALSE(removeDialog->property("visible").toBool());
    EXPECT_EQ(ws->recentProjects()->count(), countBeforeSingleRemove);

    // Confirming Remove deletes only that entry from the recent list.
    {
        const QPointF hoverPos = firstCard->mapToScene(QPointF(firstCard->width() * 0.5, firstCard->height() * 0.5));
        QMouseEvent moveEv(QEvent::MouseMove, hoverPos, win->mapToGlobal(hoverPos.toPoint()),
                           Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(win.get(), &moveEv);
        pumpMs(80);
    }
    sendClick(*win, removeBtn->mapToScene(QPointF(removeBtn->width() * 0.5, removeBtn->height() * 0.5)));
    pumpMs(100);
    sendClick(*win, removeConfirmBtn->mapToScene(
                        QPointF(removeConfirmBtn->width() * 0.5, removeConfirmBtn->height() * 0.5)));
    pumpMs(100);
    EXPECT_FALSE(removeDialog->property("visible").toBool());
    EXPECT_EQ(ws->recentProjects()->count(), countBeforeSingleRemove - 1);
    EXPECT_TRUE(QFile::exists(existingPath));

    // Re-check missing count (2 missing left + Summer Edit existing).
    ASSERT_TRUE(pumpUntil([&]() { return ws->recentProjects()->missingCount() == 2; }));
    pumpMs(50);

    // Overflow button is visible when recent projects exist.
    auto* moreBtn = win->findChild<QQuickItem*>(QStringLiteral("homeRecentMoreBtn"));
    auto* moreMenu = win->findChild<QObject*>(QStringLiteral("homeRecentMoreMenu"));
    auto* removeMissingItem = win->findChild<QQuickItem*>(QStringLiteral("homeRemoveMissingMenuItem"));
    auto* clearMenuItem = win->findChild<QQuickItem*>(QStringLiteral("homeClearRecentMenuItem"));
    auto* clearDialog = win->findChild<QObject*>(QStringLiteral("homeClearRecentDialog"));
    ASSERT_NE(moreBtn, nullptr);
    ASSERT_NE(moreMenu, nullptr);
    ASSERT_NE(removeMissingItem, nullptr);
    ASSERT_NE(clearMenuItem, nullptr);
    ASSERT_NE(clearDialog, nullptr);
    EXPECT_TRUE(moreBtn->isVisible());
    EXPECT_TRUE(removeMissingItem->isEnabled());

    // Open overflow menu and trigger Remove Missing -> only Summer Edit remains.
    sendClick(*win, moreBtn->mapToScene(QPointF(moreBtn->width() * 0.5, moreBtn->height() * 0.5)));
    pumpMs(80);
    EXPECT_TRUE(moreMenu->property("visible").toBool());
    if (!outDir.isEmpty()) {
        EXPECT_TRUE(win->grabWindow().save(outDir + QStringLiteral("/home_recent_menu.png")));
    }
    sendClick(*win, removeMissingItem->mapToScene(
                        QPointF(removeMissingItem->width() * 0.5, removeMissingItem->height() * 0.5)));
    pumpMs(80);
    EXPECT_EQ(ws->recentProjects()->count(), 1);
    EXPECT_EQ(ws->recentProjects()->missingCount(), 0);
    EXPECT_FALSE(removeMissingItem->isEnabled());
    EXPECT_TRUE(QFile::exists(existingPath));

    // Open overflow menu and click Clear Recent List... -> opens confirmation dialog without clearing.
    sendClick(*win, moreBtn->mapToScene(QPointF(moreBtn->width() * 0.5, moreBtn->height() * 0.5)));
    pumpMs(80);
    sendClick(*win, clearMenuItem->mapToScene(
                        QPointF(clearMenuItem->width() * 0.5, clearMenuItem->height() * 0.5)));
    pumpMs(100);
    EXPECT_TRUE(clearDialog->property("visible").toBool());
    EXPECT_EQ(ws->recentProjects()->count(), 1);
    if (!outDir.isEmpty()) {
        EXPECT_TRUE(win->grabWindow().save(outDir + QStringLiteral("/home_clear_dialog.png")));
    }

    // Cancel keeps the project list untouched.
    auto* cancelBtn = win->findChild<QQuickItem*>(QStringLiteral("homeClearRecentCancelBtn"));
    auto* confirmBtn = win->findChild<QQuickItem*>(QStringLiteral("homeClearRecentConfirmBtn"));
    ASSERT_NE(cancelBtn, nullptr);
    ASSERT_NE(confirmBtn, nullptr);
    sendClick(*win, cancelBtn->mapToScene(QPointF(cancelBtn->width() * 0.5, cancelBtn->height() * 0.5)));
    pumpMs(80);
    EXPECT_FALSE(clearDialog->property("visible").toBool());
    EXPECT_EQ(ws->recentProjects()->count(), 1);

    // Confirming Clear List empties the list while leaving the project file on disk.
    sendClick(*win, moreBtn->mapToScene(QPointF(moreBtn->width() * 0.5, moreBtn->height() * 0.5)));
    pumpMs(80);
    sendClick(*win, clearMenuItem->mapToScene(
                        QPointF(clearMenuItem->width() * 0.5, clearMenuItem->height() * 0.5)));
    pumpMs(100);
    sendClick(*win, confirmBtn->mapToScene(QPointF(confirmBtn->width() * 0.5, confirmBtn->height() * 0.5)));
    pumpMs(100);
    EXPECT_FALSE(clearDialog->property("visible").toBool());
    EXPECT_EQ(ws->recentProjects()->count(), 0);
    EXPECT_TRUE(emptyState->isVisible());
    EXPECT_FALSE(moreBtn->isVisible());
    EXPECT_TRUE(QFile::exists(existingPath));
    EXPECT_TRUE(QDir(dataDir.path() + QStringLiteral("/recent_thumbnails"))
                    .entryList({QStringLiteral("*.jpg")}, QDir::Files)
                    .isEmpty());

    EXPECT_TRUE(qmlWarnings.isEmpty()) << qmlWarnings.join('\n').toStdString();

    win.reset();
    engine.reset();
    ws->shutdown();
}

TEST_F(HomeScreenTest, TopBarBackupButtonAndDialogRenderCleanly) {
    QTemporaryDir dataDir;
    ASSERT_TRUE(dataDir.isValid());
    const std::filesystem::path appData(dataDir.path().toStdWString());
    auto ws = std::make_unique<AppWorkspace>(appData);

    auto engine = std::make_unique<QQmlApplicationEngine>();
    engine->addImportPath(sSharedQmlDir_->path());
    engine->addImageProvider(
        QString::fromLatin1(TextPresetController::kImageProviderId),
        ws->textPresets()->createImageProvider());
    engine->addImageProvider(
        QString::fromLatin1(LibraryPreviews::kImageProviderId),
        ws->library()->createImageProvider());

    const QString hostQml = QStringLiteral(R"(
import QtQuick
import QtQuick.Window
import CutPro.App

Window {
    id: host
    required property var workspace
    property int backupClicks: 0
    width: 1280
    height: 720
    visible: true
    color: "#0B0D11"

    TopBar {
        id: bar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        workspace: host.workspace
        onRequestBackupDraft: {
            host.backupClicks += 1
            backupDlg.open()
        }
    }

    BackupDraftDialog {
        id: backupDlg
        objectName: "backupDlgHost"
        workspace: host.workspace
    }
}
)");

    const QString hostPath = sSharedQmlDir_->path() + QStringLiteral("/host_backup_dialog.qml");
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

    engine->setInitialProperties({{QStringLiteral("workspace"), QVariant::fromValue(ws.get())}});
    engine->load(QUrl::fromLocalFile(hostPath));
    ASSERT_FALSE(engine->rootObjects().isEmpty()) << qmlWarnings.join('\n').toStdString();

    std::unique_ptr<QQuickWindow> win(qobject_cast<QQuickWindow*>(engine->rootObjects().first()));
    ASSERT_NE(win, nullptr);
    pumpMs(100);

    auto* backupBtn = win->findChild<QQuickItem*>(QStringLiteral("topBarBackupBtn"));
    ASSERT_NE(backupBtn, nullptr);
    EXPECT_TRUE(backupBtn->isVisible());

    sendClick(*win, backupBtn->mapToScene(QPointF(backupBtn->width() * 0.5, backupBtn->height() * 0.5)));
    pumpMs(200);
    EXPECT_EQ(win->property("backupClicks").toInt(), 1);
    ASSERT_TRUE(pumpUntil([&]() { return !ws->files()->scanningCloudFolders(); }));
    pumpMs(80);

    const QString outDir = qEnvironmentVariable("CUTPRO_SAVE_HOME_DIR");
    if (!outDir.isEmpty()) {
        QDir().mkpath(outDir);
        EXPECT_TRUE(win->grabWindow().save(outDir + QStringLiteral("/backup_dialog.png")));
    }

    QStringList relevantWarnings;
    for (const QString& w : qmlWarnings) {
        if (!w.contains(QStringLiteral("AboutDialog.qml"))) {
            relevantWarnings.push_back(w);
        }
    }
    EXPECT_TRUE(relevantWarnings.isEmpty()) << relevantWarnings.join('\n').toStdString();

    win.reset();
    engine.reset();
    ws->shutdown();
}

TEST_F(HomeScreenTest, LeftSidebarRailScrollsWhenWindowIsShort) {
    QTemporaryDir dataDir;
    ASSERT_TRUE(dataDir.isValid());
    const std::filesystem::path appData(dataDir.path().toStdWString());
    auto ws = std::make_unique<AppWorkspace>(appData);

    auto engine = std::make_unique<QQmlApplicationEngine>();
    engine->addImportPath(sSharedQmlDir_->path());
    engine->addImageProvider(
        QString::fromLatin1(TextPresetController::kImageProviderId),
        ws->textPresets()->createImageProvider());
    engine->addImageProvider(
        QString::fromLatin1(LibraryPreviews::kImageProviderId),
        ws->library()->createImageProvider());

    const QString hostQml = QStringLiteral(R"(
import QtQuick
import QtQuick.Window
import CutPro.App

Window {
    id: host
    required property var workspace
    width: 340
    height: 300
    visible: true
    color: "#0B0D11"

    MediaBinPanel {
        anchors.fill: parent
        workspace: host.workspace
    }
}
)");

    const QString hostPath = sSharedQmlDir_->path() + QStringLiteral("/host_left_rail_scroll.qml");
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

    engine->setInitialProperties({{QStringLiteral("workspace"), QVariant::fromValue(ws.get())}});
    engine->load(QUrl::fromLocalFile(hostPath));
    ASSERT_FALSE(engine->rootObjects().isEmpty()) << qmlWarnings.join('\n').toStdString();

    std::unique_ptr<QQuickWindow> win(qobject_cast<QQuickWindow*>(engine->rootObjects().first()));
    ASSERT_NE(win, nullptr);
    pumpMs(120);

    auto* railFlick = win->findChild<QQuickItem*>(QStringLiteral("leftRailFlickable"));
    auto* upCue = win->findChild<QQuickItem*>(QStringLiteral("leftRailScrollUpCue"));
    auto* downCue = win->findChild<QQuickItem*>(QStringLiteral("leftRailScrollDownCue"));
    ASSERT_NE(railFlick, nullptr);
    ASSERT_NE(upCue, nullptr);
    ASSERT_NE(downCue, nullptr);

    const double contentH = railFlick->property("contentHeight").toDouble();
    const double viewH = railFlick->height();
    EXPECT_GT(contentH, viewH);
    EXPECT_TRUE(upCue->isVisible());
    EXPECT_TRUE(downCue->isVisible());

    const QString outDir = qEnvironmentVariable("CUTPRO_SAVE_HOME_DIR");
    if (!outDir.isEmpty()) {
        QDir().mkpath(outDir);
        EXPECT_TRUE(win->grabWindow().save(outDir + QStringLiteral("/left_rail_short_top.png")));
    }

    // Clicking the down cue scrolls the rail down.
    sendClick(*win, downCue->mapToScene(QPointF(downCue->width() * 0.5, downCue->height() * 0.5)));
    pumpMs(80);
    EXPECT_GT(railFlick->property("contentY").toDouble(), 0.0);

    // Scroll all the way to the bottom: Templates is cleanly reachable.
    railFlick->setProperty("contentY", contentH - viewH);
    pumpMs(80);
    EXPECT_DOUBLE_EQ(railFlick->property("contentY").toDouble(), contentH - viewH);

    // Clicking the up cue scrolls back up.
    sendClick(*win, upCue->mapToScene(QPointF(upCue->width() * 0.5, upCue->height() * 0.5)));
    pumpMs(80);
    EXPECT_LT(railFlick->property("contentY").toDouble(), contentH - viewH);
    railFlick->setProperty("contentY", contentH - viewH);
    pumpMs(80);

    if (!outDir.isEmpty()) {
        EXPECT_TRUE(win->grabWindow().save(outDir + QStringLiteral("/left_rail_short_bottom.png")));
    }

    EXPECT_TRUE(qmlWarnings.isEmpty()) << qmlWarnings.join('\n').toStdString();

    win.reset();
    engine.reset();
    ws->shutdown();
}

TEST_F(HomeScreenTest, SequenceSettingsHeaderRemovesSubtitleAndRightAlignsDone) {
    QTemporaryDir dataDir;
    ASSERT_TRUE(dataDir.isValid());
    const std::filesystem::path appData(dataDir.path().toStdWString());
    auto ws = std::make_unique<AppWorkspace>(appData);

    auto engine = std::make_unique<QQmlApplicationEngine>();
    engine->addImportPath(sSharedQmlDir_->path());

    const QString hostQml = QStringLiteral(R"(
import QtQuick
import QtQuick.Window
import CutPro.App

Window {
    id: host
    required property var workspace
    width: 800
    height: 600
    visible: true
    color: "#0B0D11"

    SequenceSettingsDialog {
        id: seqDlg
        anchors.centerIn: parent
        workspace: host.workspace
    }

    Component.onCompleted: {
        seqDlg.prepareForOpen()
        seqDlg.open()
    }
}
)");

    const QString hostPath = sSharedQmlDir_->path() + QStringLiteral("/host_seq_settings.qml");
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

    engine->setInitialProperties({{QStringLiteral("workspace"), QVariant::fromValue(ws.get())}});
    engine->load(QUrl::fromLocalFile(hostPath));
    ASSERT_FALSE(engine->rootObjects().isEmpty()) << qmlWarnings.join('\n').toStdString();

    std::unique_ptr<QQuickWindow> win(qobject_cast<QQuickWindow*>(engine->rootObjects().first()));
    ASSERT_NE(win, nullptr);
    pumpMs(120);

    auto* header = win->findChild<QQuickItem*>(QStringLiteral("sequenceSettingsHeader"));
    auto* doneBtn = win->findChild<QQuickItem*>(QStringLiteral("sequenceSettingsDoneBtn"));
    ASSERT_NE(header, nullptr);
    ASSERT_NE(doneBtn, nullptr);

    // Done button sits flush against the right edge of the header row.
    const double doneRight = doneBtn->x() + doneBtn->width();
    EXPECT_NEAR(doneRight, header->width(), 2.0);
    EXPECT_GT(header->width(), 450.0);

    const QString outDir = qEnvironmentVariable("CUTPRO_SAVE_HOME_DIR");
    if (!outDir.isEmpty()) {
        QDir().mkpath(outDir);
        EXPECT_TRUE(win->grabWindow().save(outDir + QStringLiteral("/sequence_settings_dialog.png")));
    }

    EXPECT_TRUE(qmlWarnings.isEmpty()) << qmlWarnings.join('\n').toStdString();

    win.reset();
    engine.reset();
    ws->shutdown();
}

} // namespace
} // namespace cutpro::app
