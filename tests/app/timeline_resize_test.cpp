#include "app_workspace.h"

#include <cutpro/core/commands/nesting_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/serialization/project_serializer.h>

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QCursor>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QUrl>
#include <QWheelEvent>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>

namespace cutpro::app {
namespace {

void pumpMs(int ms) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
}

class TimelineResizeTest : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        sSharedQmlDir_ = std::filesystem::temp_directory_path() /
                         ("cutpro_resize_test_qml_" +
                          std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        const std::filesystem::path srcModuleDir =
            std::filesystem::path(CUTPRO_QML_IMPORT_DIR) / "CutPro" / "App";
        const std::filesystem::path dstModuleDir = sSharedQmlDir_ / "CutPro" / "App";
        std::filesystem::create_directories(dstModuleDir);
        std::filesystem::copy(srcModuleDir / "qml",
                              dstModuleDir / "qml",
                              std::filesystem::copy_options::recursive |
                                  std::filesystem::copy_options::overwrite_existing);
        std::ifstream in(srcModuleDir / "qmldir");
        std::ofstream out(dstModuleDir / "qmldir", std::ios::trunc);
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("prefer ", 0) == 0 || line.rfind("typeinfo ", 0) == 0) {
                continue;
            }
            out << line << '\n';
        }
    }

    static void TearDownTestSuite() {
        std::error_code ec;
        std::filesystem::remove_all(sSharedQmlDir_, ec);
        sSharedQmlDir_.clear();
    }

    void SetUp() override {
        static std::atomic<int> sSeq{0};
        tempRoot_ = std::filesystem::temp_directory_path() /
                    ("cutpro_timeline_resize_" + std::to_string(++sSeq) + "_" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(tempRoot_);
        QQuickStyle::setStyle(QStringLiteral("Basic"));
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(tempRoot_, ec);
    }

    static void seedTwelveTracks(AppWorkspace& workspace) {
        core::Sequence seq;
        seq.id = core::SequenceId{"seq_12tracks"};
        seq.name = "12 Tracks Sequence";
        seq.frameRate = core::kRate30;
        seq.width = 1920;
        seq.height = 1080;
        seq.sampleRate = 48000;

        for (int i = 6; i >= 1; --i) {
            core::Track t;
            t.id = core::TrackId{"v" + std::to_string(i)};
            t.name = "V" + std::to_string(i) + " - Video";
            t.type = core::TrackType::Video;
            core::Clip c;
            c.id = core::ClipId{"cv" + std::to_string(i)};
            c.name = "Video Clip " + std::to_string(i);
            c.source = core::AdjustmentLayerSource{};
            c.timelineStart = core::RationalTime{static_cast<std::int64_t>((i - 1) * 15), core::kRate30};
            c.duration = core::RationalTime{60 * 30, core::kRate30};
            t.clips.push_back(std::move(c));
            seq.tracks.push_back(std::move(t));
        }
        for (int i = 1; i <= 6; ++i) {
            core::Track t;
            t.id = core::TrackId{"a" + std::to_string(i)};
            t.name = "A" + std::to_string(i) + " - Audio";
            t.type = core::TrackType::Audio;
            core::Clip c;
            c.id = core::ClipId{"ca" + std::to_string(i)};
            c.name = "Audio Clip " + std::to_string(i);
            c.source = core::AdjustmentLayerSource{};
            c.timelineStart = core::RationalTime{static_cast<std::int64_t>((i - 1) * 15), core::kRate30};
            c.duration = core::RationalTime{60 * 30, core::kRate30};
            t.clips.push_back(std::move(c));
            seq.tracks.push_back(std::move(t));
        }
        ASSERT_TRUE(workspace.project()->executeCommand(
            std::make_unique<core::CreateSequenceCommand>(std::move(seq), true)));
    }

    static void sendMouse(QQuickWindow& window,
                          QEvent::Type type,
                          const QPointF& pos,
                          Qt::MouseButton button = Qt::LeftButton,
                          Qt::MouseButtons buttons = Qt::LeftButton) {
        const Qt::MouseButton evBtn = (type == QEvent::MouseMove) ? Qt::NoButton : button;
        QMouseEvent ev(type, pos, pos, evBtn, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &ev);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }

    static void sendWheel(QQuickWindow& window, const QPointF& pos, const QPoint& angleDelta) {
        QWheelEvent ev(pos, pos, QPoint(0, 0), angleDelta, Qt::NoButton, Qt::NoModifier,
                       Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(&window, &ev);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }

    inline static std::filesystem::path sSharedQmlDir_;
    std::filesystem::path tempRoot_;
};

TEST_F(TimelineResizeTest, PersistsAndResetsTimelineHeightAcrossRestart) {
    {
        AppWorkspace ws(tempRoot_);
        pumpMs(50);
        EXPECT_DOUBLE_EQ(ws.timeline()->timelinePanelHeight(), 0.0);
        ws.timeline()->setTimelinePanelHeight(412.0);
        EXPECT_DOUBLE_EQ(ws.timeline()->timelinePanelHeight(), 412.0);
        ws.shutdown();
    }

    {
        AppWorkspace ws(tempRoot_);
        pumpMs(80);
        EXPECT_DOUBLE_EQ(ws.timeline()->timelinePanelHeight(), 412.0);
        ws.timeline()->resetTimelinePanelHeight();
        EXPECT_DOUBLE_EQ(ws.timeline()->timelinePanelHeight(), 0.0);
        ws.shutdown();
    }

    {
        AppWorkspace ws(tempRoot_);
        pumpMs(80);
        EXPECT_DOUBLE_EQ(ws.timeline()->timelinePanelHeight(), 0.0);
        ws.shutdown();
    }
}

TEST_F(TimelineResizeTest, ResizesByTopBorderClampsDoubleClickResetsAndScrollsTwelveTracksInSync) {
    auto workspace = std::make_unique<AppWorkspace>(tempRoot_);
    seedTwelveTracks(*workspace);

    auto engine = std::make_unique<QQmlEngine>();
    engine->addImportPath(QString::fromStdU16String(sSharedQmlDir_.u16string()));

    // Host wrapper mirroring Main.qml's vertical ColumnLayout + top-border resize handle + TimelinePanel
    const QByteArray qmlSrc = R"QML(
        import QtQuick
        import QtQuick.Layouts
        import CutPro.App

        Rectangle {
            id: host
            required property var workspace
            width: 1280
            height: 820
            color: Theme.bgCanvas

            ColumnLayout {
                id: col
                anchors.fill: parent
                spacing: 0

                readonly property int handleHeight: 7
                readonly property int minUpperHeight: Math.min(340, Math.round(height * 0.45))
                readonly property int minTimelineHeight: Math.min(180, Math.round(height * 0.25))
                readonly property double maxTimelineHeight:
                    Math.max(minTimelineHeight, height - handleHeight - minUpperHeight)
                readonly property double defaultTimelineHeight:
                    Math.round(Math.max(minTimelineHeight, Math.min(maxTimelineHeight, height * 0.36)))
                property double preferredTimelineHeight:
                    host.workspace.timeline.timelinePanelHeight > 0
                    ? host.workspace.timeline.timelinePanelHeight
                    : -1.0
                readonly property double clampedTimelineHeight:
                    Math.max(minTimelineHeight,
                             Math.min(maxTimelineHeight,
                                      preferredTimelineHeight > 0 ? preferredTimelineHeight : defaultTimelineHeight))

                Connections {
                    target: host.workspace.timeline
                    function onTimelinePanelHeightChanged() {
                        col.preferredTimelineHeight =
                            host.workspace.timeline.timelinePanelHeight > 0
                            ? host.workspace.timeline.timelinePanelHeight
                            : -1.0
                    }
                }

                Rectangle {
                    id: upperArea
                    objectName: "upperArea"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: col.minUpperHeight
                    color: "#0F1218"
                    Text {
                        anchors.centerIn: parent
                        text: "PREVIEW AREA (" + Math.round(parent.height) + "px)"
                        color: Theme.textSecondary
                        font.pixelSize: 16
                    }
                }

                Item {
                    id: timelineResizeHandle
                    objectName: "timelineResizeHandle"
                    Layout.fillWidth: true
                    Layout.preferredHeight: col.handleHeight
                    z: 20

                    Rectangle {
                        objectName: "handleHighlightBand"
                        anchors.fill: parent
                        anchors.topMargin: 1
                        anchors.bottomMargin: 1
                        color: (timelineResizeMouse.containsMouse || timelineResizeMouse.pressed)
                               ? Theme.accentSubtle
                               : "transparent"
                    }
                    Rectangle {
                        objectName: "handleLine"
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width
                        height: (timelineResizeMouse.containsMouse || timelineResizeMouse.pressed) ? 2 : 1
                        color: (timelineResizeMouse.containsMouse || timelineResizeMouse.pressed)
                               ? Theme.accent
                               : Theme.borderSubtle
                    }
                    MouseArea {
                        id: timelineResizeMouse
                        objectName: "timelineResizeMouse"
                        anchors.fill: parent
                        hoverEnabled: true
                        preventStealing: true
                        cursorShape: Qt.SplitVCursor
                        property double pressSceneY: 0.0
                        property double pressHeight: 0.0
                        property bool moved: false
                        property bool justReset: false
                        onPressed: function(mouse) {
                            pressSceneY = mapToItem(col, 0, mouse.y).y
                            pressHeight = col.clampedTimelineHeight
                            moved = false
                            justReset = false
                        }
                        onPositionChanged: function(mouse) {
                            if (!pressed || justReset) return
                            var dy = mapToItem(col, 0, mouse.y).y - pressSceneY
                            if (Math.abs(dy) >= 1.0) moved = true
                            col.preferredTimelineHeight = Math.max(
                                col.minTimelineHeight,
                                Math.min(col.maxTimelineHeight, pressHeight - dy))
                        }
                        onDoubleClicked: function(mouse) {
                            void(mouse)
                            justReset = true
                            moved = false
                            col.preferredTimelineHeight = -1.0
                            host.workspace.timeline.resetTimelinePanelHeight()
                        }
                        onReleased: function(mouse) {
                            void(mouse)
                            if (!justReset && moved) {
                                host.workspace.timeline.setTimelinePanelHeight(col.clampedTimelineHeight)
                            }
                            moved = false
                            justReset = false
                        }
                    }
                }

                TimelinePanel {
                    id: tp
                    objectName: "timelinePanel"
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.round(col.clampedTimelineHeight)
                    Layout.minimumHeight: col.minTimelineHeight
                    workspace: host.workspace
                }
            }
        }
    )QML";

    QQmlComponent component(engine.get());
    component.setData(qmlSrc, QUrl::fromLocalFile(QStringLiteral(CUTPRO_TIMELINE_PANEL_QML)));
    ASSERT_EQ(component.status(), QQmlComponent::Ready) << component.errorString().toStdString();

    auto window = std::make_unique<QQuickWindow>();
    window->resize(1280, 820);
    QObject* rootObj = component.createWithInitialProperties(
        QVariantMap{{QStringLiteral("workspace"), QVariant::fromValue(workspace.get())}},
        engine->rootContext());
    ASSERT_NE(rootObj, nullptr);
    QQuickItem* rootItem = qobject_cast<QQuickItem*>(rootObj);
    ASSERT_NE(rootItem, nullptr);
    rootItem->setParentItem(window->contentItem());
    rootItem->setSize(QSizeF(1280, 820));
    window->show();
    pumpMs(80);

    auto* handleMouse = rootItem->findChild<QQuickItem*>(QStringLiteral("timelineResizeMouse"));
    auto* handleLine = rootItem->findChild<QQuickItem*>(QStringLiteral("handleLine"));
    auto* timelinePanel = rootItem->findChild<QQuickItem*>(QStringLiteral("timelinePanel"));
    auto* upperArea = rootItem->findChild<QQuickItem*>(QStringLiteral("upperArea"));
    auto* tracksFlick = rootItem->findChild<QQuickItem*>(QStringLiteral("tracksVerticalFlick"));
    auto* headersFlick = rootItem->findChild<QQuickItem*>(QStringLiteral("trackHeadersFlick"));
    auto* timelineScroll = rootItem->findChild<QQuickItem*>(QStringLiteral("timelineScroll"));
    auto* vScrollBar = rootItem->findChild<QQuickItem*>(QStringLiteral("tracksVerticalScrollBar"));
    ASSERT_NE(handleMouse, nullptr);
    ASSERT_NE(handleLine, nullptr);
    ASSERT_NE(timelinePanel, nullptr);
    ASSERT_NE(upperArea, nullptr);
    ASSERT_NE(tracksFlick, nullptr);
    ASSERT_NE(headersFlick, nullptr);
    ASSERT_NE(timelineScroll, nullptr);
    ASSERT_NE(vScrollBar, nullptr);

    const QString outDir = qEnvironmentVariable("CUTPRO_SAVE_RESIZE_DIR");
    auto snap = [&](const QString& name) {
        pumpMs(100);
        const QImage img = window->grabWindow();
        EXPECT_FALSE(img.isNull());
        if (!img.isNull() && !outDir.isEmpty()) {
            QDir().mkpath(outDir);
            EXPECT_TRUE(img.save(outDir + QLatin1Char('/') + name));
        }
    };

    const double defaultH = timelinePanel->height();
    EXPECT_GE(defaultH, 180.0);
    EXPECT_TRUE(vScrollBar->isVisible());
    // Scrollbar must sit on the right edge of the visible timeline viewport, not off-screen at canvasWidth.
    EXPECT_NEAR(vScrollBar->mapToScene(QPointF(vScrollBar->width(), 0)).x(),
                timelineScroll->mapToScene(QPointF(timelineScroll->width(), 0)).x(),
                2.0);
    EXPECT_EQ(handleMouse->cursor().shape(), Qt::SplitVCursor);
    snap(QStringLiteral("resize_default_12tracks.png"));

    // Hover highlight
    const QPointF handleCenter = handleMouse->mapToScene(QPointF(handleMouse->width() * 0.5, 3.5));
    sendMouse(*window, QEvent::MouseMove, handleCenter, Qt::NoButton, Qt::NoButton);
    EXPECT_DOUBLE_EQ(handleLine->height(), 2.0);

    // Drag UP 140 px -> taller timeline, shorter upper preview (still >= minUpperHeight)
    sendMouse(*window, QEvent::MouseButtonPress, handleCenter);
    sendMouse(*window, QEvent::MouseMove, handleCenter + QPointF(0.0, -140.0));
    sendMouse(*window, QEvent::MouseButtonRelease, handleCenter + QPointF(0.0, -140.0),
              Qt::LeftButton, Qt::NoButton);
    pumpMs(40);
    const double tallerH = timelinePanel->height();
    EXPECT_GT(tallerH, defaultH + 100.0);
    EXPECT_GE(upperArea->height(), 340.0);
    EXPECT_NEAR(workspace->timeline()->timelinePanelHeight(), tallerH, 1.0);
    // Ruler/header sync check
    EXPECT_DOUBLE_EQ(headersFlick->height(), tracksFlick->height());
    snap(QStringLiteral("resize_tall_12tracks.png"));

    // Drag far UP -> clamped to max height so upper preview remains >= 340 px
    const QPointF tallHandle = handleMouse->mapToScene(QPointF(handleMouse->width() * 0.5, 3.5));
    sendMouse(*window, QEvent::MouseButtonPress, tallHandle);
    sendMouse(*window, QEvent::MouseMove, QPointF(tallHandle.x(), 10.0));
    sendMouse(*window, QEvent::MouseButtonRelease, QPointF(tallHandle.x(), 10.0),
              Qt::LeftButton, Qt::NoButton);
    pumpMs(40);
    EXPECT_GE(upperArea->height(), 340.0);

    // Drag far DOWN -> clamped to minTimelineHeight (180 px)
    const QPointF maxHandle = handleMouse->mapToScene(QPointF(handleMouse->width() * 0.5, 3.5));
    sendMouse(*window, QEvent::MouseButtonPress, maxHandle);
    sendMouse(*window, QEvent::MouseMove, QPointF(maxHandle.x(), 815.0));
    sendMouse(*window, QEvent::MouseButtonRelease, QPointF(maxHandle.x(), 815.0),
              Qt::LeftButton, Qt::NoButton);
    pumpMs(40);
    EXPECT_NEAR(timelinePanel->height(), 180.0, 1.0);
    EXPECT_DOUBLE_EQ(headersFlick->height(), tracksFlick->height());
    snap(QStringLiteral("resize_short_12tracks.png"));

    // Double-click handle -> resets to default height and saves 0.0
    const QPointF minHandle = handleMouse->mapToScene(QPointF(handleMouse->width() * 0.5, 3.5));
    sendMouse(*window, QEvent::MouseButtonPress, minHandle);
    sendMouse(*window, QEvent::MouseButtonRelease, minHandle, Qt::LeftButton, Qt::NoButton);
    sendMouse(*window, QEvent::MouseButtonPress, minHandle);
    sendMouse(*window, QEvent::MouseButtonDblClick, minHandle);
    sendMouse(*window, QEvent::MouseButtonRelease, minHandle, Qt::LeftButton, Qt::NoButton);
    pumpMs(40);
    EXPECT_NEAR(timelinePanel->height(), defaultH, 1.0);
    EXPECT_DOUBLE_EQ(workspace->timeline()->timelinePanelHeight(), 0.0);

    // Scroll vertically down through 12 tracks (via mouse wheel over track headers) and verify sync + scrollbar
    const QPointF hdrMid = headersFlick->mapToScene(QPointF(60.0, 60.0));
    for (int i = 0; i < 6; ++i) {
        sendWheel(*window, hdrMid, QPoint(0, -120));
    }
    EXPECT_GT(tracksFlick->property("contentY").toDouble(), 150.0);
    EXPECT_DOUBLE_EQ(headersFlick->property("contentY").toDouble(),
                     tracksFlick->property("contentY").toDouble());
    // Scroll horizontally too: vertical scrollbar must stay pinned on the right edge of timelineScroll
    timelineScroll->setProperty("contentX", 300.0);
    pumpMs(40);
    EXPECT_NEAR(vScrollBar->mapToScene(QPointF(vScrollBar->width(), 0)).x(),
                timelineScroll->mapToScene(QPointF(timelineScroll->width(), 0)).x(),
                2.0);
    snap(QStringLiteral("resize_scrolled_12tracks.png"));

    window.reset();
    engine.reset();
    workspace->shutdown();
}

