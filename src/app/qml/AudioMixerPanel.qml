import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

Rectangle {
    id: mixerRoot
    required property var workspace

    color: Theme.bgPanel
    border.color: Theme.borderSubtle
    border.width: 1

    FileDialog {
        id: denoiseOnnxDialog
        title: "Select Permissive ONNX Audio Denoise Model (.onnx)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["ONNX Audio Models (*.onnx)", "All Files (*)"]
        onAccepted: mixerRoot.workspace.audioMixer.setDenoiseModelFileUrl(selectedFile)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // =========================================================
        // Slim 32px Studio Mixer Header
        // =========================================================
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            color: Theme.bgPanelHeader
            border.color: Theme.borderSubtle
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 8
                spacing: 8

                StudioIcon {
                    name: "mixer"
                    size: 14
                    iconColor: Theme.teal
                }

                Text {
                    text: "AUDIO MIXER & DSP"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    font.weight: Font.Bold
                    font.letterSpacing: 0.7
                }

                StudioBadge {
                    readonly property double mLufs: mixerRoot.workspace.audioMixer.masterMomentaryLufs
                    readonly property double sLufs: mixerRoot.workspace.audioMixer.masterShortTermLufs
                    text: "M " + (mLufs <= -99.0 ? "-inf" : mLufs.toFixed(1)) +
                          "  |  S " + (sLufs <= -99.0 ? "-inf" : sLufs.toFixed(1)) + " LUFS"
                    mono: true
                    pillColor: Theme.bgRecessed
                    pillBorder: Theme.borderSubtle
                    labelColor: Theme.teal
                }

                Item { Layout.fillWidth: true }

                StudioButton {
                    text: mixerRoot.workspace.audioMixer.masterClipped ? "CLIP Reset" : "Reset Peaks"
                    iconName: mixerRoot.workspace.audioMixer.masterClipped ? "warning" : "reset"
                    iconSize: 12
                    controlHeight: 22
                    fontPixelSize: Theme.sizeMicro
                    danger: mixerRoot.workspace.audioMixer.masterClipped
                    onClicked: mixerRoot.workspace.audioMixer.resetClipIndicators()
                }

                StudioIconButton {
                    iconName: "close"
                    iconSize: 13
                    buttonSize: 22
                    tooltipText: "Close Audio Mixer"
                    onClicked: mixerRoot.workspace.audioMixer.panelVisible = false
                }
            }
        }

        // =========================================================
        // Main Split: Left Channel Strips Console | Right DSP Rack
        // =========================================================
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Left: Channel Strips (Audio Tracks + Master Bus)
            ScrollView {
                id: stripScroll
                Layout.preferredWidth: 256
                Layout.fillHeight: true
                clip: true
                ScrollBar.horizontal: StudioScrollBar { orientation: Qt.Horizontal }

                RowLayout {
                    spacing: 6
                    height: stripScroll.availableHeight

                    Item { width: 4 }

                    Repeater {
                        model: mixerRoot.workspace.audioMixer.strips
                        delegate: Rectangle {
                            id: stripCard
                            required property var modelData
                            readonly property string bId: String(stripCard.modelData.busId)
                            readonly property bool isSel: Boolean(stripCard.modelData.selected)
                            readonly property bool isMst: Boolean(stripCard.modelData.isMaster)
                            readonly property var liveMeter: {
                                void(mixerRoot.workspace.audioMixer.meterRevision)
                                return mixerRoot.workspace.audioMixer.meterForBus(stripCard.bId)
                            }

                            width: 72
                            Layout.fillHeight: true
                            Layout.topMargin: 6
                            Layout.bottomMargin: 6
                            radius: Theme.radiusControl
                            color: stripCard.isSel ? "#182234" : "#151922"
                            border.width: 1
                            border.color: stripCard.isSel
                                          ? (stripCard.isMst ? Theme.warning : Theme.accentBorder)
                                          : Theme.borderSubtle

                            MouseArea {
                                anchors.fill: parent
                                onClicked: function(mouse) {
                                    void(mouse)
                                    mixerRoot.workspace.audioMixer.selectedBusId = stripCard.bId
                                }
                            }

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 5
                                spacing: 4

                                // Bus Name + Active DSP indicator dot
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 4

                                    Rectangle {
                                        width: 5
                                        height: 5
                                        radius: 2.5
                                        color: Boolean(stripCard.modelData.hasDsp) ? Theme.teal : Theme.textMuted
                                    }

                                    Text {
                                        text: String(stripCard.modelData.name)
                                        color: stripCard.isMst ? Theme.warning : Theme.textPrimary
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.sizeMicro
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }
                                }

                                // Mute / Solo compact buttons
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 3

                                    Rectangle {
                                        Layout.fillWidth: true
                                        height: 18
                                        radius: Theme.radiusBadge
                                        readonly property bool isMuted: Boolean(stripCard.modelData.muted)
                                        color: isMuted ? Theme.dangerSubtle : Theme.bgElevated
                                        border.width: 1
                                        border.color: isMuted ? Theme.danger : Theme.borderSubtle

                                        Text {
                                            anchors.centerIn: parent
                                            text: "M"
                                            color: parent.isMuted ? "#FCA5A5" : Theme.textSecondary
                                            font.family: Theme.fontUi
                                            font.pixelSize: 9
                                            font.weight: Font.Bold
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: function(mouse) {
                                                void(mouse)
                                                mixerRoot.workspace.audioMixer.toggleStripMute(stripCard.bId)
                                            }
                                        }
                                    }

                                    Rectangle {
                                        visible: !stripCard.isMst
                                        Layout.fillWidth: true
                                        height: 18
                                        radius: Theme.radiusBadge
                                        readonly property bool isSolo: Boolean(stripCard.modelData.solo)
                                        color: isSolo ? Theme.warningSubtle : Theme.bgElevated
                                        border.width: 1
                                        border.color: isSolo ? Theme.warning : Theme.borderSubtle

                                        Text {
                                            anchors.centerIn: parent
                                            text: "S"
                                            color: parent.isSolo ? "#FDE68A" : Theme.textSecondary
                                            font.family: Theme.fontUi
                                            font.pixelSize: 9
                                            font.weight: Font.Bold
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: function(mouse) {
                                                void(mouse)
                                                mixerRoot.workspace.audioMixer.toggleStripSolo(stripCard.bId)
                                            }
                                        }
                                    }
                                }

                                // Sleek Horizontal Pan Control (-1..+1, double-click resets center)
                                Slider {
                                    id: panControl
                                    Layout.fillWidth: true
                                    implicitHeight: 12
                                    from: -1.0
                                    to: 1.0
                                    value: Number(stripCard.modelData.pan)
                                    onPressedChanged: {
                                        if (pressed) mixerRoot.workspace.audioMixer.beginStripDrag()
                                        else mixerRoot.workspace.audioMixer.endStripDrag()
                                    }
                                    onMoved: {
                                        mixerRoot.workspace.audioMixer.selectedBusId = stripCard.bId
                                        mixerRoot.workspace.audioMixer.setStripPan(stripCard.bId, value)
                                    }

                                    background: Rectangle {
                                        x: panControl.leftPadding
                                        y: panControl.topPadding + panControl.availableHeight / 2 - height / 2
                                        width: panControl.availableWidth
                                        height: 3
                                        radius: 1.5
                                        color: Theme.bgRecessed
                                        border.color: Theme.borderSubtle
                                        border.width: 1

                                        Rectangle {
                                            x: parent.width * 0.5 - 0.5
                                            width: 1
                                            height: parent.height
                                            color: Theme.borderStrong
                                        }
                                    }

                                    handle: Rectangle {
                                        x: panControl.leftPadding + panControl.visualPosition * (panControl.availableWidth - width)
                                        y: panControl.topPadding + panControl.availableHeight / 2 - height / 2
                                        width: 8
                                        height: 8
                                        radius: 4
                                        color: panControl.pressed ? "#FFFFFF" : Theme.textPrimary
                                        border.width: 1
                                        border.color: Theme.accent
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        acceptedButtons: Qt.LeftButton
                                        propagateComposedEvents: true
                                        onPressed: function(mouse) { mouse.accepted = false }
                                        onDoubleClicked: function(mouse) {
                                            mouse.accepted = true
                                            mixerRoot.workspace.audioMixer.selectedBusId = stripCard.bId
                                            mixerRoot.workspace.audioMixer.setStripPan(stripCard.bId, 0.0)
                                        }
                                    }
                                }

                                // Vertical Studio Fader + Stereo Peak/RMS + Downward GR Bar
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    spacing: 4

                                    Slider {
                                        id: faderControl
                                        orientation: Qt.Vertical
                                        Layout.fillHeight: true
                                        implicitWidth: 20
                                        from: -60.0
                                        to: 12.0
                                        value: Number(stripCard.modelData.gainDb)
                                        onPressedChanged: {
                                            if (pressed) mixerRoot.workspace.audioMixer.beginStripDrag()
                                            else mixerRoot.workspace.audioMixer.endStripDrag()
                                        }
                                        onMoved: {
                                            mixerRoot.workspace.audioMixer.selectedBusId = stripCard.bId
                                            mixerRoot.workspace.audioMixer.setStripGainDb(stripCard.bId, value)
                                        }

                                        background: Rectangle {
                                            x: faderControl.leftPadding + faderControl.availableWidth / 2 - width / 2
                                            y: faderControl.topPadding
                                            width: 4
                                            height: faderControl.availableHeight
                                            radius: 2
                                            color: Theme.bgRecessed
                                            border.color: Theme.borderSubtle
                                            border.width: 1

                                            // 0 dB unity tick mark (60 / 72 from bottom = 12 / 72 from top)
                                            Rectangle {
                                                x: -3
                                                y: parent.height * (12.0 / 72.0)
                                                width: parent.width + 6
                                                height: 1
                                                color: Theme.borderStrong
                                            }

                                            Rectangle {
                                                y: faderControl.visualPosition * parent.height
                                                width: parent.width
                                                height: (1.0 - faderControl.visualPosition) * parent.height
                                                radius: 2
                                                color: stripCard.isMst ? Theme.warning : Theme.accent
                                            }
                                        }

                                        handle: Rectangle {
                                            x: faderControl.leftPadding + faderControl.availableWidth / 2 - width / 2
                                            y: faderControl.topPadding + faderControl.visualPosition * (faderControl.availableHeight - height)
                                            width: 16
                                            height: 8
                                            radius: 2
                                            color: faderControl.pressed ? "#FFFFFF" : "#DCE4F0"
                                            border.width: 1
                                            border.color: stripCard.isMst ? Theme.warning : Theme.accent
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            acceptedButtons: Qt.LeftButton
                                            propagateComposedEvents: true
                                            onPressed: function(mouse) { mouse.accepted = false }
                                            onDoubleClicked: function(mouse) {
                                                mouse.accepted = true
                                                mixerRoot.workspace.audioMixer.selectedBusId = stripCard.bId
                                                mixerRoot.workspace.audioMixer.setStripGainDb(stripCard.bId, 0.0)
                                            }
                                        }
                                    }

                                    // Pure LGPL QML `Canvas` Stereo Peak/RMS + Downward GR Meter
                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        radius: 3
                                        color: Theme.bgCanvas
                                        border.color: Theme.divider
                                        border.width: 1
                                        clip: true

                                        Canvas {
                                            id: stripMeterCanvas
                                            anchors.fill: parent
                                            property var mSnap: stripCard.liveMeter
                                            onMSnapChanged: requestPaint()
                                            onHeightChanged: requestPaint()

                                            onPaint: {
                                                var ctx = getContext("2d")
                                                ctx.clearRect(0, 0, width, height)

                                                function dbToNorm(db) {
                                                    return Math.max(0.0, Math.min(1.0, (db + 60.0) / 60.0))
                                                }

                                                var m = mSnap || {}
                                                var pL = dbToNorm(Number(m.peakLeftDb !== undefined ? m.peakLeftDb : -100.0))
                                                var pR = dbToNorm(Number(m.peakRightDb !== undefined ? m.peakRightDb : -100.0))
                                                var rL = dbToNorm(Number(m.rmsLeftDb !== undefined ? m.rmsLeftDb : -100.0))
                                                var rR = dbToNorm(Number(m.rmsRightDb !== undefined ? m.rmsRightDb : -100.0))
                                                var gr = Math.max(0.0, Math.min(24.0, Number(m.gainReductionDb || 0.0))) / 24.0
                                                var clipped = Boolean(m.clipped)

                                                // Clip LED strip at top
                                                ctx.fillStyle = clipped ? "#EF4444" : "#1A1E28"
                                                ctx.fillRect(2, 2, width - 4, 3)

                                                var barTop = 7
                                                var barH = Math.max(8, height - barTop - 2)
                                                var bw = Math.max(4, Math.floor((width - 8) / 3))

                                                function drawLevelCol(x, pkNorm, rmsNorm) {
                                                    var pkPx = Math.round(pkNorm * barH)
                                                    var rmsPx = Math.round(rmsNorm * barH)
                                                    if (pkPx > 0) {
                                                        ctx.fillStyle = pkNorm > 0.95 ? "#EF4444" : (pkNorm > 0.80 ? "#F59E0B" : "#22C55E")
                                                        ctx.fillRect(x, barTop + barH - pkPx, bw, pkPx)
                                                    }
                                                    if (rmsPx > 0) {
                                                        ctx.fillStyle = "#86EFAC"
                                                        ctx.fillRect(x + 1, barTop + barH - rmsPx, Math.max(2, bw - 2), rmsPx)
                                                    }
                                                }

                                                drawLevelCol(2, pL, rL)
                                                drawLevelCol(3 + bw, pR, rR)

                                                // Downward Gain-Reduction bar
                                                var grPx = Math.round(gr * barH)
                                                if (grPx > 0) {
                                                    ctx.fillStyle = "#F59E0B"
                                                    ctx.fillRect(width - bw - 2, barTop, bw, grPx)
                                                }
                                            }
                                        }
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: Number(stripCard.modelData.gainDb).toFixed(1) + " dB"
                                    color: Theme.textSecondary
                                    font.family: Theme.fontMono
                                    font.pixelSize: 9
                                    horizontalAlignment: Text.AlignHCenter
                                }
                            }
                        }
                    }

                    Item { width: 4 }
                }
            }

            Rectangle { Layout.fillHeight: true; width: 1; color: Theme.divider }

            // Right: Selected Bus Interactive DSP Rack (EQ Curve + Dynamics + Denoiser)
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: availableWidth
                clip: true
                ScrollBar.vertical: StudioScrollBar {}

                ColumnLayout {
                    width: parent.width
                    spacing: 8

                    // Selected Bus + Preset Selector Row
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 10
                        Layout.rightMargin: 10
                        Layout.topMargin: 8
                        spacing: 8

                        StudioIcon {
                            name: "sliders"
                            size: 14
                            iconColor: Theme.accent
                        }

                        Text {
                            text: mixerRoot.workspace.audioMixer.selectedBusName
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                            font.weight: Font.DemiBold
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }

                        StudioComboBox {
                            id: presetCombo
                            implicitWidth: 156
                            implicitHeight: 24
                            model: mixerRoot.workspace.audioMixer.presets
                            textRole: "name"
                            valueRole: "id"
                            displayText: "Bus Presets..."
                            onActivated: function(idx) {
                                void(idx)
                                mixerRoot.workspace.audioMixer.applyPreset(String(currentValue))
                            }
                        }

                        StudioButton {
                            text: "Reset"
                            iconName: "reset"
                            iconSize: 12
                            controlHeight: 24
                            fontPixelSize: Theme.sizeSection
                            onClicked: mixerRoot.workspace.audioMixer.resetSelectedBus()
                        }
                    }

                    // 5-Band Interactive Parametric EQ Card
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.leftMargin: 10
                        Layout.rightMargin: 10
                        implicitHeight: eqCol.implicitHeight + 16
                        radius: Theme.radiusCard
                        color: "#161A23"
                        border.color: Theme.borderSubtle
                        border.width: 1

                        ColumnLayout {
                            id: eqCol
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 6

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                StudioToggle {
                                    checked: mixerRoot.workspace.audioMixer.eqEnabled
                                    onToggled: function(on) { mixerRoot.workspace.audioMixer.eqEnabled = on }
                                }

                                Text {
                                    text: "5-BAND PARAMETRIC EQ"
                                    color: Theme.textSecondary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeMicro
                                    font.weight: Font.Bold
                                    font.letterSpacing: 0.7
                                    Layout.fillWidth: true
                                }

                                Repeater {
                                    model: 5
                                    delegate: Rectangle {
                                        id: bandTabBtn
                                        required property int index
                                        readonly property bool isSel:
                                            mixerRoot.workspace.audioMixer.selectedEqBandIndex === bandTabBtn.index
                                        width: 26
                                        height: 20
                                        radius: Theme.radiusBadge
                                        color: bandTabBtn.isSel ? Theme.accentSubtle : Theme.bgElevated
                                        border.width: 1
                                        border.color: bandTabBtn.isSel ? Theme.accentBorder : Theme.borderSubtle

                                        Text {
                                            anchors.centerIn: parent
                                            text: "B" + (bandTabBtn.index + 1)
                                            color: bandTabBtn.isSel ? "#DBEAFE" : Theme.textSecondary
                                            font.family: Theme.fontMono
                                            font.pixelSize: Theme.sizeMicro
                                            font.weight: Font.Bold
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: function(mouse) {
                                                void(mouse)
                                                mixerRoot.workspace.audioMixer.selectedEqBandIndex = bandTabBtn.index
                                            }
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                height: 108
                                radius: Theme.radiusControl
                                color: Theme.bgCanvas
                                border.color: Theme.borderSubtle
                                border.width: 1
                                clip: true

                                Canvas {
                                    id: eqGraphCanvas
                                    anchors.fill: parent
                                    property var curveDb: mixerRoot.workspace.audioMixer.eqCurveSamples
                                    property var bandsList: mixerRoot.workspace.audioMixer.eqBands
                                    onCurveDbChanged: requestPaint()
                                    onBandsListChanged: requestPaint()
                                    onWidthChanged: requestPaint()
                                    onHeightChanged: requestPaint()

                                    onPaint: {
                                        var ctx = getContext("2d")
                                        ctx.clearRect(0, 0, width, height)
                                        var pad = 8.0
                                        var pw = Math.max(10.0, width - pad * 2.0)
                                        var ph = Math.max(10.0, height - pad * 2.0)

                                        // Log frequency grid lines (`100 Hz`, `1 kHz`, `10 kHz`) & `0 dB` center line
                                        ctx.strokeStyle = "#181E2B"
                                        ctx.lineWidth = 1.0
                                        var gridFreqs = [100.0, 1000.0, 10000.0]
                                        for (var gf = 0; gf < gridFreqs.length; ++gf) {
                                            var gx = pad + (Math.log(gridFreqs[gf] / 20.0) / Math.log(1000.0)) * pw
                                            ctx.beginPath(); ctx.moveTo(gx, pad); ctx.lineTo(gx, pad + ph); ctx.stroke()
                                        }
                                        ctx.strokeStyle = "#252D3F"
                                        ctx.beginPath()
                                        ctx.moveTo(pad, pad + 0.5 * ph)
                                        ctx.lineTo(pad + pw, pad + 0.5 * ph)
                                        ctx.stroke()

                                        // Combined 5-band RBJ magnitude response curve
                                        var smp = curveDb || []
                                        if (smp.length >= 2) {
                                            ctx.beginPath()
                                            for (var i = 0; i < smp.length; ++i) {
                                                var sx = pad + (i / (smp.length - 1.0)) * pw
                                                var clampedDb = Math.max(-18.0, Math.min(18.0, Number(smp[i])))
                                                var sy = pad + (0.5 - clampedDb / 36.0) * ph
                                                if (i === 0) ctx.moveTo(sx, sy)
                                                else ctx.lineTo(sx, sy)
                                            }
                                            ctx.strokeStyle = mixerRoot.workspace.audioMixer.eqEnabled ? "#3B82F6" : "#475569"
                                            ctx.lineWidth = 1.75
                                            ctx.stroke()
                                        }

                                        // Draggable band nodes `1..5`
                                        var nodeCols = ["#F87171", "#FBBF24", "#2DD4BF", "#60A5FA", "#A78BFA"]
                                        var bArr = bandsList || []
                                        for (var bi = 0; bi < bArr.length; ++bi) {
                                            var b = bArr[bi]
                                            var bx = pad + Number(b.normX) * pw
                                            var by = pad + Number(b.normY) * ph
                                            ctx.beginPath()
                                            ctx.arc(bx, by, Boolean(b.selected) ? 5.2 : 4.0, 0, Math.PI * 2.0)
                                            ctx.fillStyle = Boolean(b.enabled) ? nodeCols[bi % 5] : "#334155"
                                            ctx.fill()
                                            ctx.strokeStyle = Boolean(b.selected) ? "#FFFFFF" : "#0B0D11"
                                            ctx.lineWidth = 1.5
                                            ctx.stroke()
                                        }
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        property int draggingBand: -1

                                        onPressed: function(mouse) {
                                            var pad = 8.0
                                            var pw = Math.max(10.0, width - pad * 2.0)
                                            var ph = Math.max(10.0, height - pad * 2.0)
                                            var bArr = eqGraphCanvas.bandsList || []
                                            var best = -1
                                            var bestD2 = 144.0
                                            for (var i = 0; i < bArr.length; ++i) {
                                                var dx = (pad + Number(bArr[i].normX) * pw) - mouse.x
                                                var dy = (pad + Number(bArr[i].normY) * ph) - mouse.y
                                                var d2 = dx * dx + dy * dy
                                                if (d2 < bestD2) {
                                                    bestD2 = d2
                                                    best = i
                                                }
                                            }
                                            if (best >= 0) {
                                                draggingBand = best
                                                mixerRoot.workspace.audioMixer.selectedEqBandIndex = best
                                                mixerRoot.workspace.audioMixer.beginStripDrag()
                                            }
                                        }

                                        onPositionChanged: function(mouse) {
                                            if (!pressed || draggingBand < 0) return
                                            var pad = 8.0
                                            var pw = Math.max(10.0, width - pad * 2.0)
                                            var ph = Math.max(10.0, height - pad * 2.0)
                                            var nx = Math.max(0.0, Math.min(1.0, (mouse.x - pad) / pw))
                                            var ny = Math.max(0.0, Math.min(1.0, (mouse.y - pad) / ph))
                                            var freq = 20.0 * Math.pow(1000.0, nx)
                                            var gain = (0.5 - ny) * 36.0
                                            mixerRoot.workspace.audioMixer.setEqBandFreqGain(draggingBand, freq, gain)
                                        }

                                        onReleased: function(mouse) {
                                            void(mouse)
                                            if (draggingBand >= 0) {
                                                draggingBand = -1
                                                mixerRoot.workspace.audioMixer.endStripDrag()
                                            }
                                        }
                                    }
                                }
                            }

                            // Active EQ Band Controls
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                StudioToggle {
                                    checked: mixerRoot.workspace.audioMixer.bandEnabled
                                    onToggled: function(on) { mixerRoot.workspace.audioMixer.bandEnabled = on }
                                }

                                StudioComboBox {
                                    implicitWidth: 104
                                    implicitHeight: 24
                                    model: ["HighPass", "LowShelf", "Peaking", "HighShelf", "LowPass"]
                                    currentIndex: mixerRoot.workspace.audioMixer.bandType
                                    onActivated: function(idx) {
                                        mixerRoot.workspace.audioMixer.bandType = idx
                                    }
                                }

                                StudioSlider {
                                    label: "Freq"
                                    value: mixerRoot.workspace.audioMixer.bandFreqHz
                                    minVal: 20.0
                                    maxVal: 20000.0
                                    defaultValue: 1000.0
                                    decimals: 0
                                    suffix: " Hz"
                                    onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                    onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                    onEdited: function(v) { mixerRoot.workspace.audioMixer.bandFreqHz = v }
                                }

                                StudioSlider {
                                    label: "Gain"
                                    value: mixerRoot.workspace.audioMixer.bandGainDb
                                    minVal: -18.0
                                    maxVal: 18.0
                                    defaultValue: 0.0
                                    decimals: 1
                                    suffix: " dB"
                                    onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                    onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                    onEdited: function(v) { mixerRoot.workspace.audioMixer.bandGainDb = v }
                                }

                                StudioSlider {
                                    label: "Q"
                                    value: mixerRoot.workspace.audioMixer.bandQ
                                    minVal: 0.2
                                    maxVal: 12.0
                                    defaultValue: 0.71
                                    decimals: 2
                                    onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                    onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                    onEdited: function(v) { mixerRoot.workspace.audioMixer.bandQ = v }
                                }
                            }
                        }
                    }

                    // Compressor + Limiter + Noise Reduction Side-by-Side Row
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 10
                        Layout.rightMargin: 10
                        Layout.bottomMargin: 10
                        spacing: 8

                        // Compressor & Brickwall Limiter Card
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: dynCol.implicitHeight + 16
                            radius: Theme.radiusCard
                            color: "#161A23"
                            border.color: Theme.borderSubtle
                            border.width: 1

                            ColumnLayout {
                                id: dynCol
                                anchors.fill: parent
                                anchors.margins: 8
                                spacing: 6

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    StudioToggle {
                                        checked: mixerRoot.workspace.audioMixer.compEnabled
                                        onToggled: function(on) { mixerRoot.workspace.audioMixer.compEnabled = on }
                                    }

                                    Text {
                                        text: "COMPRESSOR"
                                        color: Theme.textSecondary
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.sizeMicro
                                        font.weight: Font.Bold
                                        font.letterSpacing: 0.7
                                        Layout.fillWidth: true
                                    }

                                    StudioBadge {
                                        text: "GR -" + mixerRoot.workspace.audioMixer.selectedGainReductionDb.toFixed(1) + " dB"
                                        mono: true
                                        pillColor: Theme.bgRecessed
                                        labelColor: Theme.warning
                                    }
                                }

                                GridLayout {
                                    Layout.fillWidth: true
                                    columns: 2
                                    columnSpacing: 10
                                    rowSpacing: 4

                                    StudioSlider {
                                        label: "Thresh"; value: mixerRoot.workspace.audioMixer.compThresholdDb
                                        minVal: -48.0; maxVal: 0.0; defaultValue: -18.0; decimals: 1; suffix: " dB"
                                        onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                        onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                        onEdited: function(v) { mixerRoot.workspace.audioMixer.compThresholdDb = v }
                                    }
                                    StudioSlider {
                                        label: "Ratio"; value: mixerRoot.workspace.audioMixer.compRatio
                                        minVal: 1.0; maxVal: 20.0; defaultValue: 3.0; decimals: 1; suffix: ":1"
                                        onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                        onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                        onEdited: function(v) { mixerRoot.workspace.audioMixer.compRatio = v }
                                    }
                                    StudioSlider {
                                        label: "Attack"; value: mixerRoot.workspace.audioMixer.compAttackMs
                                        minVal: 0.5; maxVal: 150.0; defaultValue: 10.0; decimals: 1; suffix: " ms"
                                        onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                        onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                        onEdited: function(v) { mixerRoot.workspace.audioMixer.compAttackMs = v }
                                    }
                                    StudioSlider {
                                        label: "Release"; value: mixerRoot.workspace.audioMixer.compReleaseMs
                                        minVal: 10.0; maxVal: 800.0; defaultValue: 120.0; decimals: 0; suffix: " ms"
                                        onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                        onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                        onEdited: function(v) { mixerRoot.workspace.audioMixer.compReleaseMs = v }
                                    }
                                    StudioSlider {
                                        label: "Knee"; value: mixerRoot.workspace.audioMixer.compKneeDb
                                        minVal: 0.0; maxVal: 12.0; defaultValue: 4.0; decimals: 1; suffix: " dB"
                                        onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                        onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                        onEdited: function(v) { mixerRoot.workspace.audioMixer.compKneeDb = v }
                                    }
                                    StudioSlider {
                                        label: "Makeup"; value: mixerRoot.workspace.audioMixer.compMakeupDb
                                        minVal: -6.0; maxVal: 18.0; defaultValue: 0.0; decimals: 1; suffix: " dB"
                                        onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                        onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                        onEdited: function(v) { mixerRoot.workspace.audioMixer.compMakeupDb = v }
                                    }
                                }

                                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    StudioToggle {
                                        checked: mixerRoot.workspace.audioMixer.limiterEnabled
                                        onToggled: function(on) { mixerRoot.workspace.audioMixer.limiterEnabled = on }
                                    }

                                    Text {
                                        text: "LIMITER"
                                        color: Theme.textSecondary
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.sizeMicro
                                        font.weight: Font.Bold
                                        font.letterSpacing: 0.7
                                    }

                                    StudioSlider {
                                        label: "Ceiling"
                                        value: mixerRoot.workspace.audioMixer.limiterCeilingDb
                                        minVal: -18.0; maxVal: 0.0; defaultValue: -1.0; decimals: 1; suffix: " dBFS"
                                        onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                        onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                        onEdited: function(v) { mixerRoot.workspace.audioMixer.limiterCeilingDb = v }
                                    }
                                }
                            }
                        }

                        // Spectral / AI Noise Reduction Card
                        Rectangle {
                            Layout.preferredWidth: 196
                            Layout.fillHeight: true
                            implicitHeight: denCol.implicitHeight + 16
                            radius: Theme.radiusCard
                            color: "#161A23"
                            border.color: Theme.borderSubtle
                            border.width: 1

                            ColumnLayout {
                                id: denCol
                                anchors.fill: parent
                                anchors.margins: 8
                                spacing: 7

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 5

                                    StudioIcon {
                                        name: "wand"
                                        size: 13
                                        iconColor: Theme.teal
                                    }

                                    Text {
                                        text: "NOISE REDUCTION"
                                        color: Theme.textSecondary
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.sizeMicro
                                        font.weight: Font.Bold
                                        font.letterSpacing: 0.7
                                        Layout.fillWidth: true
                                    }
                                }

                                StudioComboBox {
                                    Layout.fillWidth: true
                                    implicitHeight: 24
                                    model: ["Off", "Spectral STFT", "AI (.onnx)"]
                                    currentIndex: mixerRoot.workspace.audioMixer.denoiseMode
                                    onActivated: function(idx) {
                                        mixerRoot.workspace.audioMixer.denoiseMode = idx
                                    }
                                }

                                StudioSlider {
                                    label: "Strength"
                                    value: mixerRoot.workspace.audioMixer.denoiseStrength * 100.0
                                    minVal: 0.0
                                    maxVal: 100.0
                                    defaultValue: 50.0
                                    decimals: 0
                                    suffix: "%"
                                    onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                    onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                    onEdited: function(v) {
                                        mixerRoot.workspace.audioMixer.denoiseStrength = v / 100.0
                                    }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    visible: mixerRoot.workspace.audioMixer.denoiseMode === 2
                                    spacing: 6

                                    Text {
                                        text: mixerRoot.workspace.audioMixer.denoiseModelFileName
                                        color: Theme.textMuted
                                        font.family: Theme.fontMono
                                        font.pixelSize: Theme.sizeMicro
                                        elide: Text.ElideMiddle
                                        Layout.fillWidth: true
                                    }

                                    StudioButton {
                                        text: "Model"
                                        iconName: "folder"
                                        iconSize: 12
                                        controlHeight: 22
                                        fontPixelSize: Theme.sizeMicro
                                        onClicked: denoiseOnnxDialog.open()
                                    }
                                }

                                Item { Layout.fillHeight: true }
                            }
                        }
                    }

                    // Ducking Card: lowers this track while others are heard
                    Rectangle {
                        visible: !mixerRoot.workspace.audioMixer.isMasterSelected
                        Layout.fillWidth: true
                        Layout.leftMargin: 10
                        Layout.rightMargin: 10
                        Layout.bottomMargin: 8
                        implicitHeight: duckCol.implicitHeight + 16
                        radius: Theme.radiusCard
                        color: "#161A23"
                        border.color: Theme.borderSubtle
                        border.width: 1

                        ColumnLayout {
                            id: duckCol
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 7

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                StudioToggle {
                                    checked: mixerRoot.workspace.audioMixer.duckEnabled
                                    onToggled: function(on) { mixerRoot.workspace.audioMixer.duckEnabled = on }
                                }
                                Text {
                                    text: "DUCKING"
                                    color: Theme.textSecondary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeMicro
                                    font.weight: Font.Bold
                                    font.letterSpacing: 0.7
                                    Layout.fillWidth: true
                                }
                                StudioComboBox {
                                    Layout.preferredWidth: 150
                                    implicitHeight: 24
                                    model: mixerRoot.workspace.audioMixer.duckKeyTracks.map(t => t.name)
                                    currentIndex: mixerRoot.workspace.audioMixer.duckKeyIndex
                                    onActivated: function(idx) { mixerRoot.workspace.audioMixer.duckKeyIndex = idx }
                                }
                            }
                            GridLayout {
                                Layout.fillWidth: true
                                columns: 2
                                columnSpacing: 12
                                rowSpacing: 7
                                StudioSlider {
                                    label: "Lower by"; value: mixerRoot.workspace.audioMixer.duckAmountDb
                                    minVal: 0.0; maxVal: 36.0; defaultValue: 12.0; decimals: 1; suffix: " dB"
                                    onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                    onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                    onEdited: function(v) { mixerRoot.workspace.audioMixer.duckAmountDb = v }
                                }
                                StudioSlider {
                                    label: "When above"; value: mixerRoot.workspace.audioMixer.duckThresholdDb
                                    minVal: -60.0; maxVal: -6.0; defaultValue: -36.0; decimals: 0; suffix: " dB"
                                    onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                    onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                    onEdited: function(v) { mixerRoot.workspace.audioMixer.duckThresholdDb = v }
                                }
                                StudioSlider {
                                    label: "Fade down"; value: mixerRoot.workspace.audioMixer.duckAttackMs
                                    minVal: 5.0; maxVal: 1000.0; defaultValue: 80.0; decimals: 0; suffix: " ms"
                                    onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                    onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                    onEdited: function(v) { mixerRoot.workspace.audioMixer.duckAttackMs = v }
                                }
                                StudioSlider {
                                    label: "Fade back"; value: mixerRoot.workspace.audioMixer.duckReleaseMs
                                    minVal: 20.0; maxVal: 4000.0; defaultValue: 450.0; decimals: 0; suffix: " ms"
                                    onDragStarted: mixerRoot.workspace.audioMixer.beginStripDrag()
                                    onDragEnded: mixerRoot.workspace.audioMixer.endStripDrag()
                                    onEdited: function(v) { mixerRoot.workspace.audioMixer.duckReleaseMs = v }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
