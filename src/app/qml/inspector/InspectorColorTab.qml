import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Inspector "Color" Tab: Auto Color, Basic Tone/Presence, Sharpen, Lift/Gamma/Gain/Offset Wheels,
// Curves, HSL Secondary & .cube 3D LUT
ColumnLayout {
    id: tab
    required property var workspace
    readonly property var insp: tab.workspace.inspector
    property int subMode: 0 // 0=Basic, 1=Wheels, 2=Curves, 3=LUT, 4=HSL Secondary

    // Same order as `core::HslColorRange`
    readonly property var hslRanges: [
        { name: "Red", swatch: "#EF4444" },
        { name: "Orange", swatch: "#F97316" },
        { name: "Yellow", swatch: "#FACC15" },
        { name: "Green", swatch: "#22C55E" },
        { name: "Cyan", swatch: "#22D3EE" },
        { name: "Blue", swatch: "#3B82F6" },
        { name: "Purple", swatch: "#8B5CF6" },
        { name: "Magenta", swatch: "#E879F9" }
    ]
    property int hslRange: 0
    readonly property var hslState: {
        void(tab.insp.stateRevision)
        return tab.insp.hslRangeState(tab.hslRange)
    }

    Layout.fillWidth: true
    spacing: Theme.sp8

    FileDialog {
        id: cubeLutFileDialog
        title: "Load .cube 3D LUT"
        fileMode: FileDialog.OpenFile
        nameFilters: ["3D LUT Files (*.cube)", "All Files (*)"]
        onAccepted: tab.insp.loadCubeLutUrl(selectedFile)
    }

    StudioSectionCard {
        visible: tab.insp.hasInputColorControls
        title: "Input Color"
        iconName: "camera"
        collapsible: false

        headerRight: [
            StudioToggle {
                id: inputColorCompareToggle
                visible: tab.insp.clipInputColorHasLog || !tab.insp.clipInputColorEnabled
                checked: tab.insp.clipInputColorEnabled
                Accessible.name: "Input Color Conversion"
                onToggled: function(on) { tab.insp.clipInputColorEnabled = on }
                ToolTip.visible: inputColorCompareHover.hovered
                ToolTip.delay: 350
                ToolTip.text: "Toggle input log conversion on or off to compare"
                HoverHandler { id: inputColorCompareHover }
            },
            StudioIconButton {
                iconName: "reset"
                buttonSize: 22
                iconSize: 13
                enabled: tab.insp.hasCustomClipInputColor
                tooltipText: "Reset Clip Input Color"
                onClicked: tab.insp.resetClipInputColor()
            }
        ]

        StudioComboBox {
            id: clipInputColorCombo
            Layout.fillWidth: true
            Accessible.name: "Clip Input Color"
            textRole: "name"
            model: tab.insp.clipInputColorProfiles
            displayText: {
                var choice = tab.insp.clipInputColorChoice
                if (choice === "mixed") {
                    return "Mixed (" + tab.insp.inputColorClipCount + " clips)"
                }
                var list = tab.insp.clipInputColorProfiles
                for (var i = 0; i < list.length; ++i) {
                    if (String(list[i].id) === choice) {
                        return String(list[i].name)
                    }
                }
                return list.length > 0 ? String(list[0].name) : "From Media File"
            }

            function syncClipColorIndex() {
                var list = tab.insp.clipInputColorProfiles
                var choice = tab.insp.clipInputColorChoice
                for (var i = 0; i < list.length; ++i) {
                    if (String(list[i].id) === choice) {
                        currentIndex = i
                        return
                    }
                }
                currentIndex = -1
            }

            Component.onCompleted: syncClipColorIndex()
            Connections {
                target: tab.insp
                function onClipChanged() { clipInputColorCombo.syncClipColorIndex() }
            }

            onActivated: function(idx) {
                var list = tab.insp.clipInputColorProfiles
                if (idx >= 0 && idx < list.length) {
                    tab.insp.clipInputColorChoice = String(list[idx].id)
                }
            }
        }

        Text {
            Layout.fillWidth: true
            visible: text.length > 0
            text: tab.insp.clipInputColorSummary
            textFormat: Text.PlainText
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            wrapMode: Text.WordWrap
        }

        StudioSlider {
            visible: tab.insp.clipInputColorHasLog || Math.abs(tab.insp.clipInputColorExposureEv) > 0.0005
            enabled: tab.insp.clipInputColorEnabled && tab.insp.clipInputColorHasLog
            label: "Input Exposure"
            value: tab.insp.clipInputColorExposureEv
            minVal: -6.0; maxVal: 6.0; defaultValue: 0.0
            decimals: 2; suffix: " EV"
            onDragStarted: tab.insp.beginInputColorDrag()
            onDragEnded: tab.insp.endInputColorDrag()
            onEdited: function(v) { tab.insp.clipInputColorExposureEv = v }
        }
    }

    InspectorColorPresets {
        workspace: tab.workspace
    }

    InspectorColorMatch {
        workspace: tab.workspace
    }

    StudioSectionCard {
        title: "Color Grading"
        iconName: "color-wheels"
        collapsible: false

        headerRight: [
            StudioToggle {
                checked: tab.insp.colorGradeEnabled
                onToggled: function(on) { tab.insp.colorGradeEnabled = on }
            },
            StudioIconButton {
                iconName: "scopes"
                buttonSize: 22
                iconSize: 13
                activeState: tab.workspace.scopes.panelVisible
                tooltipText: "Toggle Video Scopes (Alt+S)"
                onClicked: tab.workspace.scopes.togglePanel()
            },
            StudioIconButton {
                iconName: "reset"
                buttonSize: 22
                iconSize: 13
                enabled: tab.insp.hasActiveColorGrade
                tooltipText: "Reset All Color Grading"
                onClicked: tab.insp.resetColorGrade()
            }
        ]

        StudioSegmentedControl {
            Layout.fillWidth: true
            controlHeight: 26
            currentValue: tab.subMode
            items: [
                { label: "Basic", value: 0 },
                { label: "Wheels", value: 1 },
                { label: "Curves", value: 2 },
                { label: "HSL", value: 4, tip: "HSL Secondary" },
                { label: "LUT", value: 3 }
            ]
            onSelected: function(v) { tab.subMode = v }
        }

        // -----------------------------------------------------
        // MODE 0: BASIC TONE & WHITE BALANCE
        // -----------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 6
            visible: tab.subMode === 0

            StudioButton {
                Layout.fillWidth: true
                iconName: "wand"
                text: tab.insp.autoColorBusy ? "Analyzing..." : "Auto Color"
                enabled: tab.insp.autoColorAvailable && !tab.insp.autoColorBusy
                tooltipText: "Set exposure, contrast and temperature from the frame at the playhead"
                onClicked: tab.insp.applyAutoColor()
            }

            Text {
                Layout.fillWidth: true
                visible: text.length > 0
                text: tab.insp.autoColorStatus
                color: Theme.textMuted
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                wrapMode: Text.WordWrap
            }

            Text {
                text: "LIGHT & TONE"
                color: Theme.textMuted
                font.family: Theme.fontUi
                font.pixelSize: 9
                font.weight: Font.Bold
                font.letterSpacing: 0.7
            }

            StudioSlider {
                label: "Exposure"
                value: tab.insp.cgExposure
                minVal: -4.0; maxVal: 4.0; defaultValue: 0.0
                decimals: 2; suffix: " EV"
                onDragStarted: tab.insp.beginColorGradeDrag()
                onDragEnded: tab.insp.endColorGradeDrag()
                onEdited: function(v) { tab.insp.cgExposure = v }
            }

            StudioSlider {
                label: "Contrast"
                value: tab.insp.cgContrast
                minVal: 0.0; maxVal: 2.5; defaultValue: 1.0
                decimals: 2
                onDragStarted: tab.insp.beginColorGradeDrag()
                onDragEnded: tab.insp.endColorGradeDrag()
                onEdited: function(v) { tab.insp.cgContrast = v }
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 8
                rowSpacing: 6

                StudioSlider {
                    label: "Highlights"
                    value: tab.insp.cgHighlights * 100.0
                    minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0
                    onDragStarted: tab.insp.beginColorGradeDrag()
                    onDragEnded: tab.insp.endColorGradeDrag()
                    onEdited: function(v) { tab.insp.cgHighlights = v / 100.0 }
                }
                StudioSlider {
                    label: "Shadows"
                    value: tab.insp.cgShadows * 100.0
                    minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0
                    onDragStarted: tab.insp.beginColorGradeDrag()
                    onDragEnded: tab.insp.endColorGradeDrag()
                    onEdited: function(v) { tab.insp.cgShadows = v / 100.0 }
                }
                StudioSlider {
                    label: "Whites"
                    value: tab.insp.cgWhites * 100.0
                    minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0
                    onDragStarted: tab.insp.beginColorGradeDrag()
                    onDragEnded: tab.insp.endColorGradeDrag()
                    onEdited: function(v) { tab.insp.cgWhites = v / 100.0 }
                }
                StudioSlider {
                    label: "Blacks"
                    value: tab.insp.cgBlacks * 100.0
                    minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0
                    onDragStarted: tab.insp.beginColorGradeDrag()
                    onDragEnded: tab.insp.endColorGradeDrag()
                    onEdited: function(v) { tab.insp.cgBlacks = v / 100.0 }
                }
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

            Text {
                text: "WHITE BALANCE & SATURATION"
                color: Theme.textMuted
                font.family: Theme.fontUi
                font.pixelSize: 9
                font.weight: Font.Bold
                font.letterSpacing: 0.7
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 8
                rowSpacing: 6

                StudioSlider {
                    label: "Temp"
                    value: tab.insp.cgTemperature * 100.0
                    minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0
                    onDragStarted: tab.insp.beginColorGradeDrag()
                    onDragEnded: tab.insp.endColorGradeDrag()
                    onEdited: function(v) { tab.insp.cgTemperature = v / 100.0 }
                }
                StudioSlider {
                    label: "Tint"
                    value: tab.insp.cgTint * 100.0
                    minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0
                    onDragStarted: tab.insp.beginColorGradeDrag()
                    onDragEnded: tab.insp.endColorGradeDrag()
                    onEdited: function(v) { tab.insp.cgTint = v / 100.0 }
                }
                StudioSlider {
                    label: "Saturation"
                    value: tab.insp.cgSaturation * 100.0
                    minVal: 0.0; maxVal: 250.0; defaultValue: 100.0; decimals: 0; suffix: "%"
                    onDragStarted: tab.insp.beginColorGradeDrag()
                    onDragEnded: tab.insp.endColorGradeDrag()
                    onEdited: function(v) { tab.insp.cgSaturation = v / 100.0 }
                }
                StudioSlider {
                    label: "Vibrance"
                    value: tab.insp.cgVibrance * 100.0
                    minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0
                    onDragStarted: tab.insp.beginColorGradeDrag()
                    onDragEnded: tab.insp.endColorGradeDrag()
                    onEdited: function(v) { tab.insp.cgVibrance = v / 100.0 }
                }
            }

            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.divider }

            Text {
                text: "DETAIL"
                color: Theme.textMuted
                font.family: Theme.fontUi
                font.pixelSize: 9
                font.weight: Font.Bold
                font.letterSpacing: 0.7
            }

            StudioSlider {
                label: "Sharpen"
                value: tab.insp.cgSharpen * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: tab.insp.beginColorGradeDrag()
                onDragEnded: tab.insp.endColorGradeDrag()
                onEdited: function(v) { tab.insp.cgSharpen = v / 100.0 }
            }
        }

        // -----------------------------------------------------
        // MODE 4: HSL SECONDARY (8 COLOR RANGES)
        // -----------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 6
            visible: tab.subMode === 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Text {
                    Layout.fillWidth: true
                    text: "HSL SECONDARY"
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: 9
                    font.weight: Font.Bold
                    font.letterSpacing: 0.7
                }

                StudioButton {
                    controlHeight: 20
                    fontPixelSize: Theme.sizeMicro
                    ghost: true
                    text: "Reset All"
                    enabled: tab.insp.hasHslSecondary
                    onClicked: tab.insp.resetHslSecondary()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 2

                Repeater {
                    model: tab.hslRanges
                    delegate: Item {
                        id: hslChip
                        required property var modelData
                        required property int index
                        readonly property bool isCurrent: tab.hslRange === hslChip.index
                        readonly property bool isEdited: {
                            void(tab.insp.stateRevision)
                            return !Boolean(tab.insp.hslRangeState(hslChip.index).isDefault)
                        }
                        Layout.fillWidth: true
                        implicitHeight: 34

                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            y: 1
                            width: 24
                            height: 24
                            radius: 12
                            color: "transparent"
                            border.width: hslChip.isCurrent ? 2 : 1
                            border.color: hslChip.isCurrent
                                          ? Theme.textPrimary
                                          : (hslChipMouse.containsMouse ? Theme.borderStrong : "transparent")

                            Rectangle {
                                anchors.centerIn: parent
                                width: 16
                                height: 16
                                radius: 8
                                color: hslChip.modelData.swatch
                            }
                        }

                        // Marks ranges that hold an adjustment
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            y: 28
                            width: 4
                            height: 4
                            radius: 2
                            color: Theme.accent
                            visible: hslChip.isEdited
                        }

                        MouseArea {
                            id: hslChipMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: tab.hslRange = hslChip.index
                        }

                        ToolTip.visible: hslChipMouse.containsMouse
                        ToolTip.delay: 350
                        ToolTip.text: hslChip.modelData.name
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Text {
                    Layout.fillWidth: true
                    text: tab.hslRanges[tab.hslRange].name
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeBody
                    font.weight: Font.DemiBold
                }

                StudioIconButton {
                    iconName: "reset"
                    buttonSize: 20
                    iconSize: 12
                    enabled: !Boolean(tab.hslState.isDefault)
                    tooltipText: "Reset This Color"
                    onClicked: tab.insp.resetHslRange(tab.hslRange)
                }
            }

            StudioSlider {
                label: "Hue"
                value: Number(tab.hslState.hue) * 100.0
                minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0
                onDragStarted: tab.insp.beginColorGradeDrag()
                onDragEnded: tab.insp.endColorGradeDrag()
                onEdited: function(v) { tab.insp.setHslRangeValue(tab.hslRange, 0, v / 100.0) }
            }

            StudioSlider {
                label: "Saturation"
                value: Number(tab.hslState.saturation) * 100.0
                minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0
                onDragStarted: tab.insp.beginColorGradeDrag()
                onDragEnded: tab.insp.endColorGradeDrag()
                onEdited: function(v) { tab.insp.setHslRangeValue(tab.hslRange, 1, v / 100.0) }
            }

            StudioSlider {
                label: "Luma"
                value: Number(tab.hslState.lightness) * 100.0
                minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0
                onDragStarted: tab.insp.beginColorGradeDrag()
                onDragEnded: tab.insp.endColorGradeDrag()
                onEdited: function(v) { tab.insp.setHslRangeValue(tab.hslRange, 2, v / 100.0) }
            }
        }

        // -----------------------------------------------------
        // MODE 1: 4 INTERACTIVE 2D COLOR WHEELS
        // -----------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 6
            visible: tab.subMode === 1

            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 6
                rowSpacing: 6

                Repeater {
                    model: [
                        { title: "Lift", wheelIdx: 0 },
                        { title: "Gamma", wheelIdx: 1 },
                        { title: "Gain", wheelIdx: 2 },
                        { title: "Offset", wheelIdx: 3 }
                    ]
                    delegate: Rectangle {
                        id: wheelCard
                        required property var modelData
                        Layout.fillWidth: true
                        height: 140
                        radius: Theme.radiusControl
                        color: Theme.bgRecessed
                        border.color: Theme.borderSubtle
                        border.width: 1

                        property var wState: {
                            void(tab.insp.stateRevision)
                            return tab.insp.colorWheelState(wheelCard.modelData.wheelIdx)
                        }
                        onWStateChanged: wheelCanvas.requestPaint()

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 5
                            spacing: 3

                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: wheelCard.modelData.title
                                    color: Theme.textSecondary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeMicro
                                    font.weight: Font.DemiBold
                                    Layout.fillWidth: true
                                }
                                StudioIconButton {
                                    visible: !Boolean(wheelCard.wState.isDefault)
                                    iconName: "reset"
                                    buttonSize: 16
                                    iconSize: 10
                                    tooltipText: "Reset Wheel"
                                    onClicked: tab.insp.resetColorWheel(wheelCard.modelData.wheelIdx)
                                }
                            }

                            Canvas {
                                id: wheelCanvas
                                Layout.alignment: Qt.AlignHCenter
                                width: 84
                                height: 84
                                onPaint: {
                                    var ctx = getContext("2d")
                                    ctx.clearRect(0, 0, width, height)
                                    var cx = width * 0.5
                                    var cy = height * 0.5
                                    var rad = Math.min(cx, cy) - 4

                                    for (var a = 0; a < 36; ++a) {
                                        var a0 = (a / 36.0) * Math.PI * 2.0
                                        var a1 = ((a + 1.1) / 36.0) * Math.PI * 2.0
                                        var dx = Math.cos(a0)
                                        var dy = Math.sin(a0)
                                        var cr = Math.round(Math.max(0, Math.min(255, 135 + 110 * (-0.5 * dx + dy))))
                                        var cg = Math.round(Math.max(0, Math.min(255, 135 + 110 * (-0.5 * dx - 0.5 * dy))))
                                        var cb = Math.round(Math.max(0, Math.min(255, 135 + 110 * (dx - 0.5 * dy))))
                                        ctx.beginPath()
                                        ctx.arc(cx, cy, rad, -a1, -a0)
                                        ctx.strokeStyle = "rgba(" + cr + "," + cg + "," + cb + ",0.55)"
                                        ctx.lineWidth = 3.5
                                        ctx.stroke()
                                    }

                                    ctx.beginPath()
                                    ctx.arc(cx, cy, rad - 3, 0, Math.PI * 2)
                                    ctx.fillStyle = "#090B10"
                                    ctx.fill()

                                    ctx.strokeStyle = "#1E2534"
                                    ctx.lineWidth = 1
                                    ctx.beginPath()
                                    ctx.moveTo(cx - rad + 4, cy); ctx.lineTo(cx + rad - 4, cy)
                                    ctx.moveTo(cx, cy - rad + 4); ctx.lineTo(cx, cy + rad - 4)
                                    ctx.stroke()

                                    var px = cx + Number(wheelCard.wState.x || 0.0) * (rad - 5)
                                    var py = cy - Number(wheelCard.wState.y || 0.0) * (rad - 5)
                                    ctx.beginPath()
                                    ctx.moveTo(cx, cy)
                                    ctx.lineTo(px, py)
                                    ctx.strokeStyle = "#3B82F6"
                                    ctx.stroke()

                                    ctx.beginPath()
                                    ctx.arc(px, py, 3.8, 0, Math.PI * 2)
                                    ctx.fillStyle = "#FFFFFF"
                                    ctx.fill()
                                    ctx.strokeStyle = "#3B82F6"
                                    ctx.lineWidth = 1.4
                                    ctx.stroke()
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    function applyDiscMouse(mx, my) {
                                        var cx = width * 0.5
                                        var cy = height * 0.5
                                        var rad = Math.max(8.0, Math.min(cx, cy) - 9.0)
                                        tab.insp.setColorWheelDisc(
                                            wheelCard.modelData.wheelIdx,
                                            (mx - cx) / rad,
                                            (cy - my) / rad,
                                            true)
                                    }
                                    onPressed: function(mouse) {
                                        tab.insp.beginColorGradeDrag()
                                        applyDiscMouse(mouse.x, mouse.y)
                                    }
                                    onPositionChanged: function(mouse) {
                                        if (pressed) applyDiscMouse(mouse.x, mouse.y)
                                    }
                                    onReleased: function(mouse) {
                                        void(mouse)
                                        tab.insp.endColorGradeDrag()
                                    }
                                    onDoubleClicked: function(mouse) {
                                        void(mouse)
                                        tab.insp.resetColorWheel(wheelCard.modelData.wheelIdx)
                                    }
                                }
                            }

                            Slider {
                                id: wLumaSlider
                                Layout.fillWidth: true
                                implicitHeight: 14
                                from: -0.5
                                to: 0.5
                                value: Number(wheelCard.wState.luma || 0.0)
                                onPressedChanged: {
                                    if (pressed) tab.insp.beginColorGradeDrag()
                                    else tab.insp.endColorGradeDrag()
                                }
                                onMoved: tab.insp.setColorWheelLuma(wheelCard.modelData.wheelIdx, value, true)

                                background: Rectangle {
                                    x: wLumaSlider.leftPadding
                                    y: wLumaSlider.topPadding + wLumaSlider.availableHeight / 2 - 1.5
                                    width: wLumaSlider.availableWidth
                                    height: 3
                                    radius: 1.5
                                    color: "#1B202C"
                                }
                                handle: Rectangle {
                                    x: wLumaSlider.leftPadding + wLumaSlider.visualPosition * (wLumaSlider.availableWidth - width)
                                    y: wLumaSlider.topPadding + wLumaSlider.availableHeight / 2 - height / 2
                                    width: 10; height: 10; radius: 5
                                    color: "#DCE4F0"
                                    border.color: Theme.accent
                                }
                            }
                        }
                    }
                }
            }

            StudioSlider {
                label: "Luma Mix"
                value: tab.insp.cgWheelLumaMix * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 100.0
                decimals: 0; suffix: "%"
                onDragStarted: tab.insp.beginColorGradeDrag()
                onDragEnded: tab.insp.endColorGradeDrag()
                onEdited: function(v) { tab.insp.cgWheelLumaMix = v / 100.0 }
            }
        }

        // -----------------------------------------------------
        // MODE 2: RGB & HUE-VS-* SPLINE CURVES
        // -----------------------------------------------------
        ColumnLayout {
            id: curvesTabBox
            Layout.fillWidth: true
            spacing: 6
            visible: tab.subMode === 2
            property int draggingKnotIdx: -1

            Flow {
                Layout.fillWidth: true
                spacing: 4

                Repeater {
                    model: [
                        { label: "Master", cid: 0, col: "#ECEFF4" },
                        { label: "R", cid: 1, col: "#F87171" },
                        { label: "G", cid: 2, col: "#4ADE80" },
                        { label: "B", cid: 3, col: "#60A5FA" },
                        { label: "H-Sat", cid: 4, col: "#FBBF24" },
                        { label: "H-Lum", cid: 5, col: "#C084FC" },
                        { label: "H-Hue", cid: 6, col: "#38BDF8" },
                        { label: "L-Sat", cid: 7, col: "#2DD4BF" }
                    ]
                    delegate: Rectangle {
                        id: crvSelBtn
                        required property var modelData
                        readonly property bool isCur: tab.insp.activeColorCurve === modelData.cid
                        implicitHeight: 22
                        implicitWidth: crvSelTxt.implicitWidth + 12
                        radius: Theme.radiusBadge
                        color: isCur ? Theme.bgHover : Theme.bgRecessed
                        border.width: 1
                        border.color: isCur ? modelData.col : Theme.borderSubtle

                        Text {
                            id: crvSelTxt
                            anchors.centerIn: parent
                            text: crvSelBtn.modelData.label
                            color: crvSelBtn.modelData.col
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeMicro
                            font.weight: Font.DemiBold
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: function(mouse) {
                                void(mouse)
                                tab.insp.activeColorCurve = crvSelBtn.modelData.cid
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                height: 156
                radius: Theme.radiusControl
                color: Theme.bgCanvas
                border.color: Theme.borderSubtle
                clip: true

                Canvas {
                    id: gradeCurveCanvas
                    anchors.fill: parent
                    property var samples: tab.insp.colorCurveSamples
                    property var knots: tab.insp.colorCurvePoints
                    onSamplesChanged: requestPaint()
                    onKnotsChanged: requestPaint()
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()

                    onPaint: {
                        var ctx = getContext("2d")
                        ctx.clearRect(0, 0, width, height)
                        var pad = 10
                        var pw = Math.max(10, width - pad * 2)
                        var ph = Math.max(10, height - pad * 2)

                        ctx.strokeStyle = "#191E2A"
                        ctx.lineWidth = 1
                        for (var g = 1; g <= 3; ++g) {
                            var gx = pad + (g * 0.25) * pw
                            var gy = pad + (g * 0.25) * ph
                            ctx.beginPath()
                            ctx.moveTo(gx, pad); ctx.lineTo(gx, pad + ph)
                            ctx.moveTo(pad, gy); ctx.lineTo(pad + pw, gy)
                            ctx.stroke()
                        }

                        var cid = tab.insp.activeColorCurve
                        ctx.strokeStyle = "#2A3244"
                        ctx.beginPath()
                        if (cid >= 4) {
                            ctx.moveTo(pad, pad + 0.5 * ph); ctx.lineTo(pad + pw, pad + 0.5 * ph)
                        } else {
                            ctx.moveTo(pad, pad + ph); ctx.lineTo(pad + pw, pad)
                        }
                        ctx.stroke()

                        var strokeColors = ["#ECEFF4", "#F87171", "#4ADE80", "#60A5FA",
                                            "#FBBF24", "#C084FC", "#38BDF8", "#2DD4BF"]
                        var col = strokeColors[Math.max(0, Math.min(7, cid))]
                        var smp = samples
                        if (smp && smp.length >= 2) {
                            ctx.beginPath()
                            for (var i = 0; i < smp.length; ++i) {
                                var sx = pad + (i / (smp.length - 1)) * pw
                                var sy = pad + (1.0 - smp[i]) * ph
                                if (i === 0) ctx.moveTo(sx, sy)
                                else ctx.lineTo(sx, sy)
                            }
                            ctx.strokeStyle = col
                            ctx.lineWidth = 1.8
                            ctx.stroke()
                        }

                        var pts = knots
                        if (pts) {
                            for (var k = 0; k < pts.length; ++k) {
                                var kx = pad + pts[k].x * pw
                                var ky = pad + (1.0 - pts[k].y) * ph
                                ctx.beginPath()
                                ctx.arc(kx, ky, 3.8, 0, Math.PI * 2)
                                ctx.fillStyle = "#0B0D11"
                                ctx.fill()
                                ctx.strokeStyle = col
                                ctx.lineWidth = 1.6
                                ctx.stroke()
                            }
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        function toNorm(mx, my) {
                            var pad = 10.0
                            var pw = Math.max(10.0, width - pad * 2.0)
                            var ph = Math.max(10.0, height - pad * 2.0)
                            return {
                                x: Math.max(0.0, Math.min(1.0, (mx - pad) / pw)),
                                y: Math.max(0.0, Math.min(1.0, 1.0 - (my - pad) / ph))
                            }
                        }
                        function findNearestKnot(mx, my) {
                            var pad = 10.0
                            var pw = Math.max(10.0, width - pad * 2.0)
                            var ph = Math.max(10.0, height - pad * 2.0)
                            var pts = gradeCurveCanvas.knots
                            var best = -1
                            var bestD2 = 121.0
                            for (var i = 0; pts && i < pts.length; ++i) {
                                var dx = (pad + pts[i].x * pw) - mx
                                var dy = (pad + (1.0 - pts[i].y) * ph) - my
                                var d2 = dx * dx + dy * dy
                                if (d2 < bestD2) { bestD2 = d2; best = i }
                            }
                            return best
                        }
                        onPressed: function(mouse) {
                            var hit = findNearestKnot(mouse.x, mouse.y)
                            if (mouse.button === Qt.RightButton) {
                                if (hit > 0) tab.insp.removeColorCurvePoint(hit)
                                return
                            }
                            if (hit >= 0) {
                                curvesTabBox.draggingKnotIdx = hit
                                tab.insp.beginColorGradeDrag()
                            }
                        }
                        onPositionChanged: function(mouse) {
                            if (pressed && curvesTabBox.draggingKnotIdx >= 0) {
                                var p = toNorm(mouse.x, mouse.y)
                                tab.insp.updateColorCurvePoint(curvesTabBox.draggingKnotIdx, p.x, p.y, true)
                            }
                        }
                        onReleased: function(mouse) {
                            void(mouse)
                            if (curvesTabBox.draggingKnotIdx >= 0) {
                                curvesTabBox.draggingKnotIdx = -1
                                tab.insp.endColorGradeDrag()
                            }
                        }
                        onDoubleClicked: function(mouse) {
                            var hit = findNearestKnot(mouse.x, mouse.y)
                            if (hit > 0) tab.insp.removeColorCurvePoint(hit)
                            else {
                                var p = toNorm(mouse.x, mouse.y)
                                tab.insp.addColorCurvePoint(p.x, p.y)
                            }
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Text {
                    text: "Double-click to add/remove knot"
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    Layout.fillWidth: true
                }
                StudioButton {
                    controlHeight: 22
                    fontPixelSize: Theme.sizeMicro
                    iconName: "reset"
                    iconSize: 11
                    text: "Reset Curve"
                    onClicked: tab.insp.resetActiveColorCurve()
                }
            }
        }

        // -----------------------------------------------------
        // MODE 3: .CUBE 3D LUT
        // -----------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 8
            visible: tab.subMode === 3

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                StudioToggle {
                    enabled: tab.insp.cgLutPath.length > 0
                    checked: tab.insp.cgLutEnabled
                    onToggled: function(on) { tab.insp.cgLutEnabled = on }
                }

                Text {
                    text: tab.insp.cgLutPath.length > 0 ? tab.insp.cgLutFileName : "No .cube LUT loaded"
                    color: tab.insp.cgLutPath.length > 0 ? Theme.textPrimary : Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                }

                StudioButton {
                    controlHeight: 24
                    fontPixelSize: Theme.sizeSection
                    iconName: "folder"
                    iconSize: 12
                    text: "Browse"
                    onClicked: cubeLutFileDialog.open()
                }

                StudioIconButton {
                    visible: tab.insp.cgLutPath.length > 0
                    iconName: "close"
                    buttonSize: 24
                    iconSize: 12
                    tooltipText: "Clear LUT"
                    onClicked: tab.insp.clearCubeLut()
                }
            }

            StudioSlider {
                enabled: tab.insp.cgLutPath.length > 0 && tab.insp.cgLutEnabled
                label: "LUT Intensity"
                value: tab.insp.cgLutIntensity * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 100.0
                decimals: 0; suffix: "%"
                onDragStarted: tab.insp.beginColorGradeDrag()
                onDragEnded: tab.insp.endColorGradeDrag()
                onEdited: function(v) { tab.insp.cgLutIntensity = v / 100.0 }
            }

            Rectangle {
                visible: tab.insp.cgLutErrorText.length > 0
                Layout.fillWidth: true
                implicitHeight: lutErrTxt.implicitHeight + 12
                radius: Theme.radiusControl
                color: Theme.dangerSubtle
                border.color: Theme.danger

                Text {
                    id: lutErrTxt
                    anchors.fill: parent
                    anchors.margins: 6
                    text: tab.insp.cgLutErrorText
                    color: "#FECACA"
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    wrapMode: Text.WordWrap
                }
            }
        }
    }
}
