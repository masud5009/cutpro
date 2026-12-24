import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

Rectangle {
    id: panel
    required property var workspace

    color: Theme.bgPanel
    border.color: Theme.borderSubtle
    border.width: 1

    readonly property var scopesCtrl: panel.workspace.scopes
    readonly property int mode: scopesCtrl.scopeMode

    Connections {
        target: panel.scopesCtrl
        function onScopesUpdated() {
            waveformCanvas.requestPaint()
            paradeCanvas.requestPaint()
            vectorscopeCanvas.requestPaint()
            histogramCanvas.requestPaint()
        }
        function onScopeModeChanged() {
            waveformCanvas.requestPaint()
            paradeCanvas.requestPaint()
            vectorscopeCanvas.requestPaint()
            histogramCanvas.requestPaint()
        }
    }

    function drawIreGraticule(ctx, w, h, label) {
        ctx.fillStyle = "#080A0E"
        ctx.fillRect(0, 0, w, h)

        var levels = [0.0, 0.25, 0.50, 0.75, 1.0]
        ctx.strokeStyle = "#1B202C"
        ctx.lineWidth = 1
        ctx.font = "9px Consolas"
        ctx.fillStyle = "#5F6A80"
        for (var i = 0; i < levels.length; ++i) {
            var y = Math.round((1.0 - levels[i]) * (h - 14)) + 7.5
            ctx.beginPath()
            ctx.moveTo(22, y)
            ctx.lineTo(w - 4, y)
            ctx.stroke()
            ctx.fillText(Math.round(levels[i] * 100).toString(), 3, y + 3)
        }
        ctx.fillStyle = "#94A0B8"
        ctx.fillText(label, w - ctx.measureText(label).width - 6, 13)
    }

    function paintPackedDensity(ctx, trace, gridW, gridH, plotX, plotY, plotW, plotH, rgbPrefix) {
        if (!trace || trace.length === 0 || plotW <= 2 || plotH <= 2) return
        var cellW = Math.max(1.2, plotW / gridW)
        var cellH = Math.max(1.2, plotH / gridH)
        for (var i = 0; i < trace.length; ++i) {
            var packed = trace[i]
            var gx = (packed >> 16) & 0xFF
            var gy = (packed >> 8) & 0xFF
            var inten = packed & 0xFF
            var alpha = Math.min(0.96, 0.16 + (inten / 255.0) * 0.82)
            var px = plotX + (gx / gridW) * plotW
            var py = plotY + (1.0 - (gy + 1.0) / gridH) * plotH
            ctx.fillStyle = "rgba(" + rgbPrefix + "," + alpha.toFixed(2) + ")"
            ctx.fillRect(px, py, cellW, cellH)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Scopes Header & Mode Switcher
        Rectangle {
            Layout.fillWidth: true
            height: 34
            color: Theme.bgPanelHeader

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 6
                spacing: 6

                StudioIcon {
                    name: "scopes"
                    size: 13
                    iconColor: Theme.accent
                }

                Text {
                    text: "SCOPES"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    font.weight: Font.Bold
                    font.letterSpacing: 0.7
                }

                Item { Layout.fillWidth: true }

                StudioSegmentedControl {
                    controlHeight: 22
                    currentValue: panel.mode
                    items: [
                        { label: "2x2",    value: 0 },
                        { label: "Wave",   value: 1 },
                        { label: "Parade", value: 2 },
                        { label: "Vec",    value: 3 },
                        { label: "Hist",   value: 4 }
                    ]
                    onSelected: function(v) { panel.scopesCtrl.scopeMode = v }
                }

                StudioIconButton {
                    iconName: "close"
                    buttonSize: 22
                    iconSize: 12
                    tooltipText: "Close Scopes (Alt+S)"
                    onClicked: panel.scopesCtrl.panelVisible = false
                }
            }

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: Theme.borderSubtle
            }
        }

        GridLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 6
            columns: panel.mode === 0 ? 2 : 1
            rowSpacing: 6
            columnSpacing: 6

            Rectangle {
                visible: panel.mode === 0 || panel.mode === 1
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: "#080A0E"
                border.color: Theme.borderSubtle
                radius: Theme.radiusControl
                clip: true

                Canvas {
                    id: waveformCanvas
                    anchors.fill: parent
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()
                    onPaint: {
                        var ctx = getContext("2d")
                        panel.drawIreGraticule(ctx, width, height, "WAVEFORM (IRE)")
                        panel.paintPackedDensity(
                            ctx, panel.scopesCtrl.waveformTrace, 128, 96,
                            24, 7, width - 28, height - 14, "74,222,128")
                    }
                }
            }

            Rectangle {
                visible: panel.mode === 0 || panel.mode === 3
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: "#080A0E"
                border.color: Theme.borderSubtle
                radius: Theme.radiusControl
                clip: true

                Canvas {
                    id: vectorscopeCanvas
                    anchors.fill: parent
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()
                    onPaint: {
                        var ctx = getContext("2d")
                        ctx.fillStyle = "#080A0E"
                        ctx.fillRect(0, 0, width, height)

                        var side = Math.max(24, Math.min(width, height) - 18)
                        var ox = (width - side) * 0.5
                        var oy = (height - side) * 0.5
                        var cx = ox + side * 0.5
                        var cy = oy + side * 0.5
                        var rad = side * 0.5

                        ctx.strokeStyle = "#1E2534"
                        ctx.lineWidth = 1
                        ctx.beginPath(); ctx.arc(cx, cy, rad, 0, Math.PI * 2); ctx.stroke()
                        ctx.beginPath(); ctx.arc(cx, cy, rad * 0.75, 0, Math.PI * 2); ctx.stroke()

                        ctx.beginPath()
                        ctx.moveTo(cx - rad, cy); ctx.lineTo(cx + rad, cy)
                        ctx.moveTo(cx, cy - rad); ctx.lineTo(cx, cy + rad)
                        ctx.stroke()

                        var skX = ox + panel.scopesCtrl.skinToneEndX * side
                        var skY = oy + (1.0 - panel.scopesCtrl.skinToneEndY) * side
                        ctx.strokeStyle = "#9A5B25"
                        ctx.beginPath(); ctx.moveTo(cx, cy); ctx.lineTo(skX, skY); ctx.stroke()

                        panel.paintPackedDensity(
                            ctx, panel.scopesCtrl.vectorscopeTrace, 112, 112,
                            ox, oy, side, side, "56,189,248")

                        var targets = panel.scopesCtrl.smpteTargets
                        ctx.strokeStyle = "#94A0B8"
                        ctx.fillStyle = "#CBD5E1"
                        ctx.font = "8px Consolas"
                        for (var i = 0; i < targets.length; ++i) {
                            var t = targets[i]
                            var tx = ox + t.normX * side
                            var ty = oy + (1.0 - t.normY) * side
                            ctx.strokeRect(tx - 3.5, ty - 3.5, 7, 7)
                            ctx.fillText(t.label, tx + 5, ty + 3)
                        }

                        ctx.fillStyle = "#94A0B8"
                        ctx.font = "9px Consolas"
                        ctx.fillText("VECTORSCOPE", 6, 12)
                    }
                }
            }

            Rectangle {
                visible: panel.mode === 0 || panel.mode === 2
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: "#080A0E"
                border.color: Theme.borderSubtle
                radius: Theme.radiusControl
                clip: true

                Canvas {
                    id: paradeCanvas
                    anchors.fill: parent
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()
                    onPaint: {
                        var ctx = getContext("2d")
                        panel.drawIreGraticule(ctx, width, height, "RGB PARADE")
                        var totalW = Math.max(12, width - 28)
                        var colW = (totalW - 6) / 3.0
                        var py = 7
                        var ph = height - 14
                        panel.paintPackedDensity(
                            ctx, panel.scopesCtrl.paradeTraceR, 64, 96,
                            24, py, colW, ph, "248,113,113")
                        panel.paintPackedDensity(
                            ctx, panel.scopesCtrl.paradeTraceG, 64, 96,
                            24 + colW + 3, py, colW, ph, "74,222,128")
                        panel.paintPackedDensity(
                            ctx, panel.scopesCtrl.paradeTraceB, 64, 96,
                            24 + (colW + 3) * 2, py, colW, ph, "96,165,250")
                    }
                }
            }

            Rectangle {
                visible: panel.mode === 0 || panel.mode === 4
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: "#080A0E"
                border.color: Theme.borderSubtle
                radius: Theme.radiusControl
                clip: true

                Canvas {
                    id: histogramCanvas
                    anchors.fill: parent
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()

                    function drawChannelPoly(ctx, bins, strokeCol, fillCol, px, py, pw, ph) {
                        if (!bins || bins.length < 2) return
                        ctx.beginPath()
                        ctx.moveTo(px, py + ph)
                        var n = bins.length
                        for (var i = 0; i < n; ++i) {
                            var x = px + (i / (n - 1)) * pw
                            var y = py + (1.0 - Math.max(0.0, Math.min(1.0, bins[i]))) * ph
                            ctx.lineTo(x, y)
                        }
                        ctx.lineTo(px + pw, py + ph)
                        ctx.closePath()
                        ctx.fillStyle = fillCol
                        ctx.fill()
                        ctx.strokeStyle = strokeCol
                        ctx.lineWidth = 1.2
                        ctx.stroke()
                    }

                    onPaint: {
                        var ctx = getContext("2d")
                        ctx.fillStyle = "#080A0E"
                        ctx.fillRect(0, 0, width, height)

                        var px = 8
                        var py = 18
                        var pw = Math.max(10, width - 16)
                        var ph = Math.max(10, height - 26)

                        ctx.strokeStyle = "#1B202C"
                        ctx.lineWidth = 1
                        for (var q = 1; q <= 3; ++q) {
                            var gx = Math.round(px + (q * 0.25) * pw) + 0.5
                            ctx.beginPath(); ctx.moveTo(gx, py); ctx.lineTo(gx, py + ph); ctx.stroke()
                        }

                        drawChannelPoly(ctx, panel.scopesCtrl.histLuma, "#CBD5E1", "rgba(203,213,225,0.16)", px, py, pw, ph)
                        drawChannelPoly(ctx, panel.scopesCtrl.histR, "#F87171", "rgba(248,113,113,0.20)", px, py, pw, ph)
                        drawChannelPoly(ctx, panel.scopesCtrl.histG, "#4ADE80", "rgba(74,222,128,0.20)", px, py, pw, ph)
                        drawChannelPoly(ctx, panel.scopesCtrl.histB, "#60A5FA", "rgba(96,165,250,0.20)", px, py, pw, ph)

                        ctx.fillStyle = "#94A0B8"
                        ctx.font = "9px Consolas"
                        ctx.fillText("HISTOGRAM (RGB + LUMA)", 8, 12)
                    }
                }
            }
        }
    }
}
