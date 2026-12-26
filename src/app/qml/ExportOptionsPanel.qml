pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import CutPro.App

// Format, size, rate and sound of a file. Used by the export and the convert window.
ColumnLayout {
    id: panel
    required property var options // ExportOptionsModel
    spacing: 10

    component Caption: Text {
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
    }

    // Follows `value` even when the model turns a choice down
    component ChoiceBox: ColumnLayout {
        id: choice
        required property string label
        required property var choices
        required property string value
        signal picked(string value)
        spacing: 3
        Layout.fillWidth: true
        Layout.preferredWidth: 100

        function indexOfChoice() {
            for (var i = 0; i < choice.choices.length; ++i) {
                if (choice.choices[i].value === choice.value) return i
            }
            return -1
        }

        Caption { text: choice.label }

        StudioComboBox {
            id: box
            Layout.fillWidth: true
            implicitHeight: 28
            model: choice.choices
            textRole: "label"
            valueRole: "value"
            currentIndex: choice.indexOfChoice()
            onActivated: function(index) {
                choice.picked(choice.choices[index].value)
                box.currentIndex = Qt.binding(choice.indexOfChoice)
            }
        }
    }

    GridLayout {
        Layout.fillWidth: true
        columns: 2
        columnSpacing: 12
        rowSpacing: 8

        ChoiceBox {
            label: "Format"
            choices: panel.options.containers
            value: panel.options.container
            onPicked: function(v) { panel.options.container = v }
        }
        ChoiceBox {
            visible: panel.options.hasPicture
            label: "Codec"
            choices: panel.options.codecs
            value: panel.options.codec
            onPicked: function(v) { panel.options.codec = v }
        }
        ChoiceBox {
            visible: panel.options.hasPicture
            label: "Resolution"
            choices: panel.options.resolutions
            value: panel.options.resolution
            onPicked: function(v) { panel.options.resolution = v }
        }
        ChoiceBox {
            visible: panel.options.hasPicture
            label: "Frames per second"
            choices: panel.options.frameRates
            value: panel.options.frameRate
            onPicked: function(v) { panel.options.frameRate = v }
        }
    }

    // Clear inline warning and 1-click fallback when the chosen codec is unsupported on this PC.
    Rectangle {
        objectName: "encoderAdviceBanner"
        visible: panel.options.hasPicture && panel.options.problem.length > 0
        Layout.fillWidth: true
        implicitHeight: adviceRow.implicitHeight + 16
        radius: Theme.radiusControl
        color: Theme.warningSubtle
        border.color: Theme.warning
        border.width: 1

        RowLayout {
            id: adviceRow
            anchors.fill: parent
            anchors.margins: 8
            spacing: 8

            StudioIcon {
                name: "warning"
                size: 14
                iconColor: Theme.warning
                Layout.alignment: Qt.AlignTop
            }

            Text {
                Layout.fillWidth: true
                text: panel.options.problem
                color: "#FDE68A"
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                wrapMode: Text.WordWrap
            }

            StudioButton {
                objectName: "switchSuggestedCodecBtn"
                visible: panel.options.suggestedCodecLabel.length > 0
                primary: true
                controlHeight: 24
                fontPixelSize: Theme.sizeMicro
                text: "Use " + panel.options.suggestedCodecLabel
                onClicked: panel.options.useSuggestedCodec()
            }
        }
    }

    // How large the file becomes
    ColumnLayout {
        visible: panel.options.hasPicture
        Layout.fillWidth: true
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            Caption { text: panel.options.ratePicked ? "Set by" : "Quality"; Layout.fillWidth: true }
            Caption {
                visible: panel.options.rateMode === "quality"
                text: panel.options.qualityText
                color: Theme.textPrimary
            }
        }

        StudioSegmentedControl {
            visible: panel.options.ratePicked
            Layout.fillWidth: true
            readonly property var modes: ["quality", "bitrate", "size"]
            items: [{ value: 0, label: "Quality" }, { value: 1, label: "Bitrate" }, { value: 2, label: "File size" }]
            currentValue: modes.indexOf(panel.options.rateMode)
            onSelected: function(value) { panel.options.rateMode = modes[value] }
        }

        StudioSlider {
            visible: panel.options.rateMode === "quality"
            Layout.fillWidth: true
            label: "Quality"
            value: panel.options.quality
            minVal: 0
            maxVal: 100
            defaultValue: 60
            decimals: 0
            onEdited: function(v) { panel.options.quality = Math.round(v) }
        }

        RowLayout {
            visible: panel.options.rateMode !== "quality"
            Layout.fillWidth: true
            spacing: 8

            StudioTextField {
                id: amount
                readonly property bool isSize: panel.options.rateMode === "size"
                readonly property double current: isSize ? panel.options.fileMegabytes : panel.options.bitrateMbps
                implicitWidth: 90
                mono: true
                text: String(Math.round(current * 10) / 10)
                validator: DoubleValidator { bottom: 0; decimals: 2; notation: DoubleValidator.StandardNotation; locale: "C" }
                onEditingFinished: {
                    var v = parseFloat(text)
                    if (!isNaN(v)) {
                        if (isSize) panel.options.fileMegabytes = v
                        else panel.options.bitrateMbps = v
                    }
                    text = Qt.binding(function() { return String(Math.round(amount.current * 10) / 10) })
                }
            }
            Caption {
                Layout.fillWidth: true
                text: amount.isSize ? "MB at most" : "Mbps"
            }
            Repeater {
                model: amount.isSize ? [10, 25, 50, 100] : [5, 10, 20, 50]
                delegate: StudioButton {
                    required property int modelData
                    text: String(modelData)
                    controlHeight: 26
                    onClicked: {
                        if (amount.isSize) panel.options.fileMegabytes = modelData
                        else panel.options.bitrateMbps = modelData
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 12

        StudioToggle {
            visible: panel.options.hasPicture
            Layout.fillWidth: true
            Layout.preferredWidth: 100
            label: "Include sound"
            checked: panel.options.includeAudio
            onToggled: function(on) { panel.options.includeAudio = on }
        }
        ChoiceBox {
            visible: panel.options.compressedSound && panel.options.rateMode !== "size"
            label: "Sound quality"
            choices: [{ value: "128", label: "128 kbps" }, { value: "192", label: "192 kbps" },
                      { value: "256", label: "256 kbps" }, { value: "320", label: "320 kbps" }]
            value: panel.options.audioKbps
            onPicked: function(v) { panel.options.audioKbps = v }
        }
    }
}
