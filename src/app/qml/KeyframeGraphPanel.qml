import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Premiere Pro-Style Value & Speed Cubic Bezier Curve Editor
// Pure LGPLv3 QML `Canvas` implementation (ZERO GPL `QtCharts` dependencies).
Rectangle {
    id: graphRoot
    required property var workspace

    readonly property var kg: graphRoot.workspace.keyframeGraph
    readonly property int padLeft: 54
    readonly property int padRight: 18
    readonly property int padTop: 16
    readonly property int padBottom: 22

    color: "#0C0F17"
    border.color: "#222736"
    border.width: 1

    component MiniPill: Button {
        id: mp
        property bool activeState: false
        property color accentBg: "#1D4ED8"
        property color accentBorder: "#60A5FA"
        property string tip: ""
        implicitHeight: 22
        ToolTip.visible: hovered && mp.tip.length > 0
        ToolTip.text: mp.tip
        background: Rectangle {
            radius: 4
            color: !mp.enabled
                   ? "#12151E"
                   : (mp.activeState ? mp.accentBg : (mp.hovered ? "#22293B" : "#161B26"))
            border.color: !mp.enabled
                          ? "#23293A"
                          : (mp.activeState ? mp.accentBorder : "#2D3548")
        }
        contentItem: Text {
            leftPadding: 6
            rightPadding: 6
            text: mp.text
            color: !mp.enabled ? "#4B5563" : (mp.activeState ? "#FFFFFF" : "#D1D5DB")
            font.pixelSize: 10
            font.weight: mp.activeState ? Font.Bold : Font.Medium
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    Connections {
        target: graphRoot.kg
        function onGraphChanged() { graphCanvas.requestPaint() }
        function onSelectionChanged() { graphCanvas.requestPaint() }
        function onPlayheadChanged() { graphCanvas.requestPaint() }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Top Toolbar Row 1: Mode Switch, Keyframe Nav, Tangent Modes, Easing Presets & Time-Scale
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            color: "#131722"
            border.color: "#222736"
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 4

                Text {
                    text: "◇ CURVES"
                    color: "#FBBF24"
                    font.pixelSize: 10
                    font.weight: Font.Bold
                }

                Text {
                    text: graphRoot.kg.hasTargetClip ? ("• " + graphRoot.kg.clipName) : ""
                    color: "#9CA3AF"
                    font.pixelSize: 10
                    elide: Text.ElideMiddle
                    Layout.maximumWidth: 110
                }

                Rectangle { width: 1; Layout.preferredHeight: 16; color: "#283044" }

                // Value vs Speed Graph Toggle
                MiniPill {
                    text: "Value"
                    activeState: graphRoot.kg.graphMode === 0
                    accentBg: "#0369A1"
                    accentBorder: "#38BDF8"
                    tip: "Value Graph — Edit keyframe values & 2D Bezier handles"
                    onClicked: graphRoot.kg.graphMode = 0
                }
                MiniPill {
                    text: "Speed"
                    activeState: graphRoot.kg.graphMode === 1
                    accentBg: "#065F46"
                    accentBorder: "#34D399"
                    tip: "Speed Graph — Inspect instantaneous rate of change (dValue / dt)"
                    onClicked: graphRoot.kg.graphMode = 1
                }

                Rectangle { width: 1; Layout.preferredHeight: 16; color: "#283044" }

                // Prev / Toggle Diamond / Next at Playhead
                MiniPill {
                    text: "◀"
                    enabled: graphRoot.kg.hasTargetClip && graphRoot.kg.hasPrevKeyframe
                    tip: "Jump to Previous Keyframe"
                    onClicked: graphRoot.kg.seekToPrevKeyframe()
                }
                MiniPill {
                    text: graphRoot.kg.isAtKeyframe ? "◆" : "◇"
                    enabled: graphRoot.kg.hasTargetClip
                    activeState: graphRoot.kg.isAtKeyframe
                    accentBg: "#78350F"
                    accentBorder: "#FBBF24"
                    tip: "Add / Remove Keyframe at Playhead"
                    onClicked: graphRoot.kg.toggleKeyframeAtPlayhead()
                }
                MiniPill {
                    text: "▶"
                    enabled: graphRoot.kg.hasTargetClip && graphRoot.kg.hasNextKeyframe
                    tip: "Jump to Next Keyframe"
                    onClicked: graphRoot.kg.seekToNextKeyframe()
                }

                Rectangle { width: 1; Layout.preferredHeight: 16; color: "#283044" }

                // Interpolation & Tangent Mode Controls
                MiniPill {
                    text: "Hold"
                    enabled: graphRoot.kg.keyframeCount > 0
                    activeState: graphRoot.kg.selectedInterpolation === 0
                    tip: "Hold (Step) Interpolation"
                    onClicked: graphRoot.kg.setSelectedInterpolation(0)
                }
                MiniPill {
                    text: "Linear"
                    enabled: graphRoot.kg.keyframeCount > 0
                    activeState: graphRoot.kg.selectedInterpolation === 1
                    tip: "Linear Interpolation"
                    onClicked: graphRoot.kg.setSelectedInterpolation(1)
                }
                MiniPill {
                    text: "Smooth"
                    enabled: graphRoot.kg.keyframeCount > 0
                    activeState: graphRoot.kg.selectedInterpolation === 2 && graphRoot.kg.selectedTangentMode === 0
                    accentBg: "#1E40AF"
                    accentBorder: "#60A5FA"
                    tip: "Auto-Smooth Bezier (auto-flattens local extrema without overshoot)"
                    onClicked: graphRoot.kg.setSelectedTangentMode(0)
                }
                MiniPill {
                    text: "Aligned"
                    enabled: graphRoot.kg.keyframeCount > 0
                    activeState: graphRoot.kg.selectedInterpolation === 2 && graphRoot.kg.selectedTangentMode === 1
                    accentBg: "#5B21B6"
                    accentBorder: "#A78BFA"
                    tip: "Aligned Bezier Tangents (locked opposite angle, independent handle lengths)"
                    onClicked: graphRoot.kg.setSelectedTangentMode(1)
                }
                MiniPill {
                    text: "Broken"
                    enabled: graphRoot.kg.keyframeCount > 0
                    activeState: graphRoot.kg.selectedInterpolation === 2 && graphRoot.kg.selectedTangentMode === 2
                    accentBg: "#9D174D"
                    accentBorder: "#F472B6"
                    tip: "Broken Bezier Tangents (independent incoming & outgoing slopes)"
                    onClicked: graphRoot.kg.setSelectedTangentMode(2)
                }

                Item { Layout.fillWidth: true }

                MiniPill {
                    text: "Del"
                    enabled: graphRoot.kg.selectedCount > 0
                    accentBg: "#7F1D1D"
                    accentBorder: "#EF4444"
                    tip: "Delete Selected Keyframes (reverts to static when last removed)"
                    onClicked: graphRoot.kg.deleteSelectedKeyframes()
                }

                MiniPill {
                    text: "✕"
                    tip: "Hide Keyframe Curve Editor (K)"
                    onClicked: graphRoot.kg.panelVisible = false
                }
            }
        }

        // Top Toolbar Row 2: Channel Selector Chips + Easing Presets + Proportional Time-Scale
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 28
            color: "#10141E"
            border.color: "#1E2434"
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 4

                // Scrollable Channel Chips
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
                            delegate: Button {
                                id: chBtn
                                required property var modelData
                                readonly property bool isCur: graphRoot.kg.activeChannelId === chBtn.modelData.channelId
                                implicitHeight: 20
                                onClicked: graphRoot.kg.activeChannelId = chBtn.modelData.channelId
                                background: Rectangle {
                                    radius: 3
                                    color: chBtn.isCur ? "#1E3A8A" : (chBtn.hovered ? "#1E2536" : "#151924")
                                    border.color: chBtn.isCur
                                                  ? "#60A5FA"
                                                  : (Boolean(chBtn.modelData.isAnimated) ? "#B45309" : "#283044")
                                }
                                contentItem: Text {
                                    leftPadding: 6
                                    rightPadding: 6
                                    text: (Boolean(chBtn.modelData.isAnimated) ? "◆ " : "") + chBtn.modelData.name
                                    color: chBtn.isCur
                                           ? "#EFF6FF"
                                           : (Boolean(chBtn.modelData.isAnimated) ? "#FDE68A" : "#9CA3AF")
                                    font.pixelSize: 9
                                    font.weight: chBtn.isCur ? Font.Bold : Font.Medium
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                    }
                }

                Rectangle { width: 1; Layout.preferredHeight: 14; color: "#283044" }

                // Quick Easing Presets
                MiniPill {
                    text: "Ease In"
                    enabled: graphRoot.kg.keyframeCount >= 2
                    tip: "Apply Ease-In Bezier curve"
                    onClicked: graphRoot.kg.applyEasingPreset(2)
                }
                MiniPill {
                    text: "Ease Out"
                    enabled: graphRoot.kg.keyframeCount >= 2
                    tip: "Apply Ease-Out Bezier curve"
                    onClicked: graphRoot.kg.applyEasingPreset(3)
                }
                MiniPill {
                    text: "Ease I/O"
                    enabled: graphRoot.kg.keyframeCount >= 2
                    tip: "Apply Smooth S-Curve Ease-In-Out"
                    onClicked: graphRoot.kg.applyEasingPreset(4)
                }

                Rectangle { width: 1; Layout.preferredHeight: 14; color: "#283044" }

                // Multi-Keyframe Proportional Time-Scaling
                MiniPill {
                    text: "0.5x"
                    enabled: graphRoot.kg.keyframeCount >= 2
                    tip: "Compress selected keyframe timing to 0.5x"
                    onClicked: graphRoot.kg.scaleSelectedKeyframes(0.0, 0.5, false)
                }
                MiniPill {
                    text: "2.0x"
                    enabled: graphRoot.kg.keyframeCount >= 2
                    tip: "Stretch selected keyframe timing to 2.0x"
                    onClicked: graphRoot.kg.scaleSelectedKeyframes(0.0, 2.0, false)
                }
            }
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
                    var norm = (rawVal - lo) / span
                    return (height - graphRoot.padBottom) - norm * plotH()
                }

                function yToVal(py) {
                    var lo = graphRoot.kg.graphMinValue
                    var hi = graphRoot.kg.graphMaxValue
                    var span = Math.max(1e-6, hi - lo)
                    var norm = ((height - graphRoot.padBottom) - py) / plotH()
                    return lo + norm * span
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

                    // Plot frame background
                    ctx.fillStyle = "#090C12"
                    ctx.fillRect(pLeft, pTop, pw, ph)
                    ctx.strokeStyle = "#1E2638"
                    ctx.lineWidth = 1
                    ctx.strokeRect(pLeft + 0.5, pTop + 0.5, pw, ph)

                    if (!graphRoot.kg.hasTargetClip) {
                        ctx.fillStyle = "#6B7280"
                        ctx.font = "12px 'Segoe UI'"
                        ctx.textAlign = "center"
                        ctx.fillText("Select a Clip on the Timeline to edit Value & Speed Bezier Curves",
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

                    // Horizontal value/speed grid lines + Y-axis labels
                    ctx.font = "9px Consolas"
                    ctx.textAlign = "right"
                    for (var g = 0; g <= 4; ++g) {
                        var gv = lo + (hi - lo) * (g / 4.0)
                        var gy = Math.round(valToY(gv)) + 0.5
                        ctx.strokeStyle = "#182030"
                        ctx.beginPath()
                        ctx.moveTo(pLeft, gy)
                        ctx.lineTo(pLeft + pw, gy)
                        ctx.stroke()

                        var scaledGv = gv * dispScale
                        var txt = (Math.abs(scaledGv) >= 10.0 ? scaledGv.toFixed(0) : scaledGv.toFixed(1)) +
                                  unit + (isSpeed ? "/s" : "")
                        ctx.fillStyle = "#6B7280"
                        ctx.fillText(txt, pLeft - 5, gy + 3)
                    }

                    // Highlight zero-speed baseline in Speed mode
                    if (isSpeed && lo <= 0.0 && hi >= 0.0) {
                        var zeroY = Math.round(valToY(0.0)) + 0.5
                        ctx.strokeStyle = "#2D4A43"
                        ctx.beginPath()
                        ctx.moveTo(pLeft, zeroY)
                        ctx.lineTo(pLeft + pw, zeroY)
                        ctx.stroke()
                    }

                    // Vertical time ticks + X-axis labels
                    ctx.textAlign = "center"
                    var timeTicks = 5
                    for (var ti = 0; ti <= timeTicks; ++ti) {
                        var ts = dur * (ti / timeTicks)
                        var tx = Math.round(timeToX(ts)) + 0.5
                        ctx.strokeStyle = "#151C2B"
                        ctx.beginPath()
                        ctx.moveTo(tx, pTop)
                        ctx.lineTo(tx, pTop + ph)
                        ctx.stroke()

                        ctx.fillStyle = "#6B7280"
                        ctx.fillText(ts.toFixed(2) + "s", tx, pTop + ph + 14)
                    }
                    ctx.textAlign = "left"

                    // Sampled Value or Speed Curve Polyline
                    var samples = isSpeed ? graphRoot.kg.speedSamples : graphRoot.kg.valueSamples
                    if (samples && samples.length >= 2) {
                        var baseLineY = isSpeed
                                        ? valToY(Math.max(lo, Math.min(hi, 0.0)))
                                        : (pTop + ph)

                        // Soft area fill beneath curve
                        ctx.beginPath()
                        ctx.moveTo(timeToX(samples[0].t), baseLineY)
                        for (var si = 0; si < samples.length; ++si) {
                            ctx.lineTo(timeToX(samples[si].t), valToY(samples[si].v))
                        }
                        ctx.lineTo(timeToX(samples[samples.length - 1].t), baseLineY)
                        ctx.closePath()
                        ctx.fillStyle = isSpeed ? "#2210B981" : "#1C38BDF8"
                        ctx.fill()

                        // Crisp curve stroke
                        ctx.beginPath()
                        for (var k = 0; k < samples.length; ++k) {
                            var sx = timeToX(samples[k].t)
                            var sy = valToY(samples[k].v)
                            if (k === 0) ctx.moveTo(sx, sy)
                            else ctx.lineTo(sx, sy)
                        }
                        ctx.strokeStyle = isSpeed ? "#34D399" : "#38BDF8"
                        ctx.lineWidth = 2.0
                        ctx.stroke()
                    }

                    var nodes = graphRoot.kg.keyframeNodes

                    // Bezier Tangent Arms & Handles (Value Graph, on selected Bezier keyframes)
                    if (!isSpeed && nodes) {
                        for (var ni = 0; ni < nodes.length; ++ni) {
                            var nd = nodes[ni]
                            if (!nd.selected) continue

                            var kx = timeToX(nd.timeSec)
                            var ky = valToY(nd.value)
                            var tMode = nd.tangentMode
                            var armColor = (tMode === 2) ? "#F472B6" : ((tMode === 1) ? "#A78BFA" : "#60A5FA")

                            // Incoming handle (for ni > 0)
                            if (ni > 0) {
                                var inX = timeToX(nd.timeSec + nd.inTangentX)
                                var inY = valToY(nd.value + nd.inTangentY)
                                ctx.strokeStyle = armColor
                                ctx.lineWidth = 1.4
                                ctx.beginPath()
                                ctx.moveTo(kx, ky)
                                ctx.lineTo(inX, inY)
                                ctx.stroke()

                                ctx.fillStyle = armColor
                                ctx.beginPath()
                                ctx.arc(inX, inY, 4.2, 0, Math.PI * 2.0)
                                ctx.fill()
                                ctx.strokeStyle = "#FFFFFF"
                                ctx.lineWidth = 1.0
                                ctx.stroke()
                            }

                            // Outgoing handle (for ni + 1 < nodes.length && Bezier segment)
                            if (ni + 1 < nodes.length && nd.interpolation === 2) {
                                var outX = timeToX(nd.timeSec + nd.outTangentX)
                                var outY = valToY(nd.value + nd.outTangentY)
                                ctx.strokeStyle = armColor
                                ctx.lineWidth = 1.4
                                ctx.beginPath()
                                ctx.moveTo(kx, ky)
                                ctx.lineTo(outX, outY)
                                ctx.stroke()

                                ctx.fillStyle = armColor
                                ctx.beginPath()
                                ctx.arc(outX, outY, 4.2, 0, Math.PI * 2.0)
                                ctx.fill()
                                ctx.strokeStyle = "#FFFFFF"
                                ctx.lineWidth = 1.0
                                ctx.stroke()
                            }
                        }
                    }

                    // Keyframe Diamonds (`◆`)
                    if (nodes) {
                        for (var di = 0; di < nodes.length; ++di) {
                            var kf = nodes[di]
                            var dx = timeToX(kf.timeSec)
                            var dy = isSpeed ? valToY(0.0) : valToY(kf.value)
                            var r = kf.selected ? 6.2 : 5.0

                            ctx.beginPath()
                            ctx.moveTo(dx, dy - r)
                            ctx.lineTo(dx + r, dy)
                            ctx.lineTo(dx, dy + r)
                            ctx.lineTo(dx - r, dy)
                            ctx.closePath()
                            ctx.fillStyle = kf.selected ? "#FBBF24" : "#38BDF8"
                            ctx.fill()
                            ctx.strokeStyle = kf.selected ? "#FFFFFF" : "#090C12"
                            ctx.lineWidth = 1.4
                            ctx.stroke()
                        }
                    }

                    // Box Marquee Selection Overlay
                    if (marqueeActive) {
                        var rx = Math.min(marqueeX0, marqueeX1)
                        var ry = Math.min(marqueeY0, marqueeY1)
                        var rw = Math.abs(marqueeX1 - marqueeX0)
                        var rh = Math.abs(marqueeY1 - marqueeY0)
                        ctx.fillStyle = "#283B82F6"
                        ctx.fillRect(rx, ry, rw, rh)
                        ctx.strokeStyle = "#60A5FA"
                        ctx.lineWidth = 1.0
                        ctx.strokeRect(rx + 0.5, ry + 0.5, rw, rh)
                    }

                    // Playhead Scrubber Needle
                    var phX = Math.round(timeToX(graphRoot.kg.playheadClipLocalSeconds)) + 0.5
                    ctx.strokeStyle = "#EF4444"
                    ctx.lineWidth = 1.5
                    ctx.beginPath()
                    ctx.moveTo(phX, pTop - 4)
                    ctx.lineTo(phX, pTop + ph)
                    ctx.stroke()

                    ctx.fillStyle = "#EF4444"
                    ctx.fillRect(phX - 4.5, pTop - 6, 9, 7)
                }

                MouseArea {
                    id: canvasMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    enabled: graphRoot.kg.hasTargetClip

                    property string mode: "none" // "none" | "scrub" | "tangent" | "move" | "marquee"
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

                        // 1. Top scrubber strip
                        if (mouse.y <= graphRoot.padTop + 4) {
                            mode = "scrub"
                            graphRoot.kg.seekClipLocalSeconds(graphCanvas.xToTime(mouse.x))
                            return
                        }

                        // 2. Hit-test Bezier Tangent Handles on selected keyframes (`Value` mode)
                        if (!isSpeed && nodes) {
                            for (var hi = 0; hi < nodes.length; ++hi) {
                                var hn = nodes[hi]
                                if (!hn.selected) continue
                                if (hi + 1 < nodes.length && hn.interpolation === 2) {
                                    var ox = graphCanvas.timeToX(hn.timeSec + hn.outTangentX)
                                    var oy = graphCanvas.valToY(hn.value + hn.outTangentY)
                                    if (Math.hypot(mouse.x - ox, mouse.y - oy) <= 9.0) {
                                        mode = "tangent"
                                        targetKfIndex = hi
                                        targetIsOutHandle = true
                                        anchorNodeTimeSec = hn.timeSec
                                        anchorNodeRawVal = hn.value
                                        graphRoot.kg.beginInteractiveDrag()
                                        return
                                    }
                                }
                                if (hi > 0) {
                                    var ix = graphCanvas.timeToX(hn.timeSec + hn.inTangentX)
                                    var iy = graphCanvas.valToY(hn.value + hn.inTangentY)
                                    if (Math.hypot(mouse.x - ix, mouse.y - iy) <= 9.0) {
                                        mode = "tangent"
                                        targetKfIndex = hi
                                        targetIsOutHandle = false
                                        anchorNodeTimeSec = hn.timeSec
                                        anchorNodeRawVal = hn.value
                                        graphRoot.kg.beginInteractiveDrag()
                                        return
                                    }
                                }
                            }
                        }

                        // 3. Hit-test Keyframe Diamonds
                        if (nodes) {
                            for (var ki = nodes.length - 1; ki >= 0; --ki) {
                                var kn = nodes[ki]
                                var kx = graphCanvas.timeToX(kn.timeSec)
                                var ky = isSpeed ? graphCanvas.valToY(0.0) : graphCanvas.valToY(kn.value)
                                if (Math.hypot(mouse.x - kx, mouse.y - ky) <= 9.5) {
                                    if (shiftHeld) {
                                        graphRoot.kg.toggleSelectKeyframe(ki)
                                    } else if (!graphRoot.kg.isKeyframeSelected(ki)) {
                                        graphRoot.kg.selectKeyframe(ki, false)
                                    }
                                    mode = "move"
                                    prevDragTimeSec = graphCanvas.xToTime(mouse.x)
                                    prevDragRawVal = graphCanvas.yToVal(mouse.y)
                                    graphRoot.kg.beginInteractiveDrag()
                                    return
                                }
                            }
                        }

                        // 4. Empty space -> Marquee Box Select (or click-to-seek on release)
                        mode = "marquee"
                        graphCanvas.marqueeActive = true
                        graphCanvas.marqueeX0 = mouse.x
                        graphCanvas.marqueeY0 = mouse.y
                        graphCanvas.marqueeX1 = mouse.x
                        graphCanvas.marqueeY1 = mouse.y
                        graphCanvas.requestPaint()
                    }

                    onPositionChanged: function(mouse) {
                        if (!pressed) return
                        if (mode === "scrub") {
                            graphRoot.kg.seekClipLocalSeconds(graphCanvas.xToTime(mouse.x))
                        } else if (mode === "tangent") {
                            var dt = graphCanvas.xToTime(mouse.x) - anchorNodeTimeSec
                            if (targetIsOutHandle) dt = Math.max(0.0, dt)
                            else dt = Math.min(0.0, dt)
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
                            graphCanvas.marqueeX1 = mouse.x
                            graphCanvas.marqueeY1 = mouse.y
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
                                if (!shiftHeld) {
                                    graphRoot.kg.clearSelection()
                                }
                                graphRoot.kg.seekClipLocalSeconds(graphCanvas.xToTime(mouse.x))
                            }
                            graphCanvas.requestPaint()
                        }
                        mode = "none"
                    }

                    onCanceled: {
                        if (mode === "tangent" || mode === "move") {
                            graphRoot.kg.endInteractiveDrag()
                        }
                        graphCanvas.marqueeActive = false
                        mode = "none"
                        graphCanvas.requestPaint()
                    }
                }
            }
        }
    }
}
