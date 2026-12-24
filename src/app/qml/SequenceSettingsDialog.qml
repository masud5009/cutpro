import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

Popup {
    id: dlg
    required property var workspace

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    width: 548
    padding: 20

    function prepareForOpen() {
        customWidthInput.text = String(dlg.workspace.project.sequenceWidth)
        customHeightInput.text = String(dlg.workspace.project.sequenceHeight)
        bgHexInput.text = dlg.workspace.project.canvasBackgroundColor
    }

    Connections {
        target: dlg.workspace.project
        function onSequenceCanvasChanged() {
            if (!customWidthInput.activeFocus) {
                customWidthInput.text = String(dlg.workspace.project.sequenceWidth)
            }
            if (!customHeightInput.activeFocus) {
                customHeightInput.text = String(dlg.workspace.project.sequenceHeight)
            }
            if (!bgHexInput.activeFocus) {
                bgHexInput.text = dlg.workspace.project.canvasBackgroundColor
            }
        }
    }

    FileDialog {
        id: exportCoverFileDialog
        title: "Export Video Cover / Thumbnail Image"
        fileMode: FileDialog.SaveFile
        nameFilters: [
            "PNG Image (*.png)",
            "JPEG Image (*.jpg *.jpeg)"
        ]
        onAccepted: dlg.workspace.exporter.exportCoverImageUrl(selectedFile)
    }

    Overlay.modal: Rectangle {
        color: "#A806080C"
    }

    background: Rectangle {
        radius: Theme.radiusModal
        color: Theme.bgPopup
        border.color: Theme.borderStrong
        border.width: 1
    }

    contentItem: ColumnLayout {
        spacing: 14

        // Modal Header
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Rectangle {
                width: 32
                height: 32
                radius: Theme.radiusControl
                color: Theme.accentSubtle
                border.color: Theme.accentBorder
                border.width: 1

                StudioIcon {
                    anchors.centerIn: parent
                    name: "aspect-ratio"
                    size: 16
                    iconColor: Theme.accent
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1

                Text {
                    text: "Sequence & Canvas Settings"
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeHeading
                    font.weight: Font.DemiBold
                }

                Text {
                    text: dlg.workspace.project.activeSequenceName + "  ·  " +
                          dlg.workspace.project.canvasSummaryText
                    color: Theme.textSecondary
                    font.family: Theme.fontMono
                    font.pixelSize: Theme.sizeSection
                }
            }

            StudioButton {
                text: "Done"
                primary: true
                controlHeight: 28
                onClicked: dlg.close()
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

        // 1. Aspect Ratio & Canvas Resolution Presets
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 8

            Text {
                text: "ASPECT RATIO & CANVAS PRESETS"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                font.weight: Font.Bold
                font.letterSpacing: 0.7
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 3
                rowSpacing: 6
                columnSpacing: 6

                Repeater {
                    model: dlg.workspace.project.canvasPresets

                    delegate: Rectangle {
                        id: presetCard
                        required property var modelData
                        readonly property bool isActivePreset:
                            dlg.workspace.project.sequenceWidth === Number(modelData.width) &&
                            dlg.workspace.project.sequenceHeight === Number(modelData.height)

                        Layout.fillWidth: true
                        height: 44
                        radius: Theme.radiusControl
                        color: presetCard.isActivePreset
                               ? Theme.accentSubtle
                               : (presetMouse.containsMouse ? Theme.bgHover : Theme.bgElevated)
                        border.width: 1
                        border.color: presetCard.isActivePreset ? Theme.accent : Theme.borderSubtle

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 8

                            // Proportional aspect preview box
                            Item {
                                width: 18
                                height: 18

                                Rectangle {
                                    anchors.centerIn: parent
                                    readonly property real ar: Math.max(0.3, Math.min(3.0, Number(presetCard.modelData.width) / Math.max(1, Number(presetCard.modelData.height))))
                                    width: ar >= 1.0 ? 16 : Math.max(8, Math.round(16 * ar))
                                    height: ar <= 1.0 ? 16 : Math.max(8, Math.round(16 / ar))
                                    radius: 2
                                    color: "transparent"
                                    border.width: 1.5
                                    border.color: presetCard.isActivePreset ? Theme.accent : Theme.textMuted
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1

                                Text {
                                    Layout.fillWidth: true
                                    text: String(presetCard.modelData.aspectLabel)
                                    color: presetCard.isActivePreset ? Theme.textPrimary : Theme.textSecondary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeBody
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: String(presetCard.modelData.width) + " x " + String(presetCard.modelData.height)
                                    color: presetCard.isActivePreset ? "#93C5FD" : Theme.textMuted
                                    font.family: Theme.fontMono
                                    font.pixelSize: Theme.sizeMicro
                                }
                            }
                        }

                        MouseArea {
                            id: presetMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: function(mouse) {
                                void(mouse)
                                dlg.workspace.project.applyCanvasPreset(String(presetCard.modelData.id))
                            }
                        }
                    }
                }
            }

            // Custom W x H + Default Fit/Fill Scaling
            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Text {
                    text: "Custom:"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                }

                StudioTextField {
                    id: customWidthInput
                    implicitWidth: 66
                    mono: true
                    text: String(dlg.workspace.project.sequenceWidth)
                    validator: IntValidator { bottom: 16; top: 7680 }
                }

                Text {
                    text: "x"
                    color: Theme.textMuted
                    font.family: Theme.fontMono
                    font.pixelSize: Theme.sizeSection
                }

                StudioTextField {
                    id: customHeightInput
                    implicitWidth: 66
                    mono: true
                    text: String(dlg.workspace.project.sequenceHeight)
                    validator: IntValidator { bottom: 16; top: 7680 }
                }

                StudioButton {
                    text: "Apply"
                    controlHeight: 28
                    onClicked: {
                        var w = parseInt(customWidthInput.text, 10)
                        var h = parseInt(customHeightInput.text, 10)
                        if (!isNaN(w) && !isNaN(h)) {
                            dlg.workspace.project.setCustomCanvasSize(w, h, "")
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                Text {
                    text: "Scale:"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                }

                StudioSegmentedControl {
                    items: [
                        { label: "Fit", value: 0 },
                        { label: "Fill", value: 1 }
                    ]
                    currentValue: dlg.workspace.project.defaultScalingMode
                    onSelected: function(val) { dlg.workspace.project.defaultScalingMode = val }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

        // 2. Canvas Background (Solid Color vs Blur Backdrop)
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Text {
                    text: "CANVAS BACKGROUND"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    font.weight: Font.Bold
                    font.letterSpacing: 0.7
                    Layout.fillWidth: true
                }

                StudioSegmentedControl {
                    items: [
                        { label: "Solid Color", value: 0 },
                        { label: "Blur Backdrop", value: 1, icon: "blur-bg" }
                    ]
                    currentValue: dlg.workspace.project.canvasBackgroundMode
                    onSelected: function(val) { dlg.workspace.project.canvasBackgroundMode = val }
                }
            }

            // Solid Color Picker Row
            RowLayout {
                Layout.fillWidth: true
                visible: dlg.workspace.project.canvasBackgroundMode === 0
                spacing: 6

                Text {
                    text: "Swatches:"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                }

                Repeater {
                    model: ["#000000", "#111827", "#1E3A8A", "#4C1D95", "#064E3B", "#7F1D1D", "#F8FAFC"]

                    delegate: Rectangle {
                        id: bgSwatch
                        required property string modelData
                        readonly property bool isPicked:
                            dlg.workspace.project.canvasBackgroundColor.toUpperCase() ===
                            modelData.toUpperCase()
                        width: 22
                        height: 22
                        radius: Theme.radiusBadge
                        color: modelData
                        border.width: isPicked ? 2 : 1
                        border.color: isPicked ? Theme.accent : Theme.borderStrong

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: function(mouse) {
                                void(mouse)
                                dlg.workspace.project.canvasBackgroundColor = bgSwatch.modelData
                            }
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                StudioTextField {
                    id: bgHexInput
                    implicitWidth: 88
                    mono: true
                    text: dlg.workspace.project.canvasBackgroundColor
                    onAccepted: dlg.workspace.project.canvasBackgroundColor = text
                    onEditingFinished: dlg.workspace.project.canvasBackgroundColor = text
                }
            }

            // Blur Backdrop Controls
            ColumnLayout {
                Layout.fillWidth: true
                visible: dlg.workspace.project.canvasBackgroundMode === 1
                spacing: 6

                StudioSlider {
                    label: "Blur Strength"
                    value: dlg.workspace.project.canvasBlurStrength * 100.0
                    minVal: 0.0
                    maxVal: 100.0
                    defaultValue: 65.0
                    decimals: 0
                    suffix: "%"
                    onDragStarted: dlg.workspace.project.beginCanvasSettingsDrag()
                    onDragEnded: dlg.workspace.project.endCanvasSettingsDrag()
                    onEdited: function(v) { dlg.workspace.project.canvasBlurStrength = v / 100.0 }
                }

                StudioSlider {
                    label: "Backdrop Contrast Dim"
                    value: dlg.workspace.project.canvasBackdropDarken * 100.0
                    minVal: 0.0
                    maxVal: 75.0
                    defaultValue: 20.0
                    decimals: 0
                    suffix: "%"
                    onDragStarted: dlg.workspace.project.beginCanvasSettingsDrag()
                    onDragEnded: dlg.workspace.project.endCanvasSettingsDrag()
                    onEdited: function(v) { dlg.workspace.project.canvasBackdropDarken = v / 100.0 }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

        // 3. Video Cover / Thumbnail Frame Selection & Export
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Text {
                    text: "VIDEO COVER / THUMBNAIL"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    font.weight: Font.Bold
                    font.letterSpacing: 0.7
                    Layout.fillWidth: true
                }

                StudioBadge {
                    iconName: "camera"
                    mono: true
                    text: dlg.workspace.project.hasCoverFrame
                          ? ("Cover @ " + dlg.workspace.project.coverFrameTimecode)
                          : "Playhead / 00:00.00"
                    pillColor: dlg.workspace.project.hasCoverFrame ? Theme.warningSubtle : Theme.bgRecessed
                    pillBorder: dlg.workspace.project.hasCoverFrame ? Theme.warning : Theme.borderSubtle
                    labelColor: dlg.workspace.project.hasCoverFrame ? "#FDE68A" : Theme.textSecondary
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                StudioButton {
                    text: "Set Cover at Playhead"
                    iconName: "camera"
                    onClicked: dlg.workspace.exporter.setCoverFrameAtPlayhead()
                }

                StudioButton {
                    text: "Jump"
                    enabled: dlg.workspace.project.hasCoverFrame
                    onClicked: dlg.workspace.playback.seekSeconds(dlg.workspace.project.coverFrameSeconds)
                }

                StudioButton {
                    text: "Clear"
                    enabled: dlg.workspace.project.hasCoverFrame
                    onClicked: dlg.workspace.project.clearCoverFrame()
                }

                Item { Layout.fillWidth: true }

                StudioButton {
                    text: "Export Cover PNG/JPG"
                    iconName: "export"
                    primary: true
                    onClicked: exportCoverFileDialog.open()
                }
            }
        }
    }
}
