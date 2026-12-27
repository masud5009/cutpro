import QtQuick
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Zero-API-key draft backup dialog: backs up to a detected cloud sync folder
// (Google Drive, MEGA, OneDrive, Dropbox, TeraBox) or any folder the user picks.
StudioDialog {
    id: dlg
    objectName: "backupDraftDialog"
    required property var workspace
    readonly property var files: dlg.workspace.files
    readonly property bool done: !dlg.files.collecting && dlg.files.collectedFile.length > 0

    // 0 = Draft Only (.cutpro), 1 = Full Backup (.cutpro + media & fonts)
    property int backupMode: 0
    property string selectedPath: ""

    width: 520
    iconName: "cloud-up"
    title: "Back Up Draft"
    subtitle: "Save a backup copy to Google Drive, MEGA, OneDrive, Dropbox, TeraBox, or any folder."

    onAboutToShow: {
        dlg.selectedPath = ""
        dlg.files.openCollect()
        dlg.files.scanCloudFolders()
    }

    Connections {
        target: dlg.files
        function onCloudFoldersChanged() {
            if (dlg.selectedPath.length === 0 && dlg.files.cloudFolders.length > 0) {
                dlg.selectedPath = String(dlg.files.cloudFolders[0].path || "")
            }
        }
    }

    FolderDialog {
        id: folderDialog
        title: "Choose Backup Folder"
        onAccepted: dlg.files.backupDraftToFolder(selectedFolder, dlg.backupMode === 1)
    }

    component HintLine: Text {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeBody
        wrapMode: Text.WordWrap
    }

    StudioSegmentedControl {
        Layout.fillWidth: true
        enabled: !dlg.files.collecting
        currentValue: dlg.backupMode
        items: [
            { label: "Draft Only (.cutpro)", value: 0 },
            { label: "Full Backup (+ Media)", value: 1 }
        ]
        onSelected: function(val) { dlg.backupMode = val }
    }

    HintLine {
        visible: dlg.backupMode === 0
        text: "Saves just the project file (fast and small). Needs media on this PC to reopen."
        color: Theme.textSecondary
    }

    ColumnLayout {
        Layout.fillWidth: true
        visible: dlg.backupMode === 1
        spacing: 6

        StudioToggle {
            Layout.fillWidth: true
            enabled: !dlg.files.collecting
            label: "Only files that are on a timeline"
            checked: dlg.files.onlyUsed
            onToggled: function(on) { dlg.files.onlyUsed = on }
        }

        HintLine {
            text: dlg.files.collectSummary
            color: Theme.textPrimary
        }

        HintLine {
            visible: text.length > 0
            text: dlg.files.collectNote
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: Theme.divider
    }

    RowLayout {
        Layout.fillWidth: true
        Text {
            text: "Cloud Sync Folders"
            color: Theme.textPrimary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            font.weight: Font.DemiBold
            Layout.fillWidth: true
        }
        StudioButton {
            controlHeight: 24
            fontPixelSize: Theme.sizeMicro
            iconName: "folder"
            iconSize: 11
            text: "Choose Folder..."
            enabled: !dlg.files.collecting
            onClicked: folderDialog.open()
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: 6
        visible: dlg.files.cloudFolders.length > 0

        Repeater {
            model: dlg.files.cloudFolders

            delegate: Rectangle {
                id: cloudRow
                required property var modelData
                readonly property string folderPath: String(modelData.path || "")
                readonly property bool isSel: dlg.selectedPath === folderPath

                Layout.fillWidth: true
                implicitHeight: 44
                radius: Theme.radiusControl
                color: cloudRow.isSel
                       ? Theme.accentSubtle
                       : (cloudHov.hovered ? Theme.bgHover : Theme.bgElevated)
                border.width: cloudRow.isSel ? 1.5 : 1
                border.color: cloudRow.isSel ? Theme.accent : Theme.borderSubtle

                HoverHandler { id: cloudHov }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    enabled: !dlg.files.collecting
                    onClicked: dlg.selectedPath = cloudRow.folderPath
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: 10

                    StudioIcon {
                        name: "folder"
                        size: 16
                        iconColor: cloudRow.isSel ? Theme.accent : Theme.textSecondary
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1

                        Text {
                            text: String(cloudRow.modelData.provider || "")
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                            font.weight: Font.DemiBold
                        }

                        Text {
                            Layout.fillWidth: true
                            text: cloudRow.folderPath
                            textFormat: Text.PlainText
                            color: Theme.textMuted
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeMicro
                            elide: Text.ElideMiddle
                        }
                    }

                    StudioIcon {
                        visible: cloudRow.isSel
                        name: "check"
                        size: 14
                        iconColor: Theme.accent
                    }
                }
            }
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: 46
        visible: dlg.files.cloudFolders.length === 0
        radius: Theme.radiusControl
        color: Theme.bgRecessed
        border.color: Theme.borderSubtle
        border.width: 1

        Text {
            anchors.centerIn: parent
            text: dlg.files.scanningCloudFolders
                  ? "Looking for cloud folders..."
                  : "No cloud sync folder found. Pick any folder to save."
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
        }
    }

    HintLine {
        text: "Backups go into a \"CutPro Backups\" subfolder. For TeraBox web, save to any folder and click Show in folder."
        color: Theme.textMuted
        font.pixelSize: Theme.sizeMicro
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

        HintLine {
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
            objectName: "backupDraftPrimaryBtn"
            visible: !dlg.files.collecting
            primary: !dlg.done
            text: dlg.done
                  ? "Close"
                  : (dlg.selectedPath.length > 0 ? "Back Up Now" : "Choose Folder...")
            onClicked: {
                if (dlg.done) {
                    dlg.close()
                } else if (dlg.selectedPath.length > 0) {
                    dlg.files.backupDraftToPath(dlg.selectedPath, dlg.backupMode === 1)
                } else {
                    folderDialog.open()
                }
            }
        }
    }
}
