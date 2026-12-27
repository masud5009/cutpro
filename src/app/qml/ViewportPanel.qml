import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Spacious Low-Glare Studio Video Stage + Slim 36px Transport Bar
Rectangle {
    id: panel
    required property var workspace
    property bool isPopout: false
    property bool isFullScreen: false
    property bool fullScreenControlsHovered: false
    signal requestOpenSequenceSettings()
    signal requestTogglePopout()
    signal requestToggleFullScreen()
    // Narrower than this, the play buttons need the space of the buttons that are also elsewhere
    readonly property bool roomy: panel.width > 520
    readonly property bool showTransportControls: !panel.isFullScreen || panel.fullScreenControlsHovered || volumePopover.visible

    color: panel.isFullScreen ? "#000000" : Theme.bgCanvas
    border.color: Theme.borderSubtle
    border.width: panel.isFullScreen ? 0 : 1

    function formatDurationTimecode(totalSec) {
        var s = Math.max(0.0, Number(totalSec || 0.0))
        var fps = Math.max(1.0, panel.workspace.playback.viewFps)
        var wholeSec = Math.floor(s)
        var frames = Math.floor((s - wholeSec) * fps)
        var hrs = Math.floor(wholeSec / 3600)
        var mins = Math.floor((wholeSec % 3600) / 60)
        var secs = wholeSec % 60
        function pad2(n) { return (n < 10 ? "0" : "") + n }
        return pad2(hrs) + ":" + pad2(mins) + ":" + pad2(secs) + ":" + pad2(frames)
    }

    Popup {
        id: volumePopover
        parent: volBtn
        x: Math.round((volBtn.width - width) * 0.5)
        y: -height - 6
        width: 168
        padding: 10
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        background: Rectangle {
            radius: Theme.radiusCard
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 6

            RowLayout {
                Layout.fillWidth: true
                Text {
                    text: "Monitor Volume"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    Layout.fillWidth: true
                }
                Text {
                    text: panel.workspace.playback.masterMuted
                          ? "Muted"
                          : (Math.round(panel.workspace.playback.masterVolume * 100) + "%")
                    color: Theme.textPrimary
                    font.family: Theme.fontMono
                    font.pixelSize: Theme.sizeSection
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                StudioIconButton {
                    iconName: panel.workspace.playback.masterMuted ? "volume-mute" : "volume"
                    buttonSize: 22
                    iconSize: 13
                    activeState: panel.workspace.playback.masterMuted
                    activeAccent: Theme.danger
                    activeBg: Theme.dangerSubtle
                    onClicked: panel.workspace.playback.masterMuted = !panel.workspace.playback.masterMuted
                }

                Slider {
                    id: masterVolSlider
                    Layout.fillWidth: true
                    implicitHeight: 16
                    from: 0.0
                    to: 1.25
                    value: panel.workspace.playback.masterVolume
                    onMoved: {
                        if (panel.workspace.playback.masterMuted && value > 0.01) {
                            panel.workspace.playback.masterMuted = false
                        }
                        panel.workspace.playback.masterVolume = value
                    }

                    background: Rectangle {
                        x: masterVolSlider.leftPadding
                        y: masterVolSlider.topPadding + masterVolSlider.availableHeight / 2 - height / 2
                        width: masterVolSlider.availableWidth
                        height: 4
                        radius: 2
                        color: Theme.bgRecessed
                        Rectangle {
                            width: masterVolSlider.visualPosition * parent.width
                            height: parent.height
                            radius: 2
                            color: Theme.accent
                        }
                    }

                    handle: Rectangle {
                        x: masterVolSlider.leftPadding + masterVolSlider.visualPosition * (masterVolSlider.availableWidth - width)
                        y: masterVolSlider.topPadding + masterVolSlider.availableHeight / 2 - height / 2
                        width: 12
                        height: 12
                        radius: 6
                        color: "#FFFFFF"
                        border.width: 1.5
                        border.color: Theme.accent
                    }
                }
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        SourceMonitorHeader {
            Layout.fillWidth: true
            visible: panel.workspace.source.isOpen && !panel.isFullScreen
            workspace: panel.workspace
        }

        // =========================================================
        // SPACIOUS CENTER STAGE + INTERACTIVE OVERLAYS
        // =========================================================
        Item {
            id: stageContainer
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            readonly property double stageMarginPx: panel.isFullScreen ? 0.0 : 16.0
            readonly property bool trimming: panel.workspace.playback.isTrimMonitorActive
            readonly property bool colorMatching: panel.workspace.playback.isColorMatchMonitorActive && !stageContainer.trimming
            readonly property bool sourceShown: panel.workspace.playback.sourceActive && !stageContainer.trimming && !stageContainer.colorMatching
            readonly property bool withSource: panel.workspace.playback.sourceOpen && panel.workspace.playback.sideBySide &&
                                               !stageContainer.trimming && !stageContainer.colorMatching
            // Everything but the plain program picture: the tools that work on the picture are off
            readonly property bool dualActive: trimming || colorMatching || panel.workspace.multicam.viewOpen || sourceShown || withSource
            readonly property double seqAspect: Math.max(0.2, panel.workspace.playback.sequenceAspectRatio)
            readonly property double sourceAspect: Math.max(0.2, panel.workspace.playback.sourceAspectRatio)
            readonly property double effectiveAspect: withSource ? Math.max(seqAspect, sourceAspect) * 2.0
                                                                 : (sourceShown ? sourceAspect
                                                                                : (dualActive ? seqAspect * 2.0 : seqAspect))
            readonly property double padW: Math.max(2.0, stageContainer.width - 2.0 * stageMarginPx)
            readonly property double padH: Math.max(2.0, stageContainer.height - 2.0 * stageMarginPx)
            readonly property double fitW: (padW / padH > effectiveAspect) ? (padH * effectiveAspect) : padW
            readonly property double fitH: (padW / padH > effectiveAspect) ? padH : (padW / effectiveAspect)

            property bool inlineEditingText: false
            property string inlineEditClipId: ""
            property bool inlineSyncingText: false
            property double inlineCenterX: 0.0
            property double inlineCenterY: 0.0
            property double inlineBoxW: 180.0
            property double inlineBoxH: 48.0
            property double inlineRotationDeg: 0.0

            function isDarkHexColor(hex) {
                var s = String(hex || "").trim()
                if (s.length === 7 && s.charAt(0) === "#") {
                    var r = parseInt(s.slice(1, 3), 16)
                    var gr = parseInt(s.slice(3, 5), 16)
                    var b = parseInt(s.slice(5, 7), 16)
                    if (!isNaN(r) && !isNaN(gr) && !isNaN(b)) {
                        return (0.299 * r + 0.587 * gr + 0.114 * b) < 88
                    }
                }
                return false
            }

            function syncInlineTextGeometry() {
                var g = panel.workspace.inspector.computeViewportGizmo(
                    stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                if (!g || !g.visible || Boolean(g.locked)) {
                    return false
                }
                stageContainer.inlineCenterX = 0.25 * (g.tlX + g.trX + g.brX + g.blX)
                stageContainer.inlineCenterY = 0.25 * (g.tlY + g.trY + g.brY + g.blY)
                stageContainer.inlineBoxW = Math.hypot(g.trX - g.tlX, g.trY - g.tlY)
                stageContainer.inlineBoxH = Math.hypot(g.blX - g.tlX, g.blY - g.tlY)
                stageContainer.inlineRotationDeg = Number(g.rotationDegrees || 0.0)
                return true
            }

            function startInlineTextEdit() {
                if (stageContainer.dualActive || !panel.workspace.inspector.isTextClip) return
                if (panel.workspace.playback.isPlaying) {
                    panel.workspace.playback.pause()
                }
                if (!stageContainer.syncInlineTextGeometry()) return
                stageContainer.inlineEditClipId = panel.workspace.timeline.selectedClipId
                stageContainer.inlineSyncingText = true
                inlineTextEdit.text = panel.workspace.inspector.textContent
                stageContainer.inlineSyncingText = false
                stageContainer.inlineEditingText = true
                inlineTextEdit.forceActiveFocus()
                inlineTextEdit.selectAll()
                gizmoCanvas.requestPaint()
            }

            function endInlineTextEdit() {
                if (!stageContainer.inlineEditingText) return
                stageContainer.inlineEditingText = false
                stageContainer.inlineEditClipId = ""
                if (inlineTextEdit.activeFocus) {
                    stageContainer.forceActiveFocus()
                }
                gizmoCanvas.requestPaint()
            }

            onDualActiveChanged: {
                if (dualActive) endInlineTextEdit()
            }
            onWidthChanged: {
                gizmoCanvas.requestPaint()
                if (inlineEditingText) syncInlineTextGeometry()
            }
            onHeightChanged: {
                gizmoCanvas.requestPaint()
                if (inlineEditingText) syncInlineTextGeometry()
            }

            Connections {
                target: panel.workspace.inspector
                function onClipChanged() {
                    gizmoCanvas.requestPaint()
                    if (!stageContainer.inlineEditingText) return
                    if (!panel.workspace.inspector.isTextClip ||
                        panel.workspace.timeline.selectedClipId !== stageContainer.inlineEditClipId) {
                        stageContainer.endInlineTextEdit()
                        return
                    }
                    if (!stageContainer.syncInlineTextGeometry()) {
                        stageContainer.endInlineTextEdit()
                        return
                    }
                    if (inlineTextEdit.text !== panel.workspace.inspector.textContent) {
                        stageContainer.inlineSyncingText = true
                        inlineTextEdit.text = panel.workspace.inspector.textContent
                        stageContainer.inlineSyncingText = false
                    }
                }
                function onMotionPathChanged() { gizmoCanvas.requestPaint() }
            }
            Connections {
                target: panel.workspace.timeline
                function onSelectionChanged() {
                    if (stageContainer.inlineEditingText &&
                        panel.workspace.timeline.selectedClipId !== stageContainer.inlineEditClipId) {
                        stageContainer.endInlineTextEdit()
                    }
                }
            }
            Connections {
                target: panel.workspace.playback
                function onPlayheadChanged() {
                    gizmoCanvas.requestPaint()
                    if (stageContainer.inlineEditingText) stageContainer.syncInlineTextGeometry()
                }
                function onSequenceAspectChanged() {
                    gizmoCanvas.requestPaint()
                    if (stageContainer.inlineEditingText) stageContainer.syncInlineTextGeometry()
                }
                function onPlaybackStateChanged(playing) {
                    if (playing && stageContainer.inlineEditingText) {
                        stageContainer.endInlineTextEdit()
                    }
                }
            }
            Connections {
                target: panel.workspace.masks
                function onMasksChanged() { gizmoCanvas.requestPaint() }
                function onOverlayModeChanged() { gizmoCanvas.requestPaint() }
                function onTrackerStateChanged() { gizmoCanvas.requestPaint() }
            }

            Rectangle {
                id: canvasFrame
                anchors.centerIn: parent
                width: Math.round(stageContainer.fitW)
                height: Math.round(stageContainer.fitH)
                color: "#050608"
                border.color: "#1F2430"
                border.width: 1

                VideoViewportItem {
                    id: rhiViewport
                    anchors.fill: parent
                    playback: panel.workspace.playback
                }

                // Chroma Key Eyedropper HUD Pill (Monochrome Pipette SVG — zero emojis)
                Rectangle {
                    visible: !stageContainer.dualActive && panel.workspace.vfx.eyedropperActive
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.margins: 10
                    radius: Theme.radiusControl
                    color: "#EB12151C"
                    border.color: Theme.teal
                    implicitWidth: eyedropperHudRow.implicitWidth + 16
                    implicitHeight: 26
                    z: 22

                    RowLayout {
                        id: eyedropperHudRow
                        anchors.centerIn: parent
                        spacing: 7

                        StudioIcon {
                            name: "pipette"
                            size: 13
                            iconColor: Theme.teal
                        }

                        Rectangle {
                            width: 12
                            height: 12
                            radius: 3
                            color: panel.workspace.vfx.eyedropperHoverHex
                            border.color: "#FFFFFF"
                            border.width: 1
                        }

                        Text {
                            text: panel.workspace.vfx.eyedropperHoverHex + "  ·  Click screen color"
                            color: Theme.textPrimary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.sizeMicro
                        }

                        StudioIconButton {
                            iconName: "close"
                            buttonSize: 18
                            iconSize: 11
                            tooltipText: "Cancel Eyedropper (Esc)"
                            onClicked: panel.workspace.vfx.eyedropperActive = false
                        }
                    }
                }

                // Mask / Pen / Tracker ROI Mode HUD Pill
                Rectangle {
                    visible: !stageContainer.dualActive && panel.workspace.masks.overlayMode > 0 &&
                             panel.workspace.masks.canMaskSelectedClip
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.margins: 10
                    radius: Theme.radiusControl
                    color: "#EB12151C"
                    border.color: panel.workspace.masks.overlayMode === 3 ? Theme.accent : Theme.teal
                    implicitWidth: maskModeHudRow.implicitWidth + 16
                    implicitHeight: 26
                    z: 20

                    RowLayout {
                        id: maskModeHudRow
                        anchors.centerIn: parent
                        spacing: 7

                        StudioIcon {
                            name: {
                                var m = panel.workspace.masks.overlayMode
                                if (m === 2) return "pen-tool"
                                if (m === 3) return "target"
                                return "mask"
                            }
                            size: 13
                            iconColor: panel.workspace.masks.overlayMode === 3 ? Theme.accent : Theme.teal
                        }

                        Text {
                            text: {
                                var m = panel.workspace.masks.overlayMode
                                if (m === 2) return "Pen Bezier  ·  Click/drag points, Enter to close"
                                if (m === 3) return "Tracker ROI  ·  Position over textured feature"
                                return "Mask Edit  ·  Drag vertices or handles"
                            }
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeSection
                        }

                        StudioButton {
                            controlHeight: 20
                            fontPixelSize: Theme.sizeMicro
                            text: "Done"
                            onClicked: {
                                if (panel.workspace.masks.isPenToolActive) {
                                    panel.workspace.masks.finishPenPath(true)
                                }
                                panel.workspace.masks.overlayMode = 0
                            }
                        }
                    }
                }

                MulticamView {
                    anchors.fill: parent
                    visible: panel.workspace.multicam.viewOpen && !stageContainer.trimming &&
                             !stageContainer.colorMatching && !stageContainer.sourceShown && !stageContainer.withSource
                    workspace: panel.workspace
                }

                // Side-by-side Match Color comparison overlay (Reference | Current Clip)
                Item {
                    anchors.fill: parent
                    visible: stageContainer.colorMatching

                    Rectangle {
                        x: 0
                        y: 0
                        width: Math.max(2, Math.floor(parent.width * 0.5) - 1)
                        height: parent.height
                        color: "transparent"
                        border.width: 1
                        border.color: Theme.borderSubtle

                        Rectangle {
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.margins: 8
                            radius: Theme.radiusBadge
                            color: "#E012151C"
                            border.color: Theme.borderStrong
                            implicitWidth: cmLeftRow.implicitWidth + 14
                            implicitHeight: 22

                            RowLayout {
                                id: cmLeftRow
                                anchors.centerIn: parent
                                spacing: 6

                                Text {
                                    text: "REFERENCE"
                                    color: Theme.accent
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeMicro
                                    font.weight: Font.Bold
                                }

                                Text {
                                    visible: panel.workspace.playback.colorMatchLeftLabel.length > 0
                                    text: panel.workspace.playback.colorMatchLeftLabel
                                    textFormat: Text.PlainText
                                    color: Theme.textPrimary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeMicro
                                    elide: Text.ElideRight
                                    Layout.maximumWidth: 160
                                }
                            }
                        }
                    }

                    Rectangle {
                        x: Math.floor(parent.width * 0.5) - 1
                        y: 0
                        width: 1
                        height: parent.height
                        color: Theme.borderStrong
                    }

                    Rectangle {
                        x: Math.floor(parent.width * 0.5) + 1
                        y: 0
                        width: Math.max(2, parent.width - Math.floor(parent.width * 0.5) - 1)
                        height: parent.height
                        color: "transparent"
                        border.width: 1
                        border.color: Theme.teal

                        Rectangle {
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.margins: 8
                            radius: Theme.radiusBadge
                            color: "#E012151C"
                            border.color: Theme.borderStrong
                            implicitWidth: cmRightRow.implicitWidth + 14
                            implicitHeight: 22

                            RowLayout {
                                id: cmRightRow
                                anchors.centerIn: parent
                                spacing: 6

                                Text {
                                    text: "CURRENT"
                                    color: Theme.teal
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeMicro
                                    font.weight: Font.Bold
                                }

                                Text {
                                    visible: panel.workspace.playback.colorMatchRightLabel.length > 0
                                    text: panel.workspace.playback.colorMatchRightLabel
                                    textFormat: Text.PlainText
                                    color: Theme.textPrimary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeMicro
                                    elide: Text.ElideRight
                                    Layout.maximumWidth: 180
                                }
                            }
                        }
                    }
                }

                // A file with sound only has no picture to show
                Column {
                    anchors.centerIn: parent
                    anchors.horizontalCenterOffset: stageContainer.withSource ? -parent.width / 4 : 0
                    spacing: 8
                    visible: panel.workspace.source.isOpen && !panel.workspace.source.hasPicture &&
                             (stageContainer.sourceShown || stageContainer.withSource)
                    StudioIcon {
                        anchors.horizontalCenter: parent.horizontalCenter
                        name: "music"
                        size: 32
                        iconColor: Theme.teal
                    }
                    Text {
                        text: "Sound only"
                        color: Theme.textMuted
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeBody
                    }
                }

                // Side by side: a frame around the half that plays, and a click changes it
                Repeater {
                    model: stageContainer.withSource ? 2 : 0
                    delegate: Rectangle {
                        id: half
                        required property int index
                        readonly property bool isPlayer: panel.workspace.playback.sourceActive === (half.index === 0)
                        x: half.index === 0 ? 0 : parent.width - width
                        width: Math.floor(parent.width / 2) - 1
                        height: parent.height
                        color: "transparent"
                        border.width: half.isPlayer ? 2 : 1
                        border.color: half.isPlayer ? Theme.accent : Theme.borderSubtle
                        MouseArea {
                            anchors.fill: parent
                            onClicked: panel.workspace.playback.sourceActive = half.index === 0
                        }
                    }
                }

                // Clean Dual-Up (`OUT | IN`) Trim Monitor Overlay
                Item {
                    anchors.fill: parent
                    visible: panel.workspace.playback.isTrimMonitorActive

                    Rectangle {
                        x: 0
                        y: 0
                        width: Math.max(2, Math.floor(parent.width * 0.5) - 1)
                        height: parent.height
                        color: "transparent"
                        border.width: 1
                        border.color: panel.workspace.playback.trimLeftAtLimit ? Theme.danger : Theme.borderSubtle

                        Rectangle {
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.margins: 8
                            radius: Theme.radiusBadge
                            color: "#E012151C"
                            border.color: panel.workspace.playback.trimLeftAtLimit ? Theme.danger : Theme.borderStrong
                            implicitWidth: leftHdrRow.implicitWidth + 14
                            implicitHeight: 22

                            RowLayout {
                                id: leftHdrRow
                                anchors.centerIn: parent
                                spacing: 6

                                Text {
                                    text: panel.workspace.playback.trimLeftLabel
                                    color: panel.workspace.playback.trimLeftAtLimit ? Theme.danger : Theme.accent
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeMicro
                                    font.weight: Font.Bold
                                }

                                Text {
                                    visible: panel.workspace.playback.trimLeftClipName.length > 0
                                    text: panel.workspace.playback.trimLeftClipName
                                    color: Theme.textPrimary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeMicro
                                    elide: Text.ElideRight
                                    Layout.maximumWidth: 120
                                }

                                Text {
                                    visible: panel.workspace.playback.trimLeftHandleText.length > 0
                                    text: panel.workspace.playback.trimLeftHandleText
                                    color: panel.workspace.playback.trimLeftAtLimit ? Theme.danger : Theme.textSecondary
                                    font.family: Theme.fontMono
                                    font.pixelSize: 9
                                }
                            }
                        }
                    }

                    Rectangle {
                        x: Math.floor(parent.width * 0.5) - 1
                        y: 0
                        width: 1
                        height: parent.height
                        color: Theme.borderStrong
                    }

                    Rectangle {
                        x: Math.floor(parent.width * 0.5) + 1
                        y: 0
                        width: Math.max(2, parent.width - Math.floor(parent.width * 0.5) - 1)
                        height: parent.height
                        color: "transparent"
                        border.width: 1
                        border.color: panel.workspace.playback.trimRightAtLimit ? Theme.danger : Theme.borderSubtle

                        Rectangle {
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.margins: 8
                            radius: Theme.radiusBadge
                            color: "#E012151C"
                            border.color: panel.workspace.playback.trimRightAtLimit ? Theme.danger : Theme.borderStrong
                            implicitWidth: rightHdrRow.implicitWidth + 14
                            implicitHeight: 22

                            RowLayout {
                                id: rightHdrRow
                                anchors.centerIn: parent
                                spacing: 6

                                Text {
                                    text: panel.workspace.playback.trimRightLabel
                                    color: panel.workspace.playback.trimRightAtLimit ? Theme.danger : Theme.teal
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeMicro
                                    font.weight: Font.Bold
                                }

                                Text {
                                    visible: panel.workspace.playback.trimRightClipName.length > 0
                                    text: panel.workspace.playback.trimRightClipName
                                    color: Theme.textPrimary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeMicro
                                    elide: Text.ElideRight
                                    Layout.maximumWidth: 120
                                }

                                Text {
                                    visible: panel.workspace.playback.trimRightHandleText.length > 0
                                    text: panel.workspace.playback.trimRightHandleText
                                    color: panel.workspace.playback.trimRightAtLimit ? Theme.danger : Theme.textSecondary
                                    font.family: Theme.fontMono
                                    font.pixelSize: 9
                                }
                            }
                        }
                    }

                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 10
                        radius: Theme.radiusControl
                        color: "#EB12151C"
                        border.color: (panel.workspace.playback.trimLeftAtLimit ||
                                       panel.workspace.playback.trimRightAtLimit)
                                      ? Theme.danger
                                      : (panel.workspace.playback.trimSyncLockClamped ? Theme.warning : Theme.borderStrong)
                        implicitWidth: deltaHudRow.implicitWidth + 18
                        implicitHeight: 24

                        RowLayout {
                            id: deltaHudRow
                            anchors.centerIn: parent
                            spacing: 8

                            Text {
                                text: panel.workspace.playback.trimToolBadge
                                color: Theme.accent
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeMicro
                                font.weight: Font.Bold
                            }

                            Text {
                                text: panel.workspace.playback.trimDeltaText
                                color: Theme.textPrimary
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.sizeSection
                                font.weight: Font.DemiBold
                            }

                            Text {
                                visible: panel.workspace.playback.trimSyncLockClamped
                                text: "SYNC CLAMP"
                                color: Theme.warning
                                font.family: Theme.fontUi
                                font.pixelSize: 9
                                font.weight: Font.Bold
                            }
                        }
                    }
                }
            }

            // Clean Thin Viewport Gizmo / Mask / Tracker Canvas
            Canvas {
                id: gizmoCanvas
                anchors.fill: parent
                visible: (panel.workspace.inspector.isVisualClip ||
                          (panel.workspace.masks.overlayMode > 0 && panel.workspace.masks.canMaskSelectedClip)) &&
                         !stageContainer.dualActive &&
                         !stageContainer.inlineEditingText

                onPaint: {
                    var ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    if (width < 16 || height < 16) return

                    var ovMode = panel.workspace.masks.overlayMode
                    if (ovMode > 0 && panel.workspace.masks.canMaskSelectedClip) {
                        var ov = panel.workspace.masks.computeViewportOverlay(
                            width, height, stageContainer.stageMarginPx)
                        if (!ov || !ov.visible) return

                        ctx.save()
                        if (ovMode === 3) {
                            var conf = Number(ov.confidence || 1.0)
                            var roiCol = conf >= 0.70 ? "#14B8A6" : (conf >= 0.45 ? "#F59E0B" : "#EF4444")
                            ctx.strokeStyle = roiCol
                            ctx.lineWidth = 1.4
                            ctx.beginPath()
                            ctx.moveTo(ov.roiTlX, ov.roiTlY)
                            ctx.lineTo(ov.roiTrX, ov.roiTrY)
                            ctx.lineTo(ov.roiBrX, ov.roiBrY)
                            ctx.lineTo(ov.roiBlX, ov.roiBlY)
                            ctx.closePath()
                            ctx.stroke()

                            var rcx = ov.roiCenterX
                            var rcy = ov.roiCenterY
                            ctx.beginPath()
                            ctx.moveTo(rcx - 7, rcy); ctx.lineTo(rcx + 7, rcy)
                            ctx.moveTo(rcx, rcy - 7); ctx.lineTo(rcx, rcy + 7)
                            ctx.stroke()

                            var rCorners = [
                                [ov.roiTlX, ov.roiTlY], [ov.roiTrX, ov.roiTrY],
                                [ov.roiBrX, ov.roiBrY], [ov.roiBlX, ov.roiBlY]
                            ]
                            ctx.fillStyle = "#FFFFFF"
                            for (var rc = 0; rc < 4; ++rc) {
                                ctx.beginPath()
                                ctx.arc(rCorners[rc][0], rCorners[rc][1], 3.2, 0, Math.PI * 2.0)
                                ctx.fill()
                                ctx.stroke()
                            }
                            ctx.restore()
                            return
                        }

                        var st = Number(ov.shapeType || 0)
                        var maskStroke = Boolean(ov.inverted) ? "#F472B6" : "#14B8A6"
                        ctx.strokeStyle = maskStroke
                        ctx.lineWidth = 1.5

                        if (st === 2) {
                            var verts = ov.vertices || []
                            var closed = Boolean(ov.closed)
                            if (verts.length >= 2) {
                                ctx.beginPath()
                                ctx.moveTo(verts[0].x, verts[0].y)
                                var segCount = closed ? verts.length : (verts.length - 1)
                                for (var s = 0; s < segCount; ++s) {
                                    var v0 = verts[s]
                                    var v1 = verts[(s + 1) % verts.length]
                                    ctx.bezierCurveTo(v0.outX, v0.outY, v1.inX, v1.inY, v1.x, v1.y)
                                }
                                if (closed) ctx.closePath()
                                ctx.stroke()
                            }

                            if (Boolean(ov.penActive) && gizmoMouseArea.pressed) {
                                ctx.strokeStyle = "#8814B8A6"
                                ctx.lineWidth = 1.0
                                ctx.beginPath()
                                ctx.moveTo(gizmoMouseArea.pressVx, gizmoMouseArea.pressVy)
                                ctx.lineTo(gizmoMouseArea.lastMouseX, gizmoMouseArea.lastMouseY)
                                ctx.stroke()
                            }

                            for (var vi = 0; vi < verts.length; ++vi) {
                                var vp = verts[vi]
                                if (Boolean(vp.hasHandles)) {
                                    ctx.strokeStyle = "#64748B"
                                    ctx.lineWidth = 1.0
                                    ctx.beginPath()
                                    ctx.moveTo(vp.inX, vp.inY)
                                    ctx.lineTo(vp.x, vp.y)
                                    ctx.lineTo(vp.outX, vp.outY)
                                    ctx.stroke()

                                    ctx.fillStyle = "#38BDF8"
                                    ctx.beginPath(); ctx.arc(vp.inX, vp.inY, 3.0, 0, Math.PI * 2.0); ctx.fill()
                                    ctx.beginPath(); ctx.arc(vp.outX, vp.outY, 3.0, 0, Math.PI * 2.0); ctx.fill()
                                }

                                var isStartCloseable = Boolean(ov.penActive) && vi === 0 && verts.length >= 3
                                ctx.fillStyle = isStartCloseable ? "#22C55E" : (Boolean(vp.selected) ? "#3B82F6" : "#FFFFFF")
                                ctx.strokeStyle = "#0B0D11"
                                ctx.lineWidth = 1.2
                                ctx.beginPath()
                                ctx.arc(vp.x, vp.y, 3.6, 0, Math.PI * 2.0)
                                ctx.fill()
                                ctx.stroke()
                            }
                        } else {
                            if (st === 1) {
                                var ecx = 0.25 * (ov.tlX + ov.trX + ov.brX + ov.blX)
                                var ecy = 0.25 * (ov.tlY + ov.trY + ov.brY + ov.blY)
                                var rxX = 0.5 * (ov.trX - ov.tlX)
                                var rxY = 0.5 * (ov.trY - ov.tlY)
                                var ryX = 0.5 * (ov.blX - ov.tlX)
                                var ryY = 0.5 * (ov.blY - ov.tlY)

                                ctx.beginPath()
                                for (var step = 0; step <= 48; ++step) {
                                    var ang = (step / 48.0) * Math.PI * 2.0
                                    var px = ecx + Math.cos(ang) * rxX + Math.sin(ang) * ryX
                                    var py = ecy + Math.cos(ang) * rxY + Math.sin(ang) * ryY
                                    if (step === 0) ctx.moveTo(px, py)
                                    else ctx.lineTo(px, py)
                                }
                                ctx.closePath()
                                ctx.stroke()
                            } else {
                                ctx.beginPath()
                                ctx.moveTo(ov.tlX, ov.tlY)
                                ctx.lineTo(ov.trX, ov.trY)
                                ctx.lineTo(ov.brX, ov.brY)
                                ctx.lineTo(ov.blX, ov.blY)
                                ctx.closePath()
                                ctx.stroke()
                            }

                            if (!Boolean(ov.locked)) {
                                var mCorners = [
                                    [ov.tlX, ov.tlY], [ov.trX, ov.trY],
                                    [ov.brX, ov.brY], [ov.blX, ov.blY]
                                ]
                                ctx.fillStyle = "#FFFFFF"
                                ctx.strokeStyle = maskStroke
                                for (var mc = 0; mc < 4; ++mc) {
                                    ctx.beginPath()
                                    ctx.arc(mCorners[mc][0], mCorners[mc][1], 3.4, 0, Math.PI * 2.0)
                                    ctx.fill()
                                    ctx.stroke()
                                }
                            }
                        }
                        ctx.restore()
                        return
                    }

                    if (!panel.workspace.inspector.isVisualClip) return

                    var g = panel.workspace.inspector.computeViewportGizmo(
                        width, height, stageContainer.stageMarginPx)
                    if (!g || !g.visible) return

                    ctx.save()
                    ctx.strokeStyle = g.locked ? "#64748B" : "#38BDF8"
                    ctx.lineWidth = 1.25

                    // Clean 1.25px cyan bounding frame
                    ctx.beginPath()
                    ctx.moveTo(g.tlX, g.tlY)
                    ctx.lineTo(g.trX, g.trY)
                    ctx.lineTo(g.brX, g.brY)
                    ctx.lineTo(g.blX, g.blY)
                    ctx.closePath()
                    ctx.stroke()

                    if (!g.locked) {
                        // Subtle stem + 5px circular rotation handle
                        ctx.beginPath()
                        ctx.moveTo(g.topMidX, g.topMidY)
                        ctx.lineTo(g.rotX, g.rotY)
                        ctx.stroke()

                        ctx.fillStyle = "#FFFFFF"
                        ctx.strokeStyle = "#3B82F6"
                        ctx.lineWidth = 1.5
                        ctx.beginPath()
                        ctx.arc(g.rotX, g.rotY, 4.2, 0, Math.PI * 2.0)
                        ctx.fill()
                        ctx.stroke()

                        // Crisp 6px circular corner scale handles
                        var corners = [
                            [g.tlX, g.tlY],
                            [g.trX, g.trY],
                            [g.brX, g.brY],
                            [g.blX, g.blY]
                        ]
                        for (var i = 0; i < 4; ++i) {
                            ctx.beginPath()
                            ctx.arc(corners[i][0], corners[i][1], 3.4, 0, Math.PI * 2.0)
                            ctx.fill()
                            ctx.stroke()
                        }
                    }

                    // Curved Spatial Motion Path Overlay (only when explicitly enabled & >= 2 waypoints)
                    if (panel.workspace.inspector.showMotionPath &&
                        panel.workspace.inspector.hasMotionPath) {
                        var mp = panel.workspace.inspector.computeViewportMotionPath(
                            width, height, stageContainer.stageMarginPx)
                        if (mp && mp.visible) {
                            var cpts = mp.curvePoints || []
                            if (cpts.length >= 2) {
                                ctx.strokeStyle = "#14B8A6"
                                ctx.lineWidth = 1.75
                                ctx.beginPath()
                                ctx.moveTo(cpts[0].x, cpts[0].y)
                                for (var ci = 1; ci < cpts.length; ++ci) {
                                    ctx.lineTo(cpts[ci].x, cpts[ci].y)
                                }
                                ctx.stroke()
                            }

                            var wps = mp.waypoints || []
                            for (var wi = 0; wi < wps.length; ++wi) {
                                var wp = wps[wi]
                                var isAtPh = Boolean(wp.atPlayhead)
                                ctx.beginPath()
                                ctx.arc(wp.x, wp.y, isAtPh ? 4.8 : 3.8, 0, Math.PI * 2.0)
                                ctx.fillStyle = isAtPh ? "#F59E0B" : "#14B8A6"
                                ctx.strokeStyle = "#FFFFFF"
                                ctx.lineWidth = 1.3
                                ctx.fill()
                                ctx.stroke()
                            }

                            ctx.beginPath()
                            ctx.arc(mp.playheadX, mp.playheadY, 2.8, 0, Math.PI * 2.0)
                            ctx.fillStyle = "#FFFFFF"
                            ctx.fill()
                        }
                    }
                    ctx.restore()
                }
            }

            // Brush strokes of the image editor
            Canvas {
                id: brushCanvas
                anchors.fill: parent
                visible: panel.workspace.images.brushMode > 0 && !stageContainer.dualActive
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()

                Connections {
                    target: panel.workspace.images
                    function onStrokesChanged() { brushCanvas.requestPaint() }
                    function onBrushChanged() { brushCanvas.requestPaint() }
                }

                onPaint: {
                    var ctx = getContext("2d")
                    ctx.reset()
                    var strokes = panel.workspace.images.viewportStrokes(width, height, stageContainer.stageMarginPx)
                    ctx.lineCap = "round"
                    ctx.lineJoin = "round"
                    for (var i = 0; i < strokes.length; ++i) {
                        var s = strokes[i]
                        ctx.strokeStyle = s.mode === 2 ? "rgba(34,197,94,0.45)" : "rgba(239,68,68,0.45)"
                        ctx.lineWidth = Math.max(1, 2 * s.radius)
                        ctx.beginPath()
                        ctx.moveTo(s.points[0], s.points[1])
                        ctx.lineTo(s.points[0] + 0.01, s.points[1])
                        for (var k = 2; k + 1 < s.points.length; k += 2) ctx.lineTo(s.points[k], s.points[k + 1])
                        ctx.stroke()
                    }
                }

                Rectangle {
                    readonly property double r: brushCanvas.visible && gizmoMouseArea.containsMouse
                        ? panel.workspace.images.brushRadiusPx(brushCanvas.width, brushCanvas.height, stageContainer.stageMarginPx) : 0
                    visible: r > 0
                    x: gizmoMouseArea.mouseX - r
                    y: gizmoMouseArea.mouseY - r
                    width: 2 * r
                    height: 2 * r
                    radius: r
                    color: "transparent"
                    border.width: 1.5
                    border.color: "#FFFFFF"
                }
            }

            MouseArea {
                id: gizmoMouseArea
                anchors.fill: parent
                hoverEnabled: true
                enabled: !stageContainer.dualActive

                property int activeHandle: 0
                property int hoveredHandle: 0
                property int activeWaypointIdx: -1
                property int hoveredWaypointIdx: -1
                property double pressVx: 0.0
                property double pressVy: 0.0
                property double lastMouseX: 0.0
                property double lastMouseY: 0.0
                property double anchorVx: 0.0
                property double anchorVy: 0.0
                property double startPosX: 0.0
                property double startPosY: 0.0
                property double startScale: 1.0
                property double startRotDeg: 0.0

                property bool painting: false
                property int maskDragKind: 0
                property int maskTargetIdx: -1
                property double lastEyedropperSampleMs: 0.0

                function pointInQuad(px, py, ax, ay, bx, by, cx, cy, dx, dy) {
                    var c1 = (bx - ax) * (py - ay) - (by - ay) * (px - ax)
                    var c2 = (cx - bx) * (py - by) - (cy - by) * (px - bx)
                    var c3 = (dx - cx) * (py - cy) - (dy - cy) * (px - cx)
                    var c4 = (ax - dx) * (py - dy) - (ay - dy) * (px - dx)
                    var hasNeg = (c1 < 0) || (c2 < 0) || (c3 < 0) || (c4 < 0)
                    var hasPos = (c1 > 0) || (c2 > 0) || (c3 > 0) || (c4 > 0)
                    return !(hasNeg && hasPos)
                }

                cursorShape: {
                    if (panel.workspace.vfx.eyedropperActive || panel.workspace.images.brushMode > 0) return Qt.CrossCursor
                    var ovMode = panel.workspace.masks.overlayMode
                    if (ovMode === 2) return Qt.CrossCursor
                    if (ovMode === 1 || ovMode === 3) {
                        return pressed ? Qt.ClosedHandCursor : Qt.CrossCursor
                    }
                    var wpH = pressed ? activeWaypointIdx : hoveredWaypointIdx
                    if (wpH >= 0) return pressed ? Qt.ClosedHandCursor : Qt.PointingHandCursor
                    var h = pressed ? activeHandle : hoveredHandle
                    if (h === 6) return Qt.PointingHandCursor
                    if (h === 2 || h === 4) return Qt.SizeFDiagCursor
                    if (h === 3 || h === 5) return Qt.SizeBDiagCursor
                    if (h === 1) return pressed ? Qt.ClosedHandCursor : Qt.SizeAllCursor
                    return Qt.ArrowCursor
                }

                onPressed: function(mouse) {
                    if (panel.workspace.vfx.eyedropperActive) {
                        panel.workspace.vfx.pickChromaKeyFromViewport(
                            mouse.x, mouse.y,
                            stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        return
                    }
                    if (panel.workspace.images.brushMode > 0) {
                        painting = panel.workspace.images.strokeBegin(
                            mouse.x, mouse.y,
                            stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        return
                    }
                    pressVx = mouse.x
                    pressVy = mouse.y
                    lastMouseX = mouse.x
                    lastMouseY = mouse.y
                    maskDragKind = 0
                    maskTargetIdx = -1

                    var ovMode = panel.workspace.masks.overlayMode
                    if (ovMode > 0 && panel.workspace.masks.canMaskSelectedClip) {
                        if (ovMode === 2) {
                            gizmoCanvas.requestPaint()
                            return
                        }
                        var ov = panel.workspace.masks.computeViewportOverlay(
                            stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        if (!ov || !ov.visible || Boolean(ov.locked)) return

                        var hitR2 = 81.0
                        if (ovMode === 3) {
                            var rC = [
                                [ov.roiTlX, ov.roiTlY], [ov.roiTrX, ov.roiTrY],
                                [ov.roiBrX, ov.roiBrY], [ov.roiBlX, ov.roiBlY]
                            ]
                            for (var rc = 0; rc < 4; ++rc) {
                                var rdx = mouse.x - rC[rc][0]
                                var rdy = mouse.y - rC[rc][1]
                                if (rdx * rdx + rdy * rdy <= hitR2) {
                                    maskDragKind = 7
                                    maskTargetIdx = rc
                                    return
                                }
                            }
                            if (pointInQuad(mouse.x, mouse.y,
                                            ov.roiTlX, ov.roiTlY, ov.roiTrX, ov.roiTrY,
                                            ov.roiBrX, ov.roiBrY, ov.roiBlX, ov.roiBlY)) {
                                maskDragKind = 6
                            }
                            return
                        }

                        var st = Number(ov.shapeType || 0)
                        if (st === 2) {
                            var verts = ov.vertices || []
                            for (var hi = 0; hi < verts.length; ++hi) {
                                var vh = verts[hi]
                                if (Boolean(vh.hasHandles)) {
                                    var odx = mouse.x - vh.outX
                                    var ody = mouse.y - vh.outY
                                    if (odx * odx + ody * ody <= hitR2) {
                                        maskDragKind = 5
                                        maskTargetIdx = hi
                                        panel.workspace.masks.beginViewportDrag()
                                        return
                                    }
                                    var idxIn = mouse.x - vh.inX
                                    var idyIn = mouse.y - vh.inY
                                    if (idxIn * idxIn + idyIn * idyIn <= hitR2) {
                                        maskDragKind = 4
                                        maskTargetIdx = hi
                                        panel.workspace.masks.beginViewportDrag()
                                        return
                                    }
                                }
                            }
                            for (var vi = 0; vi < verts.length; ++vi) {
                                var vdx = mouse.x - verts[vi].x
                                var vdy = mouse.y - verts[vi].y
                                if (vdx * vdx + vdy * vdy <= hitR2) {
                                    maskDragKind = 3
                                    maskTargetIdx = vi
                                    panel.workspace.masks.selectedVertexIndex = vi
                                    panel.workspace.masks.beginViewportDrag()
                                    return
                                }
                            }
                            maskDragKind = 1
                            panel.workspace.masks.beginViewportDrag()
                        } else {
                            var mC = [
                                [ov.tlX, ov.tlY], [ov.trX, ov.trY],
                                [ov.brX, ov.brY], [ov.blX, ov.blY]
                            ]
                            for (var mc = 0; mc < 4; ++mc) {
                                var mdx = mouse.x - mC[mc][0]
                                var mdy = mouse.y - mC[mc][1]
                                if (mdx * mdx + mdy * mdy <= hitR2) {
                                    maskDragKind = 2
                                    maskTargetIdx = mc
                                    panel.workspace.masks.beginViewportDrag()
                                    return
                                }
                            }
                            if (pointInQuad(mouse.x, mouse.y,
                                            ov.tlX, ov.tlY, ov.trX, ov.trY,
                                            ov.brX, ov.brY, ov.blX, ov.blY)) {
                                maskDragKind = 1
                                panel.workspace.masks.beginViewportDrag()
                            }
                        }
                        return
                    }

                    if (!panel.workspace.inspector.isVisualClip) {
                        activeHandle = 0
                        activeWaypointIdx = -1
                        return
                    }
                    if (panel.workspace.inspector.showMotionPath &&
                        panel.workspace.inspector.hasMotionPath) {
                        var wpHit = panel.workspace.inspector.hitTestMotionPathWaypoint(
                            mouse.x, mouse.y,
                            stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        if (wpHit >= 0) {
                            activeWaypointIdx = wpHit
                            activeHandle = 0
                            panel.workspace.inspector.beginGizmoInteraction()
                            return
                        }
                    }
                    activeWaypointIdx = -1
                    var hit = panel.workspace.inspector.hitTestViewportGizmo(
                        mouse.x, mouse.y, stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                    if (hit <= 0) {
                        activeHandle = 0
                        panel.workspace.timeline.clearSelection()
                        return
                    }

                    var g = panel.workspace.inspector.computeViewportGizmo(
                        stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                    activeHandle = hit
                    anchorVx = g.anchorX
                    anchorVy = g.anchorY
                    startPosX = g.posX
                    startPosY = g.posY
                    startScale = g.scale
                    startRotDeg = g.rotationDegrees
                    panel.workspace.inspector.beginGizmoInteraction()
                }

                onPositionChanged: function(mouse) {
                    if (panel.workspace.vfx.eyedropperActive) {
                        var nowMs = Date.now()
                        if (nowMs - lastEyedropperSampleMs >= 90.0) {
                            lastEyedropperSampleMs = nowMs
                            panel.workspace.vfx.sampleViewportHexAt(
                                mouse.x, mouse.y,
                                stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        }
                        return
                    }
                    if (painting || panel.workspace.images.brushMode > 0) {
                        if (painting) {
                            panel.workspace.images.strokeMove(
                                mouse.x, mouse.y,
                                stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        }
                        return
                    }
                    var ovMode = panel.workspace.masks.overlayMode
                    if (ovMode > 0 && panel.workspace.masks.canMaskSelectedClip) {
                        if (!pressed) return
                        if (ovMode === 2) {
                            lastMouseX = mouse.x
                            lastMouseY = mouse.y
                            gizmoCanvas.requestPaint()
                            return
                        }
                        var vw = stageContainer.width
                        var vh = stageContainer.height
                        var mg = stageContainer.stageMarginPx
                        var brk = (mouse.modifiers & Qt.AltModifier) !== 0
                        if (maskDragKind === 1) {
                            panel.workspace.masks.dragMaskShapeTranslate(
                                lastMouseX, lastMouseY, mouse.x, mouse.y, vw, vh, mg)
                        } else if (maskDragKind === 2) {
                            panel.workspace.masks.dragMaskRectCorner(maskTargetIdx, mouse.x, mouse.y, vw, vh, mg)
                        } else if (maskDragKind === 3) {
                            panel.workspace.masks.dragMaskBezierVertex(maskTargetIdx, mouse.x, mouse.y, vw, vh, mg)
                        } else if (maskDragKind === 4) {
                            panel.workspace.masks.dragMaskBezierHandle(maskTargetIdx, false, mouse.x, mouse.y, brk, vw, vh, mg)
                        } else if (maskDragKind === 5) {
                            panel.workspace.masks.dragMaskBezierHandle(maskTargetIdx, true, mouse.x, mouse.y, brk, vw, vh, mg)
                        } else if (maskDragKind === 6) {
                            panel.workspace.masks.dragTrackerRoiTranslate(
                                lastMouseX, lastMouseY, mouse.x, mouse.y, vw, vh, mg)
                        } else if (maskDragKind === 7) {
                            panel.workspace.masks.dragTrackerRoiCorner(maskTargetIdx, mouse.x, mouse.y, vw, vh, mg)
                        }
                        lastMouseX = mouse.x
                        lastMouseY = mouse.y
                        return
                    }

                    if (!pressed) {
                        if (panel.workspace.inspector.isVisualClip) {
                            hoveredWaypointIdx = (panel.workspace.inspector.showMotionPath &&
                                                  panel.workspace.inspector.hasMotionPath)
                                ? panel.workspace.inspector.hitTestMotionPathWaypoint(
                                      mouse.x, mouse.y,
                                      stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                                : -1
                            hoveredHandle = panel.workspace.inspector.hitTestViewportGizmo(
                                mouse.x, mouse.y, stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        } else {
                            hoveredWaypointIdx = -1
                            hoveredHandle = 0
                        }
                        return
                    }

                    if (activeWaypointIdx >= 0) {
                        panel.workspace.inspector.dragMotionPathWaypoint(
                            activeWaypointIdx, mouse.x, mouse.y,
                            stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        return
                    }

                    if (activeHandle === 1) {
                        panel.workspace.inspector.applyGizmoDragMove(
                            startPosX, startPosY,
                            pressVx, pressVy,
                            mouse.x, mouse.y,
                            stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                    } else if (activeHandle >= 2 && activeHandle <= 5) {
                        panel.workspace.inspector.applyGizmoDragScale(
                            startScale, anchorVx, anchorVy, pressVx, pressVy, mouse.x, mouse.y)
                    } else if (activeHandle === 6) {
                        panel.workspace.inspector.applyGizmoDragRotate(
                            startRotDeg, anchorVx, anchorVy, pressVx, pressVy, mouse.x, mouse.y)
                    }
                }

                onReleased: function(mouse) {
                    if (painting) {
                        painting = false
                        panel.workspace.images.strokeEnd()
                        return
                    }
                    var ovMode = panel.workspace.masks.overlayMode
                    if (ovMode === 2 && panel.workspace.masks.canMaskSelectedClip) {
                        panel.workspace.masks.penAddOrCloseVertex(
                            pressVx, pressVy, mouse.x, mouse.y,
                            stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        gizmoCanvas.requestPaint()
                    } else if (maskDragKind >= 1 && maskDragKind <= 5) {
                        panel.workspace.masks.endViewportDrag()
                    }
                    maskDragKind = 0
                    maskTargetIdx = -1
                    activeHandle = 0
                    activeWaypointIdx = -1
                }

                onCanceled: {
                    if (painting) {
                        painting = false
                        panel.workspace.images.strokeCancel()
                    }
                    if (maskDragKind >= 1 && maskDragKind <= 5) {
                        panel.workspace.masks.endViewportDrag()
                    }
                    maskDragKind = 0
                    maskTargetIdx = -1
                    activeHandle = 0
                    activeWaypointIdx = -1
                }

                onDoubleClicked: function(mouse) {
                    if (panel.workspace.images.brushMode > 0) return
                    if (panel.workspace.masks.overlayMode === 1 && panel.workspace.masks.canMaskSelectedClip) {
                        var ov = panel.workspace.masks.computeViewportOverlay(
                            stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        if (ov && ov.visible && Number(ov.shapeType || 0) === 2) {
                            var verts = ov.vertices || []
                            for (var vi = 0; vi < verts.length; ++vi) {
                                var vdx = mouse.x - verts[vi].x
                                var vdy = mouse.y - verts[vi].y
                                if (vdx * vdx + vdy * vdy <= 81.0) {
                                    panel.workspace.masks.toggleMaskBezierVertexSmooth(vi)
                                    return
                                }
                            }
                        }
                    }
                    if (!panel.workspace.vfx.eyedropperActive &&
                        panel.workspace.masks.overlayMode === 0 &&
                        panel.workspace.videoTools.marking === 0 &&
                        panel.workspace.inspector.isTextClip) {
                        var textHit = panel.workspace.inspector.hitTestViewportGizmo(
                            mouse.x, mouse.y,
                            stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        if (textHit === 1) {
                            activeHandle = 0
                            activeWaypointIdx = -1
                            stageContainer.startInlineTextEdit()
                            return
                        }
                    }
                    if (panel.isPopout && !panel.workspace.vfx.eyedropperActive &&
                        panel.workspace.masks.overlayMode === 0 &&
                        panel.workspace.videoTools.marking === 0) {
                        panel.requestToggleFullScreen()
                    }
                }
            }

            // Inline text editor opened directly on top of a text clip box on double-click
            Item {
                id: inlineTextOverlay
                objectName: "inlineTextOverlay"
                anchors.fill: parent
                visible: stageContainer.inlineEditingText && !stageContainer.dualActive
                z: 30

                // Clicking anywhere outside the box commits/finishes inline text editing
                MouseArea {
                    id: inlineDismissArea
                    anchors.fill: parent
                    onPressed: stageContainer.endInlineTextEdit()
                }

                Rectangle {
                    id: inlineTextBox
                    objectName: "inlineTextBox"
                    readonly property double maxW: Math.max(120.0, stageContainer.width - 24.0)
                    readonly property double maxH: Math.max(44.0, stageContainer.height - 24.0)
                    readonly property double desiredW: Math.max(176.0, stageContainer.inlineBoxW + 40.0)
                    readonly property double desiredH: Math.max(46.0, stageContainer.inlineBoxH + 14.0,
                                                                inlineTextEdit.contentHeight + 18.0)
                    readonly property bool lightBackdrop: stageContainer.isDarkHexColor(
                        panel.workspace.inspector.textFillColor)

                    width: Math.min(maxW, desiredW)
                    height: Math.min(maxH, desiredH)
                    x: Math.max(12.0, Math.min(stageContainer.width - width - 12.0,
                                               stageContainer.inlineCenterX - width * 0.5))
                    y: Math.max(12.0, Math.min(stageContainer.height - height - 12.0,
                                               stageContainer.inlineCenterY - height * 0.5))
                    rotation: stageContainer.inlineRotationDeg
                    radius: Theme.radiusControl
                    color: lightBackdrop ? "#EBEEF2F7" : "#E60D1117"
                    border.width: 1.5
                    border.color: Theme.accent

                    // Keep clicks inside the editor box from dismissing it
                    MouseArea {
                        anchors.fill: parent
                        onPressed: function(mouse) {
                            mouse.accepted = true
                            inlineTextEdit.forceActiveFocus()
                        }
                    }

                    TextEdit {
                        id: inlineTextEdit
                        objectName: "inlineTextEdit"
                        x: 14
                        y: 9
                        width: Math.max(20, inlineTextBox.width - 28)
                        height: Math.max(22, inlineTextBox.height - 18)
                        wrapMode: TextEdit.Wrap
                        selectByMouse: true
                        verticalAlignment: TextEdit.AlignVCenter
                        horizontalAlignment: {
                            var a = panel.workspace.inspector.textAlignment
                            if (a === 0) return TextEdit.AlignLeft
                            if (a === 2) return TextEdit.AlignRight
                            return TextEdit.AlignHCenter
                        }
                        color: {
                            var c = String(panel.workspace.inspector.textFillColor || "").trim()
                            return c.length === 7 && c.charAt(0) === "#" ? c : "#FFFFFF"
                        }
                        selectionColor: Theme.accent
                        selectedTextColor: "#FFFFFF"
                        font.family: panel.workspace.inspector.fontFamily.length > 0
                                     ? panel.workspace.inspector.fontFamily
                                     : Theme.fontUi
                        font.pixelSize: Math.max(
                            12,
                            Math.min(84, Math.round(panel.workspace.inspector.fontSize *
                                                    (stageContainer.fitH / 1080.0) *
                                                    Math.max(0.25, panel.workspace.inspector.scale))))
                        font.bold: panel.workspace.inspector.bold
                        font.italic: panel.workspace.inspector.italic
                        clip: true

                        onTextChanged: {
                            if (!stageContainer.inlineEditingText || stageContainer.inlineSyncingText) return
                            if (text !== panel.workspace.inspector.textContent) {
                                panel.workspace.inspector.textContent = text
                            }
                        }

                        Keys.onEscapePressed: function(event) {
                            event.accepted = true
                            stageContainer.endInlineTextEdit()
                        }

                        Keys.onPressed: function(event) {
                            if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) &&
                                (event.modifiers & Qt.ControlModifier)) {
                                event.accepted = true
                                stageContainer.endInlineTextEdit()
                            }
                        }
                    }
                }

                // Compact unrotated hint + Done pill below (or above if near the bottom edge)
                Rectangle {
                    id: inlineTextHint
                    readonly property double belowY: inlineTextBox.y + inlineTextBox.height + 8.0
                    readonly property bool placeAbove: (belowY + height) > (stageContainer.height - 8.0)

                    x: Math.max(8.0, Math.min(stageContainer.width - width - 8.0,
                                              inlineTextBox.x + (inlineTextBox.width - width) * 0.5))
                    y: placeAbove
                       ? Math.max(8.0, inlineTextBox.y - height - 8.0)
                       : Math.min(stageContainer.height - height - 8.0, belowY)
                    width: inlineHintRow.implicitWidth + 16
                    height: 30
                    radius: Theme.radiusControl
                    color: "#EB12151C"
                    border.color: Theme.borderStrong
                    border.width: 1

                    RowLayout {
                        id: inlineHintRow
                        anchors.centerIn: parent
                        spacing: 8

                        Text {
                            Layout.alignment: Qt.AlignVCenter
                            text: "Enter new line  ·  Esc done"
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeMicro
                        }

                        StudioButton {
                            objectName: "inlineTextDoneBtn"
                            Layout.alignment: Qt.AlignVCenter
                            controlHeight: 22
                            topPadding: 0
                            bottomPadding: 0
                            fontPixelSize: Theme.sizeMicro
                            primary: true
                            text: "Done"
                            onClicked: stageContainer.endInlineTextEdit()
                        }
                    }
                }
            }

            // Painted brush strokes for Remove Object on the video canvas
            Item {
                id: objectBrushOverlay
                x: canvasFrame.x
                y: canvasFrame.y
                width: canvasFrame.width
                height: canvasFrame.height
                visible: panel.workspace.videoTools.marking === 3 && !stageContainer.dualActive

                Canvas {
                    id: objectBrushCanvas
                    anchors.fill: parent
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()

                    Connections {
                        target: panel.workspace.videoTools
                        function onObjectStrokesChanged() { objectBrushCanvas.requestPaint() }
                        function onMarkingChanged() { objectBrushCanvas.requestPaint() }
                    }

                    onPaint: {
                        var ctx = getContext("2d")
                        ctx.reset()
                        if (width < 8 || height < 8) return
                        var strokes = panel.workspace.videoTools.canvasObjectStrokes(width, height)
                        ctx.lineCap = "round"
                        ctx.lineJoin = "round"
                        for (var i = 0; i < strokes.length; ++i) {
                            var s = strokes[i]
                            var pts = s.points || []
                            if (pts.length < 2) continue
                            ctx.strokeStyle = s.live ? "rgba(239,68,68,0.58)" : "rgba(239,68,68,0.44)"
                            ctx.lineWidth = Math.max(2, 2.0 * Number(s.radius || 4.0))
                            ctx.beginPath()
                            ctx.moveTo(pts[0], pts[1])
                            ctx.lineTo(pts[0] + 0.01, pts[1])
                            for (var k = 2; k + 1 < pts.length; k += 2) {
                                ctx.lineTo(pts[k], pts[k + 1])
                            }
                            ctx.stroke()
                        }
                    }
                }

                MouseArea {
                    id: objectBrushMouse
                    anchors.fill: parent
                    enabled: panel.workspace.videoTools.objectMarkTool === 1
                    hoverEnabled: true
                    cursorShape: Qt.CrossCursor
                    property bool drawing: false

                    onPressed: function(mouse) {
                        if (width < 8 || height < 8) return
                        drawing = panel.workspace.videoTools.objectStrokeBegin(
                            mouse.x / width, mouse.y / height)
                    }
                    onPositionChanged: function(mouse) {
                        if (!drawing || width < 8 || height < 8) return
                        panel.workspace.videoTools.objectStrokeMove(
                            mouse.x / width, mouse.y / height)
                    }
                    onReleased: {
                        if (drawing) {
                            drawing = false
                            panel.workspace.videoTools.objectStrokeEnd()
                        }
                    }
                    onCanceled: {
                        if (drawing) {
                            drawing = false
                            panel.workspace.videoTools.objectStrokeCancel()
                        }
                    }
                }

                Rectangle {
                    readonly property double r: panel.workspace.videoTools.objectMarkTool === 1 &&
                                                objectBrushMouse.containsMouse
                        ? panel.workspace.videoTools.objectBrushRadiusPx(objectBrushOverlay.width, objectBrushOverlay.height)
                        : 0
                    visible: r > 0
                    x: objectBrushMouse.mouseX - r
                    y: objectBrushMouse.mouseY - r
                    width: 2 * r
                    height: 2 * r
                    radius: r
                    color: "transparent"
                    border.width: 1.5
                    border.color: "#FFFFFF"
                }

                Rectangle {
                    visible: panel.workspace.videoTools.objectMarkTool === 1
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: 8
                    width: brushHudRow.implicitWidth + 16
                    height: brushHudRow.implicitHeight + 8
                    radius: Theme.radiusControl
                    color: "#EB12151C"
                    border.color: Theme.danger

                    MouseArea { anchors.fill: parent }

                    RowLayout {
                        id: brushHudRow
                        anchors.centerIn: parent
                        spacing: 6

                        StudioButton {
                            controlHeight: 22
                            fontPixelSize: Theme.sizeMicro
                            iconName: "rect-shape"
                            iconSize: 11
                            enabled: !panel.workspace.videoTools.busy
                            text: "Box"
                            onClicked: panel.workspace.videoTools.objectMarkTool = 0
                        }
                        StudioButton {
                            controlHeight: 22
                            fontPixelSize: Theme.sizeMicro
                            iconName: "target"
                            iconSize: 11
                            enabled: !panel.workspace.videoTools.busy && panel.workspace.videoTools.hasObjectMarks
                            text: "Follow"
                            onClicked: panel.workspace.videoTools.followObjectMarks()
                        }
                        StudioButton {
                            controlHeight: 22
                            fontPixelSize: Theme.sizeMicro
                            iconName: "play"
                            iconSize: 11
                            enabled: !panel.workspace.videoTools.busy && panel.workspace.videoTools.hasObjectMarks
                            text: "Preview"
                            onClicked: panel.workspace.videoTools.previewObjectRemoval(1.5)
                        }
                        StudioButton {
                            controlHeight: 22
                            fontPixelSize: Theme.sizeMicro
                            primary: true
                            enabled: !panel.workspace.videoTools.busy && panel.workspace.videoTools.hasObjectMarks
                            text: "Remove"
                            onClicked: panel.workspace.videoTools.startObjectRemoval()
                        }
                        StudioIconButton {
                            iconName: "close"
                            buttonSize: 20
                            iconSize: 11
                            tooltipText: "Done"
                            onClicked: panel.workspace.videoTools.cancelMarking()
                        }
                    }
                }
            }

            // Marks the object that a text, a sticker, the camera, or Remove Object uses
            MarkObjectOverlay {
                x: canvasFrame.x
                y: canvasFrame.y
                width: canvasFrame.width
                height: canvasFrame.height
                visible: (panel.workspace.videoTools.marking === 1 ||
                          panel.workspace.videoTools.marking === 2 ||
                          (panel.workspace.videoTools.marking === 3 &&
                           panel.workspace.videoTools.objectMarkTool === 0)) &&
                         !stageContainer.dualActive
                workspace: panel.workspace
            }
        }

        SourceMonitorBar {
            Layout.fillWidth: true
            visible: panel.workspace.source.isOpen &&
                     (panel.workspace.playback.sourceActive || panel.workspace.playback.sideBySide) &&
                     !panel.isFullScreen
            workspace: panel.workspace
        }

        // Slim Scrub Bar shown in the pop-out preview window (and revealed on bottom hover in full screen)
        Item {
            id: popoutScrubBar
            objectName: "popoutScrubBar"
            Layout.fillWidth: true
            Layout.preferredHeight: 18
            visible: panel.isPopout && panel.showTransportControls

            readonly property double totalSec: Math.max(0.0, Number(panel.workspace.playback.viewDurationSeconds || 0.0))
            readonly property double currentSec: panel.workspace.playback.sourceActive
                                                 ? Number(panel.workspace.playback.sourceSeconds || 0.0)
                                                 : Number(panel.workspace.playback.playheadSeconds || 0.0)
            readonly property double progress: totalSec > 0.0
                                               ? Math.max(0.0, Math.min(1.0, currentSec / totalSec))
                                               : 0.0

            Rectangle {
                anchors.fill: parent
                color: Theme.bgPanel
            }

            Rectangle {
                anchors.top: parent.top
                width: parent.width
                height: 1
                color: Theme.borderSubtle
            }

            Rectangle {
                id: scrubTrack
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.sp12
                anchors.rightMargin: Theme.sp12
                anchors.verticalCenter: parent.verticalCenter
                height: (scrubMouse.containsMouse || scrubMouse.pressed) ? 5 : 3
                radius: height * 0.5
                color: Theme.bgRecessed

                Rectangle {
                    width: scrubTrack.width * popoutScrubBar.progress
                    height: parent.height
                    radius: parent.radius
                    color: Theme.accent
                }

                Rectangle {
                    x: Math.max(0, Math.min(scrubTrack.width - width,
                                            scrubTrack.width * popoutScrubBar.progress - width * 0.5))
                    anchors.verticalCenter: parent.verticalCenter
                    width: (scrubMouse.containsMouse || scrubMouse.pressed) ? 11 : 8
                    height: width
                    radius: width * 0.5
                    color: "#FFFFFF"
                    border.width: 1.5
                    border.color: Theme.accent
                    visible: popoutScrubBar.totalSec > 0.0
                }
            }

            MouseArea {
                id: scrubMouse
                objectName: "popoutScrubMouse"
                anchors.fill: parent
                hoverEnabled: true
                preventStealing: true
                cursorShape: Qt.PointingHandCursor
                enabled: popoutScrubBar.totalSec > 0.0

                function seekAt(mx) {
                    if (scrubTrack.width <= 0.0 || popoutScrubBar.totalSec <= 0.0) return
                    var t = Math.max(0.0, Math.min(1.0, (mx - scrubTrack.x) / scrubTrack.width))
                    panel.workspace.playback.seekViewSeconds(t * popoutScrubBar.totalSec)
                }

                onPressed: function(mouse) { seekAt(mouse.x) }
                onPositionChanged: function(mouse) { if (pressed) seekAt(mouse.x) }
            }
        }

        // =========================================================
        // SLIM 36px STUDIO TRANSPORT BAR
        // =========================================================
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            visible: panel.showTransportControls
            color: Theme.bgPanel
            border.color: Theme.borderSubtle
            border.width: 1

            Item {
                anchors.fill: parent
                anchors.leftMargin: Theme.sp12
                anchors.rightMargin: Theme.sp12

                // LEFT: Crisp Tabular Monospace Timecode (`current / duration`)
                RowLayout {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 4

                    Text {
                        text: panel.workspace.playback.viewTimecodeText
                        color: Theme.accent
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.sizeBody
                        font.weight: Font.DemiBold
                    }

                    Text {
                        visible: panel.width > 500
                        text: "/ " + panel.formatDurationTimecode(panel.workspace.playback.viewDurationSeconds)
                        color: Theme.textMuted
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.sizeSection
                    }

                    StudioBadge {
                        visible: panel.workspace.playback.playbackRate !== 1
                        text: panel.workspace.playback.playbackRate + "x"
                        mono: true
                        pillColor: Theme.accentSubtle
                        pillBorder: Theme.accentBorder
                        labelColor: Theme.accent
                    }
                }

                // CENTER: Clean Monochrome Transport Controls + Circular Play/Pause
                RowLayout {
                    anchors.centerIn: parent
                    spacing: 4

                    StudioIconButton {
                        iconName: "skip-start"
                        buttonSize: 26
                        iconSize: 13
                        tooltipText: "Jump to Start (Home)"
                        onClicked: panel.workspace.playback.seekToStart()
                    }

                    StudioIconButton {
                        iconName: "step-back"
                        buttonSize: 26
                        iconSize: 13
                        tooltipText: "Previous Frame (Left Arrow)"
                        onClicked: panel.workspace.playback.stepFrames(-1)
                    }

                    Rectangle {
                        width: 28
                        height: 28
                        radius: 14
                        color: playHover.hovered ? Theme.accentHover : Theme.accent

                        HoverHandler { id: playHover }

                        StudioIcon {
                            anchors.centerIn: parent
                            anchors.horizontalCenterOffset: panel.workspace.playback.isPlaying ? 0 : 1
                            name: panel.workspace.playback.isPlaying ? "pause" : "play"
                            size: 13
                            filled: true
                            iconColor: "#FFFFFF"
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: function(mouse) {
                                void(mouse)
                                panel.workspace.playback.togglePlayPause()
                            }
                        }

                        ToolTip.visible: playHover.hovered
                        ToolTip.delay: 320
                        ToolTip.text: panel.workspace.playback.isPlaying ? "Pause (Space)" : "Play (Space)"
                    }

                    StudioIconButton {
                        iconName: "step-forward"
                        buttonSize: 26
                        iconSize: 13
                        tooltipText: "Next Frame (Right Arrow)"
                        onClicked: panel.workspace.playback.stepFrames(1)
                    }

                    StudioIconButton {
                        iconName: "skip-end"
                        buttonSize: 26
                        iconSize: 13
                        tooltipText: "Jump to End (End)"
                        onClicked: panel.workspace.playback.seekToEnd()
                    }
                }

                // RIGHT: Preview Quality Dropdown + Motion Path + Cover + Volume + Blur BG / Canvas
                RowLayout {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 4

                    StudioComboBox {
                        id: scaleCombo
                        implicitWidth: panel.roomy ? 100 : 72
                        implicitHeight: 24
                        font.pixelSize: Theme.sizeSection
                        model: ["Auto", "Full", "1/2", "1/4", "Fast"]
                        displayText: {
                            var now = panel.workspace.playback.playingScaleIndex
                            return currentIndex === 0 && now > 0 ? (now === 1 ? "Auto 1/2" : "Auto 1/4") : currentText
                        }
                        currentIndex: panel.workspace.playback.qualityChoice
                        onActivated: function(idx) {
                            panel.workspace.playback.qualityChoice = idx
                        }
                        ToolTip.visible: hovered && !popup.visible
                        ToolTip.text: "Auto lowers resolution when playback falls behind.\nFast also skips live motion blur, retouching, relighting and video cleanup.\nPause or export for full effects."
                    }

                    StudioIconButton {
                        visible: panel.workspace.inspector.isVisualClip &&
                                 (panel.workspace.inspector.hasMotionPath ||
                                  panel.workspace.inspector.showMotionPath)
                        iconName: "curve"
                        buttonSize: 26
                        iconSize: 14
                        activeState: panel.workspace.inspector.showMotionPath
                        activeAccent: Theme.teal
                        activeBg: Theme.tealSubtle
                        tooltipText: "Toggle Custom Motion Path Overlay"
                        onClicked: {
                            panel.workspace.inspector.showMotionPath =
                                !panel.workspace.inspector.showMotionPath
                        }
                    }

                    StudioIconButton {
                        visible: panel.roomy
                        iconName: "camera"
                        buttonSize: 26
                        iconSize: 14
                        activeState: panel.workspace.project.hasCoverFrame
                        activeAccent: Theme.warning
                        activeBg: Theme.warningSubtle
                        tooltipText: "Set Video Cover Frame at Playhead"
                        onClicked: panel.workspace.exporter.setCoverFrameAtPlayhead()
                    }

                    StudioIconButton {
                        id: volBtn
                        iconName: panel.workspace.playback.masterMuted ? "volume-mute" : "volume"
                        buttonSize: 26
                        iconSize: 14
                        activeState: panel.workspace.playback.masterMuted
                        activeAccent: Theme.danger
                        activeBg: Theme.dangerSubtle
                        tooltipText: "Monitor Volume & Mute"
                        onClicked: {
                            if (volumePopover.visible) volumePopover.close()
                            else volumePopover.open()
                        }
                    }

                    StudioIconButton {
                        visible: panel.roomy
                        iconName: "blur-bg"
                        buttonSize: 26
                        iconSize: 14
                        activeState: panel.workspace.project.canvasBackgroundMode === 1
                        activeAccent: Theme.teal
                        activeBg: Theme.tealSubtle
                        tooltipText: "Toggle Blurred Canvas Backdrop"
                        onClicked: {
                            panel.workspace.project.canvasBackgroundMode =
                                (panel.workspace.project.canvasBackgroundMode === 1) ? 0 : 1
                        }
                    }

                    StudioIconButton {
                        visible: panel.roomy
                        iconName: "aspect-ratio"
                        buttonSize: 26
                        iconSize: 14
                        tooltipText: "Canvas & Sequence Settings (" + panel.workspace.project.canvasSummaryText + ")"
                        onClicked: panel.requestOpenSequenceSettings()
                    }

                    StudioIconButton {
                        visible: panel.isPopout
                        objectName: "popoutFullScreenBtn"
                        iconName: panel.isFullScreen ? "fullscreen-exit" : "fullscreen"
                        buttonSize: 26
                        iconSize: 14
                        activeState: panel.isFullScreen
                        tooltipText: panel.isFullScreen ? "Exit Full Screen (F11 / Esc)" : "Full Screen (F11)"
                        onClicked: panel.requestToggleFullScreen()
                    }

                    StudioIconButton {
                        objectName: "popoutToggleBtn"
                        iconName: panel.isPopout ? "dock-in" : "pop-out"
                        buttonSize: 26
                        iconSize: 14
                        activeState: panel.isPopout
                        tooltipText: panel.isPopout
                                     ? "Dock Preview Back (Alt+P)"
                                     : "Pop Out Preview Window (Alt+P)"
                        onClicked: panel.requestTogglePopout()
                    }
                }
            }
        }
    }

    // Hover strip at bottom edge to reveal controls while in full screen inside the pop-out window
    Item {
        id: bottomRevealZone
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 68
        visible: panel.isFullScreen
        z: 100

        HoverHandler {
            enabled: panel.isFullScreen
            onHoveredChanged: panel.fullScreenControlsHovered = hovered
        }
    }
}
