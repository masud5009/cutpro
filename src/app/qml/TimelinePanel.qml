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

    component TrimModeChip: Button {
        id: modeChip
        required property int modeCode
        required property string tipText
        readonly property bool isCurrent: panel.workspace.timeline.activeToolMode === modeChip.modeCode
        implicitHeight: 24
        onClicked: panel.workspace.timeline.setActiveToolMode(modeChip.modeCode)
        ToolTip.visible: hovered
        ToolTip.text: modeChip.tipText
        background: Rectangle {
            radius: 4
            color: modeChip.isCurrent ? "#1D4ED8" : (modeChip.hovered ? "#22293B" : "#151924")
            border.color: modeChip.isCurrent ? "#60A5FA" : "#2B3347"
        }
        contentItem: Text {
            leftPadding: 6
            rightPadding: 6
            text: modeChip.text
            color: modeChip.isCurrent ? "#FFFFFF" : "#D1D5DB"
            font.pixelSize: 10
            font.weight: modeChip.isCurrent ? Font.Bold : Font.Medium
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

                Button {
                    text: "+ Text"
                    implicitHeight: 26
                    onClicked: panel.workspace.timeline.addTextClip("Title Text", -1.0, 3.0)
                    background: Rectangle {
                        radius: 4
                        color: parent.hovered ? "#6B21A8" : "#581C87"
                        border.color: "#A855F7"
                    }
                    contentItem: Text {
                        leftPadding: 8
                        rightPadding: 8
                        text: parent.text
                        color: "#F3E8FF"
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Button {
                    text: "+ Sticker"
                    implicitHeight: 26
                    onClicked: panel.workspace.timeline.addStickerClip("builtin:pulse_ring", -1.0, 3.0)
                    background: Rectangle {
                        radius: 4
                        color: parent.hovered ? "#7C2D12" : "#5C210E"
                        border.color: "#F97316"
                    }
                    contentItem: Text {
                        leftPadding: 8
                        rightPadding: 8
                        text: parent.text
                        color: "#FFEDD5"
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Button {
                    text: "+ Dissolve"
                    implicitHeight: 26
                    enabled: panel.workspace.timeline.selectedClipId.length > 0 ||
                             panel.workspace.timeline.selectedTransitionId.length > 0
                    onClicked: panel.workspace.timeline.applyTransitionToSelection("cross_dissolve", -1.0)
                    background: Rectangle {
                        radius: 4
                        color: !parent.enabled ? "#161923" : (parent.hovered ? "#BE185D" : "#831843")
                        border.color: parent.enabled ? "#EC4899" : "#2D3548"
                    }
                    contentItem: Text {
                        leftPadding: 8
                        rightPadding: 8
                        text: parent.text
                        color: parent.enabled ? "#FCE7F3" : "#5A6275"
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Rectangle {
                    width: 1
                    Layout.preferredHeight: 18
                    color: "#293042"
                }

                ToolBtn {
                    text: "Split (S)"
                    onClicked: panel.workspace.timeline.splitAtPlayhead()
                }

                Button {
                    text: "❄ Freeze"
                    implicitHeight: 26
                    enabled: panel.workspace.timeline.canFreezeAtPlayhead
                    onClicked: panel.workspace.timeline.insertFreezeFrameAtPlayhead(3.0)
                    background: Rectangle {
                        radius: 4
                        color: !parent.enabled ? "#141720" : (parent.hovered ? "#0369A1" : "#075985")
                        border.color: parent.enabled ? "#38BDF8" : "#2D3548"
                    }
                    contentItem: Text {
                        leftPadding: 8
                        rightPadding: 8
                        text: parent.text
                        color: parent.enabled ? "#E0F2FE" : "#5A6275"
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                ToolBtn {
                    text: "Delete"
                    enabled: panel.workspace.timeline.selectedClipId.length > 0 ||
                             panel.workspace.timeline.selectedTransitionId.length > 0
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

                // Linked A/V Selection Toggle (`Alt` temporarily overrides for J/L-Cuts)
                Button {
                    id: linkToggleBtn
                    checkable: true
                    checked: panel.workspace.timeline.linkedSelectionEnabled
                    text: checked ? "🔗 Link" : "⛓ Unlink"
                    implicitHeight: 26
                    onToggled: panel.workspace.timeline.linkedSelectionEnabled = checked
                    ToolTip.visible: hovered
                    ToolTip.text: "Linked A/V Selection (Hold Alt while trimming/rolling for J/L-cut split edits)"
                    background: Rectangle {
                        radius: 4
                        color: linkToggleBtn.checked ? "#064E3B" : "#3B2508"
                        border.color: linkToggleBtn.checked ? "#10B981" : "#F59E0B"
                    }
                    contentItem: Text {
                        leftPadding: 7
                        rightPadding: 7
                        text: linkToggleBtn.text
                        color: linkToggleBtn.checked ? "#A7F3D0" : "#FEF3C7"
                        font.pixelSize: 10
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Rectangle {
                    width: 1
                    Layout.preferredHeight: 18
                    color: "#293042"
                }

                // Premiere Pro-Style Precision Trim Tool Bar (`V` | `B` | `N` | `Y` | `U`)
                RowLayout {
                    spacing: 3

                    TrimModeChip {
                        modeCode: 0
                        text: "V Select"
                        tipText: "Selection & Move Tool (V) — Hold Alt on edges for J/L split trim"
                    }
                    TrimModeChip {
                        modeCode: 1
                        text: "B Ripple"
                        tipText: "Ripple Edit Tool (B) — Trims In/Out & shifts sync-locked tracks"
                    }
                    TrimModeChip {
                        modeCode: 2
                        text: "N Roll"
                        tipText: "Rolling Edit Tool (N) — Rolls shared cut preserving total duration"
                    }
                    TrimModeChip {
                        modeCode: 3
                        text: "Y Slip"
                        tipText: "Slip Tool (Y) — Drag clip body to shift source In/Out window"
                    }
                    TrimModeChip {
                        modeCode: 4
                        text: "U Slide"
                        tipText: "Slide Tool (U) — Drag clip body to slide between adjacent neighbors"
                    }
                }

                Rectangle {
                    width: 1
                    Layout.preferredHeight: 18
                    color: "#293042"
                }

                // Keyframe & Cubic Bezier Curve Editor Toggle (`K`)
                Button {
                    id: kfGraphToggleBtn
                    checkable: true
                    checked: panel.workspace.keyframeGraph.panelVisible
                    text: checked ? "◆ Keyframes" : "◇ Keyframes"
                    implicitHeight: 24
                    onClicked: panel.workspace.keyframeGraph.togglePanel()
                    ToolTip.visible: hovered
                    ToolTip.text: "Toggle Keyframe & Cubic Bezier Curve Editor (K)"
                    background: Rectangle {
                        radius: 4
                        color: kfGraphToggleBtn.checked
                               ? "#78350F"
                               : (kfGraphToggleBtn.hovered ? "#22293B" : "#151924")
                        border.color: kfGraphToggleBtn.checked ? "#FBBF24" : "#2B3347"
                    }
                    contentItem: Text {
                        leftPadding: 7
                        rightPadding: 7
                        text: kfGraphToggleBtn.text
                        color: kfGraphToggleBtn.checked ? "#FEF3C7" : "#D1D5DB"
                        font.pixelSize: 10
                        font.weight: kfGraphToggleBtn.checked ? Font.Bold : Font.Medium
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
                    Layout.maximumWidth: 300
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
                                        onClicked: panel.workspace.timeline.toggleTrackMute(hdrDelegate.trackId)
                                    }

                                    TrackFlagPill {
                                        visible: !hdrDelegate.isVideoTrack
                                        text: "S"
                                        checked: hdrDelegate.solo
                                        activeColor: "#D97706"
                                        onClicked: panel.workspace.timeline.toggleTrackSolo(hdrDelegate.trackId)
                                    }

                                    TrackFlagPill {
                                        text: "L"
                                        checked: hdrDelegate.locked
                                        activeColor: "#7C3AED"
                                        onClicked: panel.workspace.timeline.toggleTrackLock(hdrDelegate.trackId)
                                    }

                                    TrackFlagPill {
                                        text: "Sy"
                                        checked: hdrDelegate.syncLock
                                        activeColor: "#0284C7"
                                        onClicked: panel.workspace.timeline.toggleTrackSyncLock(hdrDelegate.trackId)
                                    }

                                    TrackFlagPill {
                                        text: "Mg"
                                        checked: hdrDelegate.magnetic
                                        activeColor: "#059669"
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

                    // Time Ruler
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
                                    required property var visibleTransitions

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

                                    // Virtualized visible clip items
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

                                            color: slotClipDropArea.containsDrag
                                                   ? "#2B3266"
                                                   : (modelData.isUnfilledPlaceholder
                                                      ? (modelData.selected ? "#273056" : "#1C2340")
                                                      : (modelData.isFreezeFrame
                                                         ? (modelData.selected ? "#0E4B68" : "#0B3950")
                                                         : (modelData.clipKind === "caption"
                                                            ? (modelData.selected ? "#155E75" : "#0E4152")
                                                            : (modelData.clipKind === "text"
                                                               ? (modelData.selected ? "#4C1D95" : "#3B176E")
                                                               : (modelData.clipKind === "sticker"
                                                                  ? (modelData.selected ? "#7C2D12" : "#5C210E")
                                                                  : (modelData.isVideo
                                                                     ? (modelData.selected ? "#244B82" : "#1B365D")
                                                                     : (modelData.selected ? "#1B5E49" : "#144536")))))))
                                            border.width: (modelData.selected || slotClipDropArea.containsDrag) ? 2 : 1
                                            border.color: slotClipDropArea.containsDrag
                                                          ? "#A5B4FC"
                                                          : (modelData.selected
                                                             ? "#F59E0B"
                                                             : (modelData.isUnfilledPlaceholder
                                                                ? "#6366F1"
                                                                : (modelData.isFreezeFrame
                                                                   ? "#38BDF8"
                                                                   : (modelData.clipKind === "caption"
                                                                      ? "#22D3EE"
                                                                      : (modelData.clipKind === "text"
                                                                         ? "#A855F7"
                                                                         : (modelData.clipKind === "sticker"
                                                                            ? "#F97316"
                                                                            : (modelData.isVideo ? "#3B82F6" : "#10B981")))))))

                                            DropArea {
                                                id: slotClipDropArea
                                                anchors.fill: parent
                                                enabled: Boolean(clipBox.modelData.isPlaceholderSlot) && !laneItem.locked
                                                keys: ["text/x-cutpro-asset-id"]
                                                onDropped: function(drop) {
                                                    var aid = (drop.source && drop.source.cutproAssetId)
                                                              ? drop.source.cutproAssetId
                                                              : ""
                                                    if (aid.length > 0) {
                                                        panel.workspace.templates.replacePlaceholderByClipId(
                                                            clipBox.modelData.clipId, aid, -1)
                                                        drop.acceptProposedAction()
                                                    }
                                                }
                                            }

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
                                                    text: (clipBox.modelData.clipKind === "caption" ? "CC  " :
                                                          (clipBox.modelData.clipKind === "text" ? "T  " :
                                                          (clipBox.modelData.clipKind === "sticker" ? "✦  " :
                                                          (clipBox.modelData.linked ? "🔗 " : "")))) + clipBox.modelData.name
                                                    color: "#F9FAFB"
                                                    font.pixelSize: 10
                                                    font.weight: Font.Medium
                                                    elide: Text.ElideRight
                                                    width: Math.max(0, clipBox.width - clipBadgesRow.implicitWidth - 44)
                                                }
                                            }

                                            // Compact Clip Status Badges (Placeholder SLOT, Freeze, Reverse, Speed, Filter)
                                            Row {
                                                id: clipBadgesRow
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                anchors.margins: 4
                                                spacing: 3
                                                visible: clipBox.width > 42

                                                Rectangle {
                                                    visible: Boolean(clipBox.modelData.hasSplitOffset)
                                                    radius: 3
                                                    color: "#CC312E81"
                                                    border.color: "#FBBF24"
                                                    width: splitEditBadgeTxt.implicitWidth + 8
                                                    height: 14
                                                    Text {
                                                        id: splitEditBadgeTxt
                                                        anchors.centerIn: parent
                                                        text: String(clipBox.modelData.splitEditBadgeText || "")
                                                        color: "#FEF3C7"
                                                        font.pixelSize: 8
                                                        font.family: "Consolas"
                                                        font.weight: Font.Bold
                                                    }
                                                }

                                                Rectangle {
                                                    visible: Boolean(clipBox.modelData.hasBgRemoval)
                                                    radius: 3
                                                    color: Boolean(clipBox.modelData.bgMatteStale) ? "#CC78350F" : "#CC065F46"
                                                    border.color: Boolean(clipBox.modelData.bgMatteStale) ? "#F59E0B" : "#10B981"
                                                    width: bgBadgeTxt.implicitWidth + 8
                                                    height: 14
                                                    Text {
                                                        id: bgBadgeTxt
                                                        anchors.centerIn: parent
                                                        text: Boolean(clipBox.modelData.bgMatteStale) ? "BG !" : "BG"
                                                        color: Boolean(clipBox.modelData.bgMatteStale) ? "#FEF3C7" : "#D1FAE5"
                                                        font.pixelSize: 8
                                                        font.weight: Font.Bold
                                                    }
                                                }

                                                Rectangle {
                                                    visible: Boolean(clipBox.modelData.isUnfilledPlaceholder)
                                                    radius: 3
                                                    color: "#E6312E81"
                                                    border.color: "#818CF8"
                                                    width: slotBadgeTxt.implicitWidth + 8
                                                    height: 14
                                                    Text {
                                                        id: slotBadgeTxt
                                                        anchors.centerIn: parent
                                                        text: "SLOT"
                                                        color: "#E0E7FF"
                                                        font.pixelSize: 8
                                                        font.weight: Font.Bold
                                                    }
                                                }

                                                Rectangle {
                                                    visible: clipBox.modelData.isFreezeFrame
                                                    radius: 3
                                                    color: "#CC075985"
                                                    border.color: "#38BDF8"
                                                    width: freezeBadgeTxt.implicitWidth + 8
                                                    height: 14
                                                    Text {
                                                        id: freezeBadgeTxt
                                                        anchors.centerIn: parent
                                                        text: "❄ FREEZE"
                                                        color: "#E0F2FE"
                                                        font.pixelSize: 8
                                                        font.weight: Font.Bold
                                                    }
                                                }

                                                Rectangle {
                                                    visible: clipBox.modelData.isReversed
                                                    radius: 3
                                                    color: "#CC78350F"
                                                    border.color: "#F59E0B"
                                                    width: revBadgeTxt.implicitWidth + 8
                                                    height: 14
                                                    Text {
                                                        id: revBadgeTxt
                                                        anchors.centerIn: parent
                                                        text: "⇄ REV"
                                                        color: "#FEF3C7"
                                                        font.pixelSize: 8
                                                        font.weight: Font.Bold
                                                    }
                                                }

                                                Rectangle {
                                                    visible: Boolean(clipBox.modelData.isSpeedRamp)
                                                    radius: 3
                                                    color: "#CC065F46"
                                                    border.color: "#34D399"
                                                    width: rampBadgeTxt.implicitWidth + 8
                                                    height: 14
                                                    Text {
                                                        id: rampBadgeTxt
                                                        anchors.centerIn: parent
                                                        text: "RAMP"
                                                        color: "#ECFDF5"
                                                        font.pixelSize: 8
                                                        font.weight: Font.Bold
                                                    }
                                                }

                                                Rectangle {
                                                    visible: clipBox.modelData.hasCustomSpeed
                                                    radius: 3
                                                    color: "#CC064E3B"
                                                    border.color: "#34D399"
                                                    width: spdBadgeTxt.implicitWidth + 8
                                                    height: 14
                                                    Text {
                                                        id: spdBadgeTxt
                                                        anchors.centerIn: parent
                                                        text: clipBox.modelData.speedLabel
                                                        color: "#D1FAE5"
                                                        font.pixelSize: 8
                                                        font.weight: Font.Bold
                                                    }
                                                }

                                                Rectangle {
                                                    visible: clipBox.modelData.hasFilter && clipBox.width > 74
                                                    radius: 3
                                                    color: "#CC0C4A6E"
                                                    border.color: "#38BDF8"
                                                    width: Math.min(82, fltBadgeTxt.implicitWidth + 8)
                                                    height: 14

                                                    Text {
                                                        id: fltBadgeTxt
                                                        anchors.centerIn: parent
                                                        width: parent.width - 6
                                                        text: "FX " + clipBox.modelData.filterName
                                                        color: "#BAE6FD"
                                                        font.pixelSize: 8
                                                        font.weight: Font.Bold
                                                        elide: Text.ElideRight
                                                        horizontalAlignment: Text.AlignHCenter
                                                    }
                                                }
                                            }

                                            // Subtle Red Media-Handle Limit Endcaps (Premiere-style limit indicators)
                                            Rectangle {
                                                visible: Boolean(clipBox.modelData.atLeftMediaLimit)
                                                anchors.left: parent.left
                                                anchors.top: parent.top
                                                anchors.bottom: parent.bottom
                                                width: 2
                                                color: "#EF4444"
                                                z: 8
                                            }
                                            Rectangle {
                                                visible: Boolean(clipBox.modelData.atRightMediaLimit)
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                anchors.bottom: parent.bottom
                                                width: 2
                                                color: "#EF4444"
                                                z: 8
                                            }

                                            // Clickable Keyframe Diamonds (`◆`) along Clip Bottom Strip (Step 4.2)
                                            Item {
                                                visible: Boolean(clipBox.modelData.hasKeyframes) && clipBox.width > 18
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.bottom: parent.bottom
                                                height: 13
                                                z: 14

                                                Repeater {
                                                    model: clipBox.modelData.keyframeTimesSec || []
                                                    delegate: Item {
                                                        id: kfMarker
                                                        required property double modelData
                                                        readonly property double rawPx: kfMarker.modelData * panel.pps
                                                        readonly property bool atPlayhead:
                                                            Math.abs((clipBox.modelData.startSec + kfMarker.modelData) -
                                                                     panel.workspace.playback.playheadSeconds) < 0.02
                                                        x: Math.max(2.0, Math.min(clipBox.width - 12.0, rawPx - 5.0))
                                                        y: 1
                                                        width: 10
                                                        height: 10

                                                        Rectangle {
                                                            anchors.centerIn: parent
                                                            width: 6
                                                            height: 6
                                                            rotation: 45
                                                            color: kfMarker.atPlayhead ? "#FFFFFF" : "#FBBF24"
                                                            border.width: 1
                                                            border.color: kfMarker.atPlayhead ? "#F59E0B" : "#78350F"
                                                        }

                                                        MouseArea {
                                                            anchors.fill: parent
                                                            cursorShape: Qt.PointingHandCursor
                                                            onClicked: {
                                                                panel.workspace.keyframeGraph.focusClipKeyframe(
                                                                    clipBox.modelData.clipId, kfMarker.modelData)
                                                            }
                                                        }
                                                    }
                                                }
                                            }

                                            // Center Body Area (`Select` Move vs `Slip` [Y] / `Slide` [U] Live Trim)
                                            MouseArea {
                                                id: bodyDragArea
                                                anchors.fill: parent
                                                anchors.leftMargin: panel.workspace.timeline.activeToolMode === 2 ? 10 : 7
                                                anchors.rightMargin: panel.workspace.timeline.activeToolMode === 2 ? 10 : 7
                                                enabled: !laneItem.locked
                                                readonly property int toolMode: panel.workspace.timeline.activeToolMode
                                                readonly property bool isBodyTrimTool: (toolMode === 3 || toolMode === 4)
                                                cursorShape: isBodyTrimTool
                                                             ? Qt.SizeHorCursor
                                                             : (pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor)

                                                property double pressSceneX: 0.0
                                                property double pressSceneY: 0.0
                                                property double initialStartSec: 0.0
                                                property bool altHeldAtPress: false
                                                property bool liveBodyTrimStarted: false

                                                onPressed: function(mouse) {
                                                    panel.workspace.timeline.selectClip(clipBox.modelData.clipId)
                                                    var pt = mapToItem(lanesColumn, mouse.x, mouse.y)
                                                    pressSceneX = pt.x
                                                    pressSceneY = pt.y
                                                    initialStartSec = clipBox.modelData.startSec
                                                    clipBox.dragPreviewStartSec = initialStartSec
                                                    clipBox.dragTargetRowDelta = 0
                                                    altHeldAtPress = (mouse.modifiers & Qt.AltModifier) !== 0
                                                    liveBodyTrimStarted = false
                                                    if (isBodyTrimTool) {
                                                        liveBodyTrimStarted = panel.workspace.timeline.beginTrimGesture(
                                                            clipBox.modelData.clipId, false, toolMode, altHeldAtPress)
                                                    }
                                                }

                                                onPositionChanged: function(mouse) {
                                                    if (!pressed) return
                                                    var pt = mapToItem(lanesColumn, mouse.x, mouse.y)
                                                    var dx = pt.x - pressSceneX
                                                    var dy = pt.y - pressSceneY

                                                    if (liveBodyTrimStarted) {
                                                        // For Slip (`3`), dragging right pulls earlier source frames forward (`-dx / pps`);
                                                        // for Slide (`4`), dragging right moves clip right (`+dx / pps`).
                                                        var deltaSec = (toolMode === 3) ? (-dx / panel.pps) : (dx / panel.pps)
                                                        panel.workspace.timeline.updateTrimGesture(deltaSec)
                                                        return
                                                    }
                                                    if (isBodyTrimTool) {
                                                        return
                                                    }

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
                                                    if (liveBodyTrimStarted) {
                                                        panel.workspace.timeline.endTrimGesture()
                                                        liveBodyTrimStarted = false
                                                        return
                                                    }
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
                                                            clipBox.dragPreviewStartSec,
                                                            altHeldAtPress)
                                                    }
                                                    clipBox.draggingBody = false
                                                    clipBox.dragTargetRowDelta = 0
                                                    panel.workspace.timeline.clearSnapGuide()
                                                }

                                                onCanceled: {
                                                    if (liveBodyTrimStarted) {
                                                        panel.workspace.timeline.endTrimGesture()
                                                        liveBodyTrimStarted = false
                                                    }
                                                    clipBox.draggingBody = false
                                                    clipBox.dragTargetRowDelta = 0
                                                    panel.workspace.timeline.clearSnapGuide()
                                                }
                                            }

                                            // Left Trim / Roll / Ripple Handle (Trim In)
                                            Rectangle {
                                                readonly property int toolMode: panel.workspace.timeline.activeToolMode
                                                readonly property bool handleActive: (toolMode === 0 || toolMode === 1 ||
                                                                                     (toolMode === 2 && Boolean(clipBox.modelData.touchesLeftNeighbor)))
                                                visible: handleActive
                                                anchors.left: parent.left
                                                anchors.top: parent.top
                                                anchors.bottom: parent.bottom
                                                width: toolMode === 2 ? 10 : 7
                                                color: (leftTrimArea.containsMouse || clipBox.trimmingLeft)
                                                       ? (Boolean(clipBox.modelData.atLeftMediaLimit)
                                                          ? "#AAEF4444"
                                                          : (toolMode === 2 ? "#AAEC4899" : (toolMode === 1 ? "#AA34D399" : "#88FBBF24")))
                                                       : "transparent"

                                                MouseArea {
                                                    id: leftTrimArea
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    enabled: !laneItem.locked && parent.handleActive
                                                    cursorShape: parent.toolMode === 2 ? Qt.SplitHCursor : Qt.SizeHorCursor
                                                    property double startLaneX: 0.0
                                                    property bool gestureActive: false

                                                    onPressed: function(mouse) {
                                                        startLaneX = mapToItem(laneItem, mouse.x, 0).x
                                                        clipBox.trimDeltaPx = 0.0
                                                        var altHeld = (mouse.modifiers & Qt.AltModifier) !== 0
                                                        gestureActive = panel.workspace.timeline.beginTrimGesture(
                                                            clipBox.modelData.clipId, true, parent.toolMode, altHeld)
                                                        clipBox.trimmingLeft = gestureActive
                                                    }
                                                    onPositionChanged: function(mouse) {
                                                        if (!pressed || !gestureActive) return
                                                        var curX = mapToItem(laneItem, mouse.x, 0).x
                                                        panel.workspace.timeline.updateTrimGesture((curX - startLaneX) / panel.pps)
                                                    }
                                                    onReleased: {
                                                        if (gestureActive) {
                                                            panel.workspace.timeline.endTrimGesture()
                                                        }
                                                        gestureActive = false
                                                        clipBox.trimmingLeft = false
                                                        clipBox.trimDeltaPx = 0.0
                                                    }
                                                    onCanceled: {
                                                        if (gestureActive) {
                                                            panel.workspace.timeline.endTrimGesture()
                                                        }
                                                        gestureActive = false
                                                        clipBox.trimmingLeft = false
                                                        clipBox.trimDeltaPx = 0.0
                                                    }
                                                }
                                            }

                                            // Right Trim / Roll / Ripple Handle (Trim Out)
                                            Rectangle {
                                                readonly property int toolMode: panel.workspace.timeline.activeToolMode
                                                readonly property bool handleActive: (toolMode === 0 || toolMode === 1 ||
                                                                                     (toolMode === 2 && Boolean(clipBox.modelData.touchesRightNeighbor)))
                                                visible: handleActive
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                anchors.bottom: parent.bottom
                                                width: toolMode === 2 ? 10 : 7
                                                color: (rightTrimArea.containsMouse || clipBox.trimmingRight)
                                                       ? (Boolean(clipBox.modelData.atRightMediaLimit)
                                                          ? "#AAEF4444"
                                                          : (toolMode === 2 ? "#AAEC4899" : (toolMode === 1 ? "#AA34D399" : "#88FBBF24")))
                                                       : "transparent"

                                                MouseArea {
                                                    id: rightTrimArea
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    enabled: !laneItem.locked && parent.handleActive
                                                    cursorShape: parent.toolMode === 2 ? Qt.SplitHCursor : Qt.SizeHorCursor
                                                    property double startLaneX: 0.0
                                                    property bool gestureActive: false

                                                    onPressed: function(mouse) {
                                                        startLaneX = mapToItem(laneItem, mouse.x, 0).x
                                                        clipBox.trimDeltaPx = 0.0
                                                        var altHeld = (mouse.modifiers & Qt.AltModifier) !== 0
                                                        gestureActive = panel.workspace.timeline.beginTrimGesture(
                                                            clipBox.modelData.clipId, false, parent.toolMode, altHeld)
                                                        clipBox.trimmingRight = gestureActive
                                                    }
                                                    onPositionChanged: function(mouse) {
                                                        if (!pressed || !gestureActive) return
                                                        var curX = mapToItem(laneItem, mouse.x, 0).x
                                                        panel.workspace.timeline.updateTrimGesture((curX - startLaneX) / panel.pps)
                                                    }
                                                    onReleased: {
                                                        if (gestureActive) {
                                                            panel.workspace.timeline.endTrimGesture()
                                                        }
                                                        gestureActive = false
                                                        clipBox.trimmingRight = false
                                                        clipBox.trimDeltaPx = 0.0
                                                    }
                                                    onCanceled: {
                                                        if (gestureActive) {
                                                            panel.workspace.timeline.endTrimGesture()
                                                        }
                                                        gestureActive = false
                                                        clipBox.trimmingRight = false
                                                        clipBox.trimDeltaPx = 0.0
                                                    }
                                                }
                                            }
                                        }
                                    }

                                    // Clickable Transition Pills / Badges on Cuts & Clip Edges
                                    Repeater {
                                        model: laneItem.visibleTransitions

                                        delegate: Rectangle {
                                            id: trPill
                                            required property var modelData

                                            readonly property double spanW: Math.max(24.0, modelData.durationSec * panel.pps)
                                            x: modelData.startSec * panel.pps
                                            y: Math.round((panel.laneHeight - 20) * 0.5)
                                            z: 15
                                            width: spanW
                                            height: 20
                                            radius: 4
                                            color: modelData.selected ? "#BE185D" : "#D9500724"
                                            border.width: modelData.selected ? 2 : 1
                                            border.color: modelData.selected ? "#FBBF24" : "#EC4899"

                                            Text {
                                                anchors.centerIn: parent
                                                width: parent.width - 6
                                                text: "⇄ " + trPill.modelData.label
                                                color: "#FDF2F8"
                                                font.pixelSize: 9
                                                font.weight: Font.Bold
                                                elide: Text.ElideRight
                                                horizontalAlignment: Text.AlignHCenter
                                            }

                                            MouseArea {
                                                anchors.fill: parent
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: panel.workspace.timeline.selectTransition(trPill.modelData.transitionId)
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
