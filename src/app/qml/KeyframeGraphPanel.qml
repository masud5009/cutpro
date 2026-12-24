import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Premiere / Resolve-Style Value & Speed Cubic Bezier Curve Editor (Pure LGPLv3 QML Canvas)
Rectangle {
    id: graphRoot
    required property var workspace

    readonly property var kg: graphRoot.workspace.keyframeGraph
    readonly property int padLeft: 54
    readonly property int padRight: 18
    readonly property int padTop: 16
    readonly property int padBottom: 22

    color: Theme.bgPanel
    border.color: Theme.borderSubtle
    border.width: 1

    Connections {
        target: graphRoot.kg
        function onGraphChanged() { graphCanvas.requestPaint() }
        function onSelectionChanged() { graphCanvas.requestPaint() }
        function onPlayheadChanged() { graphCanvas.requestPaint() }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header Row 1: Mode Switch, Keyframe Nav, Tangent Modes & Close
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            color: Theme.bgPanelHeader

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 6
                spacing: 4

                StudioIcon { name: "curve"; size: 13; iconColor: Theme.accent }

                Text {
                    text: "CURVES"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    font.weight: Font.Bold
                    font.letterSpacing: 0.7
                }

                Text {
                    visible: graphRoot.kg.hasTargetClip
                    text: "· " + graphRoot.kg.clipName
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    elide: Text.ElideMiddle
                    Layout.maximumWidth: 96
                }

                Rectangle { width: 1; Layout.preferredHeight: 14; color: Theme.divider }

                StudioSegmentedControl {
                    controlHeight: 22
                    currentValue: graphRoot.kg.graphMode
                    items: [
                        { label: "Value", value: 0 },
                        { label: "Speed", value: 1 }
                    ]
                    onSelected: function(v) { graphRoot.kg.graphMode = v }
                }

                StudioIconButton {
                    iconName: "chevron-left"
                    buttonSize: 20; iconSize: 11
                    enabled: graphRoot.kg.hasTargetClip && graphRoot.kg.hasPrevKeyframe
                    tooltipText: "Previous Keyframe"
                    onClicked: graphRoot.kg.seekToPrevKeyframe()
                }
                StudioIconButton {
                    iconName: "keyframe"
                    buttonSize: 22; iconSize: 12
                    iconFilled: graphRoot.kg.isAtKeyframe
                    activeState: graphRoot.kg.isAtKeyframe
                    activeAccent: Theme.warning
                    activeBg: Theme.warningSubtle
                    enabled: graphRoot.kg.hasTargetClip
                    tooltipText: "Add / Remove Keyframe at Playhead"
                    onClicked: graphRoot.kg.toggleKeyframeAtPlayhead()
                }
                StudioIconButton {
                    iconName: "chevron-right"
                    buttonSize: 20; iconSize: 11
                    enabled: graphRoot.kg.hasTargetClip && graphRoot.kg.hasNextKeyframe
                    tooltipText: "Next Keyframe"
                    onClicked: graphRoot.kg.seekToNextKeyframe()
                }

                Rectangle { width: 1; Layout.preferredHeight: 14; color: Theme.divider }

                StudioButton {
                    controlHeight: 22; fontPixelSize: 9; text: "Hold"
                    enabled: graphRoot.kg.keyframeCount > 0
                    activeState: graphRoot.kg.selectedInterpolation === 0
                    onClicked: graphRoot.kg.setSelectedInterpolation(0)
                }
                StudioButton {
                    controlHeight: 22; fontPixelSize: 9; text: "Linear"
                    enabled: graphRoot.kg.keyframeCount > 0
                    activeState: graphRoot.kg.selectedInterpolation === 1
                    onClicked: graphRoot.kg.setSelectedInterpolation(1)
                }
                StudioButton {
                    controlHeight: 22; fontPixelSize: 9; text: "Smooth"
                    enabled: graphRoot.kg.keyframeCount > 0
                    activeState: graphRoot.kg.selectedInterpolation === 2 && graphRoot.kg.selectedTangentMode === 0
                    onClicked: graphRoot.kg.setSelectedTangentMode(0)
                }
                StudioButton {
                    controlHeight: 22; fontPixelSize: 9; text: "Aligned"
                    enabled: graphRoot.kg.keyframeCount > 0
                    activeState: graphRoot.kg.selectedInterpolation === 2 && graphRoot.kg.selectedTangentMode === 1
                    onClicked: graphRoot.kg.setSelectedTangentMode(1)
                }
                StudioButton {
                    controlHeight: 22; fontPixelSize: 9; text: "Broken"
                    enabled: graphRoot.kg.keyframeCount > 0
                    activeState: graphRoot.kg.selectedInterpolation === 2 && graphRoot.kg.selectedTangentMode === 2
                    onClicked: graphRoot.kg.setSelectedTangentMode(2)
                }

                Item { Layout.fillWidth: true }

                StudioIconButton {
                    iconName: "trash"
                    buttonSize: 22; iconSize: 12
                    enabled: graphRoot.kg.selectedCount > 0
                    tooltipText: "Delete Selected Keyframes"
                    onClicked: graphRoot.kg.deleteSelectedKeyframes()
                }

                StudioIconButton {
                    iconName: "close"
                    buttonSize: 22; iconSize: 12
                    tooltipText: "Close Curve Editor"
                    onClicked: graphRoot.kg.panelVisible = false
                }
            }

            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.borderSubtle }
        }

        // Header Row 2: Channel Chips + Easing Presets + Time-Scale
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 30
            color: Theme.bgRecessed

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 4

                Flickable {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 22
                    contentWidth: channelChipsRow.implicitWidth
                    contentHeight: 22
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds

                    Row {
                        id: channelChipsRow
                        spacing: 4

                        Repeater {
                            model: graphRoot.kg.availableChannels
                            delegate: StudioButton {
                                id: chBtn
                                required property var modelData
                                controlHeight: 21
                                fontPixelSize: 9
                                iconName: Boolean(modelData.isAnimated) ? "keyframe" : ""
                                iconSize: 9
                                activeState: graphRoot.kg.activeChannelId === modelData.channelId
                                text: String(modelData.name)
                                onClicked: graphRoot.kg.activeChannelId = chBtn.modelData.channelId
                            }
                        }
                    }
                }

                Rectangle { width: 1; Layout.preferredHeight: 14; color: Theme.divider }

                StudioButton {
                    controlHeight: 21; fontPixelSize: 9; text: "Ease In"
                    enabled: graphRoot.kg.keyframeCount >= 2
                    onClicked: graphRoot.kg.applyEasingPreset(2)
                }
                StudioButton {
                    controlHeight: 21; fontPixelSize: 9; text: "Ease Out"
                    enabled: graphRoot.kg.keyframeCount >= 2
                    onClicked: graphRoot.kg.applyEasingPreset(3)
                }
                StudioButton {
                    controlHeight: 21; fontPixelSize: 9; text: "Ease I/O"
                    enabled: graphRoot.kg.keyframeCount >= 2
                    onClicked: graphRoot.kg.applyEasingPreset(4)
                }

                Rectangle { width: 1; Layout.preferredHeight: 14; color: Theme.divider }

                StudioButton {
                    controlHeight: 21; fontPixelSize: 9; text: "0.5x"
                    enabled: graphRoot.kg.keyframeCount >= 2
                    tooltipText: "Compress selected keyframe timing to 0.5x"
                    onClicked: graphRoot.kg.scaleSelectedKeyframes(0.0, 0.5, false)
                }
                StudioButton {
                    controlHeight: 21; fontPixelSize: 9; text: "2x"
                    enabled: graphRoot.kg.keyframeCount >= 2
                    tooltipText: "Stretch selected keyframe timing to 2.0x"
                    onClicked: graphRoot.kg.scaleSelectedKeyframes(0.0, 2.0, false)
                }
            }

            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.borderSubtle }
        }

        // Interactive Bezier Curve Canvas
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Canvas {
                id: graphCanvas
                anchors.fill: parent

                property bool marqueeActive: false
                property double marqueeX0: 0.0
                property double marqueeY0: 0.0
                property double marqueeX1: 0.0
                property double marqueeY1: 0.0

                function plotW() { return Math.max(20.0, width - graphRoot.padLeft - graphRoot.padRight) }
                function plotH() { return Math.max(20.0, height - graphRoot.padTop - graphRoot.padBottom) }

                function timeToX(tSec) {
                    var dur = Math.max(0.01, graphRoot.kg.clipDurationSeconds)
                    return graphRoot.padLeft + (Math.max(0.0, Math.min(dur, tSec)) / dur) * plotW()
                }
                function xToTime(px) {
                    var dur = Math.max(0.01, graphRoot.kg.clipDurationSeconds)
                    var u = (px - graphRoot.padLeft) / plotW()
                    return Math.max(0.0, Math.min(dur, u * dur))
                }
                function valToY(rawVal) {
                    var lo = graphRoot.kg.graphMinValue
                    var hi = graphRoot.kg.graphMaxValue
                    var span = Math.max(1e-6, hi - lo)
                    return (height - graphRoot.padBottom) - ((rawVal - lo) / span) * plotH()
                }
                function yToVal(py) {
                    var lo = graphRoot.kg.graphMinValue
                    var hi = graphRoot.kg.graphMaxValue
                    var span = Math.max(1e-6, hi - lo)
                    return lo + (((height - graphRoot.padBottom) - py) / plotH()) * span
                }

                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()

                onPaint: {
                    var ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    if (width < 80 || height < 60) return

                    var pLeft = graphRoot.padLeft
                    var pTop = graphRoot.padTop
                    var pw = plotW()
                    var ph = plotH()

                    ctx.fillStyle = "#090B10"
                    ctx.fillRect(pLeft, pTop, pw, ph)
                    ctx.strokeStyle = "#1E2432"
                    ctx.lineWidth = 1
                    ctx.strokeRect(pLeft + 0.5, pTop + 0.5, pw, ph)

                    if (!graphRoot.kg.hasTargetClip) {
                        ctx.fillStyle = "#5F6A80"
                        ctx.font = "12px 'Segoe UI'"
                        ctx.textAlign = "center"
                        ctx.fillText("Select a Clip on the Timeline to edit Bezier Curves",
                                     width * 0.5, height * 0.5)
                        ctx.textAlign = "left"
                        return
                    }

                    var isSpeed = (graphRoot.kg.graphMode === 1)
                    var dispScale = graphRoot.kg.activeChannelDisplayScale
                    var unit = graphRoot.kg.activeChannelUnit
                    var lo = graphRoot.kg.graphMinValue
                    var hi = graphRoot.kg.graphMaxValue
                    var dur = Math.max(0.01, graphRoot.kg.clipDurationSeconds)

                    ctx.font = "9px Consolas"
                    ctx.textAlign = "right"
                    for (var g = 0; g <= 4; ++g) {
                        var gv = lo + (hi - lo) * (g / 4.0)
                        var gy = Math.round(valToY(gv)) + 0.5
                        ctx.strokeStyle = "#161B26"
                        ctx.beginPath(); ctx.moveTo(pLeft, gy); ctx.lineTo(pLeft + pw, gy); ctx.stroke()

                        var scaledGv = gv * dispScale
                        var txt = (Math.abs(scaledGv) >= 10.0 ? scaledGv.toFixed(0) : scaledGv.toFixed(1)) +
                                  unit + (isSpeed ? "/s" : "")
                        ctx.fillStyle = "#5F6A80"
                        ctx.fillText(txt, pLeft - 5, gy + 3)
                    }

                    if (isSpeed && lo <= 0.0 && hi >= 0.0) {
                        var zeroY = Math.round(valToY(0.0)) + 0.5
                        ctx.strokeStyle = "#263D3B"
                        ctx.beginPath(); ctx.moveTo(pLeft, zeroY); ctx.lineTo(pLeft + pw, zeroY); ctx.stroke()
                    }

                    ctx.textAlign = "center"
                    for (var ti = 0; ti <= 5; ++ti) {
                        var ts = dur * (ti / 5.0)
                        var tx = Math.round(timeToX(ts)) + 0.5
                        ctx.strokeStyle = "#141923"
                        ctx.beginPath(); ctx.moveTo(tx, pTop); ctx.lineTo(tx, pTop + ph); ctx.stroke()
                        ctx.fillStyle = "#5F6A80"
                        ctx.fillText(ts.toFixed(2) + "s", tx, pTop + ph + 14)
                    }
                    ctx.textAlign = "left"

                    var samples = isSpeed ? graphRoot.kg.speedSamples : graphRoot.kg.valueSamples
                    if (samples && samples.length >= 2) {
                        var baseLineY = isSpeed ? valToY(Math.max(lo, Math.min(hi, 0.0))) : (pTop + ph)
                        ctx.beginPath()
                        ctx.moveTo(timeToX(samples[0].t), baseLineY)
                        for (var si = 0; si < samples.length; ++si) {
                            ctx.lineTo(timeToX(samples[si].t), valToY(samples[si].v))
                        }
                        ctx.lineTo(timeToX(samples[samples.length - 1].t), baseLineY)
                        ctx.closePath()
                        ctx.fillStyle = isSpeed ? "#2014B8A6" : "#1C3B82F6"
                        ctx.fill()

                        ctx.beginPath()
                        for (var k = 0; k < samples.length; ++k) {
                            var sx = timeToX(samples[k].t)
                            var sy = valToY(samples[k].v)
                            if (k === 0) ctx.moveTo(sx, sy); else ctx.lineTo(sx, sy)
                        }
                        ctx.strokeStyle = isSpeed ? "#14B8A6" : "#3B82F6"
                        ctx.lineWidth = 1.8
                        ctx.stroke()
                    }

                    var nodes = graphRoot.kg.keyframeNodes
                    if (!isSpeed && nodes) {
                        for (var ni = 0; ni < nodes.length; ++ni) {
                            var nd = nodes[ni]
                            if (!nd.selected) continue
                            var kx = timeToX(nd.timeSec)
                            var ky = valToY(nd.value)
                            var armColor = (nd.tangentMode === 2) ? "#F472B6" : ((nd.tangentMode === 1) ? "#A78BFA" : "#60A5FA")

                            if (ni > 0) {
                                var inX = timeToX(nd.timeSec + nd.inTangentX)
                                var inY = valToY(nd.value + nd.inTangentY)
                                ctx.strokeStyle = armColor; ctx.lineWidth = 1.3
                                ctx.beginPath(); ctx.moveTo(kx, ky); ctx.lineTo(inX, inY); ctx.stroke()
                                ctx.fillStyle = armColor
                                ctx.beginPath(); ctx.arc(inX, inY, 3.8, 0, Math.PI * 2.0); ctx.fill()
                            }
                            if (ni + 1 < nodes.length && nd.interpolation === 2) {
                                var outX = timeToX(nd.timeSec + nd.outTangentX)
                                var outY = valToY(nd.value + nd.outTangentY)
                                ctx.strokeStyle = armColor; ctx.lineWidth = 1.3
                                ctx.beginPath(); ctx.moveTo(kx, ky); ctx.lineTo(outX, outY); ctx.stroke()
                                ctx.fillStyle = armColor
                                ctx.beginPath(); ctx.arc(outX, outY, 3.8, 0, Math.PI * 2.0); ctx.fill()
                            }
                        }
                    }

                    if (nodes) {
                        for (var di = 0; di < nodes.length; ++di) {
                            var kf = nodes[di]
                            var dx = timeToX(kf.timeSec)
                            var dy = isSpeed ? valToY(0.0) : valToY(kf.value)
                            var r = kf.selected ? 5.6 : 4.6
                            ctx.beginPath()
                            ctx.moveTo(dx, dy - r); ctx.lineTo(dx + r, dy)
                            ctx.lineTo(dx, dy + r); ctx.lineTo(dx - r, dy)
                            ctx.closePath()
                            ctx.fillStyle = kf.selected ? "#F59E0B" : "#3B82F6"
                            ctx.fill()
                            ctx.strokeStyle = kf.selected ? "#FFFFFF" : "#090B10"
                            ctx.lineWidth = 1.3
                            ctx.stroke()
                        }
                    }

                    if (marqueeActive) {
                        var rx = Math.min(marqueeX0, marqueeX1)
                        var ry = Math.min(marqueeY0, marqueeY1)
                        var rw = Math.abs(marqueeX1 - marqueeX0)
                        var rh = Math.abs(marqueeY1 - marqueeY0)
                        ctx.fillStyle = "#243B82F6"; ctx.fillRect(rx, ry, rw, rh)
                        ctx.strokeStyle = "#3B82F6"; ctx.lineWidth = 1.0
                        ctx.strokeRect(rx + 0.5, ry + 0.5, rw, rh)
                    }

                    var phX = Math.round(timeToX(graphRoot.kg.playheadClipLocalSeconds)) + 0.5
                    ctx.strokeStyle = "#F43F5E"; ctx.lineWidth = 1.4
                    ctx.beginPath(); ctx.moveTo(phX, pTop - 4); ctx.lineTo(phX, pTop + ph); ctx.stroke()
                    ctx.fillStyle = "#F43F5E"; ctx.fillRect(phX - 4, pTop - 5, 8, 6)
                }

                MouseArea {
                    id: canvasMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    enabled: graphRoot.kg.hasTargetClip

                    property string mode: "none"
                    property int targetKfIndex: -1
                    property bool targetIsOutHandle: true
                    property double anchorNodeTimeSec: 0.0
                    property double anchorNodeRawVal: 0.0
                    property double prevDragTimeSec: 0.0
                    property double prevDragRawVal: 0.0

                    onDoubleClicked: function(mouse) {
                        if (graphRoot.kg.graphMode === 0 &&
                            mouse.x >= graphRoot.padLeft &&
                            mouse.x <= width - graphRoot.padRight) {
                            graphRoot.kg.addOrUpdateKeyframeAt(
                                graphCanvas.xToTime(mouse.x),
                                graphCanvas.yToVal(mouse.y))
                        }
                    }

                    onPressed: function(mouse) {
                        var isSpeed = (graphRoot.kg.graphMode === 1)
                        var shiftHeld = (mouse.modifiers & Qt.ShiftModifier) !== 0
                        var nodes = graphRoot.kg.keyframeNodes

                        if (mouse.y <= graphRoot.padTop + 4) {
                            mode = "scrub"
                            graphRoot.kg.seekClipLocalSeconds(graphCanvas.xToTime(mouse.x))
                            return
                        }

                        if (!isSpeed && nodes) {
                            for (var hi = 0; hi < nodes.length; ++hi) {
                                var hn = nodes[hi]
                                if (!hn.selected) continue
                                if (hi + 1 < nodes.length && hn.interpolation === 2) {
                                    var ox = graphCanvas.timeToX(hn.timeSec + hn.outTangentX)
                                    var oy = graphCanvas.valToY(hn.value + hn.outTangentY)
                                    if (Math.hypot(mouse.x - ox, mouse.y - oy) <= 9.0) {
                                        mode = "tangent"; targetKfIndex = hi; targetIsOutHandle = true
                                        anchorNodeTimeSec = hn.timeSec; anchorNodeRawVal = hn.value
                                        graphRoot.kg.beginInteractiveDrag()
                                        return
                                    }
                                }
                                if (hi > 0) {
                                    var ix = graphCanvas.timeToX(hn.timeSec + hn.inTangentX)
                                    var iy = graphCanvas.valToY(hn.value + hn.inTangentY)
                                    if (Math.hypot(mouse.x - ix, mouse.y - iy) <= 9.0) {
                                        mode = "tangent"; targetKfIndex = hi; targetIsOutHandle = false
                                        anchorNodeTimeSec = hn.timeSec; anchorNodeRawVal = hn.value
                                        graphRoot.kg.beginInteractiveDrag()
                                        return
                                    }
                                }
                            }
                        }

                        if (nodes) {
                            for (var ki = nodes.length - 1; ki >= 0; --ki) {
                                var kn = nodes[ki]
                                var kx = graphCanvas.timeToX(kn.timeSec)
                                var ky = isSpeed ? graphCanvas.valToY(0.0) : graphCanvas.valToY(kn.value)
                                if (Math.hypot(mouse.x - kx, mouse.y - ky) <= 9.5) {
                                    if (shiftHeld) graphRoot.kg.toggleSelectKeyframe(ki)
                                    else if (!graphRoot.kg.isKeyframeSelected(ki)) graphRoot.kg.selectKeyframe(ki, false)
                                    mode = "move"
                                    prevDragTimeSec = graphCanvas.xToTime(mouse.x)
                                    prevDragRawVal = graphCanvas.yToVal(mouse.y)
                                    graphRoot.kg.beginInteractiveDrag()
                                    return
                                }
                            }
                        }

                        mode = "marquee"
                        graphCanvas.marqueeActive = true
                        graphCanvas.marqueeX0 = mouse.x; graphCanvas.marqueeY0 = mouse.y
                        graphCanvas.marqueeX1 = mouse.x; graphCanvas.marqueeY1 = mouse.y
                        graphCanvas.requestPaint()
                    }

                    onPositionChanged: function(mouse) {
                        if (!pressed) return
                        if (mode === "scrub") {
                            graphRoot.kg.seekClipLocalSeconds(graphCanvas.xToTime(mouse.x))
                        } else if (mode === "tangent") {
                            var dt = graphCanvas.xToTime(mouse.x) - anchorNodeTimeSec
                            dt = targetIsOutHandle ? Math.max(0.0, dt) : Math.min(0.0, dt)
                            var dv = graphCanvas.yToVal(mouse.y) - anchorNodeRawVal
                            graphRoot.kg.setTangentHandle(targetKfIndex, targetIsOutHandle, dt, dv, true)
                        } else if (mode === "move") {
                            var curT = graphCanvas.xToTime(mouse.x)
                            var curV = graphCanvas.yToVal(mouse.y)
                            var stepDt = curT - prevDragTimeSec
                            var stepDv = (graphRoot.kg.graphMode === 0) ? (curV - prevDragRawVal) : 0.0
                            if (Math.abs(stepDt) > 1e-4 || Math.abs(stepDv) > 1e-5) {
                                if (graphRoot.kg.moveSelectedKeyframes(stepDt, stepDv, true)) {
                                    prevDragTimeSec = curT
                                    prevDragRawVal = curV
                                }
                            }
                        } else if (mode === "marquee") {
                            graphCanvas.marqueeX1 = mouse.x; graphCanvas.marqueeY1 = mouse.y
                            graphCanvas.requestPaint()
                        }
                    }

                    onReleased: function(mouse) {
                        var shiftHeld = (mouse.modifiers & Qt.ShiftModifier) !== 0
                        if (mode === "tangent" || mode === "move") {
                            graphRoot.kg.endInteractiveDrag()
                        } else if (mode === "marquee") {
                            var dragDist = Math.hypot(graphCanvas.marqueeX1 - graphCanvas.marqueeX0,
                                                      graphCanvas.marqueeY1 - graphCanvas.marqueeY0)
                            graphCanvas.marqueeActive = false
                            if (dragDist > 4.0 && graphRoot.kg.graphMode === 0) {
                                graphRoot.kg.selectKeyframesInRect(
                                    graphCanvas.xToTime(graphCanvas.marqueeX0),
                                    graphCanvas.xToTime(graphCanvas.marqueeX1),
                                    graphCanvas.yToVal(graphCanvas.marqueeY0),
                                    graphCanvas.yToVal(graphCanvas.marqueeY1),
                                    shiftHeld)
                            } else {
                                if (!shiftHeld) graphRoot.kg.clearSelection()
                                graphRoot.kg.seekClipLocalSeconds(graphCanvas.xToTime(mouse.x))
                            }
                            graphCanvas.requestPaint()
                        }
                        mode = "none"
                    }

                    onCanceled: {
                        if (mode === "tangent" || mode === "move") graphRoot.kg.endInteractiveDrag()
                        graphCanvas.marqueeActive = false
                        mode = "none"
                        graphCanvas.requestPaint()
                    }
                }
            }
        }
    }
}
