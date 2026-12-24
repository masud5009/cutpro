import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Inspector "Speed" Tab: Constant Speed, Variable Speed Ramps, Pitch WSOLA, Reverse & Optical Flow
ColumnLayout {
    id: tab
    required property var workspace
    readonly property var insp: tab.workspace.inspector

    Layout.fillWidth: true
    spacing: Theme.sp8

    // Freeze-Frame Hold Card
    StudioSectionCard {
        visible: tab.insp.isFreezeClip
        title: "Freeze Frame Hold"
        iconName: "snowflake"
        collapsible: false

        Text {
            Layout.fillWidth: true
            text: tab.insp.speedDurationSummaryText
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            wrapMode: Text.WordWrap
        }
    }

    StudioSectionCard {
        visible: tab.insp.hasSpeedControls
        title: "Speed & Time Remapping"
        iconName: "speed"
        collapsible: false

        headerRight: [
            StudioBadge {
                mono: true
                text: tab.insp.instantaneousSpeed.toFixed(tab.insp.instantaneousSpeed < 10.0 ? 2 : 1) + "x"
                pillColor: Theme.accentSubtle
                pillBorder: Theme.accentBorder
                labelColor: "#93C5FD"
            }
        ]

        StudioSegmentedControl {
            Layout.fillWidth: true
            controlHeight: 26
            currentValue: tab.insp.speedMode
            items: [
                { label: "Constant", value: 0 },
                { label: "Speed Ramp", value: 1 }
            ]
            onSelected: function(v) { tab.insp.speedMode = v }
        }

        // A. Constant Speed Controls
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 6
            visible: !tab.insp.isSpeedRamp

            Slider {
                id: logSpeedSlider
                Layout.fillWidth: true
                implicitHeight: 16
                from: -1.0
                to: 2.0
                value: Math.log(Math.max(0.1, tab.insp.clipSpeed)) / Math.LN10
                onMoved: {
                    var rawRate = Math.pow(10.0, value)
                    var rounded = rawRate < 1.0
                                  ? (Math.round(rawRate * 100.0) / 100.0)
                                  : (rawRate < 10.0 ? (Math.round(rawRate * 20.0) / 20.0) : (Math.round(rawRate * 2.0) / 2.0))
                    tab.insp.clipSpeed = Math.max(0.1, Math.min(100.0, rounded))
                }

                background: Rectangle {
                    x: logSpeedSlider.leftPadding
                    y: logSpeedSlider.topPadding + logSpeedSlider.availableHeight / 2 - 2
                    width: logSpeedSlider.availableWidth
                    height: 4
                    radius: 2
                    color: Theme.bgRecessed
                    border.color: Theme.borderSubtle
                    Rectangle {
                        width: logSpeedSlider.visualPosition * parent.width
                        height: parent.height
                        radius: 2
                        color: Theme.accent
                    }
                }
                handle: Rectangle {
                    x: logSpeedSlider.leftPadding + logSpeedSlider.visualPosition * (logSpeedSlider.availableWidth - width)
                    y: logSpeedSlider.topPadding + logSpeedSlider.availableHeight / 2 - height / 2
                    width: 12; height: 12; radius: 6
                    color: "#FFFFFF"
                    border.width: 1.5; border.color: Theme.accent
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 4

                Repeater {
                    model: [
                        { label: "0.25x", rate: 0.25 },
                        { label: "0.5x",  rate: 0.50 },
                        { label: "1x",    rate: 1.00 },
                        { label: "2x",    rate: 2.00 },
                        { label: "4x",    rate: 4.00 },
                        { label: "10x",   rate: 10.0 }
                    ]
                    delegate: StudioButton {
                        required property var modelData
                        Layout.fillWidth: true
                        controlHeight: 22
                        fontPixelSize: Theme.sizeMicro
                        activeState: Math.abs(tab.insp.clipSpeed - modelData.rate) < 0.015
                        text: String(modelData.label)
                        onClicked: tab.insp.applySpeedPreset(Number(modelData.rate))
                    }
                }
            }
        }

        // B. Interactive Variable Speed Ramp Curve Editor
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 6
            visible: tab.insp.isSpeedRamp

            Connections {
                target: tab.insp
                function onClipChanged() {
                    if (speedRampCanvas.visible) speedRampCanvas.requestPaint()
                }
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 4
                rowSpacing: 4
                columnSpacing: 4

                Repeater {
                    model: [
                        { id: "hero",        label: "Hero" },
                        { id: "bullet",      label: "Bullet" },
                        { id: "montage",     label: "Montage" },
                        { id: "jump_cut",    label: "Jump" },
                        { id: "flash_in",    label: "Flash In" },
                        { id: "flash_out",   label: "Flash Out" },
                        { id: "ease_in_out", label: "Ease I/O" },
                        { id: "__reset__",   label: "Reset 1x" }
                    ]
                    delegate: StudioButton {
                        required property var modelData
                        Layout.fillWidth: true
                        controlHeight: 22
                        fontPixelSize: 9
                        text: String(modelData.label)
                        onClicked: {
                            if (modelData.id === "__reset__") tab.insp.resetSpeedRampToConstant(1.0)
                            else tab.insp.applySpeedRampPreset(String(modelData.id))
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 146
                radius: Theme.radiusControl
                color: Theme.bgCanvas
                border.color: Theme.borderSubtle

                Canvas {
                    id: speedRampCanvas
                    anchors.fill: parent
                    readonly property int padL: 34
                    readonly property int padR: 10
                    readonly property int padT: 12
                    readonly property int padB: 14

                    function plotW() { return Math.max(16.0, width - padL - padR) }
                    function plotH() { return Math.max(16.0, height - padT - padB) }
                    function uToX(u) { return padL + Math.max(0.0, Math.min(1.0, u)) * plotW() }
                    function xToU(px) { return Math.max(0.0, Math.min(1.0, (px - padL) / plotW())) }
                    function speedToY(spd) {
                        var clamped = Math.max(0.1, Math.min(10.0, spd))
                        var norm = (Math.log(clamped) / Math.LN10 + 1.0) * 0.5
                        return (height - padB) - norm * plotH()
                    }
                    function yToSpeed(py) {
                        var norm = Math.max(0.0, Math.min(1.0, ((height - padB) - py) / plotH()))
                        return Math.max(0.1, Math.min(10.0, Math.pow(10.0, norm * 2.0 - 1.0)))
                    }

                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()
                    onVisibleChanged: if (visible) requestPaint()

                    onPaint: {
                        var ctx = getContext("2d")
                        ctx.clearRect(0, 0, width, height)
                        if (width < 40 || height < 40) return

                        var pw = plotW()
                        var ph = plotH()
                        var guides = [0.1, 0.25, 1.0, 4.0, 10.0]
                        ctx.font = "9px Consolas"
                        ctx.textAlign = "right"
                        for (var gi = 0; gi < guides.length; ++gi) {
                            var gs = guides[gi]
                            var gy = Math.round(speedToY(gs)) + 0.5
                            ctx.beginPath()
                            if (Math.abs(gs - 1.0) < 1e-4) {
                                ctx.strokeStyle = "#334155"
                                ctx.setLineDash([4, 3])
                            } else {
                                ctx.strokeStyle = "#181E2B"
                                ctx.setLineDash([])
                            }
                            ctx.moveTo(padL, gy); ctx.lineTo(padL + pw, gy); ctx.stroke()
                            ctx.setLineDash([])
                            ctx.fillStyle = Math.abs(gs - 1.0) < 1e-4 ? "#93C5FD" : "#5F6A80"
                            ctx.fillText((gs < 1.0 ? gs.toFixed(gs < 0.2 ? 1 : 2) : gs.toFixed(0)) + "x", padL - 4, gy + 3)
                        }
                        ctx.textAlign = "left"

                        var samples = tab.insp.speedRampSamples
                        if (samples && samples.length >= 2) {
                            var yBase1x = speedToY(1.0)
                            ctx.beginPath()
                            ctx.moveTo(uToX(samples[0].u), yBase1x)
                            for (var si = 0; si < samples.length; ++si) {
                                ctx.lineTo(uToX(samples[si].u), speedToY(samples[si].speed))
                            }
                            ctx.lineTo(uToX(samples[samples.length - 1].u), yBase1x)
                            ctx.closePath()
                            ctx.fillStyle = "#243B82F6"
                            ctx.fill()

                            ctx.beginPath()
                            for (var k = 0; k < samples.length; ++k) {
                                var sx = uToX(samples[k].u)
                                var sy = speedToY(samples[k].speed)
                                if (k === 0) ctx.moveTo(sx, sy); else ctx.lineTo(sx, sy)
                            }
                            ctx.strokeStyle = "#3B82F6"
                            ctx.lineWidth = 1.8
                            ctx.stroke()
                        }

                        var nodes = tab.insp.speedRampNodes
                        if (nodes) {
                            for (var ni = 0; ni < nodes.length; ++ni) {
                                var nd = nodes[ni]
                                var nx = uToX(nd.u)
                                var ny = speedToY(nd.speed)
                                ctx.beginPath()
                                ctx.arc(nx, ny, nd.selected ? 4.8 : 3.8, 0, Math.PI * 2.0)
                                ctx.fillStyle = nd.selected ? "#FFFFFF" : "#3B82F6"
                                ctx.fill()
                                ctx.strokeStyle = nd.selected ? "#3B82F6" : "#0B0D11"
                                ctx.lineWidth = 1.4
                                ctx.stroke()
                            }
                        }

                        var phX = Math.round(uToX(tab.insp.playheadClipNormalizedU)) + 0.5
                        ctx.strokeStyle = "#F43F5E"
                        ctx.lineWidth = 1.3
                        ctx.beginPath()
                        ctx.moveTo(phX, padT - 3); ctx.lineTo(phX, padT + ph)
                        ctx.stroke()
                    }

                    MouseArea {
                        anchors.fill: parent
                        property int draggingNode: -1
                        property bool scrubbing: false

                        onDoubleClicked: function(mouse) {
                            if (mouse.x >= speedRampCanvas.padL && mouse.x <= width - speedRampCanvas.padR) {
                                tab.insp.addSpeedRampNode(speedRampCanvas.xToU(mouse.x), speedRampCanvas.yToSpeed(mouse.y))
                            }
                        }
                        onPressed: function(mouse) {
                            var nodes = tab.insp.speedRampNodes
                            if (nodes) {
                                for (var i = nodes.length - 1; i >= 0; --i) {
                                    var nx = speedRampCanvas.uToX(nodes[i].u)
                                    var ny = speedRampCanvas.speedToY(nodes[i].speed)
                                    if (Math.hypot(mouse.x - nx, mouse.y - ny) <= 9.5) {
                                        draggingNode = i; scrubbing = false
                                        tab.insp.selectSpeedRampNode(i)
                                        tab.insp.beginSpeedRampDrag()
                                        return
                                    }
                                }
                            }
                            draggingNode = -1; scrubbing = true
                            tab.insp.seekClipNormalizedU(speedRampCanvas.xToU(mouse.x))
                        }
                        onPositionChanged: function(mouse) {
                            if (!pressed) return
                            if (draggingNode >= 0) {
                                tab.insp.updateSpeedRampNode(
                                    draggingNode,
                                    speedRampCanvas.xToU(mouse.x),
                                    Math.round(speedRampCanvas.yToSpeed(mouse.y) * 100.0) / 100.0,
                                    true)
                            } else if (scrubbing) {
                                tab.insp.seekClipNormalizedU(speedRampCanvas.xToU(mouse.x))
                            }
                        }
                        onReleased: function(mouse) {
                            void(mouse)
                            if (draggingNode >= 0) tab.insp.endSpeedRampDrag()
                            draggingNode = -1; scrubbing = false
                        }
                        onCanceled: {
                            if (draggingNode >= 0) tab.insp.endSpeedRampDrag()
                            draggingNode = -1; scrubbing = false
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 4

                StudioButton {
                    Layout.fillWidth: true; controlHeight: 22; fontPixelSize: Theme.sizeMicro
                    iconName: "plus"; iconSize: 10; text: "Node"
                    onClicked: tab.insp.addSpeedRampNode(tab.insp.playheadClipNormalizedU, tab.insp.instantaneousSpeed)
                }
                StudioButton {
                    Layout.fillWidth: true; controlHeight: 22; fontPixelSize: Theme.sizeMicro
                    text: "Smooth"
                    onClicked: tab.insp.setSpeedRampNodeSmooth(tab.insp.selectedRampNodeIndex, true)
                }
                StudioButton {
                    Layout.fillWidth: true; controlHeight: 22; fontPixelSize: Theme.sizeMicro
                    text: "Linear"
                    onClicked: tab.insp.setSpeedRampNodeSmooth(tab.insp.selectedRampNodeIndex, false)
                }
                StudioIconButton {
                    iconName: "trash"
                    buttonSize: 22; iconSize: 12
                    enabled: tab.insp.selectedRampNodeIndex > 0 &&
                             tab.insp.selectedRampNodeIndex + 1 < tab.insp.speedRampNodes.length
                    tooltipText: "Delete Selected Ramp Node"
                    onClicked: tab.insp.removeSpeedRampNode(tab.insp.selectedRampNodeIndex)
                }
            }
        }

        Text {
            Layout.fillWidth: true
            text: tab.insp.speedDurationSummaryText
            color: Theme.textMuted
            font.family: Theme.fontMono
            font.pixelSize: Theme.sizeMicro
            wrapMode: Text.WordWrap
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            StudioToggle {
                Layout.fillWidth: true
                label: "Preserve Pitch (WSOLA)"
                checked: tab.insp.preservePitch
                onToggled: function(on) { tab.insp.preservePitch = on }
            }

            StudioButton {
                controlHeight: 24
                fontPixelSize: Theme.sizeSection
                iconName: "reverse"
                iconSize: 12
                activeState: tab.insp.clipReversed
                text: tab.insp.clipReversed ? "Reversed" : "Reverse"
                onClicked: tab.insp.clipReversed = !tab.insp.clipReversed
            }
        }

        RowLayout {
            visible: tab.insp.hasVideoControls
            Layout.fillWidth: true
            spacing: 8

            Text {
                text: "Slow-Mo"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
            }

            StudioComboBox {
                Layout.fillWidth: true
                implicitHeight: 26
                model: ["Nearest (Crisp)", "Frame Blend", "Optical Flow"]
                currentIndex: tab.insp.frameBlendMode
                onActivated: function(idx) { tab.insp.frameBlendMode = idx }
            }
        }
    }
}
