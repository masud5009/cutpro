pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

Popup {
    id: dlg
    required property var workspace
    readonly property var exporter: dlg.workspace.exporter
    signal missingFilesRequested()
    readonly property bool finished: !dlg.exporter.isExporting && dlg.exporter.finishedFile.length > 0

    modal: true
    focus: true
    closePolicy: dlg.exporter.isExporting ? Popup.NoAutoClose : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)
    width: 780
    height: Math.min(690, (parent ? parent.height : 690) - 24)
    padding: 18

    onAboutToShow: {
        dlg.workspace.sharing.clearMessage()
        dlg.exporter.openWindow()
    }
    onClosed: dlg.exporter.closeWindow()

    Overlay.modal: Rectangle { color: "#A806080C" }

    background: Rectangle {
        radius: Theme.radiusModal
        color: Theme.bgPopup
        border.color: Theme.borderStrong
        border.width: 1
    }

    FileDialog {
        id: saveExportFileDialog
        title: "Save the export as"
        fileMode: FileDialog.SaveFile
        nameFilters: ["Media (*" + dlg.exporter.recommendedExtension + ")", "All files (*)"]
        onAccepted: dlg.exporter.setOutputFileUrl(selectedFile)
    }

    component SmallText: Text {
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }

    contentItem: ColumnLayout {
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            StudioIcon { name: "export"; size: 18; iconColor: Theme.accent }
            Text {
                Layout.fillWidth: true
                text: "Export"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeHeading
                font.weight: Font.DemiBold
            }
            StudioIconButton {
                iconName: "close"
                buttonSize: 26
                iconSize: 14
                enabled: !dlg.exporter.isExporting
                tooltipText: "Close"
                onClicked: dlg.close()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 16

            // Presets
            ListView {
                id: presetList
                Layout.preferredWidth: 200
                Layout.fillHeight: true
                enabled: !dlg.exporter.isExporting
                opacity: enabled ? 1.0 : 0.5
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: dlg.exporter.presets
                spacing: 2
                ScrollBar.vertical: StudioScrollBar {}

                delegate: Column {
                    id: presetItem
                    required property var modelData
                    required property int index
                    readonly property bool current: dlg.exporter.selectedPresetId === presetItem.modelData.id
                    readonly property bool first: presetItem.index === 0
                        || presetList.model[presetItem.index - 1].group !== presetItem.modelData.group
                    width: presetList.width - 8

                    SmallText {
                        visible: presetItem.first
                        topPadding: presetItem.index === 0 ? 0 : 10
                        bottomPadding: 4
                        text: presetItem.modelData.group
                    }

                    Rectangle {
                        width: parent.width
                        height: 32
                        radius: Theme.radiusControl
                        color: presetItem.current ? Theme.accentSubtle : (hover.hovered ? Theme.bgHover : "transparent")
                        border.width: presetItem.current ? 1 : 0
                        border.color: Theme.accentBorder

                        Text {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 6
                            verticalAlignment: Text.AlignVCenter
                            text: presetItem.modelData.name
                            elide: Text.ElideRight
                            color: presetItem.current ? Theme.textPrimary : Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                        }
                        HoverHandler { id: hover }
                        TapHandler { onTapped: dlg.exporter.selectedPresetId = presetItem.modelData.id }
                    }
                }
            }

            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.divider }

            // Choices
            Flickable {
                id: choices
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentHeight: choiceColumn.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: StudioScrollBar {}

                ColumnLayout {
                    id: choiceColumn
                    width: choices.width - 12
                    spacing: 12

                    ExportShareCard {
                        visible: dlg.finished
                        Layout.fillWidth: true
                        sharing: dlg.workspace.sharing
                        filePath: dlg.exporter.finishedFile
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        SmallText {
                            Layout.fillWidth: true
                            text: dlg.exporter.presetChangedByUser ? "You changed this preset." : dlg.exporter.selectedPresetDescription
                        }
                        StudioButton {
                            visible: dlg.exporter.presetChangedByUser
                            enabled: !dlg.exporter.isExporting
                            text: "Reset"
                            iconName: "reset"
                            controlHeight: 24
                            onClicked: dlg.exporter.resetPreset()
                        }
                    }

                    Rectangle {
                        visible: dlg.exporter.presetWarnings.length > 0
                        Layout.fillWidth: true
                        implicitHeight: warningRow.implicitHeight + 16
                        radius: Theme.radiusCard
                        color: Theme.warningSubtle

                        RowLayout {
                            id: warningRow
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 8
                            SmallText {
                                Layout.fillWidth: true
                                text: dlg.exporter.presetWarnings.join("\n")
                                color: Theme.textPrimary
                            }
                            StudioButton {
                                visible: dlg.exporter.canMakeUpright
                                enabled: !dlg.exporter.isExporting
                                text: "Make it upright"
                                controlHeight: 26
                                onClicked: dlg.exporter.makeUpright()
                            }
                        }
                    }

                    ExportOptionsPanel {
                        Layout.fillWidth: true
                        enabled: !dlg.exporter.isExporting
                        opacity: enabled ? 1.0 : 0.5
                        options: dlg.exporter.options
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        enabled: !dlg.exporter.isExporting
                        spacing: 8

                        StudioToggle {
                            Layout.fillWidth: true
                            label: "Only a part (seconds)"
                            checked: dlg.exporter.useCustomRange
                            onToggled: function(on) { dlg.exporter.useCustomRange = on }
                        }
                        StudioTextField {
                            visible: dlg.exporter.useCustomRange
                            implicitWidth: 70
                            mono: true
                            text: dlg.exporter.rangeInSeconds.toFixed(2)
                            onEditingFinished: dlg.exporter.rangeInSeconds = parseFloat(text) || 0.0
                        }
                        SmallText { visible: dlg.exporter.useCustomRange; text: "to" }
                        StudioTextField {
                            visible: dlg.exporter.useCustomRange
                            implicitWidth: 70
                            mono: true
                            text: dlg.exporter.rangeOutSeconds.toFixed(2)
                            onEditingFinished: dlg.exporter.rangeOutSeconds = parseFloat(text) || 1.0
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        SmallText { text: "Save as" }
                        RowLayout {
                            Layout.fillWidth: true
                            enabled: !dlg.exporter.isExporting
                            spacing: 8
                            StudioTextField {
                                Layout.fillWidth: true
                                implicitHeight: 28
                                text: dlg.exporter.outputFilePath
                                onTextEdited: dlg.exporter.outputFilePath = text
                            }
                            StudioButton {
                                text: "Browse"
                                iconName: "folder"
                                onClicked: saveExportFileDialog.open()
                            }
                        }
                        SmallText {
                            visible: dlg.exporter.replacesFile && !dlg.exporter.isExporting && !dlg.finished
                            text: "Replaces the file with this name."
                            color: Theme.warning
                        }
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        RowLayout {
            visible: dlg.workspace.files.missingCount > 0 && !dlg.exporter.isExporting
            Layout.fillWidth: true
            spacing: 8
            StudioIcon { name: "warning"; size: 14; iconColor: Theme.warning }
            SmallText {
                Layout.fillWidth: true
                color: Theme.warning
                text: (dlg.workspace.files.missingCount === 1 ? "1 file is" : dlg.workspace.files.missingCount + " files are")
                      + " missing. Clips that use missing files are exported without them."
            }
            StudioButton { controlHeight: 26; text: "Find"; onClicked: dlg.missingFilesRequested() }
        }

        // Progress
        ColumnLayout {
            visible: dlg.exporter.isExporting
            Layout.fillWidth: true
            spacing: 6

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 6
                radius: 3
                color: Theme.bgRecessed
                Rectangle {
                    width: Math.max(0, Math.min(1, dlg.exporter.progress)) * parent.width
                    height: parent.height
                    radius: 3
                    color: Theme.accent
                }
            }
            RowLayout {
                Layout.fillWidth: true
                SmallText { text: dlg.exporter.phaseText; Layout.fillWidth: true }
                SmallText { text: dlg.exporter.remainingText }
                SmallText { text: Math.round(dlg.exporter.progress * 100) + "%"; color: Theme.textPrimary }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            ColumnLayout {
                visible: !dlg.exporter.isExporting
                Layout.fillWidth: true
                spacing: 2

                Text {
                    Layout.fillWidth: true
                    text: dlg.finished ? dlg.exporter.statusText
                          : (dlg.exporter.options.sizeText.length > 0 ? dlg.exporter.options.sizeText : "The timeline is empty")
                    color: dlg.finished ? Theme.success : Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeBody
                    elide: Text.ElideRight
                }
                SmallText {
                    Layout.fillWidth: true
                    readonly property string trouble: dlg.exporter.options.problem.length > 0
                        ? dlg.exporter.options.problem : (dlg.finished ? "" : dlg.exporter.statusText)
                    text: trouble.length > 0 ? trouble : dlg.exporter.options.summary + "  /  no watermark"
                    color: trouble.length > 0 ? Theme.warning : Theme.textSecondary
                }
            }
            Item { visible: dlg.exporter.isExporting; Layout.fillWidth: true }

            StudioButton {
                visible: dlg.exporter.isExporting
                text: "Cancel"
                iconName: "close"
                danger: true
                controlHeight: 32
                onClicked: dlg.exporter.cancelExport()
            }
            StudioButton {
                visible: !dlg.exporter.isExporting
                text: dlg.finished ? "Export again" : "Export"
                iconName: "export"
                primary: !dlg.finished
                controlHeight: 32
                enabled: dlg.exporter.options.problem.length === 0
                onClicked: dlg.exporter.startExport()
            }
        }
    }
}
