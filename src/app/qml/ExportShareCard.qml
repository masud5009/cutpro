pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import CutPro.App

// What can be done with a finished file.
Rectangle {
    id: card
    required property var sharing // ShareController
    required property string filePath

    implicitHeight: column.implicitHeight + 20
    radius: Theme.radiusCard
    color: Theme.bgPanel
    border.color: Theme.borderSubtle
    border.width: 1

    ColumnLayout {
        id: column
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        Flow {
            Layout.fillWidth: true
            spacing: 6

            StudioButton {
                visible: card.sharing.canShare
                text: "Share with an app..."
                primary: true
                onClicked: card.sharing.share(card.filePath)
            }
            StudioButton {
                text: "Show in folder"
                iconName: "folder"
                onClicked: card.sharing.showInFolder(card.filePath)
            }
            StudioButton {
                text: "Copy file"
                iconName: "copy"
                onClicked: card.sharing.copyFile(card.filePath)
            }
        }

        Text {
            Layout.fillWidth: true
            text: "Post it. Opens the website in your browser, where you sign in and add the file."
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            wrapMode: Text.WordWrap
        }

        Flow {
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: card.sharing.platforms
                delegate: StudioButton {
                    required property var modelData
                    text: modelData.name
                    controlHeight: 26
                    onClicked: card.sharing.openPlatform(modelData.id, card.filePath)
                }
            }
        }

        Text {
            visible: text.length > 0
            Layout.fillWidth: true
            text: card.sharing.message
            color: Theme.textPrimary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            wrapMode: Text.WordWrap
        }
    }
}
