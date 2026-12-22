import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

Rectangle {
    id: panel
    required property var workspace

    color: "#0C0E13"
    border.color: "#222736"
    border.width: 1

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Aspect-preserving studio canvas area + Interactive Transform Gizmo Overlay
        Item {
            id: stageContainer
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            readonly property double stageMarginPx: 12.0
            readonly property bool dualActive: panel.workspace.playback.isTrimMonitorActive
            readonly property double seqAspect: Math.max(0.2, panel.workspace.playback.sequenceAspectRatio)
            readonly property double effectiveAspect: dualActive ? (seqAspect * 2.0) : seqAspect
            readonly property double padW: Math.max(2.0, stageContainer.width - 2.0 * stageMarginPx)
            readonly property double padH: Math.max(2.0, stageContainer.height - 2.0 * stageMarginPx)
            readonly property double fitW: (padW / padH > effectiveAspect) ? (padH * effectiveAspect) : padW
            readonly property double fitH: (padW / padH > effectiveAspect) ? padH : (padW / effectiveAspect)

            onWidthChanged: gizmoCanvas.requestPaint()
            onHeightChanged: gizmoCanvas.requestPaint()

            Connections {
                target: panel.workspace.inspector
                function onClipChanged() { gizmoCanvas.requestPaint() }
            }
            Connections {
                target: panel.workspace.playback
                function onPlayheadChanged() { gizmoCanvas.requestPaint() }
                function onSequenceAspectChanged() { gizmoCanvas.requestPaint() }
            }

            Rectangle {
                id: canvasFrame
                anchors.centerIn: parent
                width: Math.round(stageContainer.fitW)
                height: Math.round(stageContainer.fitH)
                color: "#060709"
                border.color: "#242A38"
                border.width: 1

                VideoViewportItem {
                    id: rhiViewport
                    anchors.fill: parent
                    playback: panel.workspace.playback
                }

                // Dual-Up (`OUT | IN`) Trim Monitor HUD Overlay (Active during Ripple/Roll/Slip/Slide)
                Item {
                    anchors.fill: parent
                    visible: stageContainer.dualActive

                    // Left Pane Border & Header Pill (`OUT` / `SLIP IN` / `PREV OUT`)
                    Rectangle {
                        x: 0
                        y: 0
                        width: Math.max(2, Math.floor(parent.width * 0.5) - 1)
                        height: parent.height
                        color: "transparent"
                        border.width: panel.workspace.playback.trimLeftAtLimit ? 2 : 1
                        border.color: panel.workspace.playback.trimLeftAtLimit ? "#EF4444" : "#2E374B"

                        Rectangle {
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.margins: 8
                            radius: 4
                            color: "#D90B0E14"
                            border.color: panel.workspace.playback.trimLeftAtLimit ? "#EF4444" : "#38BDF8"
                            implicitWidth: leftHdrRow.implicitWidth + 14
                            implicitHeight: 22

                            RowLayout {
                                id: leftHdrRow
                                anchors.centerIn: parent
                                spacing: 6

                                Text {
                                    text: panel.workspace.playback.trimLeftLabel
                                    color: panel.workspace.playback.trimLeftAtLimit ? "#FCA5A5" : "#7DD3FC"
                                    font.pixelSize: 10
                                    font.weight: Font.Bold
                                }

                                Text {
                                    visible: panel.workspace.playback.trimLeftClipName.length > 0
                                    text: panel.workspace.playback.trimLeftClipName
                                    color: "#E5E7EB"
                                    font.pixelSize: 10
                                    elide: Text.ElideRight
                                    Layout.maximumWidth: 120
                                }

                                Text {
                                    visible: panel.workspace.playback.trimLeftHandleText.length > 0
                                    text: panel.workspace.playback.trimLeftHandleText
                                    color: panel.workspace.playback.trimLeftAtLimit ? "#F87171" : "#6EE7B7"
                                    font.pixelSize: 9
                                    font.family: "Consolas"
                                    font.weight: Font.Bold
                                }
                            }
                        }
                    }

                    // Center Divider Line
                    Rectangle {
                        x: Math.floor(parent.width * 0.5) - 1
                        y: 0
                        width: 2
                        height: parent.height
                        color: "#1F2937"
                    }

                    // Right Pane Border & Header Pill (`IN` / `SLIP OUT` / `NEXT IN`)
                    Rectangle {
                        x: Math.floor(parent.width * 0.5) + 1
                        y: 0
                        width: Math.max(2, parent.width - Math.floor(parent.width * 0.5) - 1)
                        height: parent.height
                        color: "transparent"
                        border.width: panel.workspace.playback.trimRightAtLimit ? 2 : 1
                        border.color: panel.workspace.playback.trimRightAtLimit ? "#EF4444" : "#2E374B"

                        Rectangle {
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.margins: 8
                            radius: 4
                            color: "#D90B0E14"
                            border.color: panel.workspace.playback.trimRightAtLimit ? "#EF4444" : "#34D399"
                            implicitWidth: rightHdrRow.implicitWidth + 14
                            implicitHeight: 22

                            RowLayout {
                                id: rightHdrRow
                                anchors.centerIn: parent
                                spacing: 6

                                Text {
                                    text: panel.workspace.playback.trimRightLabel
                                    color: panel.workspace.playback.trimRightAtLimit ? "#FCA5A5" : "#6EE7B7"
                                    font.pixelSize: 10
                                    font.weight: Font.Bold
                                }

                                Text {
                                    visible: panel.workspace.playback.trimRightClipName.length > 0
                                    text: panel.workspace.playback.trimRightClipName
                                    color: "#E5E7EB"
                                    font.pixelSize: 10
                                    elide: Text.ElideRight
                                    Layout.maximumWidth: 120
                                }

                                Text {
                                    visible: panel.workspace.playback.trimRightHandleText.length > 0
                                    text: panel.workspace.playback.trimRightHandleText
                                    color: panel.workspace.playback.trimRightAtLimit ? "#F87171" : "#6EE7B7"
                                    font.pixelSize: 9
                                    font.family: "Consolas"
                                    font.weight: Font.Bold
                                }
                            }
                        }
                    }

                    // Bottom-Center Signed Frame / Timecode Delta Pill
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 10
                        radius: 5
                        color: "#EB0B0D12"
                        border.color: (panel.workspace.playback.trimLeftAtLimit ||
                                       panel.workspace.playback.trimRightAtLimit)
                                      ? "#EF4444"
                                      : (panel.workspace.playback.trimSyncLockClamped ? "#F59E0B" : "#3B82F6")
                        implicitWidth: deltaHudRow.implicitWidth + 18
                        implicitHeight: 24

                        RowLayout {
                            id: deltaHudRow
                            anchors.centerIn: parent
                            spacing: 8

                            Text {
                                text: panel.workspace.playback.trimToolBadge
                                color: "#FBBF24"
                                font.pixelSize: 10
                                font.weight: Font.Bold
                            }

                            Text {
                                text: panel.workspace.playback.trimDeltaText
                                color: "#F9FAFB"
                                font.pixelSize: 11
                                font.family: "Consolas"
                                font.weight: Font.Bold
                            }

                            Text {
                                visible: panel.workspace.playback.trimSyncLockClamped
                                text: "SYNC-LOCK CLAMP"
                                color: "#FCD34D"
                                font.pixelSize: 9
                                font.weight: Font.Bold
                            }
                        }
                    }
                }
            }

            // Interactive Viewport Transform Gizmo (Bounding Box + 4 Resize Corners + Top Rotate Handle)
            Canvas {
                id: gizmoCanvas
                anchors.fill: parent
                visible: panel.workspace.inspector.isVisualClip && !stageContainer.dualActive

                onPaint: {
                    var ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    if (!panel.workspace.inspector.isVisualClip || width < 16 || height < 16) return

                    var g = panel.workspace.inspector.computeViewportGizmo(
                        width, height, stageContainer.stageMarginPx)
                    if (!g || !g.visible) return

                    ctx.save()
                    ctx.strokeStyle = g.locked ? "#9CA3AF" : "#38BDF8"
                    ctx.lineWidth = 1.6

                    // Oriented bounding quad
                    ctx.beginPath()
                    ctx.moveTo(g.tlX, g.tlY)
                    ctx.lineTo(g.trX, g.trY)
                    ctx.lineTo(g.brX, g.brY)
                    ctx.lineTo(g.blX, g.blY)
                    ctx.closePath()
                    ctx.stroke()

                    if (!g.locked) {
                        // Stem to rotation handle
                        ctx.beginPath()
                        ctx.moveTo(g.topMidX, g.topMidY)
                        ctx.lineTo(g.rotX, g.rotY)
                        ctx.stroke()

                        // Rotation knob (circle)
                        ctx.fillStyle = "#FBBF24"
                        ctx.strokeStyle = "#0B0D12"
                        ctx.lineWidth = 1.5
                        ctx.beginPath()
                        ctx.arc(g.rotX, g.rotY, 5.5, 0, Math.PI * 2.0)
                        ctx.fill()
                        ctx.stroke()

                        // 4 Corner scale handles
                        var corners = [
                            [g.tlX, g.tlY],
                            [g.trX, g.trY],
                            [g.brX, g.brY],
                            [g.blX, g.blY]
                        ]
                        ctx.fillStyle = "#FFFFFF"
                        ctx.strokeStyle = "#2563EB"
                        for (var i = 0; i < 4; ++i) {
                            var cx = corners[i][0]
                            var cy = corners[i][1]
                            ctx.fillRect(cx - 4.5, cy - 4.5, 9.0, 9.0)
                            ctx.strokeRect(cx - 4.5, cy - 4.5, 9.0, 9.0)
                        }

                        // Anchor crosshair
                        ctx.strokeStyle = "#8838BDF8"
                        ctx.lineWidth = 1.0
                        ctx.beginPath()
                        ctx.moveTo(g.anchorX - 5, g.anchorY)
                        ctx.lineTo(g.anchorX + 5, g.anchorY)
                        ctx.moveTo(g.anchorX, g.anchorY - 5)
                        ctx.lineTo(g.anchorX, g.anchorY + 5)
                        ctx.stroke()
                    }
                    ctx.restore()
                }
            }

            MouseArea {
                id: gizmoMouseArea
                anchors.fill: parent
                hoverEnabled: true
                enabled: !stageContainer.dualActive

                // GizmoHandle codes: 0=None, 1=Body, 2=TL, 3=TR, 4=BR, 5=BL, 6=Rotate
                property int activeHandle: 0
                property int hoveredHandle: 0
                property double pressVx: 0.0
                property double pressVy: 0.0
                property double anchorVx: 0.0
                property double anchorVy: 0.0
                property double startPosX: 0.0
                property double startPosY: 0.0
                property double startScale: 1.0
                property double startRotDeg: 0.0

                cursorShape: {
                    var h = pressed ? activeHandle : hoveredHandle
                    if (h === 6) return Qt.PointingHandCursor
                    if (h === 2 || h === 4) return Qt.SizeFDiagCursor
                    if (h === 3 || h === 5) return Qt.SizeBDiagCursor
                    if (h === 1) return pressed ? Qt.ClosedHandCursor : Qt.SizeAllCursor
                    return Qt.ArrowCursor
                }

                onPressed: function(mouse) {
                    if (!panel.workspace.inspector.isVisualClip) {
                        activeHandle = 0
                        return
                    }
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
                    pressVx = mouse.x
                    pressVy = mouse.y
                    anchorVx = g.anchorX
                    anchorVy = g.anchorY
                    startPosX = g.posX
                    startPosY = g.posY
                    startScale = g.scale
                    startRotDeg = g.rotationDegrees
                    panel.workspace.inspector.beginGizmoInteraction()
                }

                onPositionChanged: function(mouse) {
                    if (!pressed) {
                        if (panel.workspace.inspector.isVisualClip) {
                            hoveredHandle = panel.workspace.inspector.hitTestViewportGizmo(
                                mouse.x, mouse.y, stageContainer.width, stageContainer.height, stageContainer.stageMarginPx)
                        } else {
                            hoveredHandle = 0
                        }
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

                onReleased: { activeHandle = 0 }
                onCanceled: { activeHandle = 0 }
            }
        }

        // Transport & Preview Quality Bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            color: "#12151D"
            border.color: "#222736"
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 8

                Rectangle {
                    radius: 4
                    color: "#0B0D12"
                    border.color: "#252B3B"
                    implicitWidth: 108
                    implicitHeight: 28

                    Text {
                        anchors.centerIn: parent
                        text: panel.workspace.playback.timecodeText
                        color: "#60A5FA"
                        font.family: "Consolas"
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                    }
                }

                Item { Layout.fillWidth: true }

                Button {
                    text: "|<"
                    implicitWidth: 32
                    implicitHeight: 28
                    ToolTip.visible: hovered
                    ToolTip.text: "Jump to Start (Home)"
                    onClicked: panel.workspace.playback.seekToStart()
                    background: Rectangle {
                        radius: 4
                        color: parent.hovered ? "#242B3D" : "#191E2B"
                        border.color: "#2D354A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#E5E7EB"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Button {
                    text: "-1f"
                    implicitWidth: 34
                    implicitHeight: 28
                    ToolTip.visible: hovered
                    ToolTip.text: "Step Back 1 Frame (Left)"
                    onClicked: panel.workspace.playback.stepFrames(-1)
                    background: Rectangle {
                        radius: 4
                        color: parent.hovered ? "#242B3D" : "#191E2B"
                        border.color: "#2D354A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#E5E7EB"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Button {
                    text: panel.workspace.playback.isPlaying ? "Pause" : "Play"
                    implicitWidth: 68
                    implicitHeight: 30
                    ToolTip.visible: hovered
                    ToolTip.text: "Play / Pause (Space)"
                    onClicked: panel.workspace.playback.togglePlayPause()
                    background: Rectangle {
                        radius: 5
                        color: panel.workspace.playback.isPlaying ? "#D97706" : "#2563EB"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#FFFFFF"
                        font.pixelSize: 12
                        font.weight: Font.Bold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Button {
                    text: "+1f"
                    implicitWidth: 34
                    implicitHeight: 28
                    ToolTip.visible: hovered
                    ToolTip.text: "Step Forward 1 Frame (Right)"
                    onClicked: panel.workspace.playback.stepFrames(1)
                    background: Rectangle {
                        radius: 4
                        color: parent.hovered ? "#242B3D" : "#191E2B"
                        border.color: "#2D354A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#E5E7EB"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Button {
                    text: ">|"
                    implicitWidth: 32
                    implicitHeight: 28
                    ToolTip.visible: hovered
                    ToolTip.text: "Jump to End (End)"
                    onClicked: panel.workspace.playback.seekToEnd()
                    background: Rectangle {
                        radius: 4
                        color: parent.hovered ? "#242B3D" : "#191E2B"
                        border.color: "#2D354A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#E5E7EB"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Item { Layout.fillWidth: true }

                Text {
                    text: "Quality:"
                    color: "#9CA3AF"
                    font.pixelSize: 11
                }

                ComboBox {
                    id: scaleCombo
                    implicitWidth: 78
                    implicitHeight: 26
                    model: ["Full", "1/2", "1/4"]
                    currentIndex: panel.workspace.playback.previewScaleIndex
                    onActivated: function(idx) {
                        panel.workspace.playback.previewScaleIndex = idx
                    }
                    contentItem: Text {
                        leftPadding: 8
                        text: scaleCombo.displayText
                        color: "#E5E7EB"
                        font.pixelSize: 11
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: 4
                        color: "#191E2B"
                        border.color: "#2D354A"
                    }
                }

                Button {
                    text: panel.workspace.playback.masterMuted ? "Muted" : "Vol"
                    implicitWidth: 46
                    implicitHeight: 26
                    onClicked: panel.workspace.playback.masterMuted = !panel.workspace.playback.masterMuted
                    background: Rectangle {
                        radius: 4
                        color: panel.workspace.playback.masterMuted ? "#451A1A" : "#191E2B"
                        border.color: panel.workspace.playback.masterMuted ? "#EF4444" : "#2D354A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: panel.workspace.playback.masterMuted ? "#FCA5A5" : "#D1D5DB"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Slider {
                    id: masterVolSlider
                    implicitWidth: 76
                    from: 0.0
                    to: 1.25
                    value: panel.workspace.playback.masterVolume
                    onMoved: panel.workspace.playback.masterVolume = value
                }
            }
        }
    }
}
