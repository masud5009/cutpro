pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Exports the active sequence as Final Cut Pro 7 XML (xmeml v5) or CMX 3600 EDL (.edl),
// listing any unsupported features clearly before writing.
Popup {
    id: dlg
    required property var workspace
    readonly property var exchange: dlg.workspace.timelineExchange

    modal: true
    focus: true
    closePolicy: dlg.exchange.isBusy ? Popup.NoAutoClose : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)
    width: 680
    height: Math.min(600, (parent ? parent.height : 600) - 24)
    padding: 18

    onAboutToShow: dlg.exchange.prepareExport()

    Overlay.modal: Rectangle { color: "#A806080C" }

    background: Rectangle {
        radius: Theme.radiusModal
        color: Theme.bgPopup
        border.color: Theme.borderStrong
        border.width: 1
    }

    FileDialog {
        id: saveTimelineDialog
        title: "Save Timeline File"
        fileMode: FileDialog.SaveFile
        nameFilters: dlg.exchange.exportFormat === 1
                     ? ["CMX 3600 EDL (*.edl)", "All files (*)"]
                     : ["Final Cut Pro 7 XML (*.xml)", "All files (*)"]
        onAccepted: dlg.exchange.setExportFileUrl(selectedFile)
    }

    component SmallText: Text {
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }

    contentItem: ColumnLayout {
        Accessible.role: Accessible.Dialog
        Accessible.name: "Export Timeline Window"
        spacing: 12

        // Header
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            StudioIcon { name: "export"; size: 18; iconColor: Theme.accent }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                Text {
                    text: "Export Timeline"
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeHeading
                    font.weight: Font.DemiBold
                }
                SmallText {
                    Layout.fillWidth: true
                    text: dlg.exchange.sequenceSummary
                }
            }
            StudioIconButton {
                iconName: "close"
                buttonSize: 26
                iconSize: 14
                enabled: !dlg.exchange.isBusy
                tooltipText: "Close"
                onClicked: dlg.close()
            }
        }

        // Format Picker
        ColumnLayout {
            Layout.fillWidth: true
            enabled: !dlg.exchange.isBusy
            spacing: 6

            StudioSegmentedControl {
                Layout.fillWidth: true
                items: [
                    { value: 0, label: "Final Cut Pro 7 XML (.xml)" },
                    { value: 1, label: "CMX 3600 EDL (.edl)" }
                ]
                currentValue: dlg.exchange.exportFormat
                onSelected: function(v) { dlg.exchange.exportFormat = v }
            }

            SmallText {
                Layout.fillWidth: true
                text: dlg.exchange.exportFormat === 0
                      ? "For Adobe Premiere Pro and DaVinci Resolve. Carries tracks, edits, linked audio, markers, constant speed, volume, opacity, motion keyframes, and cross dissolves."
                      : "CMX 3600 edit list (one video track per .edl file) with FROM CLIP NAME comments, constant speed, markers, and cross dissolves."
            }

            StudioToggle {
                visible: dlg.exchange.canChooseDropFrame
                Layout.fillWidth: true
                label: "Drop-frame timecode (;)"
                checked: dlg.exchange.exportDropFrame
                onToggled: function(on) { dlg.exchange.exportDropFrame = on }
            }
        }

        // Pre-Export Compatibility Report
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 6

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                StudioIcon {
                    name: dlg.exchange.exportReportCount === 0 ? "check" : "warning"
                    size: 14
                    iconColor: dlg.exchange.exportReportCount === 0 ? Theme.success : Theme.warning
                }
                SmallText {
                    Layout.fillWidth: true
                    color: dlg.exchange.exportReportCount === 0 ? Theme.success : Theme.textPrimary
                    text: dlg.exchange.exportReportCount === 0
                          ? "Everything in this sequence can be carried by this format."
                          : (dlg.exchange.exportReportCount === 1
                             ? "1 feature in this sequence cannot be carried or will be simplified:"
                             : dlg.exchange.exportReportCount + " features in this sequence cannot be carried or will be simplified:")
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: Theme.radiusCard
                color: Theme.bgRecessed
                border.width: 1
                border.color: Theme.borderSubtle

                SmallText {
                    anchors.centerIn: parent
                    visible: dlg.exchange.exportReportCount === 0
                    text: "No unsupported effects, grades, titles, masks, or speed ramps in this sequence."
                }

                ListView {
                    id: reportList
                    visible: dlg.exchange.exportReportCount > 0
                    anchors.fill: parent
                    anchors.margins: 6
                    clip: true
                    spacing: 4
                    boundsBehavior: Flickable.StopAtBounds
                    model: dlg.exchange.exportReportItems
                    ScrollBar.vertical: StudioScrollBar {}

                    delegate: Rectangle {
                        id: reportRow
                        required property var modelData
                        width: reportList.width - 8
                        implicitHeight: rowLayout.implicitHeight + 12
                        radius: Theme.radiusControl
                        color: Theme.bgElevated

                        RowLayout {
                            id: rowLayout
                            anchors.fill: parent
                            anchors.margins: 6
                            spacing: 8

                            StudioBadge {
                                Layout.alignment: Qt.AlignTop
                                text: reportRow.modelData.category
                                pillColor: Theme.warningSubtle
                                pillBorder: Theme.warning
                                labelColor: Theme.warning
                            }
                            SmallText {
                                Layout.fillWidth: true
                                text: reportRow.modelData.detail
                                color: Theme.textPrimary
                            }
                        }
                    }
                }
            }
        }

        // Destination Path
        ColumnLayout {
            Layout.fillWidth: true
            enabled: !dlg.exchange.isBusy
            spacing: 3

            SmallText { text: "Save as" }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                StudioTextField {
                    Layout.fillWidth: true
                    implicitHeight: 28
                    Accessible.name: "Timeline export path"
                    text: dlg.exchange.exportFilePath
                    onTextChanged: {
                        if (dlg.exchange.exportFilePath !== text) {
                            dlg.exchange.exportFilePath = text
                        }
                    }
                }
                StudioButton {
                    text: "Browse"
                    iconName: "folder"
                    onClicked: saveTimelineDialog.open()
                }
            }
        }

        // Explicit overwrite confirmation
        Rectangle {
            visible: dlg.exchange.hasExportOverwriteConflict && !dlg.exchange.isBusy
            Layout.fillWidth: true
            implicitHeight: conflictRow.implicitHeight + 16
            radius: Theme.radiusCard
            color: Theme.warningSubtle
            border.width: 1
            border.color: Theme.warning

            RowLayout {
                id: conflictRow
                anchors.fill: parent
                anchors.margins: 8
                spacing: 8

                StudioIcon { name: "warning"; size: 14; iconColor: Theme.warning }
                SmallText {
                    Layout.fillWidth: true
                    text: dlg.exchange.statusText + " Replace it?"
                    color: Theme.textPrimary
                }
                StudioButton {
                    text: "Replace"
                    danger: true
                    controlHeight: 26
                    onClicked: dlg.exchange.startExport(true)
                }
                StudioButton {
                    text: "Cancel"
                    controlHeight: 26
                    onClicked: dlg.exchange.clearExportOverwriteConflict()
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        // Footer
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            SmallText {
                Layout.fillWidth: true
                text: dlg.exchange.statusText
                color: dlg.exchange.statusIsError
                       ? Theme.warning
                       : (dlg.exchange.finishedExportFile.length > 0 ? Theme.success : Theme.textSecondary)
            }

            StudioButton {
                visible: !dlg.exchange.isBusy && dlg.exchange.finishedExportFile.length > 0
                text: "Show in folder"
                iconName: "folder"
                controlHeight: 30
                onClicked: dlg.workspace.sharing.showInFolder(dlg.exchange.finishedExportFile)
            }

            StudioButton {
                visible: dlg.exchange.isBusy
                text: "Cancel"
                iconName: "close"
                danger: true
                controlHeight: 30
                onClicked: dlg.exchange.cancel()
            }

            StudioButton {
                visible: !dlg.exchange.isBusy
                text: "Export Timeline"
                iconName: "export"
                primary: true
                controlHeight: 30
                enabled: dlg.exchange.exportFilePath.length > 0
                onClicked: dlg.exchange.startExport(false)
            }
        }
    }
}
