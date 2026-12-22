import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: panel
    required property var workspace

    readonly property double pps: panel.workspace.timeline.pixelsPerSecond
    readonly property int headerWidth: 212
    readonly property int rulerHeight: 26
    readonly property int laneHeight: 54
    readonly property double contentDurationSec: Math.max(30.0, panel.workspace.timeline.totalDurationSeconds + 15.0)
    readonly property double canvasWidthPx: Math.max(timelineScroll.width, contentDurationSec * pps)

    color: "#0E1117"
    border.color: "#222736"
    border.width: 1

    component ToolBtn: Button {
        implicitHeight: 26
        background: Rectangle {
            radius: 4
            color: !parent.enabled ? "#141720" : (parent.down ? "#2B3347" : (parent.hovered ? "#222838" : "#181C27"))
            border.color: "#2D3548"
        }
        contentItem: Text {
            leftPadding: 8
            rightPadding: 8
            text: parent.text
            color: parent.enabled ? "#E5E7EB" : "#5A6275"
            font.pixelSize: 11
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    component TrackFlagPill: Button {
        id: pill
        property color activeColor: "#2563EB"
        implicitWidth: 26
        implicitHeight: 18
        checkable: true
        background: Rectangle {
            radius: 3
            color: pill.checked ? pill.activeColor : "#191E2A"
            border.color: pill.checked ? Qt.lighter(pill.activeColor, 1.3) : "#2E364A"
        }
        contentItem: Text {
            text: pill.text
            color: pill.checked ? "#FFFFFF" : "#9CA3AF"
            font.pixelSize: 9
            font.weight: Font.Bold
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Timeline Action Toolbar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            color: "#131720"
            border.color: "#222736"
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 6

                ToolBtn {
                    text: "Split (S)"
                    onClicked: panel.workspace.timeline.splitAtPlayhead()
                }

                ToolBtn {
                    text: "Delete"
                    enabled: panel.workspace.timeline.selectedClipId.length > 0
                    onClicked: panel.workspace.timeline.deleteSelectedClip(false)
                }

                ToolBtn {
                    text: "Ripple Del"
                    enabled: panel.workspace.timeline.selectedClipId.length > 0
                    onClicked: panel.workspace.timeline.deleteSelectedClip(true)
                }

                Rectangle {
                    width: 1
                    Layout.preferredHeight: 18
                    color: "#293042"
                }

                Button {
                    id: snapBtn
                    checkable: true
                    checked: panel.workspace.timeline.snappingEnabled
                    text: checked ? "Snap: ON" : "Snap: OFF"
                    implicitHeight: 26
                    onToggled: panel.workspace.timeline.snappingEnabled = checked
                    background: Rectangle {
                        radius: 4
                        color: snapBtn.checked ? "#162C4E" : "#181C27"
                        border.color: snapBtn.checked ? "#3B82F6" : "#2D3548"
                    }
                    contentItem: Text {
                        leftPadding: 8
                        rightPadding: 8
                        text: snapBtn.text
                        color: snapBtn.checked ? "#93C5FD" : "#9CA3AF"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Item { Layout.fillWidth: true }

                Text {
                    text: panel.workspace.project.statusMessage
                    color: "#9CA3AF"
                    font.pixelSize: 11
                    elide: Text.ElideRight
                    Layout.maximumWidth: 360
                }

                Item { Layout.fillWidth: true }

                ToolBtn {
                    text: "-"
                    onClicked: panel.workspace.timeline.zoomOut()
                }

                Slider {
                    implicitWidth: 96
                    from: 12.0
                    to: 350.0
                    value: panel.workspace.timeline.pixelsPerSecond
                    onMoved: panel.workspace.timeline.pixelsPerSecond = value
                }

                ToolBtn {
                    text: "+"
                    onClicked: panel.workspace.timeline.zoomIn()
                }
            }
        }

        // Track Headers + Virtualized Scrollable Lanes
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Left Track Header Column
            Rectangle {
                Layout.preferredWidth: panel.headerWidth
                Layout.fillHeight: true
                color: "#12151E"
                border.color: "#222736"
                border.width: 1
                clip: true

                Column {
                    width: parent.width
                    y: -tracksVerticalFlick.contentY

                    Rectangle {
                        width: parent.width
                        height: panel.rulerHeight
                        color: "#151924"
                        border.color: "#23293A"

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.leftMargin: 10
                            text: "TRACKS"
                            color: "#6B7280"
                            font.pixelSize: 10
                            font.weight: Font.Bold
                        }
                    }

                    Repeater {
                        model: panel.workspace.timeline.trackModel

                        delegate: Rectangle {
                            id: hdrDelegate
                            required property string trackId
                            required property string trackName
                            required property bool isVideoTrack
                            required property bool muted
                            required property bool solo
                            required property bool locked
                            required property bool syncLock
                            required property bool magnetic

                            width: panel.headerWidth
                            height: panel.laneHeight
                            color: hdrDelegate.isVideoTrack ? "#141824" : "#12191E"
                            border.color: "#222838"

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 6
                                spacing: 4

                                Text {
                                    Layout.fillWidth: true
                                    text: hdrDelegate.trackName
                                    color: hdrDelegate.isVideoTrack ? "#BFDBFE" : "#A7F3D0"
                                    font.pixelSize: 11
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }

                                RowLayout {
                                    spacing: 4

                                    TrackFlagPill {
                                        text: "M"
                                        checked: hdrDelegate.muted
                                        activeColor: "#DC2626"
                                        ToolTip.visible: hovered
                                        ToolTip.text: "Mute Track"
                                        onClicked: panel.workspace.timeline.toggleTrackMute(hdrDelegate.trackId)
                                    }

                                    TrackFlagPill {
                                        visible: !hdrDelegate.isVideoTrack
                                        text: "S"
                                        checked: hdrDelegate.solo
                                        activeColor: "#D97706"
                                        ToolTip.visible: hovered
                                        ToolTip.text: "Solo Audio Track"
                                        onClicked: panel.workspace.timeline.toggleTrackSolo(hdrDelegate.trackId)
                                    }

                                    TrackFlagPill {
                                        text: "L"
                                        checked: hdrDelegate.locked
                                        activeColor: "#7C3AED"
                                        ToolTip.visible: hovered
                                        ToolTip.text: "Lock Track"
                                        onClicked: panel.workspace.timeline.toggleTrackLock(hdrDelegate.trackId)
                                    }

                                    TrackFlagPill {
                                        text: "Sy"
                                        checked: hdrDelegate.syncLock
                                        activeColor: "#0284C7"
                                        ToolTip.visible: hovered
                                        ToolTip.text: "Sync Lock"
                                        onClicked: panel.workspace.timeline.toggleTrackSyncLock(hdrDelegate.trackId)
                                    }

                                    TrackFlagPill {
                                        text: "Mg"
                                        checked: hdrDelegate.magnetic
                                        activeColor: "#059669"
                                        ToolTip.visible: hovered
                                        ToolTip.text: "Magnetic Ripple Track"
                                        onClicked: panel.workspace.timeline.toggleTrackMagnetic(hdrDelegate.trackId)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Right Horizontally + Vertically Virtualized Timeline Canvas
            Flickable {
                id: timelineScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: panel.canvasWidthPx
                contentHeight: height
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                onContentXChanged: {
                    panel.workspace.timeline.updateViewportWindow(contentX, width)
                    rulerCanvas.requestPaint()
                }
                onWidthChanged: {
                    panel.workspace.timeline.updateViewportWindow(contentX, width)
                    rulerCanvas.requestPaint()
                }

                Connections {
                    target: panel.workspace.timeline
                    function onZoomChanged() { rulerCanvas.requestPaint() }
                }

                Item {
                    width: panel.canvasWidthPx
                    height: timelineScroll.height

                    // Time Ruler (virtualized Canvas drawing only visible viewport tick marks)
                    Rectangle {
                        id: rulerBox
                        x: 0
                        y: 0
                        width: parent.width
                        height: panel.rulerHeight
                        color: "#151924"
                        border.color: "#23293A"

                        Canvas {
                            id: rulerCanvas
                            x: timelineScroll.contentX
                            y: 0
                            width: timelineScroll.width
                            height: parent.height

                            onPaint: {
                                var ctx = getContext("2d")
                                ctx.clearRect(0, 0, width, height)
                                var pps = panel.pps
                                if (pps <= 0) return

                                var majorStepSec = pps >= 120 ? 1 : (pps >= 50 ? 2 : (pps >= 24 ? 5 : 10))
                                var startSec = Math.max(0, Math.floor(timelineScroll.contentX / pps / majorStepSec) * majorStepSec)
                                var endSec = Math.ceil((timelineScroll.contentX + width) / pps)

                                ctx.font = "10px Consolas"
                                ctx.fillStyle = "#9CA3AF"
                                ctx.strokeStyle = "#333B52"
                                ctx.lineWidth = 1

                                for (var s = startSec; s <= endSec; s += majorStepSec) {
                                    var localX = Math.round(s * pps - timelineScroll.contentX) + 0.5
                                    ctx.beginPath()
                                    ctx.moveTo(localX, height - 10)
                                    ctx.lineTo(localX, height)
                                    ctx.stroke()

                                    var mins = Math.floor(s / 60)
                                    var secs = s % 60
                                    var lbl = (mins < 10 ? "0" : "") + mins + ":" + (secs < 10 ? "0" : "") + secs
                                    ctx.fillText(lbl, localX + 4, 13)
                                }
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            onPressed: function(mouse) {
                                panel.workspace.playback.seekSeconds(Math.max(0.0, mouse.x / panel.pps))
                            }
                            onPositionChanged: function(mouse) {
                                if (pressed) {
                                    panel.workspace.playback.seekSeconds(Math.max(0.0, mouse.x / panel.pps))
                                }
                            }
                        }
                    }

                    // Vertically scrollable Track Lanes
                    Flickable {
                        id: tracksVerticalFlick
                        x: 0
                        y: panel.rulerHeight
                        width: parent.width
                        height: parent.height - panel.rulerHeight
                        contentWidth: width
                        contentHeight: lanesColumn.implicitHeight
                        clip: true
                        interactive: contentHeight > height

                        Column {
                            id: lanesColumn
                            width: parent.width

                            Repeater {
                                id: laneRepeater
                                model: panel.workspace.timeline.trackModel

                                delegate: Rectangle {
                                    id: laneItem
                                    required property int index
                                    required property string trackId
                                    required property bool isVideoTrack
                                    required property bool locked
                                    required property var visibleClips

                                    width: lanesColumn.width
                                    height: panel.laneHeight
                                    color: (laneItem.index % 2 === 0) ? "#0F131B" : "#121722"
                                    border.color: "#1D2332"

                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: function(mouse) {
                                            panel.workspace.timeline.clearSelection()
                                            panel.workspace.playback.seekSeconds(Math.max(0.0, mouse.x / panel.pps))
                                        }
                                    }

                                    // Virtualized visible clip items ONLY
                                    Repeater {
                                        model: laneItem.visibleClips

                                        delegate: Rectangle {
                                            id: clipBox
                                            required property var modelData

                                            property bool draggingBody: false
                                            property double dragPreviewStartSec: 0.0
                                            property int dragTargetRowDelta: 0
                                            property bool trimmingLeft: false
                                            property bool trimmingRight: false
                                            property double trimDeltaPx: 0.0

                                            readonly property double baseX: modelData.startSec * panel.pps
                                            readonly property double baseW: Math.max(8.0, modelData.durationSec * panel.pps)

                                            x: draggingBody
                                               ? (dragPreviewStartSec * panel.pps)
                                               : (trimmingLeft ? (baseX + trimDeltaPx) : baseX)
                                            y: draggingBody
                                               ? (4 + dragTargetRowDelta * panel.laneHeight)
                                               : 4
                                            z: (draggingBody || trimmingLeft || trimmingRight) ? 20 : (modelData.selected ? 5 : 1)
                                            width: trimmingLeft
                                                   ? Math.max(8.0, baseW - trimDeltaPx)
                                                   : (trimmingRight ? Math.max(8.0, baseW + trimDeltaPx) : baseW)
                                            height: panel.laneHeight - 8
                                            radius: 5
                                            clip: true

                                            color: modelData.isVideo
                                                   ? (modelData.selected ? "#244B82" : "#1B365D")
                                                   : (modelData.selected ? "#1B5E49" : "#144536")
                                            border.width: modelData.selected ? 2 : 1
                                            border.color: modelData.selected
                                                          ? "#F59E0B"
                                                          : (modelData.isVideo ? "#3B82F6" : "#10B981")

                                            // Sliced Audio Waveform Canvas (zero per-bar QQuickItem overhead!)
                                            Canvas {
                                                id: waveCanvas
                                                anchors.fill: parent
                                                anchors.topMargin: 18
                                                anchors.bottomMargin: 3
                                                anchors.leftMargin: 4
                                                anchors.rightMargin: 4
                                                property var peaks: clipBox.modelData.waveformPeaks
                                                onPeaksChanged: requestPaint()
                                                onWidthChanged: requestPaint()

                                                onPaint: {
                                                    var ctx = getContext("2d")
                                                    ctx.clearRect(0, 0, width, height)
                                                    var arr = peaks
                                                    if (!arr || arr.length === 0 || width < 6 || height < 4) return

                                                    ctx.fillStyle = clipBox.modelData.isVideo ? "#6693C5FD" : "#886EE7B7"
                                                    var count = arr.length
                                                    var barStep = width / count
                                                    var barW = Math.max(1.0, barStep - 1.0)
                                                    for (var i = 0; i < count; ++i) {
                                                        var amp = Math.max(0.05, Math.min(1.0, arr[i]))
                                                        var bh = amp * height
                                                        ctx.fillRect(i * barStep, height - bh, barW, bh)
                                                    }
                                                }
                                            }

                                            Row {
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                anchors.margins: 4
                                                spacing: 5

                                                Image {
                                                    width: 26
                                                    height: 16
                                                    source: clipBox.modelData.thumbnailUrl
                                                    fillMode: Image.PreserveAspectCrop
                                                    asynchronous: true
                                                    visible: clipBox.modelData.isVideo &&
                                                             clipBox.modelData.thumbnailUrl.length > 0 &&
                                                             clipBox.width > 48
                                                }

                                                Text {
                                                    text: (clipBox.modelData.linked ? "🔗 " : "") + clipBox.modelData.name
                                                    color: "#F9FAFB"
                                                    font.pixelSize: 10
                                                    font.weight: Font.Medium
                                                    elide: Text.ElideRight
                                                    width: Math.max(0, clipBox.width - 40)
                                                }
                                            }

                                            // Center Body Move Area
                                            MouseArea {
                                                id: bodyDragArea
                                                anchors.fill: parent
                                                anchors.leftMargin: 7
                                                anchors.rightMargin: 7
                                                enabled: !laneItem.locked
                                                cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor

                                                property double pressSceneX: 0.0
                                                property double pressSceneY: 0.0
                                                property double initialStartSec: 0.0

                                                onPressed: function(mouse) {
                                                    panel.workspace.timeline.selectClip(clipBox.modelData.clipId)
                                                    var pt = mapToItem(lanesColumn, mouse.x, mouse.y)
                                                    pressSceneX = pt.x
                                                    pressSceneY = pt.y
                                                    initialStartSec = clipBox.modelData.startSec
                                                    clipBox.dragPreviewStartSec = initialStartSec
                                                    clipBox.dragTargetRowDelta = 0
                                                }

                                                onPositionChanged: function(mouse) {
                                                    if (!pressed) return
                                                    var pt = mapToItem(lanesColumn, mouse.x, mouse.y)
                                                    var dx = pt.x - pressSceneX
                                                    var dy = pt.y - pressSceneY
                                                    if (!clipBox.draggingBody && (Math.abs(dx) > 3 || Math.abs(dy) > 6)) {
                                                        clipBox.draggingBody = true
                                                    }
                                                    if (clipBox.draggingBody) {
                                                        var rawSec = Math.max(0.0, initialStartSec + dx / panel.pps)
                                                        clipBox.dragPreviewStartSec = panel.workspace.timeline.previewSnapSeconds(
                                                            rawSec, clipBox.modelData.clipId, 10.0)
                                                        clipBox.dragTargetRowDelta = Math.round(dy / panel.laneHeight)
                                                    }
                                                }

                                                onReleased: {
                                                    if (clipBox.draggingBody) {
                                                        var targetRow = Math.max(0, Math.min(
                                                            laneRepeater.count - 1,
                                                            laneItem.index + clipBox.dragTargetRowDelta))
                                                        var targetTid = panel.workspace.timeline.trackModel.trackIdAtRow(targetRow)
                                                        if (targetTid.length === 0) {
                                                            targetTid = laneItem.trackId
                                                        }
                                                        panel.workspace.timeline.moveClip(
                                                            clipBox.modelData.clipId,
                                                            targetTid,
                                                            clipBox.dragPreviewStartSec)
                                                    }
                                                    clipBox.draggingBody = false
                                                    clipBox.dragTargetRowDelta = 0
                                                    panel.workspace.timeline.clearSnapGuide()
                                                }

                                                onCanceled: {
                                                    clipBox.draggingBody = false
                                                    clipBox.dragTargetRowDelta = 0
                                                    panel.workspace.timeline.clearSnapGuide()
                                                }
                                            }

                                            // Left Trim Handle (Trim In)
                                            Rectangle {
                                                anchors.left: parent.left
                                                anchors.top: parent.top
                                                anchors.bottom: parent.bottom
                                                width: 7
                                                color: leftTrimArea.containsMouse || clipBox.trimmingLeft ? "#88FBBF24" : "transparent"

                                                MouseArea {
                                                    id: leftTrimArea
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    enabled: !laneItem.locked
                                                    cursorShape: Qt.SizeHorCursor
                                                    property double startLaneX: 0.0

                                                    onPressed: function(mouse) {
                                                        panel.workspace.timeline.selectClip(clipBox.modelData.clipId)
                                                        startLaneX = mapToItem(laneItem, mouse.x, 0).x
                                                        clipBox.trimDeltaPx = 0.0
                                                        clipBox.trimmingLeft = true
                                                    }
                                                    onPositionChanged: function(mouse) {
                                                        if (!pressed) return
                                                        var curX = mapToItem(laneItem, mouse.x, 0).x
                                                        clipBox.trimDeltaPx = Math.min(clipBox.baseW - 10.0, curX - startLaneX)
                                                    }
                                                    onReleased: {
                                                        if (clipBox.trimmingLeft && Math.abs(clipBox.trimDeltaPx) > 1.0) {
                                                            panel.workspace.timeline.trimClip(
                                                                clipBox.modelData.clipId,
                                                                true,
                                                                clipBox.trimDeltaPx / panel.pps)
                                                        }
                                                        clipBox.trimmingLeft = false
                                                        clipBox.trimDeltaPx = 0.0
                                                    }
                                                }
                                            }

                                            // Right Trim Handle (Trim Out)
                                            Rectangle {
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                anchors.bottom: parent.bottom
                                                width: 7
                                                color: rightTrimArea.containsMouse || clipBox.trimmingRight ? "#88FBBF24" : "transparent"

                                                MouseArea {
                                                    id: rightTrimArea
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    enabled: !laneItem.locked
                                                    cursorShape: Qt.SizeHorCursor
                                                    property double startLaneX: 0.0

                                                    onPressed: function(mouse) {
                                                        panel.workspace.timeline.selectClip(clipBox.modelData.clipId)
                                                        startLaneX = mapToItem(laneItem, mouse.x, 0).x
                                                        clipBox.trimDeltaPx = 0.0
                                                        clipBox.trimmingRight = true
                                                    }
                                                    onPositionChanged: function(mouse) {
                                                        if (!pressed) return
                                                        var curX = mapToItem(laneItem, mouse.x, 0).x
                                                        clipBox.trimDeltaPx = Math.max(-(clipBox.baseW - 10.0), curX - startLaneX)
                                                    }
                                                    onReleased: {
                                                        if (clipBox.trimmingRight && Math.abs(clipBox.trimDeltaPx) > 1.0) {
                                                            panel.workspace.timeline.trimClip(
                                                                clipBox.modelData.clipId,
                                                                false,
                                                                clipBox.trimDeltaPx / panel.pps)
                                                        }
                                                        clipBox.trimmingRight = false
                                                        clipBox.trimDeltaPx = 0.0
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Live Snap Guide Line
                    Rectangle {
                        visible: panel.workspace.timeline.activeSnapGuideSeconds >= 0.0
                        x: Math.round(panel.workspace.timeline.activeSnapGuideSeconds * panel.pps)
                        y: 0
                        width: 1
                        height: parent.height
                        color: "#22D3EE"
                        z: 30
                    }

                    // Master Playhead Needle
                    Item {
                        x: Math.round(panel.workspace.playback.playheadSeconds * panel.pps)
                        y: 0
                        width: 1
                        height: parent.height
                        z: 40

                        Rectangle {
                            x: -5
                            y: 0
                            width: 11
                            height: 11
                            radius: 2
                            color: "#EF4444"
                        }

                        Rectangle {
                            x: 0
                            y: 0
                            width: 2
                            height: parent.height
                            color: "#EF4444"
                        }
                    }
                }
            }
        }
    }
}
