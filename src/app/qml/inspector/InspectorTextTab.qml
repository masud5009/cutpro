import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Inspector "Text" Tab: Rich Typography, Complex-Script Shaping, Fill, Stroke, Shadow & Box
ColumnLayout {
    id: tab
    required property var workspace
    readonly property var insp: tab.workspace.inspector

    Layout.fillWidth: true
    spacing: Theme.sp8

    readonly property var design: tab.insp.textDesign

    property int colorTarget: 0 // 0=Fill, 1=Stroke, 2=Shadow, 3=Box, 4=`colorKey` of `design`
    property string colorKey: ""
    ColorDialog {
        id: textColorDialog
        title: "Select Text Style Color"
        options: ColorDialog.NoAlphaChannel
        onAccepted: {
            var hex = selectedColor.toString()
            if (tab.colorTarget === 0) tab.insp.textFillColor = hex
            else if (tab.colorTarget === 1) tab.insp.strokeColor = hex
            else if (tab.colorTarget === 2) tab.insp.shadowColor = hex
            else if (tab.colorTarget === 3) tab.insp.boxColor = hex
            else if (tab.colorTarget === 4) tab.insp.setTextDesign(tab.colorKey, hex)
        }
    }

    // Edits one `textDesign` field
    component DesignSlider: StudioSlider {
        id: dSlider
        required property string key
        value: Number(tab.design[dSlider.key])
        onEdited: function(v) { tab.insp.setTextDesign(dSlider.key, v) }
    }
    component DesignToggle: StudioToggle {
        id: dToggle
        required property string key
        Layout.fillWidth: true
        checked: Boolean(tab.design[dToggle.key])
        onToggled: function(on) { tab.insp.setTextDesign(dToggle.key, on) }
    }
    component DesignSwatches: SwatchRow {
        id: dSwatches
        targetId: 4
        currentHex: String(tab.design[dSwatches.key])
        onPicked: function(hex) { tab.insp.setTextDesign(dSwatches.key, hex) }
    }
    component FieldLabel: Text {
        Layout.fillWidth: true
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
    }
    component Divider: Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: Theme.divider
    }

    component SwatchRow: RowLayout {
        id: swRow
        property string key: ""
        required property string currentHex
        required property int targetId
        property var colors: ["#FFFFFF", "#FACC15", "#38BDF8", "#FB7185", "#4ADE80", "#111827"]
        signal picked(string hex)
        spacing: 5

        Repeater {
            model: swRow.colors
            delegate: Rectangle {
                required property string modelData
                width: 18; height: 18; radius: 4
                color: modelData
                border.width: swRow.currentHex.toUpperCase() === modelData.toUpperCase() ? 2 : 1
                border.color: swRow.currentHex.toUpperCase() === modelData.toUpperCase() ? Theme.accent : Theme.borderStrong
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        swRow.picked(parent.modelData)
                    }
                }
            }
        }

        Rectangle {
            width: 18; height: 18; radius: 4
            color: swRow.currentHex
            border.color: Theme.textSecondary
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: function(mouse) {
                    void(mouse)
                    tab.colorTarget = swRow.targetId
                    tab.colorKey = swRow.key
                    textColorDialog.selectedColor = swRow.currentHex
                    textColorDialog.open()
                }
            }
        }
    }

    StudioSectionCard {
        title: "Typography"
        iconName: "text"
        collapsible: false

        TextArea {
            id: titleTextArea
            Layout.fillWidth: true
            implicitHeight: 64
            text: tab.insp.textContent
            color: Theme.textPrimary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeTitle
            wrapMode: TextEdit.Wrap
            selectByMouse: true
            selectionColor: Theme.accent
            onTextChanged: {
                if (text !== tab.insp.textContent) tab.insp.textContent = text
            }
            background: Rectangle {
                radius: Theme.radiusControl
                color: Theme.bgRecessed
                border.color: titleTextArea.activeFocus ? Theme.borderFocus : Theme.borderSubtle
                border.width: 1
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 5

            TextFontPicker {
                Layout.fillWidth: true
                fonts: tab.workspace.fonts
                family: tab.insp.fontFamily
                onPicked: function(family) { tab.insp.fontFamily = family }
            }

            StudioButton {
                controlHeight: 26
                activeState: tab.insp.bold
                text: "B"
                onClicked: tab.insp.bold = !tab.insp.bold
            }

            StudioButton {
                controlHeight: 26
                activeState: tab.insp.italic
                text: "I"
                onClicked: tab.insp.italic = !tab.insp.italic
            }
        }

        Text {
            Layout.fillWidth: true
            visible: tab.insp.textFontMissing
            text: "This font is not on this computer, so a substitute is shown. Import the font file or pick another font."
            color: Theme.warning
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            wrapMode: Text.WordWrap
        }

        StudioSegmentedControl {
            Layout.fillWidth: true
            controlHeight: 24
            currentValue: tab.insp.textAlignment
            items: [
                { label: "Left", value: 0 },
                { label: "Center", value: 1 },
                { label: "Right", value: 2 }
            ]
            onSelected: function(v) { tab.insp.textAlignment = v }
        }

        StudioSlider {
            label: "Font Size"
            value: tab.insp.fontSize
            minVal: 16.0; maxVal: 180.0; defaultValue: 64.0
            decimals: 0; suffix: " px"
            onEdited: function(v) { tab.insp.fontSize = v }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6

            StudioSlider {
                label: "Spacing"
                value: tab.insp.letterSpacing
                minVal: -4.0; maxVal: 24.0; defaultValue: 0.0
                decimals: 1; suffix: " px"
                onEdited: function(v) { tab.insp.letterSpacing = v }
            }

            StudioSlider {
                label: "Line Height"
                value: tab.insp.lineHeight
                minVal: 0.8; maxVal: 2.4; defaultValue: 1.2
                decimals: 2; suffix: "x"
                onEdited: function(v) { tab.insp.lineHeight = v }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: "Fill"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                Layout.fillWidth: true
            }
            SwatchRow {
                targetId: 0
                currentHex: tab.insp.textFillColor
                onPicked: function(hex) { tab.insp.textFillColor = hex }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            DesignToggle { label: "Gradient"; key: "gradientOn" }
            DesignSwatches {
                visible: tab.design.gradientOn
                key: "gradientColor"
                colors: ["#FF8C1A", "#EC4899", "#8B5CF6", "#38BDF8"]
            }
        }
        DesignSlider {
            visible: tab.design.gradientOn
            key: "gradientAngle"
            label: "Gradient Angle"
            minVal: 0.0; maxVal: 360.0; defaultValue: 90.0; decimals: 0; suffix: " deg"
        }

        Divider {}

        RowLayout {
            Layout.fillWidth: true
            DesignToggle { label: "Second Line Style"; key: "secondOn" }
            DesignSwatches {
                visible: tab.design.secondOn
                key: "secondColor"
                colors: ["#CCD6EB", "#FACC15", "#38BDF8", "#94A3B8"]
            }
        }
        GridLayout {
            visible: tab.design.secondOn
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            DesignSlider {
                key: "secondSize"
                label: "Relative Size"
                value: Number(tab.design.secondSize) * 100.0
                minVal: 20.0; maxVal: 200.0; defaultValue: 55.0; decimals: 0; suffix: "%"
                onEdited: function(v) { tab.insp.setTextDesign("secondSize", v / 100.0) }
            }
            DesignSlider {
                key: "secondSpacing"
                label: "Spacing"
                minVal: -4.0; maxVal: 24.0; defaultValue: 0.0; decimals: 1; suffix: " px"
            }
        }
        DesignToggle { visible: tab.design.secondOn; label: "Second Line Bold"; key: "secondBold" }

        StudioButton {
            Layout.fillWidth: true
            visible: tab.insp.isCaptionCue
            controlHeight: 26
            iconName: "captions"
            text: "Apply style to all captions"
            onClicked: tab.workspace.captions.applySelectedCueStyleToAll()
        }
    }

    StudioSectionCard {
        title: "Outline & Shadow"
        iconName: "effects"

        RowLayout {
            Layout.fillWidth: true
            StudioToggle {
                Layout.fillWidth: true
                label: "Stroke"
                checked: tab.insp.strokeEnabled
                onToggled: function(on) { tab.insp.strokeEnabled = on }
            }
            SwatchRow {
                visible: tab.insp.strokeEnabled
                targetId: 1
                currentHex: tab.insp.strokeColor
                colors: ["#0B0D11", "#FFFFFF", "#EF4444", "#2563EB"]
                onPicked: function(hex) { tab.insp.strokeColor = hex }
            }
        }

        StudioSlider {
            visible: tab.insp.strokeEnabled
            label: "Stroke Width"
            value: tab.insp.strokeWidth
            minVal: 0.5; maxVal: 16.0; defaultValue: 3.0
            decimals: 1; suffix: " px"
            onEdited: function(v) { tab.insp.strokeWidth = v }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

        RowLayout {
            Layout.fillWidth: true
            DesignToggle { label: "Outer Outline"; key: "outlineOn" }
            DesignSwatches {
                visible: tab.design.outlineOn
                key: "outlineColor"
                colors: ["#FFFFFF", "#0B0D11", "#FACC15", "#EC4899"]
            }
        }
        DesignSlider {
            visible: tab.design.outlineOn
            key: "outlineWidth"
            label: "Outline Width"
            minVal: 0.5; maxVal: 30.0; defaultValue: 5.0; decimals: 1; suffix: " px"
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

        RowLayout {
            Layout.fillWidth: true
            StudioToggle {
                Layout.fillWidth: true
                label: "Drop Shadow"
                checked: tab.insp.shadowEnabled
                onToggled: function(on) { tab.insp.shadowEnabled = on }
            }
            SwatchRow {
                visible: tab.insp.shadowEnabled
                targetId: 2
                currentHex: tab.insp.shadowColor
                colors: ["#000000", "#1E293B", "#3B82F6", "#FFFFFF"]
                onPicked: function(hex) { tab.insp.shadowColor = hex }
            }
        }

        GridLayout {
            visible: tab.insp.shadowEnabled
            Layout.fillWidth: true
            columns: 3
            columnSpacing: 6

            StudioSlider {
                label: "Blur"
                value: tab.insp.shadowBlur
                minVal: 0.0; maxVal: 32.0; defaultValue: 8.0; decimals: 0
                onEdited: function(v) { tab.insp.shadowBlur = v }
            }
            StudioSlider {
                label: "Off X"
                value: tab.insp.shadowOffsetX
                minVal: -24.0; maxVal: 24.0; defaultValue: 2.0; decimals: 0
                onEdited: function(v) { tab.insp.shadowOffsetX = v }
            }
            StudioSlider {
                label: "Off Y"
                value: tab.insp.shadowOffsetY
                minVal: -24.0; maxVal: 24.0; defaultValue: 4.0; decimals: 0
                onEdited: function(v) { tab.insp.shadowOffsetY = v }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

        RowLayout {
            Layout.fillWidth: true
            StudioToggle {
                Layout.fillWidth: true
                label: "Background Box"
                checked: tab.insp.boxEnabled
                onToggled: function(on) { tab.insp.boxEnabled = on }
            }
            SwatchRow {
                visible: tab.insp.boxEnabled
                targetId: 3
                currentHex: tab.insp.boxColor
                colors: ["#000000", "#1E3A8A", "#064E3B", "#FFFFFF"]
                onPicked: function(hex) { tab.insp.boxColor = hex }
            }
        }

        GridLayout {
            visible: tab.insp.boxEnabled
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6

            StudioSlider {
                label: "Box Opacity"
                value: tab.insp.boxOpacity * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 75.0; decimals: 0; suffix: "%"
                onEdited: function(v) { tab.insp.boxOpacity = v / 100.0 }
            }
            StudioSlider {
                label: "Radius"
                value: tab.insp.boxCornerRadius
                minVal: 0.0; maxVal: 40.0; defaultValue: 12.0; decimals: 0; suffix: " px"
                onEdited: function(v) { tab.insp.boxCornerRadius = v }
            }
            StudioSlider {
                label: "Pad X"
                value: tab.insp.boxPaddingX
                minVal: 0.0; maxVal: 60.0; defaultValue: 18.0; decimals: 0; suffix: " px"
                onEdited: function(v) { tab.insp.boxPaddingX = v }
            }
            StudioSlider {
                label: "Pad Y"
                value: tab.insp.boxPaddingY
                minVal: 0.0; maxVal: 40.0; defaultValue: 10.0; decimals: 0; suffix: " px"
                onEdited: function(v) { tab.insp.boxPaddingY = v }
            }
        }
    }

    StudioSectionCard {
        title: "3D & Accent"
        iconName: "nest"

        RowLayout {
            Layout.fillWidth: true
            DesignToggle { label: "3D Extrusion"; key: "extrudeOn" }
            DesignSwatches {
                visible: tab.design.extrudeOn
                key: "extrudeColor"
                colors: ["#292E42", "#7A4A0A", "#4C1D95", "#1E3A8A"]
            }
        }
        GridLayout {
            visible: tab.design.extrudeOn
            Layout.fillWidth: true
            columns: 3
            columnSpacing: 6
            DesignSlider {
                key: "extrudeDepth"
                label: "Depth"
                minVal: 0.0; maxVal: 60.0; defaultValue: 14.0; decimals: 0
            }
            DesignSlider {
                key: "extrudeAngle"
                label: "Angle"
                minVal: 0.0; maxVal: 360.0; defaultValue: 60.0; decimals: 0
            }
            DesignSlider {
                key: "extrudeBevel"
                label: "Bevel"
                value: Number(tab.design.extrudeBevel) * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 40.0; decimals: 0
                onEdited: function(v) { tab.insp.setTextDesign("extrudeBevel", v / 100.0) }
            }
        }

        Divider {}

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            FieldLabel { text: "Accent" }
            StudioComboBox {
                implicitHeight: 26
                model: ["None", "Left Bar", "Underline", "Overline", "Frame"]
                currentIndex: Number(tab.design.accentType)
                onActivated: function(idx) { tab.insp.setTextDesign("accentType", idx) }
            }
        }
        RowLayout {
            visible: Number(tab.design.accentType) > 0
            Layout.fillWidth: true
            FieldLabel { text: "Accent Color" }
            DesignSwatches {
                key: "accentColor"
                colors: ["#2673FF", "#EF4444", "#FACC15", "#FFFFFF"]
            }
        }
        GridLayout {
            visible: Number(tab.design.accentType) > 0
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            DesignSlider {
                key: "accentThickness"
                label: "Thickness"
                minVal: 1.0; maxVal: 40.0; defaultValue: 6.0; decimals: 0; suffix: " px"
            }
            DesignSlider {
                key: "accentGap"
                label: "Gap"
                minVal: 0.0; maxVal: 80.0; defaultValue: 14.0; decimals: 0; suffix: " px"
            }
        }
    }

    StudioSectionCard {
        id: unitCard
        readonly property int type: Number(tab.design.unitType)
        readonly property bool isHighlight: unitCard.type === 9
        title: "Text Animation"
        iconName: "speed"

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            StudioComboBox {
                Layout.fillWidth: true
                implicitHeight: 26
                model: ["None", "Typewriter", "Fade", "Rise", "Drop", "Slide", "Pop", "Spin", "Wave", "Highlight Words"]
                currentIndex: unitCard.type
                onActivated: function(idx) { tab.insp.setTextDesign("unitType", idx) }
            }
        }

        StudioSegmentedControl {
            Layout.fillWidth: true
            visible: unitCard.type > 0 && !unitCard.isHighlight
            controlHeight: 24
            currentValue: Number(tab.design.unitUnit)
            items: [
                { label: "Letters", value: 0 },
                { label: "Words", value: 1 },
                { label: "Lines", value: 2 }
            ]
            onSelected: function(v) { tab.insp.setTextDesign("unitUnit", v) }
        }

        GridLayout {
            visible: unitCard.type > 0
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            DesignSlider {
                visible: !unitCard.isHighlight
                key: "unitSeconds"
                label: unitCard.type === 8 ? "Cycle" : "Duration"
                minVal: 0.1; maxVal: 5.0; defaultValue: 1.0; decimals: 1; suffix: " s"
            }
            DesignSlider {
                visible: unitCard.type >= 3 && !unitCard.isHighlight
                key: "unitIntensity"
                label: "Amount"
                value: Number(tab.design.unitIntensity) * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 100.0; decimals: 0; suffix: "%"
                onEdited: function(v) { tab.insp.setTextDesign("unitIntensity", v / 100.0) }
            }
        }

        DesignToggle {
            visible: unitCard.type > 0 && unitCard.type < 8
            label: "Animate out at the end"
            key: "unitOut"
        }
        DesignToggle { visible: unitCard.type === 1; label: "Typing cursor"; key: "unitCursor" }

        RowLayout {
            visible: unitCard.isHighlight
            Layout.fillWidth: true
            FieldLabel { text: "Highlight Color" }
            DesignSwatches {
                key: "highlightColor"
                colors: ["#FFD91A", "#38BDF8", "#4ADE80", "#F472B6"]
            }
        }
        RowLayout {
            visible: unitCard.isHighlight
            Layout.fillWidth: true
            DesignToggle { label: "Word Pill"; key: "highlightPill" }
            DesignSwatches {
                visible: tab.design.highlightPill
                key: "pillColor"
                colors: ["#2659F2", "#EF4444", "#16A34A", "#111827"]
            }
        }
    }
}
