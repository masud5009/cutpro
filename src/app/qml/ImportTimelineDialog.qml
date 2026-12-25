pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Imports a Final Cut Pro 7 XML (.xml) or CMX 3600 EDL (.edl) as a new sequence in one undo step,
// displaying any unsupported items and offering MissingFilesDialog when media files are missing.
Popup {
    id: dlg
    required property var workspace
    readonly property var exchange: dlg.workspace.timelineExchange
    signal missingFilesRequested()

    modal: true
    focus: true
    closePolicy: dlg.exchange.isBusy ? Popup.NoAutoClose : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)
    width: 680
    height: Math.min(580, (parent ? parent.height : 580) - 24)
    padding: 18

    onAboutToShow: dlg.exchange.prepareImport()

    Overlay.modal: Rectangle { color: "#A806080C" }

    background: Rectangle {
        radius: Theme.radiusModal
        color: Theme.bgPopup
        border.color: Theme.borderStrong
        border.width: 1
    }

    FileDialog {
        id: openTimelineDialog
        title: "Choose Timeline File (.xml or .edl)"
        fileMode: FileDialog.OpenFile
        nameFilters: [
            "Timeline Files (*.xml *.edl)",
            "Final Cut Pro 7 XML (*.xml)",
            "CMX 3600 EDL (*.edl)",
            "All Files (*)"
        ]
        onAccepted: dlg.exchange.setImportFileUrl(selectedFile)
    }

    component SmallText: Text {
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }

    contentItem: ColumnLayout {
        Accessible.role: Accessible.Dialog
        Accessible.name: "Import Timeline Window"
        spacing: 12

        // Header
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            StudioIcon { name: "insert"; size: 18; iconColor: Theme.accent }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                Text {
                    text: "Import Timeline"
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeHeading
                    font.weight: Font.DemiBold
                }
                SmallText {
                    Layout.fillWidth: true
                    text: "Adds a new sequence to the current project as one undo step without replacing your work."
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

        // Source File Picker
        ColumnLayout {
            Layout.fillWidth: true
            enabled: !dlg.exchange.isBusy
            spacing: 4

            SmallText { text: "Timeline file (.xml or .edl)" }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                StudioTextField {
                    Layout.fillWidth: true
                    implicitHeight: 28
                    Accessible.name: "Timeline import path"
                    placeholderText: "Choose a Premiere Pro / DaVinci Resolve XML or CMX 3600 EDL file..."
                    text: dlg.exchange.importFilePath
                    onTextChanged: {
                        if (dlg.exchange.importFilePath !== text) {
                            dlg.exchange.importFilePath = text
                        }
                    }
                }
                StudioButton {
                    text: "Browse"
                    iconName: "folder"
                    onClicked: openTimelineDialog.open()
                }
            }
        }

        // EDL Fallback Rate & Canvas Size (EDL headers do not carry dimensions or base fps)
        RowLayout {
            visible: dlg.exchange.isImportEdl
            enabled: !dlg.exchange.isBusy
            Layout.fillWidth: true
            spacing: 12

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 3
                SmallText { text: "EDL frame rate" }
                StudioComboBox {
                    id: edlRateCombo
                    Layout.fillWidth: true
                    implicitHeight: 28
                    model: dlg.exchange.edlFrameRateChoices
                    textRole: "label"
                    valueRole: "value"
                    currentIndex: {
                        for (var i = 0; i < dlg.exchange.edlFrameRateChoices.length; ++i) {
                            if (dlg.exchange.edlFrameRateChoices[i].value === dlg.exchange.edlFrameRate) return i
                        }
                        return 0
                    }
                    onActivated: function(idx) {
                        dlg.exchange.edlFrameRate = dlg.exchange.edlFrameRateChoices[idx].value
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 3
                SmallText { text: "EDL canvas size" }
                StudioComboBox {
                    id: edlSizeCombo
                    Layout.fillWidth: true
                    implicitHeight: 28
                    model: dlg.exchange.edlResolutionChoices
                    textRole: "label"
                    valueRole: "value"
                    currentIndex: {
                        for (var i = 0; i < dlg.exchange.edlResolutionChoices.length; ++i) {
                            if (dlg.exchange.edlResolutionChoices[i].value === dlg.exchange.edlResolution) return i
                        }
                        return 0
                    }
                    onActivated: function(idx) {
                        dlg.exchange.edlResolution = dlg.exchange.edlResolutionChoices[idx].value
                    }
                }
            }
        }

        // Missing media prompt after import
        Rectangle {
            visible: dlg.exchange.importSucceeded && dlg.exchange.importedMissingCount > 0
            Layout.fillWidth: true
            implicitHeight: missingRow.implicitHeight + 16
            radius: Theme.radiusCard
            color: Theme.warningSubtle
            border.width: 1
            border.color: Theme.warning

            RowLayout {
                id: missingRow
                anchors.fill: parent
                anchors.margins: 8
                spacing: 8

                StudioIcon { name: "warning"; size: 14; iconColor: Theme.warning }
                SmallText {
                    Layout.fillWidth: true
                    color: Theme.textPrimary
                    text: (dlg.exchange.importedMissingCount === 1
                           ? "1 media file referenced by this timeline was not found on disk."
                           : dlg.exchange.importedMissingCount + " media files referenced by this timeline were not found on disk.")
                }
                StudioButton {
                    text: "Find Missing Files..."
                    iconName: "search"
                    primary: true
                    controlHeight: 26
                    onClicked: {
                        dlg.close()
                        dlg.missingFilesRequested()
                    }
                }
            }
        }

        // Post-Import Report Area
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 6

            RowLayout {
                visible: dlg.exchange.importSucceeded
                Layout.fillWidth: true
                spacing: 6
                StudioIcon {
                    name: dlg.exchange.importReportCount === 0 ? "check" : "warning"
                    size: 14
                    iconColor: dlg.exchange.importReportCount === 0 ? Theme.success : Theme.warning
                }
                SmallText {
                    Layout.fillWidth: true
                    color: dlg.exchange.importReportCount === 0 ? Theme.success : Theme.textPrimary
                    text: dlg.exchange.importReportCount === 0
                          ? "Imported " + dlg.exchange.importedSequenceSummary + " — all items carried cleanly."
                          : "Imported " + dlg.exchange.importedSequenceSummary + " — " + dlg.exchange.importReportCount + " item(s) could not be carried:"
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: Theme.radiusCard
                color: Theme.bgRecessed
                border.width: 1
                border.color: dlg.exchange.statusIsError ? Theme.warning : Theme.borderSubtle

                SmallText {
                    anchors.centerIn: parent
                    width: parent.width - 32
                    horizontalAlignment: Text.AlignHCenter
                    visible: !dlg.exchange.importSucceeded || dlg.exchange.importReportCount === 0
                    color: dlg.exchange.statusIsError ? Theme.warning : Theme.textSecondary
                    text: dlg.exchange.statusIsError
                          ? dlg.exchange.statusText
                          : (dlg.exchange.importSucceeded
                             ? "No unsupported effects, transitions, or generators were skipped."
                             : "Choose a Final Cut Pro 7 XML (.xml) or CMX 3600 EDL (.edl) file from Premiere Pro or DaVinci Resolve.")
                }

                ListView {
                    id: importReportList
                    visible: dlg.exchange.importSucceeded && dlg.exchange.importReportCount > 0
                    anchors.fill: parent
                    anchors.margins: 6
                    clip: true
                    spacing: 4
                    boundsBehavior: Flickable.StopAtBounds
                    model: dlg.exchange.importReportItems
                    ScrollBar.vertical: StudioScrollBar {}

                    delegate: Rectangle {
                        id: impRow
                        required property var modelData
                        width: importReportList.width - 8
                        implicitHeight: impRowLayout.implicitHeight + 12
                        radius: Theme.radiusControl
                        color: Theme.bgElevated

                        RowLayout {
                            id: impRowLayout
                            anchors.fill: parent
                            anchors.margins: 6
                            spacing: 8

                            StudioBadge {
                                Layout.alignment: Qt.AlignTop
                                text: impRow.modelData.category
                                pillColor: Theme.warningSubtle
                                pillBorder: Theme.warning
                                labelColor: Theme.warning
                            }
                            SmallText {
                                Layout.fillWidth: true
                                text: impRow.modelData.detail
                                color: Theme.textPrimary
                            }
                        }
                    }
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
                       : (dlg.exchange.importSucceeded ? Theme.success : Theme.textSecondary)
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
                visible: !dlg.exchange.isBusy && dlg.exchange.importSucceeded
                text: "Done"
                primary: true
                controlHeight: 30
                onClicked: dlg.close()
            }

            StudioButton {
                visible: !dlg.exchange.isBusy
                text: dlg.exchange.importSucceeded ? "Import Again" : "Import Timeline"
                iconName: "insert"
                primary: !dlg.exchange.importSucceeded
                controlHeight: 30
                enabled: dlg.exchange.importFilePath.trim().length > 0
                onClicked: dlg.exchange.startImport()
            }
        }
    }
}