TEST_F(TimelineResizeTest, FilmstripProviderCachesAndTimelineRendersFullWidthStrip) {
    const std::filesystem::path imgPath = tempRoot_ / "filmstrip_sample.png";
    {
        QImage img(320, 180, QImage::Format_RGB32);
        QPainter p(&img);
        QLinearGradient grad(0, 0, img.width(), img.height());
        grad.setColorAt(0.0, QColor(14, 116, 144));
        grad.setColorAt(0.5, QColor(29, 78, 216));
        grad.setColorAt(1.0, QColor(190, 24, 93));
        p.fillRect(img.rect(), grad);
        p.setBrush(QColor(253, 224, 71, 220));
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(210, 75), 34, 34);
        p.end();
        ASSERT_TRUE(img.save(QString::fromStdU16String(imgPath.u16string()), "PNG"));
    }

    const std::filesystem::path projPath = tempRoot_ / "filmstrip_proj.cutpro";
    {
        core::Project proj;
        proj.name = "Filmstrip Test";
        core::Sequence seq;
        seq.id = core::SequenceId{"seq_fs"};
        seq.name = "Main";
        seq.width = 1920;
        seq.height = 1080;
        seq.aspectLabel = "16:9";
        seq.frameRate = core::kRate30;

        core::MediaAsset asset;
        asset.id = core::AssetId{"asset_fs"};
        asset.name = "Walk In Forest.mp4";
        asset.filePath = imgPath;
        asset.kind = core::MediaKind::Image;
        asset.duration = core::RationalTime{300, core::kRate30};
        core::VideoStreamInfo vs;
        vs.width = 320;
        vs.height = 180;
        asset.video = vs;
        proj.assets.emplace(asset.id, asset);

        core::Track v1;
        v1.id = core::TrackId{"track_v1"};
        v1.name = "V1";
        v1.type = core::TrackType::Video;
        v1.visible = true;
        core::Clip c;
        c.id = core::ClipId{"clip_fs"};
        c.name = "Walk In Forest.mp4";
        c.source = core::MediaClipSource{asset.id};
        c.timelineStart = core::RationalTime{0, core::kRate30};
        c.duration = core::RationalTime{300, core::kRate30};
        c.sourceIn = core::RationalTime{0, core::kRate30};
        v1.clips.push_back(c);
        seq.tracks.push_back(v1);

        proj.activeSequenceId = seq.id;
        proj.sequences.emplace(seq.id, seq);
        ASSERT_TRUE(core::saveProjectToFile(proj, projPath).hasValue());
    }

    auto workspace = std::make_unique<AppWorkspace>(tempRoot_);
    ASSERT_TRUE(workspace->project()->openProjectPath(QString::fromStdU16String(projPath.u16string())));
    pumpMs(150);

    // Direct FilmstripProvider contract: missing returns null, valid caches in bounded LRU store.
    QSize outSz;
    EXPECT_TRUE(workspace->filmstrip()->requestFrame(QStringLiteral("unknown/0"), &outSz, QSize(120, 68)).isNull());
    const QImage frame =
        workspace->filmstrip()->requestFrame(QStringLiteral("asset_fs/0"), &outSz, QSize(120, 68));
    ASSERT_FALSE(frame.isNull());
    EXPECT_GT(workspace->filmstrip()->cacheUsedBytes(), 0U);
    EXPECT_LE(workspace->filmstrip()->cacheUsedBytes(), FilmstripProvider::kMaxCacheBytes);

    auto engine = std::make_unique<QQmlEngine>();
    engine->addImportPath(QString::fromStdU16String(sSharedQmlDir_.u16string()));
    engine->addImageProvider(QString::fromLatin1(FilmstripProvider::kImageProviderId),
                             workspace->filmstrip()->createImageProvider());

    QStringList qmlWarnings;
    QObject::connect(engine.get(), &QQmlEngine::warnings, engine.get(),
                     [&](const QList<QQmlError>& warnings) {
                         for (const auto& w : warnings) {
                             qmlWarnings.push_back(w.toString());
                         }
                     });

    const QByteArray qmlSrc = R"QML(
        import QtQuick
        import CutPro.App

        Rectangle {
            id: host
            required property var workspace
            width: 1120
            height: 240
            color: Theme.bgCanvas

            TimelinePanel {
                anchors.fill: parent
                workspace: host.workspace
            }
        }
    )QML";

    QQmlComponent comp(engine.get());
    comp.setData(qmlSrc, QUrl::fromLocalFile(QStringLiteral(CUTPRO_TIMELINE_PANEL_QML)));
    ASSERT_EQ(comp.status(), QQmlComponent::Ready) << comp.errorString().toStdString();
    auto* root = qobject_cast<QQuickItem*>(comp.createWithInitialProperties(
        QVariantMap{{QStringLiteral("workspace"), QVariant::fromValue(workspace.get())}},
        engine->rootContext()));
    ASSERT_NE(root, nullptr);

    auto window = std::make_unique<QQuickWindow>();
    window->resize(1120, 240);
    window->setColor(QColor(QStringLiteral("#0B0D11")));
    root->setParentItem(window->contentItem());
    root->setSize(QSizeF(1120, 240));
    window->show();
    pumpMs(400);

    std::function<QQuickItem*(QQuickItem*, const QString&)> findVisualItem =
        [&](QQuickItem* parent, const QString& name) -> QQuickItem* {
        if (!parent) return nullptr;
        if (parent->objectName() == name) return parent;
        for (QQuickItem* child : parent->childItems()) {
            if (auto* found = findVisualItem(child, name)) return found;
        }
        return nullptr;
    };

    const QString outDir = qEnvironmentVariable("CUTPRO_SAVE_HOME_DIR");
    if (!outDir.isEmpty()) {
        QDir().mkpath(outDir);
        EXPECT_TRUE(window->grabWindow().save(outDir + QStringLiteral("/timeline_filmstrip.png")));
    }

    auto* strip = findVisualItem(root, QStringLiteral("timelineClipFilmstrip"));
    ASSERT_NE(strip, nullptr);
    EXPECT_TRUE(strip->isVisible());
    EXPECT_GT(strip->width(), 300.0);
    EXPECT_GE(strip->property("visibleCount").toInt(), 5);
    EXPECT_TRUE(qmlWarnings.isEmpty()) << qmlWarnings.join('\n').toStdString();

    window.reset();
    engine.reset();
    workspace->shutdown();
    EXPECT_EQ(workspace->filmstrip()->cacheUsedBytes(), 0U);
}

} // namespace
} // namespace cutpro::app
