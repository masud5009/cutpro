pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Converts and compresses files without putting them into a project.
Popup {
    id: dlg
    required property var workspace
    readonly property var converter: dlg.workspace.converter

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape // The work goes on when the window is closed
    width: 860
    height: Math.min(620, (parent ? parent.height : 620) - 24)
    padding: 18

    onAboutToShow: {
        dlg.workspace.sharing.clearMessage()
        dlg.converter.openWindow()
    }
    onClosed: dlg.converter.closeWindow()

    Overlay.modal: Rectangle { color: "#A806080C" }

    background: Rectangle {
        radius: Theme.radiusModal
        color: Theme.bgPopup
        border.color: Theme.borderStrong
        border.width: 1
    }

    FileDialog {
        id: addDialog
        title: "Choose files to convert"
        fileMode: FileDialog.OpenFiles
        nameFilters: ["Video and sound (*.mp4 *.mov *.mkv *.webm *.avi *.m4v *.mts *.m2ts *.ts *.wmv *.flv *.3gp *.mpg *.mpeg *.mp3 *.wav *.m4a *.aac *.flac *.ogg *.opus *.wma)", "All files (*)"]
        onAccepted: dlg.converter.addFiles(selectedFiles)
    }
    FolderDialog {
        id: folderDialog
        title: "Choose a folder for the new files"
        onAccepted: dlg.converter.setOutputFolderUrl(selectedFolder)
    }

    component SmallText: Text {
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        elide: Text.ElideRight
    }

    contentItem: ColumnLayout {
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            StudioIcon { name: "sync"; size: 18; iconColor: Theme.accent }
            Text {
                Layout.fillWidth: true
                text: "Convert or compress files"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeHeading
                font.weight: Font.DemiBold
            }
            StudioIconButton {
                iconName: "close"
                buttonSize: 26
                iconSize: 14
                tooltipText: "Close"
                onClicked: dlg.close()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 16

            // Files
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    StudioButton {
                        text: "Add files"
                        iconName: "plus"
                        onClicked: addDialog.open()
                    }
                    StudioButton {
                        visible: dlg.converter.items.length > 0
                        enabled: !dlg.converter.isConverting
                        text: "Clear"
                        onClicked: dlg.converter.clear()
                    }
                    Item { Layout.fillWidth: true }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    radius: Theme.radiusCard
                    color: Theme.bgRecessed
                    border.width: 1
                    border.color: drop.containsDrag ? Theme.accent : Theme.borderSubtle

                    DropArea {
                        id: drop
                        anchors.fill: parent
                        onDropped: function(event) {
                            if (event.hasUrls) {
                                dlg.converter.addFiles(event.urls)
                                event.accept()
                            }
                        }
                    }

                    SmallText {
                        anchors.centerIn: parent
                        visible: dlg.converter.items.length === 0
                        text: "Drop videos or sound files here"
                    }

                    ListView {
                        id: list
                        anchors.fill: parent
                        anchors.margins: 6
                        clip: true
                        spacing: 4
                        boundsBehavior: Flickable.StopAtBounds
                        // By number, so that the list keeps its place while the texts change
                        model: dlg.converter.items.length
                        ScrollBar.vertical: StudioScrollBar {}

                        delegate: Rectangle {
                            id: row
                            required property int index
                            readonly property var file: dlg.converter.items[row.index] || ({ state: "", name: "", details: "", text: "", progress: 0, id: 0, outputPath: "" })
                            width: list.width - 8
                            height: 62
                            radius: Theme.radiusControl
                            color: Theme.bgElevated

                            Rectangle {
                                visible: row.file.state === "working"
                                anchors.left: parent.left
                                anchors.bottom: parent.bottom
                                width: parent.width * row.file.progress
                                height: 2
                                color: Theme.accent
                            }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 6
                                spacing: 4

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 1
                                    Text {
                                        Layout.fillWidth: true
                                        text: row.file.name
                                        color: Theme.textPrimary
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.sizeBody
                                        elide: Text.ElideMiddle
                                    }
                                    SmallText { Layout.fillWidth: true; visible: text.length > 0; text: row.file.details }
                                    SmallText {
                                        Layout.fillWidth: true
                                        text: row.file.text
                                        color: row.file.state === "done" ? Theme.success
                                               : (row.file.state === "failed" ? Theme.warning : Theme.textPrimary)
                                    }
                                }
                                StudioIconButton {
                                    visible: row.file.state === "done" && dlg.workspace.sharing.canShare
                                    iconName: "export"
                                    tooltipText: "Share"
                                    onClicked: dlg.workspace.sharing.share(row.file.outputPath)
                                }
                                StudioIconButton {
                                    visible: row.file.state === "done"
                                    iconName: "folder"
                                    tooltipText: "Show in folder"
                                    onClicked: dlg.workspace.sharing.showInFolder(row.file.outputPath)
                                }
                                StudioIconButton {
                                    enabled: row.file.state !== "working"
                                    iconName: "close"
                                    tooltipText: "Remove from the list"
                                    onClicked: dlg.converter.removeItem(row.file.id)
                                }
                            }
                        }
                    }
                }
            }

            // Choices
            Flickable {
                id: choices
                Layout.preferredWidth: 350
                Layout.fillHeight: true
                contentHeight: choiceColumn.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: StudioScrollBar {}

                ColumnLayout {
                    id: choiceColumn
                    width: choices.width - 12
                    enabled: !dlg.converter.isConverting
                    opacity: enabled ? 1.0 : 0.5
                    spacing: 12

                    ExportOptionsPanel {
                        Layout.fillWidth: true
                        options: dlg.converter.options
                    }

                    ColumnLayout {
                        visible: dlg.converter.canKeepQuality
                        Layout.fillWidth: true
                        spacing: 2
                        StudioToggle {
                            Layout.fillWidth: true
                            label: "Only change the format"
                            checked: dlg.converter.keepQuality
                            onToggled: function(on) { dlg.converter.keepQuality = on }
                        }
                        SmallText {
                            Layout.fillWidth: true
                            text: "Fast and without any loss, where the file allows it. The choices above then only apply to the other files."
                            wrapMode: Text.WordWrap
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        SmallText { text: "Save to" }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            SmallText {
                                Layout.fillWidth: true
                                text: dlg.converter.outputFolder.length > 0 ? dlg.converter.outputFolder : "Next to each original"
                                color: Theme.textPrimary
                                elide: Text.ElideMiddle
                            }
                            StudioIconButton {
                                visible: dlg.converter.outputFolder.length > 0
                                iconName: "reset"
                                tooltipText: "Next to each original"
                                onClicked: dlg.converter.setOutputFolderUrl("")
                            }
                            StudioButton {
                                text: "Choose"
                                iconName: "folder"
                                onClicked: folderDialog.open()
                            }
                        }
                    }

                    SmallText {
                        readonly property string trouble: dlg.converter.options.problem
                        visible: text.length > 0
                        Layout.fillWidth: true
                        text: trouble.length > 0 ? trouble : dlg.converter.options.note
                        color: trouble.length > 0 ? Theme.warning : Theme.textSecondary
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            SmallText {
                Layout.fillWidth: true
                text: dlg.converter.message.length > 0 ? dlg.converter.message
                      : (dlg.converter.isConverting ? Math.round(dlg.converter.progress * 100) + "% of all files"
                                                    : "The originals stay as they are.")
            }
            StudioButton {
                visible: dlg.converter.isConverting
                text: "Stop"
                iconName: "close"
                danger: true
                controlHeight: 32
                onClicked: dlg.converter.cancel()
            }
            StudioButton {
                visible: !dlg.converter.isConverting
                enabled: dlg.converter.readyCount > 0
                text: dlg.converter.readyCount > 1 ? "Convert " + dlg.converter.readyCount + " files" : "Convert"
                iconName: "sync"
                primary: true
                controlHeight: 32
                onClicked: dlg.converter.start()
            }
        }
    }
}
