#include "app_workspace.h"

#include <cutpro/core/commands/nesting_commands.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/model/clip.h>

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QMouseEvent>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlProperty>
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
#include <vector>

namespace cutpro::app {
namespace {

void pumpMs(int ms) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
}

class TimelinePlayheadDragTest : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        if (!sSharedQmlDir_.empty()) {
            return; // Shared by the suites of this file
        }
        sSharedQmlDir_ = std::filesystem::temp_directory_path() /
                         ("cutpro_timeline_test_qml_" +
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

    void SetUp() override {
        static std::atomic<int> sSeq{0};
        tempRoot_ = std::filesystem::temp_directory_path() /
                    ("cutpro_playhead_drag_" + std::to_string(++sSeq) + "_" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(tempRoot_);
        QQuickStyle::setStyle(QStringLiteral("Basic"));
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(tempRoot_, ec);
    }

    static void seedLongTimeline(AppWorkspace& workspace) {
        const core::Sequence* seq = workspace.project()->activeSequence();
        ASSERT_NE(seq, nullptr);
        const core::TrackId trackId = seq->tracks.front().id;
        core::Clip adj;
        adj.id = core::ClipId{"clip_long_span"};
        adj.name = "Long Span";
        adj.source = core::AdjustmentLayerSource{};
        adj.timelineStart = core::RationalTime{0, core::kRate30};
        adj.duration = core::RationalTime{60 * 30, core::kRate30}; // 60 s timeline
        ASSERT_TRUE(workspace.project()->executeCommand(
            std::make_unique<core::InsertClipCommand>(seq->id, trackId, std::move(adj))));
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

    static void sendWheel(QQuickWindow& window,
                          const QPointF& pos,
                          const QPoint& angleDelta,
                          Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QWheelEvent ev(pos,
                       pos,
                       QPoint(0, 0),
                       angleDelta,
                       Qt::NoButton,
                       modifiers,
                       Qt::NoScrollPhase,
                       false);
        QCoreApplication::sendEvent(&window, &ev);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }

    struct Harness {
        std::unique_ptr<AppWorkspace> workspace;
        std::unique_ptr<QQmlEngine> engine;
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* panel = nullptr;
        QQuickItem* timelineScroll = nullptr;
    };

    Harness loadPanel(void (*seed)(AppWorkspace&) = &seedLongTimeline) {
        Harness h;
        h.workspace = std::make_unique<AppWorkspace>(tempRoot_);
        seed(*h.workspace);

        h.engine = std::make_unique<QQmlEngine>();
        h.engine->addImportPath(QString::fromStdU16String(sSharedQmlDir_.u16string()));

        h.window = std::make_unique<QQuickWindow>();
        h.window->resize(960, 320);

        QQmlComponent component(h.engine.get(),
                                QUrl::fromLocalFile(QStringLiteral(CUTPRO_TIMELINE_PANEL_QML)));
        EXPECT_EQ(component.status(), QQmlComponent::Ready) << component.errorString().toStdString();
        if (component.status() != QQmlComponent::Ready) {
            return h;
        }

        QVariantMap props{{QStringLiteral("workspace"), QVariant::fromValue(h.workspace.get())}};
        QObject* obj = component.createWithInitialProperties(props, h.engine->rootContext());
        EXPECT_NE(obj, nullptr) << component.errorString().toStdString();
        h.panel = qobject_cast<QQuickItem*>(obj);
        EXPECT_NE(h.panel, nullptr);
        if (h.panel != nullptr) {
            h.panel->setParentItem(h.window->contentItem());
            h.panel->setSize(QSizeF(960, 320));
            h.timelineScroll = h.panel->findChild<QQuickItem*>(QStringLiteral("timelineScroll"));
        }
        h.window->show();
        pumpMs(60);
        return h;
    }

    // QML singletons stay registered to this folder, so it is removed only when the program ends
    struct SharedDir : std::filesystem::path {
        using std::filesystem::path::operator=;
        ~SharedDir() {
            std::error_code ec;
            if (!empty()) {
                std::filesystem::remove_all(*this, ec);
            }
        }
    };
    inline static SharedDir sSharedQmlDir_;
    std::filesystem::path tempRoot_;
};

TEST_F(TimelinePlayheadDragTest, PlayheadAndRulerDragKeepTimelineStillAndEdgeAutoScrollWorks) {
    Harness h = loadPanel();
    ASSERT_NE(h.panel, nullptr);
    ASSERT_NE(h.timelineScroll, nullptr);

    const double viewW = h.timelineScroll->width();
    const double contentW = h.timelineScroll->property("contentWidth").toDouble();
    ASSERT_GT(viewW, 300.0);
    ASSERT_GT(contentW, viewW + 400.0) << "Timeline must overflow horizontally for this test";

    // Point on the ruler centered inside timelineScroll
    const QPointF rulerCenter = h.timelineScroll->mapToScene(QPointF(viewW * 0.5, 12.0));
    const double startContentX = h.timelineScroll->property("contentX").toDouble();
    EXPECT_DOUBLE_EQ(startContentX, 0.0);

    // 1. Drag right and left inside the safe middle zone (well past Qt's drag threshold).
    // Only the playhead may move; the timeline scroll offset must stay completely still.
    sendMouse(*h.window, QEvent::MouseButtonPress, rulerCenter);
    const double secAtPress = h.workspace->playback()->playheadSeconds();

    for (int i = 1; i <= 8; ++i) {
        sendMouse(*h.window, QEvent::MouseMove, rulerCenter + QPointF(i * 20.0, 0.0));
    }
    const double secAfterRight = h.workspace->playback()->playheadSeconds();
    EXPECT_GT(secAfterRight, secAtPress + 1.0);
    EXPECT_DOUBLE_EQ(h.timelineScroll->property("contentX").toDouble(), 0.0);

    for (int i = 7; i >= -6; --i) {
        sendMouse(*h.window, QEvent::MouseMove, rulerCenter + QPointF(i * 20.0, 0.0));
    }
    EXPECT_LT(h.workspace->playback()->playheadSeconds(), secAtPress - 0.5);
    EXPECT_DOUBLE_EQ(h.timelineScroll->property("contentX").toDouble(), 0.0);

    sendMouse(*h.window, QEvent::MouseButtonRelease, rulerCenter + QPointF(-120.0, 0.0),
              Qt::LeftButton, Qt::NoButton);

    // 2. Drag from the playhead pentagon handle while pre-scrolled in the middle.
    h.timelineScroll->setProperty("contentX", 240.0);
    h.workspace->playback()->seekSeconds((240.0 + viewW * 0.5) / h.panel->property("pps").toDouble());
    pumpMs(20);

    QQuickItem* handle = h.panel->findChild<QQuickItem*>(QStringLiteral("playheadHandleArea"));
    ASSERT_NE(handle, nullptr);
    const QPointF handleCenter = handle->mapToScene(QPointF(handle->width() * 0.5, handle->height() * 0.5));
    const double secBeforeHandleDrag = h.workspace->playback()->playheadSeconds();

    sendMouse(*h.window, QEvent::MouseButtonPress, handleCenter);
    const bool draggingAfterHandlePress = h.timelineScroll->property("playheadDragging").toBool();
    for (int i = 1; i <= 6; ++i) {
        sendMouse(*h.window, QEvent::MouseMove, handleCenter + QPointF(i * 15.0, 0.0));
    }
    EXPECT_TRUE(draggingAfterHandlePress)
        << "handleCenter=(" << handleCenter.x() << "," << handleCenter.y()
        << ") scrollOrigin=(" << h.timelineScroll->mapToScene(QPointF(0, 0)).x() << ","
        << h.timelineScroll->mapToScene(QPointF(0, 0)).y() << ") viewW=" << viewW
        << " pps=" << h.panel->property("pps").toDouble()
        << " contentW=" << h.timelineScroll->property("contentWidth").toDouble();
    EXPECT_GT(h.workspace->playback()->playheadSeconds(), secBeforeHandleDrag + 0.5);
    EXPECT_NEAR(h.timelineScroll->property("contentX").toDouble(), 240.0, 0.01);

    // 3. Move pointer into the RIGHT edge zone -> smooth bounded auto-scroll rightward.
    const QPointF rightEdge = h.timelineScroll->mapToScene(QPointF(viewW - 8.0, 12.0));
    const double contentBeforeRightEdge = h.timelineScroll->property("contentX").toDouble();
    sendMouse(*h.window, QEvent::MouseMove, rightEdge);
    const double speedAtRightEdge = h.timelineScroll->property("autoScrollSpeedPxPerSec").toDouble();
    pumpMs(260);
    const double contentAfterRightEdge = h.timelineScroll->property("contentX").toDouble();
    EXPECT_GT(speedAtRightEdge, 0.0)
        << "vx=" << (viewW - 8.0) << " zone=" << h.timelineScroll->property("edgeScrollZonePx").toDouble()
        << " dragging=" << h.timelineScroll->property("playheadDragging").toBool()
        << " dragVX=" << h.timelineScroll->property("playheadDragViewportX").toDouble();
    EXPECT_GT(contentAfterRightEdge, contentBeforeRightEdge + 15.0);
    EXPECT_LT(contentAfterRightEdge, contentBeforeRightEdge + 300.0); // smooth, not instant jump

    // Move back inside safe zone -> auto-scroll stops immediately.
    sendMouse(*h.window, QEvent::MouseMove, rulerCenter);
    const double contentAtStop = h.timelineScroll->property("contentX").toDouble();
    EXPECT_DOUBLE_EQ(h.timelineScroll->property("autoScrollSpeedPxPerSec").toDouble(), 0.0);
    pumpMs(100);
    EXPECT_DOUBLE_EQ(h.timelineScroll->property("contentX").toDouble(), contentAtStop);

    // 4. Move pointer into the LEFT edge zone -> smooth bounded auto-scroll leftward.
    const QPointF leftEdge = h.timelineScroll->mapToScene(QPointF(8.0, 12.0));
    sendMouse(*h.window, QEvent::MouseMove, leftEdge);
    pumpMs(260);
    const double contentAfterLeftEdge = h.timelineScroll->property("contentX").toDouble();
    EXPECT_LT(contentAfterLeftEdge, contentAtStop - 15.0);
    EXPECT_GE(contentAfterLeftEdge, 0.0);

    // Release -> stops cleanly.
    sendMouse(*h.window, QEvent::MouseButtonRelease, leftEdge, Qt::LeftButton, Qt::NoButton);
    EXPECT_FALSE(h.timelineScroll->property("playheadDragging").toBool());
    EXPECT_DOUBLE_EQ(h.timelineScroll->property("autoScrollSpeedPxPerSec").toDouble(), 0.0);
    const double contentAfterRelease = h.timelineScroll->property("contentX").toDouble();
    pumpMs(100);
    EXPECT_DOUBLE_EQ(h.timelineScroll->property("contentX").toDouble(), contentAfterRelease);

    // 5. Manual scrolling via mouse wheel and scrollbar still works.
    const double wheelStart = h.timelineScroll->property("contentX").toDouble();
    const QPointF midTimeline = h.timelineScroll->mapToScene(QPointF(viewW * 0.5, 100.0));
    sendWheel(*h.window, midTimeline, QPoint(-120, 0));
    const double afterHorizWheel = h.timelineScroll->property("contentX").toDouble();
    EXPECT_GT(afterHorizWheel, wheelStart);

    sendWheel(*h.window, midTimeline, QPoint(0, -120), Qt::ShiftModifier);
    const double afterShiftWheel = h.timelineScroll->property("contentX").toDouble();
    EXPECT_GT(afterShiftWheel, afterHorizWheel);

    // Horizontal scrollbar position still scrolls timelineScroll.
    QObject* hBar = QQmlProperty(h.timelineScroll, QStringLiteral("ScrollBar.horizontal"),
                                 qmlContext(h.timelineScroll)).read().value<QObject*>();
    ASSERT_NE(hBar, nullptr);
    const double beforeBar = h.timelineScroll->property("contentX").toDouble();
    ASSERT_TRUE(hBar->setProperty("position", 0.3));
    pumpMs(20);
    EXPECT_NE(h.timelineScroll->property("contentX").toDouble(), beforeBar);
    EXPECT_GT(h.timelineScroll->property("contentX").toDouble(), 200.0);

    h.window.reset();
    h.engine.reset();
    h.workspace->shutdown();
}

TEST_F(TimelinePlayheadDragTest, LeftInsetKeepsPlayheadHeadVisibleAndEverythingAlignedAtZeroAndZoom) {
    Harness h = loadPanel();
    ASSERT_NE(h.panel, nullptr);
    ASSERT_NE(h.timelineScroll, nullptr);

    const double inset = h.panel->property("timeZeroInsetPx").toDouble();
    ASSERT_GE(inset, 5.5) << "Left inset must fit at least half of the 11px playhead head";

    // Place a marker at 0.0 s and another at 5.0 s, and a cover flag at 0.0 s
    ASSERT_FALSE(h.workspace->markers()->add(0.0).isEmpty());
    ASSERT_FALSE(h.workspace->markers()->add(5.0).isEmpty());
    ASSERT_TRUE(h.workspace->project()->setCoverFrameTime(core::RationalTime{0, core::kRate30}));
    pumpMs(30);

    QQuickItem* needle = h.panel->findChild<QQuickItem*>(QStringLiteral("playheadNeedle"));
    ASSERT_NE(needle, nullptr);

    // At 00:00 the entire 11px head (x - 5.5 .. x + 5.5) must stay inside the viewport (>= 0)
    h.workspace->playback()->seekSeconds(0.0);
    pumpMs(20);
    EXPECT_DOUBLE_EQ(needle->x(), std::round(inset));
    EXPECT_GE(needle->x() - 5.5, 0.0);

    // Clicking inside the left inset (left of 00:00) clamps to 0.0 (never negative)
    const QPointF insideInsetRuler = h.timelineScroll->mapToScene(QPointF(1.0, 12.0));
    sendMouse(*h.window, QEvent::MouseButtonPress, insideInsetRuler);
    sendMouse(*h.window, QEvent::MouseButtonRelease, insideInsetRuler, Qt::LeftButton, Qt::NoButton);
    EXPECT_DOUBLE_EQ(h.workspace->playback()->playheadSeconds(), 0.0);

    // Clicking empty track lane inside the left inset also clamps to 0.0
    const QPointF insideInsetLane = h.timelineScroll->mapToScene(QPointF(1.0, 100.0));
    sendMouse(*h.window, QEvent::MouseButtonPress, insideInsetLane);
    sendMouse(*h.window, QEvent::MouseButtonRelease, insideInsetLane, Qt::LeftButton, Qt::NoButton);
    EXPECT_DOUBLE_EQ(h.workspace->playback()->playheadSeconds(), 0.0);

    // Click-to-seek at inset + 2 * pps lands at exact 2.0 s
    const double pps0 = h.panel->property("pps").toDouble();
    const QPointF twoSecPt = h.timelineScroll->mapToScene(QPointF(inset + 2.0 * pps0, 12.0));
    sendMouse(*h.window, QEvent::MouseButtonPress, twoSecPt);
    sendMouse(*h.window, QEvent::MouseButtonRelease, twoSecPt, Qt::LeftButton, Qt::NoButton);
    EXPECT_NEAR(h.workspace->playback()->playheadSeconds(), 2.0, 0.02);

    // Verify helper alignment for snap/clips/markers at 0s and 5s across zoom in / zoom out / fit
    auto checkAlignedAtZoom = [&]() {
        const double pps = h.panel->property("pps").toDouble();
        h.workspace->playback()->seekSeconds(0.0);
        pumpMs(20);
        EXPECT_DOUBLE_EQ(needle->x(), std::round(inset));
        EXPECT_DOUBLE_EQ(h.timelineScroll->property("contentX").toDouble(), 0.0);

        h.workspace->playback()->seekSeconds(5.0);
        pumpMs(20);
        EXPECT_DOUBLE_EQ(needle->x(), std::round(inset + 5.0 * pps));

        QVariant xAt0;
        QVariant xAt5;
        QMetaObject::invokeMethod(h.panel, "secondsToCanvasX", Q_RETURN_ARG(QVariant, xAt0),
                                  Q_ARG(QVariant, 0.0));
        QMetaObject::invokeMethod(h.panel, "secondsToCanvasX", Q_RETURN_ARG(QVariant, xAt5),
                                  Q_ARG(QVariant, 5.0));
        EXPECT_DOUBLE_EQ(xAt0.toDouble(), inset);
        EXPECT_DOUBLE_EQ(xAt5.toDouble(), inset + 5.0 * pps);

        QVariant secNeg;
        QMetaObject::invokeMethod(h.panel, "canvasXToSeconds", Q_RETURN_ARG(QVariant, secNeg),
                                  Q_ARG(QVariant, 0.0));
        EXPECT_DOUBLE_EQ(secNeg.toDouble(), 0.0);

        // Snap guide at 0.0 s must match the playhead and inset exactly
        EXPECT_DOUBLE_EQ(h.workspace->timeline()->previewSnapSeconds(0.02, "", 8.0), 0.0);
        QQuickItem* snapLine = h.panel->findChild<QQuickItem*>(QStringLiteral("snapGuideLine"));
        ASSERT_NE(snapLine, nullptr);
        EXPECT_TRUE(snapLine->isVisible());
        EXPECT_DOUBLE_EQ(snapLine->x(), std::round(inset));
        h.workspace->timeline()->clearSnapGuide();
    };

    checkAlignedAtZoom();
    h.workspace->timeline()->zoomIn();
    pumpMs(20);
    checkAlignedAtZoom();
    h.workspace->timeline()->zoomOut();
    pumpMs(20);
    checkAlignedAtZoom();
    QMetaObject::invokeMethod(h.panel, "fitTimelineToWindow");
    pumpMs(20);
    checkAlignedAtZoom();

    // Dragging the playhead past the left edge must clamp to 00:00 and keep head visible
    const QPointF startPt = h.timelineScroll->mapToScene(QPointF(inset + 60.0, 12.0));
    sendMouse(*h.window, QEvent::MouseButtonPress, startPt);
    sendMouse(*h.window, QEvent::MouseMove, h.timelineScroll->mapToScene(QPointF(-25.0, 12.0)));
    EXPECT_DOUBLE_EQ(h.workspace->playback()->playheadSeconds(), 0.0);
    EXPECT_DOUBLE_EQ(needle->x(), std::round(inset));
    EXPECT_GE(needle->x() - 5.5, 0.0);
    sendMouse(*h.window, QEvent::MouseButtonRelease, h.timelineScroll->mapToScene(QPointF(-25.0, 12.0)),
              Qt::LeftButton, Qt::NoButton);

    h.window.reset();
    h.engine.reset();
    h.workspace->shutdown();
}

TEST_F(TimelinePlayheadDragTest, FrameGridUsesSequenceFpsVisibilityThresholdZoomAndFrameSnapping) {
    Harness h = loadPanel();
    ASSERT_NE(h.panel, nullptr);
    ASSERT_NE(h.timelineScroll, nullptr);

    QQuickItem* grid = h.panel->findChild<QQuickItem*>(QStringLiteral("frameGridCanvas"));
    QQuickItem* needle = h.panel->findChild<QQuickItem*>(QStringLiteral("playheadNeedle"));
    ASSERT_NE(grid, nullptr);
    ASSERT_NE(needle, nullptr);

    const double inset = h.panel->property("timeZeroInsetPx").toDouble();
    EXPECT_FALSE(grid->isEnabled());
    EXPECT_LT(grid->z(), needle->z());

    // 1. Default 30 fps sequence: hidden below 6 px/frame, visible at >= 6 px/frame.
    h.workspace->timeline()->setPixelsPerSecond(170.0); // 5.67 px/frame
    pumpMs(20);
    EXPECT_FALSE(h.panel->property("showFrameGrid").toBool());
    EXPECT_FALSE(grid->isVisible());

    h.workspace->timeline()->setPixelsPerSecond(180.0); // 6.00 px/frame
    pumpMs(20);
    EXPECT_TRUE(h.panel->property("showFrameGrid").toBool());
    EXPECT_TRUE(grid->isVisible());
    // Viewport-virtualized: grid width matches viewport, not full 60s+ canvas.
    EXPECT_DOUBLE_EQ(grid->width(), h.timelineScroll->width());

    // 2. Clicking between frames snaps playhead to nearest exact frame boundary (30 fps).
    h.workspace->timeline()->setPixelsPerSecond(300.0); // 10 px/frame
    pumpMs(20);
    const double betweenFramesX = inset + 5.4 * 10.0; // between frame 5 and 6
    const QPointF clickPt = h.timelineScroll->mapToScene(QPointF(betweenFramesX, 12.0));
    sendMouse(*h.window, QEvent::MouseButtonPress, clickPt);
    sendMouse(*h.window, QEvent::MouseButtonRelease, clickPt, Qt::LeftButton, Qt::NoButton);
    EXPECT_NEAR(h.workspace->playback()->playheadSeconds(), 5.0 / 30.0, 1e-4);
    EXPECT_DOUBLE_EQ(needle->x(), std::round(inset + (5.0 / 30.0) * 300.0));

    // Left/Right arrow stepping lands on exact frame lines.
    h.workspace->playback()->stepFrames(1);
    pumpMs(15);
    EXPECT_NEAR(h.workspace->playback()->playheadSeconds(), 6.0 / 30.0, 1e-4);
    EXPECT_DOUBLE_EQ(needle->x(), std::round(inset + (6.0 / 30.0) * 300.0));
    h.workspace->playback()->stepFrames(-1);
    pumpMs(15);
    EXPECT_NEAR(h.workspace->playback()->playheadSeconds(), 5.0 / 30.0, 1e-4);

    // Clip/marker drag snap helper rounds to exact frame boundary even when snapping is OFF.
    h.workspace->timeline()->setSnappingEnabled(false);
    EXPECT_NEAR(h.workspace->timeline()->previewSnapSeconds(5.4 / 30.0, QString{}, 8.0),
                5.0 / 30.0, 1e-5);
    h.workspace->timeline()->setSnappingEnabled(true);

    // 3. Switch to 60 fps sequence: requires higher zoom (max zoom reaches 1200 px/s = 20 px/frame).
    core::Sequence seq60;
    seq60.id = core::SequenceId{"seq_60fps"};
    seq60.name = "60fps Test";
    seq60.frameRate = core::Rational{60, 1};
    seq60.width = 1920;
    seq60.height = 1080;
    seq60.sampleRate = 48000;
    core::Track v60;
    v60.id = core::TrackId{"v60"};
    v60.name = "V1";
    v60.type = core::TrackType::Video;
    seq60.tracks.push_back(std::move(v60));
    ASSERT_TRUE(h.workspace->project()->executeCommand(
        std::make_unique<core::CreateSequenceCommand>(std::move(seq60), true)));
    pumpMs(20);

    EXPECT_DOUBLE_EQ(h.panel->property("sequenceFps").toDouble(), 60.0);
    h.workspace->timeline()->setPixelsPerSecond(300.0); // 5 px/frame at 60 fps -> hidden
    pumpMs(20);
    EXPECT_FALSE(h.panel->property("showFrameGrid").toBool());

    h.workspace->timeline()->setPixelsPerSecond(1200.0); // 20 px/frame at 60 fps -> clearly visible
    pumpMs(20);
    EXPECT_DOUBLE_EQ(h.workspace->timeline()->pixelsPerSecond(), 1200.0);
    EXPECT_TRUE(h.panel->property("showFrameGrid").toBool());

    h.workspace->playback()->seekToNearestFrameSeconds(0.0);
    h.workspace->playback()->stepFrames(1);
    pumpMs(15);
    EXPECT_NEAR(h.workspace->playback()->playheadSeconds(), 1.0 / 60.0, 1e-4);
    EXPECT_DOUBLE_EQ(needle->x(), std::round(inset + (1.0 / 60.0) * 1200.0));

    // 4. Switch to 23.976 fps (24000/1001) sequence and verify exact frame rate + stepping.
    core::Sequence seq23976;
    seq23976.id = core::SequenceId{"seq_23976"};
    seq23976.name = "23.976 Test";
    seq23976.frameRate = core::Rational{24000, 1001};
    seq23976.width = 1920;
    seq23976.height = 1080;
    seq23976.sampleRate = 48000;
    core::Track v23;
    v23.id = core::TrackId{"v23"};
    v23.name = "V1";
    v23.type = core::TrackType::Video;
    seq23976.tracks.push_back(std::move(v23));
    ASSERT_TRUE(h.workspace->project()->executeCommand(
        std::make_unique<core::CreateSequenceCommand>(std::move(seq23976), true)));
    pumpMs(20);

    const double fps23976 = 24000.0 / 1001.0;
    EXPECT_NEAR(h.panel->property("sequenceFps").toDouble(), fps23976, 1e-6);
    h.workspace->timeline()->setPixelsPerSecond(150.0); // 6.26 px/frame -> visible
    pumpMs(20);
    EXPECT_TRUE(h.panel->property("showFrameGrid").toBool());

    h.workspace->playback()->seekToNearestFrameSeconds(0.0);
    h.workspace->playback()->stepFrames(1);
    pumpMs(15);
    EXPECT_NEAR(h.workspace->playback()->playheadSeconds(), 1.0 / fps23976, 1e-4);
    EXPECT_DOUBLE_EQ(needle->x(), std::round(inset + (1.0 / fps23976) * 150.0));

    h.window.reset();
    h.engine.reset();
    h.workspace->shutdown();
}

TEST_F(TimelinePlayheadDragTest, FrameGridActuallyDrawsVisibleVerticalLinesOnRulerTracksAndClips) {
    Harness h = loadPanel();
    ASSERT_NE(h.panel, nullptr);
    ASSERT_NE(h.timelineScroll, nullptr);

    QQuickItem* grid = h.panel->findChild<QQuickItem*>(QStringLiteral("frameGridCanvas"));
    ASSERT_NE(grid, nullptr);

    const double inset = h.panel->property("timeZeroInsetPx").toDouble();
    const double fps = h.panel->property("sequenceFps").toDouble();
    ASSERT_DOUBLE_EQ(fps, 30.0);

    // Put playhead at frame 10 so its needle doesn't overlap our sampled frames (1..5).
    h.workspace->playback()->seekToNearestFrameSeconds(10.0 / 30.0);

    const QString outDir = qEnvironmentVariable("CUTPRO_SAVE_FRAME_GRID_DIR");
    auto luma = [](const QColor& c) {
        return 0.2126 * c.red() + 0.7152 * c.green() + 0.0722 * c.blue();
    };

    auto captureAndCheck = [&](double pps, const QString& name) -> QImage {
        h.workspace->timeline()->setPixelsPerSecond(pps);
        pumpMs(150);
        const QImage img = h.window->grabWindow();
        EXPECT_FALSE(img.isNull());
        if (!img.isNull() && !outDir.isEmpty()) {
            QDir().mkpath(outDir);
            EXPECT_TRUE(img.save(outDir + QLatin1Char('/') + name));
        }
        return img;
    };

    // 1. Capture at 260 px/s (~8.67 px/frame) and 600 px/s (20 px/frame) + zoomed-out 100 px/s.
    const QImage img100 = captureAndCheck(100.0, QStringLiteral("timeline_100pps.png"));
    const QImage img260 = captureAndCheck(260.0, QStringLiteral("timeline_260pps.png"));
    const QImage img600 = captureAndCheck(600.0, QStringLiteral("timeline_600pps.png"));
    (void)img100;

    // 2. Verify actual rendered pixels at 600 px/s (20 px/frame) over:
    //    - ruler bottom tick area (y = scrollOrigin.y + 20)
    //    - first track clip area (y = scrollOrigin.y + 49)
    //    - empty track area below clip (y = scrollOrigin.y + 150)
    const QPointF scrollOrigin = h.timelineScroll->mapToScene(QPointF(0.0, 0.0));
    const double dpr = img600.devicePixelRatio();
    auto pxAt = [&](double sceneX, double sceneY) -> QColor {
        return img600.pixelColor(static_cast<int>(std::llround(sceneX * dpr)),
                                 static_cast<int>(std::llround(sceneY * dpr)));
    };

    // Compare frame 2 (x = inset + 2*20) vs midpoint between frame 2 and 3 (x = inset + 2.5*20)
    const double frame2X = scrollOrigin.x() + std::round(inset + (2.0 / 30.0) * 600.0);
    const double midX = scrollOrigin.x() + std::round(inset + (2.5 / 30.0) * 600.0);

    const double rulerOn = luma(pxAt(frame2X, scrollOrigin.y() + 21.0));
    const double rulerOff = luma(pxAt(midX, scrollOrigin.y() + 21.0));
    const double clipOn = luma(pxAt(frame2X, scrollOrigin.y() + 49.0));
    const double clipOff = luma(pxAt(midX, scrollOrigin.y() + 49.0));
    const double laneOn = luma(pxAt(frame2X, scrollOrigin.y() + 150.0));
    const double laneOff = luma(pxAt(midX, scrollOrigin.y() + 150.0));

    EXPECT_GT(rulerOn, rulerOff + 5.0)
        << "Frame line not visibly painted on ruler at 600 px/s (on=" << rulerOn << " off=" << rulerOff << ")";
    EXPECT_GT(clipOn, clipOff + 3.0)
        << "Frame line not visibly painted over clip at 600 px/s (on=" << clipOn << " off=" << clipOff << ")";
    EXPECT_GT(laneOn, laneOff + 3.0)
        << "Frame line not visibly painted on track lane at 600 px/s (on=" << laneOn << " off=" << laneOff << ")";

    // Every frame 0..20 (skipping playhead frame 10) must be visibly painted at exact 20 px spacing.
    for (int f = 0; f <= 20; ++f) {
        if (f == 10) continue; // playhead needle sits here
        const double fx = scrollOrigin.x() + std::round(inset + (static_cast<double>(f) / 30.0) * 600.0);
        const double mx = fx + 10.0;
        const double onLuma = luma(pxAt(fx, scrollOrigin.y() + 150.0));
        const double offLuma = luma(pxAt(mx, scrollOrigin.y() + 150.0));
        EXPECT_GT(onLuma, offLuma + 8.0) << "Missing frame line on lane at frame " << f;
    }

    // Whole-second line at 0.0 s (x = inset) must be strictly stronger than a regular frame line.
    const double sec0X = scrollOrigin.x() + std::round(inset);
    const double secOn = luma(pxAt(sec0X, scrollOrigin.y() + 150.0));
    EXPECT_GT(secOn, laneOn + 10.0)
        << "Second line not stronger than frame line at 600 px/s (sec=" << secOn << " frame=" << laneOn << ")";

    // Verify at 260 px/s too (~8.67 px/frame)
    const double dpr260 = img260.devicePixelRatio();
    auto px260 = [&](double sceneX, double sceneY) -> QColor {
        return img260.pixelColor(static_cast<int>(std::llround(sceneX * dpr260)),
                                 static_cast<int>(std::llround(sceneY * dpr260)));
    };
    const double f2_260 = scrollOrigin.x() + std::round(inset + (2.0 / 30.0) * 260.0);
    const double m2_260 = f2_260 + 4.0;
    EXPECT_GT(luma(px260(f2_260, scrollOrigin.y() + 150.0)),
              luma(px260(m2_260, scrollOrigin.y() + 150.0)) + 3.0)
        << "Frame line not visibly painted on track lane at 260 px/s";

    h.window.reset();
    h.engine.reset();
    h.workspace->shutdown();
}

// Three touching 4 s clips on V1 (each with 4 s of spare media on both sides) and a title on V2
class TimelineClipDragTest : public TimelinePlayheadDragTest {
protected:
    static void seedClips(AppWorkspace& workspace) {
        const core::SequenceId seqId = workspace.project()->activeSequenceId();
        core::MediaAsset asset;
        asset.id = core::AssetId{"drag_asset"};
        asset.name = "Drag";
        asset.kind = core::MediaKind::Video;
        asset.duration = core::RationalTime{12 * 30, core::kRate30};
        ASSERT_TRUE(workspace.project()->executeCommand(
            std::make_unique<core::AddAssetCommand>(std::move(asset))));

        const auto insert = [&](const char* id, const char* track, core::ClipSource source, int start,
                                int duration, int sourceIn) {
            core::Clip clip;
            clip.id = core::ClipId{id};
            clip.name = id;
            clip.source = std::move(source);
            clip.timelineStart = core::RationalTime{start, core::kRate30};
            clip.duration = core::RationalTime{duration, core::kRate30};
            clip.sourceIn = core::RationalTime{sourceIn, core::kRate30};
            ASSERT_TRUE(workspace.project()->executeCommand(std::make_unique<core::InsertClipCommand>(
                seqId, core::TrackId{track}, std::move(clip))));
        };
        const core::MediaClipSource media{core::AssetId{"drag_asset"}};
        insert("left", "v1", media, 0, 120, 120);
        insert("mid", "v1", media, 120, 120, 120);
        insert("right", "v1", media, 240, 120, 120);
        insert("title", "v2", core::TextClipSource{.text = "Title"}, 15, 60, 0);
        workspace.timeline()->setSnappingEnabled(false);
    }

    void open() {
        h = loadPanel(&seedClips);
        ASSERT_NE(h.panel, nullptr);
        h.workspace->timeline()->setPixelsPerSecond(60.0); // 2 px per frame
        pumpMs(30);
        sMessages_.clear();
        previousHandler_ = qInstallMessageHandler(&collectMessage);
        handlerInstalled_ = true;
    }

    void TearDown() override {
        if (handlerInstalled_) {
            qInstallMessageHandler(previousHandler_);
        }
        EXPECT_TRUE(sMessages_.isEmpty()) << sMessages_.join(QLatin1Char('\n')).toStdString();
        h.window.reset();
        h.engine.reset();
        if (h.workspace) {
            h.workspace->shutdown();
        }
        h.workspace.reset();
        TimelinePlayheadDragTest::TearDown();
    }

    static void collectMessage(QtMsgType type, const QMessageLogContext&, const QString& text) {
        if (type != QtDebugMsg && type != QtInfoMsg) {
            sMessages_.push_back(text);
        }
    }

    static QQuickItem* findClip(QQuickItem* root, const QString& clipId) {
        for (QQuickItem* child : root->childItems()) {
            if (child->property("draggingBody").isValid() &&
                child->property("modelData").toMap().value(QStringLiteral("clipId")) == clipId) {
                return child;
            }
            if (QQuickItem* hit = findClip(child, clipId)) {
                return hit;
            }
        }
        return nullptr;
    }

    [[nodiscard]] QQuickItem* clipItem(const char* id) const {
        return findClip(h.panel, QString::fromLatin1(id));
    }

    struct Placement {
        std::string track;
        std::int64_t start = -1;
        std::int64_t duration = -1;
        std::int64_t sourceIn = -1;
        bool operator==(const Placement&) const = default;
        friend std::ostream& operator<<(std::ostream& os, const Placement& p) {
            return os << p.track << " start " << p.start << " duration " << p.duration << " source "
                      << p.sourceIn;
        }
    };

    [[nodiscard]] Placement at(const char* id) const {
        for (const core::Track& t : h.workspace->project()->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) {
                if (c.id.value() == id) {
                    const auto frames = [](const core::RationalTime& time) {
                        return static_cast<std::int64_t>(std::llround(time.toSecondsDouble() * 30.0));
                    };
                    return {t.id.value(), frames(c.timelineStart), frames(c.duration), frames(c.sourceIn)};
                }
            }
        }
        return {};
    }

    // Pixel in the middle of the clip's height, counted from its left edge (or its right edge if negative)
    [[nodiscard]] QPointF pointOn(const char* id, double x) const {
        const QQuickItem* item = clipItem(id);
        EXPECT_NE(item, nullptr) << id;
        return item == nullptr ? QPointF()
                               : item->mapToScene(QPointF(x < 0.0 ? item->width() + x : x,
                                                          item->height() * 0.5));
    }

    void press(const QPointF& pos) { sendMouse(*h.window, QEvent::MouseButtonPress, pos); }
    void release(const QPointF& pos) {
        sendMouse(*h.window, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
        pumpMs(20);
    }
    // Many small steps, as a real mouse sends them
    void moveBy(const QPointF& from, const QPointF& delta) {
        for (int i = 1; i <= 20; ++i) {
            sendMouse(*h.window, QEvent::MouseMove, from + delta * (i / 20.0));
            pumpMs(2);
        }
    }
    void drag(const QPointF& from, const QPointF& delta) {
        press(from);
        moveBy(from, delta);
        release(from + delta);
    }

    Harness h;
    inline static QStringList sMessages_;
    QtMessageHandler previousHandler_ = nullptr;
    bool handlerInstalled_ = false;
};

TEST_F(TimelineClipDragTest, DraggingAClipSavesItsNewTimeAndTrack) {
    open();
    const double lane = h.panel->property("laneHeight").toDouble();

    // Along its own track, 90 px = 45 frames; one undo step brings it back
    drag(pointOn("title", 40.0), QPointF(90.0, 0.0));
    EXPECT_EQ(at("title"), (Placement{"v2", 60, 60, 0}));
    ASSERT_NE(clipItem("title"), nullptr);
    EXPECT_FALSE(clipItem("title")->property("draggingBody").toBool());
    h.workspace->project()->undo();
    pumpMs(20);
    EXPECT_EQ(at("title"), (Placement{"v2", 15, 60, 0}));

    // Down one track to the free space after the last clip, in front of that track all the way
    const QPointF grip = pointOn("title", 40.0);
    press(grip);
    moveBy(grip, QPointF(750.0, lane));
    ASSERT_NE(clipItem("title"), nullptr);
    EXPECT_GT(clipItem("title")->parentItem()->z(), clipItem("mid")->parentItem()->z());
    release(grip + QPointF(750.0, lane));
    EXPECT_EQ(at("title"), (Placement{"v1", 390, 60, 0}));
    ASSERT_NE(clipItem("title"), nullptr);
    EXPECT_EQ(clipItem("title")->property("modelData").toMap().value("trackId").toString(), "v1");

    // Picture cannot go to a sound track: the clip returns to its place
    drag(pointOn("title", 40.0), QPointF(0.0, lane));
    EXPECT_EQ(at("title"), (Placement{"v1", 390, 60, 0}));
    ASSERT_NE(clipItem("title"), nullptr);
    EXPECT_FALSE(clipItem("title")->property("draggingBody").toBool());
    EXPECT_EQ(clipItem("title")->y(), 3.0);
}

TEST_F(TimelineClipDragTest, EdgeTrimFollowsTheWholeDragAndKeepsTheSameItem) {
    open();
    QQuickItem* const before = clipItem("title");
    ASSERT_NE(before, nullptr);

    const QPointF rightEdge = pointOn("title", -3.0);
    press(rightEdge);
    moveBy(rightEdge, QPointF(80.0, 0.0));
    EXPECT_TRUE(h.workspace->timeline()->isTrimGestureActive());
    EXPECT_EQ(clipItem("title"), before) << "The clip under the mouse was created again";
    EXPECT_EQ(at("title"), (Placement{"v2", 15, 100, 0}));
    moveBy(rightEdge + QPointF(80.0, 0.0), QPointF(-40.0, 0.0));
    release(rightEdge + QPointF(40.0, 0.0));
    EXPECT_FALSE(h.workspace->timeline()->isTrimGestureActive());
    EXPECT_EQ(at("title"), (Placement{"v2", 15, 80, 0}));
    EXPECT_NEAR(clipItem("title")->width(), 160.0, 0.01);

    // The whole drag is one undo step
    h.workspace->project()->undo();
    pumpMs(20);
    EXPECT_EQ(at("title"), (Placement{"v2", 15, 60, 0}));

    drag(pointOn("right", 3.0), QPointF(60.0, 0.0));
    EXPECT_EQ(at("right"), (Placement{"v1", 270, 90, 150}));
    EXPECT_FALSE(h.workspace->timeline()->isTrimGestureActive());
}

TEST_F(TimelineClipDragTest, RippleRollSlipAndSlideFollowTheWholeDrag) {
    open();
    auto* timeline = h.workspace->timeline();
    const auto undo = [&] {
        h.workspace->project()->undo();
        pumpMs(20);
        EXPECT_EQ(at("left"), (Placement{"v1", 0, 120, 120}));
        EXPECT_EQ(at("mid"), (Placement{"v1", 120, 120, 120}));
        EXPECT_EQ(at("right"), (Placement{"v1", 240, 120, 120}));
        EXPECT_FALSE(timeline->isTrimGestureActive());
    };

    timeline->setActiveToolMode(static_cast<int>(core::TrimToolMode::Ripple));
    drag(pointOn("mid", -3.0), QPointF(-60.0, 0.0));
    EXPECT_EQ(at("mid"), (Placement{"v1", 120, 90, 120}));
    EXPECT_EQ(at("right"), (Placement{"v1", 210, 120, 120}));
    undo();

    timeline->setActiveToolMode(static_cast<int>(core::TrimToolMode::Roll));
    drag(pointOn("mid", -4.0), QPointF(60.0, 0.0));
    EXPECT_EQ(at("mid"), (Placement{"v1", 120, 150, 120}));
    EXPECT_EQ(at("right"), (Placement{"v1", 270, 90, 150}));
    undo();

    timeline->setActiveToolMode(static_cast<int>(core::TrimToolMode::Slip));
    drag(pointOn("mid", 100.0), QPointF(-60.0, 0.0));
    EXPECT_EQ(at("mid"), (Placement{"v1", 120, 120, 150}));
    undo();

    timeline->setActiveToolMode(static_cast<int>(core::TrimToolMode::Slide));
    drag(pointOn("mid", 100.0), QPointF(60.0, 0.0));
    EXPECT_EQ(at("left"), (Placement{"v1", 0, 150, 120}));
    EXPECT_EQ(at("mid"), (Placement{"v1", 150, 120, 120}));
    EXPECT_EQ(at("right"), (Placement{"v1", 270, 90, 150}));
    undo();
}

TEST_F(TimelineClipDragTest, TrimsWithSnappingFollowEveryFrameButStillSnapToOtherClips) {
    open();
    auto* timeline = h.workspace->timeline();
    timeline->setSnappingEnabled(true);
    h.workspace->playback()->seekSeconds(11.0);

    // 2 px per frame: every step counts, although the next cut is always within snapping distance
    const auto expectSmooth = [&](core::TrimToolMode mode, double grab, auto framesMoved) {
        timeline->setActiveToolMode(static_cast<int>(mode));
        const QPointF from = pointOn("mid", grab);
        press(from);
        for (int frames = 1; frames <= 12; ++frames) {
            sendMouse(*h.window, QEvent::MouseMove, from - QPointF(frames * 2.0, 0.0));
            EXPECT_EQ(framesMoved(), -frames) << timeline->activeToolName().toStdString();
        }
        release(from - QPointF(24.0, 0.0));
        h.workspace->project()->undo();
        pumpMs(20);
        EXPECT_EQ(at("mid"), (Placement{"v1", 120, 120, 120}));
    };
    expectSmooth(core::TrimToolMode::Ripple, -3.0, [&] { return at("mid").duration - 120; });
    expectSmooth(core::TrimToolMode::Roll, 3.0, [&] { return at("mid").start - 120; });
    expectSmooth(core::TrimToolMode::Slide, 100.0, [&] { return at("mid").start - 120; });

    // The title on V2 ends at frame 75: a cut dragged to frame 77 snaps to it
    timeline->setActiveToolMode(static_cast<int>(core::TrimToolMode::Roll));
    drag(pointOn("mid", 3.0), QPointF(-86.0, 0.0));
    EXPECT_EQ(at("mid").start, 75);
    EXPECT_EQ(at("left").duration, 75);
}

TEST_F(TimelineClipDragTest, TrackListDoesNotTakeOverADragWhenItCanScroll) {
    open();
    for (int i = 0; i < 6; ++i) {
        core::Track track;
        track.id = core::TrackId{"extra" + std::to_string(i)};
        track.name = "Extra";
        track.type = core::TrackType::Video;
        ASSERT_TRUE(h.workspace->project()->executeCommand(std::make_unique<core::AddTrackCommand>(
            h.workspace->project()->activeSequenceId(), std::move(track), std::size_t{0})));
    }
    pumpMs(30);
    QQuickItem* flick = h.panel->findChild<QQuickItem*>(QStringLiteral("tracksVerticalFlick"));
    ASSERT_NE(flick, nullptr);
    ASSERT_TRUE(flick->property("interactive").toBool());

    const double lane = h.panel->property("laneHeight").toDouble();
    drag(pointOn("title", 40.0), QPointF(30.0, 2.0 * lane));
    EXPECT_EQ(at("title"), (Placement{"extra0", 30, 60, 0}));
    EXPECT_DOUBLE_EQ(flick->property("contentY").toDouble(), 0.0);
}

TEST_F(TimelineClipDragTest, GestureEndsWhenTheClipDisappearsDuringTheDrag) {
    open();
    const QPointF rightEdge = pointOn("title", -3.0);
    press(rightEdge);
    moveBy(rightEdge, QPointF(20.0, 0.0));
    ASSERT_TRUE(h.workspace->timeline()->isTrimGestureActive());
    ASSERT_TRUE(h.workspace->timeline()->deleteSelectedClip(false));
    pumpMs(20);
    EXPECT_FALSE(h.workspace->timeline()->isTrimGestureActive());
    release(rightEdge);
}

TEST_F(TimelineClipDragTest, ClipItemsSurviveSelectionAndEditsOfOtherClips) {
    open();
    QQuickItem* const mid = clipItem("mid");
    ASSERT_NE(mid, nullptr);
    h.workspace->timeline()->selectClip(QStringLiteral("left"));
    ASSERT_TRUE(h.workspace->timeline()->deleteSelectedClip(true));
    pumpMs(20);
    EXPECT_EQ(clipItem("left"), nullptr);
    EXPECT_EQ(clipItem("mid"), mid);
    EXPECT_NEAR(mid->x(), h.panel->property("timeZeroInsetPx").toDouble(), 0.01);
    h.workspace->project()->undo();
    pumpMs(20);
    EXPECT_NE(clipItem("left"), nullptr);
    EXPECT_EQ(clipItem("mid"), mid);
}

} // namespace
} // namespace cutpro::app
