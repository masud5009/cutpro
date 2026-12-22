import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Popup {
    id: dlg
    required property var workspace

    modal: true
    focus: true
    closePolicy: dlg.workspace.exporter.isExporting ? Popup.NoAutoClose : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)
    width: 520
    padding: 18

    background: Rectangle {
        radius: 10
        color: "#151923"
        border.color: "#2E364B"
        border.width: 1
    }

    FileDialog {
        id: saveExportFileDialog
        title: "Choose Export Output File"
        fileMode: FileDialog.SaveFile
        nameFilters: ["Media Output (*" + dlg.workspace.exporter.recommendedExtension + ")", "All Files (*)"]
        onAccepted: dlg.workspace.exporter.setOutputFileUrl(selectedFile)
    }

    contentItem: ColumnLayout {
        spacing: 12

        Text {
            text: "Export Video / Audio"
            color: "#F9FAFB"
            font.pixelSize: 16
            font.weight: Font.Bold
        }

        Text {
            text: "Full-resolution render (automatically bypasses proxy media)"
            color: "#9CA3AF"
            font.pixelSize: 11
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Text {
                text: "Preset"
                color: "#D1D5DB"
                font.pixelSize: 12
                font.weight: Font.Medium
            }

            ComboBox {
                id: presetBox
                Layout.fillWidth: true
                enabled: !dlg.workspace.exporter.isExporting
                model: dlg.workspace.exporter.presets
                textRole: "name"
                valueRole: "id"
                Component.onCompleted: {
                    var idx = indexOfValue(dlg.workspace.exporter.selectedPresetId)
                    if (idx >= 0) currentIndex = idx
                }
                onActivated: {
                    dlg.workspace.exporter.selectedPresetId = currentValue
                }
            }

            Text {
                Layout.fillWidth: true
                text: dlg.workspace.exporter.selectedPresetDescription
                color: "#9CA3AF"
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Text {
                text: "Output File"
                color: "#D1D5DB"
                font.pixelSize: 12
                font.weight: Font.Medium
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                TextField {
                    Layout.fillWidth: true
                    enabled: !dlg.workspace.exporter.isExporting
                    text: dlg.workspace.exporter.outputFilePath
                    color: "#F3F4F6"
                    font.pixelSize: 12
                    onTextEdited: dlg.workspace.exporter.outputFilePath = text
                    background: Rectangle {
                        radius: 5
                        color: "#0E1118"
                        border.color: "#2D354A"
                    }
                }

                Button {
                    text: "Browse..."
                    enabled: !dlg.workspace.exporter.isExporting
                    onClicked: saveExportFileDialog.open()
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            CheckBox {
                id: rangeChk
                enabled: !dlg.workspace.exporter.isExporting
                checked: dlg.workspace.exporter.useCustomRange
                onToggled: dlg.workspace.exporter.useCustomRange = checked
                contentItem: Text {
                    leftPadding: rangeChk.indicator.width + 6
                    text: "Custom Time Range (sec):"
                    color: "#D1D5DB"
                    font.pixelSize: 12
                    verticalAlignment: Text.AlignVCenter
                }
            }

            TextField {
                implicitWidth: 68
                enabled: rangeChk.checked && !dlg.workspace.exporter.isExporting
                text: dlg.workspace.exporter.rangeInSeconds.toFixed(2)
                color: "#F3F4F6"
                font.pixelSize: 12
                onEditingFinished: dlg.workspace.exporter.rangeInSeconds = parseFloat(text) || 0.0
                background: Rectangle { radius: 4; color: "#0E1118"; border.color: "#2D354A" }
            }

            Text { text: "to"; color: "#9CA3AF"; font.pixelSize: 12 }

            TextField {
                implicitWidth: 68
                enabled: rangeChk.checked && !dlg.workspace.exporter.isExporting
                text: dlg.workspace.exporter.rangeOutSeconds.toFixed(2)
                color: "#F3F4F6"
                font.pixelSize: 12
                onEditingFinished: dlg.workspace.exporter.rangeOutSeconds = parseFloat(text) || 1.0
                background: Rectangle { radius: 4; color: "#0E1118"; border.color: "#2D354A" }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            ProgressBar {
                Layout.fillWidth: true
                from: 0.0
                to: 1.0
                value: dlg.workspace.exporter.progress
            }

            RowLayout {
                Layout.fillWidth: true
                Text {
                    text: dlg.workspace.exporter.phaseText
                    color: "#93C5FD"
                    font.pixelSize: 11
                    Layout.fillWidth: true
                }
                Text {
                    text: Math.round(dlg.workspace.exporter.progress * 100) + "%"
                    color: "#E5E7EB"
                    font.pixelSize: 11
                }
            }

            Text {
                Layout.fillWidth: true
                text: dlg.workspace.exporter.statusText
                color: dlg.workspace.exporter.lastExportSucceeded ? "#6EE7B7" : "#9CA3AF"
                font.pixelSize: 11
                elide: Text.ElideMiddle
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Item { Layout.fillWidth: true }

            Button {
                visible: dlg.workspace.exporter.isExporting
                text: "Cancel Export"
                onClicked: dlg.workspace.exporter.cancelExport()
            }

            Button {
                visible: !dlg.workspace.exporter.isExporting
                text: "Close"
                onClicked: dlg.close()
            }

            Button {
                visible: !dlg.workspace.exporter.isExporting
                text: "Start Export"
                onClicked: dlg.workspace.exporter.startExport()
                background: Rectangle {
                    radius: 6
                    color: parent.hovered ? "#3B82F6" : "#2563EB"
                }
                contentItem: Text {
                    leftPadding: 14
                    rightPadding: 14
                    text: parent.text
                    color: "#FFFFFF"
                    font.pixelSize: 12
                    font.weight: Font.Bold
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }
}
