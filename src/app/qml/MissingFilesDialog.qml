pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Files of the project that are not where they were, and the ways to find them again.
StudioDialog {
    id: dlg
    required property var workspace
    readonly property var files: dlg.workspace.files

    width: 620
    iconName: dlg.files.missingCount > 0 ? "warning" : "check"
    title: dlg.files.missingCount === 0 ? "No files are missing"
           : (dlg.files.missingCount === 1 ? "1 file is missing" : dlg.files.missingCount + " files are missing")
    subtitle: dlg.files.missingCount > 0 ? "Moved, renamed or deleted, or the disk is not connected."
                                         : "Every file of this project is where it should be."

    onAboutToShow: {
        dlg.files.clearMessage()
        dlg.files.check()
    }
    onClosed: dlg.files.stopSearch()

    FolderDialog {
        id: folderDialog
        title: "Choose the folder to search"
        onAccepted: dlg.files.searchFolder(selectedFolder)
    }
    FileDialog {
        id: fileDialog
        property string missingPath: ""
        title: "Choose the file to use"
        nameFilters: ["All files (*)"]
        onAccepted: dlg.files.chooseFile(fileDialog.missingPath, selectedFile)
    }

    component Line: Text {
        textFormat: Text.PlainText
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        elide: Text.ElideMiddle
    }

    ListView {
        id: list
        visible: dlg.files.missingCount > 0
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(320, contentHeight)
        clip: true
        spacing: 4
        boundsBehavior: Flickable.StopAtBounds
        model: dlg.files.missing
        ScrollBar.vertical: StudioScrollBar {}

        delegate: Rectangle {
            id: row
            required property var modelData
            width: list.width - 10
            height: 50
            radius: Theme.radiusControl
            color: Theme.bgElevated
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 8
                spacing: 8
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Line {
                        Layout.fillWidth: true
                        text: row.modelData.name
                        color: Theme.textPrimary
                        font.pixelSize: Theme.sizeBody
                    }
                    Line {
                        Layout.fillWidth: true
                        text: (row.modelData.isMedia ? "" : row.modelData.kind + "  /  ") + row.modelData.folder
                    }
                }
                StudioButton {
                    enabled: !dlg.files.searching
                    text: "Choose file"
                    onClicked: {
                        fileDialog.missingPath = row.modelData.path
                        fileDialog.open()
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        Line {
            Layout.fillWidth: true
            text: dlg.files.message.length > 0 ? dlg.files.message
                  : (dlg.files.missingCount > 0 ? "Search a folder to find all of them at once." : "")
            color: dlg.files.messageIsError ? Theme.warning : Theme.textSecondary
            wrapMode: Text.WordWrap
            elide: Text.ElideNone
        }
        StudioButton {
            visible: dlg.files.searching
            text: "Stop"
            onClicked: dlg.files.stopSearch()
        }
        StudioButton {
            visible: !dlg.files.searching && dlg.files.missingCount > 0
            primary: true
            iconName: "search"
            text: "Search a folder"
            onClicked: folderDialog.open()
        }
        StudioButton {
            visible: dlg.files.missingCount === 0
            text: "Close"
            onClicked: dlg.close()
        }
    }
}
