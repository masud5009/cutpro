import QtQuick
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Copies the project with all its files into one folder.
StudioDialog {
    id: dlg
    required property var workspace
    readonly property var files: dlg.workspace.files
    readonly property bool done: !dlg.files.collecting && dlg.files.collectedFile.length > 0

    width: 500
    iconName: "folder"
    title: "Collect project in one folder"
    subtitle: "Makes a copy of the project and every file it needs, to move it to another disk or computer."

    onAboutToShow: dlg.files.openCollect() // Work that is going on is shown as it is

    FolderDialog {
        id: folderDialog
        title: "Choose where the new folder goes"
        onAccepted: dlg.files.collect(selectedFolder)
    }

    component Line: Text {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeBody
        wrapMode: Text.WordWrap
    }

    StudioToggle {
        Layout.fillWidth: true
        enabled: !dlg.files.collecting
        label: "Only files that are on a timeline"
        checked: dlg.files.onlyUsed
        onToggled: function(on) { dlg.files.onlyUsed = on }
    }
    Line {
        text: dlg.files.collectSummary
        color: Theme.textPrimary
    }
    Line {
        visible: text.length > 0
        text: dlg.files.collectNote
    }
    Line {
        text: "Your project and the files it uses now stay as they are."
    }

    Rectangle {
        visible: dlg.files.collecting
        Layout.fillWidth: true
        implicitHeight: 6
        radius: 3
        color: Theme.bgRecessed
        Rectangle {
            width: parent.width * Math.max(0, Math.min(1, dlg.files.collectProgress))
            height: parent.height
            radius: 3
            color: Theme.accent
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        Line {
            text: dlg.files.collectMessage
            color: dlg.files.collectFailed ? Theme.warning : (dlg.done ? Theme.success : Theme.textSecondary)
        }
        StudioButton {
            visible: dlg.files.collecting
            danger: true
            text: "Stop"
            onClicked: dlg.files.stopCollect()
        }
        StudioButton {
            visible: dlg.done
            iconName: "folder"
            text: "Show in folder"
            onClicked: dlg.workspace.sharing.showInFolder(dlg.files.collectedFile)
        }
        StudioButton {
            visible: !dlg.files.collecting
            primary: !dlg.done
            text: dlg.done ? "Close" : "Choose folder and copy"
            onClicked: {
                if (dlg.done) dlg.close()
                else folderDialog.open()
            }
        }
    }
}
