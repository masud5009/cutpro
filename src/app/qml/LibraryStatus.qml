import QtQuick
import QtQuick.Layouts
import CutPro.App

// What the library is making right now, with a bar and a way to stop it.
ColumnLayout {
    id: root
    required property var library

    visible: root.library.statusText.length > 0
    spacing: 4

    RowLayout {
        Layout.fillWidth: true
        spacing: 6
        Text {
            Layout.fillWidth: true
            text: root.library.statusText
            textFormat: Text.PlainText
            color: root.library.statusIsError ? Theme.warning : Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            wrapMode: Text.WordWrap
        }
        StudioIconButton {
            iconName: "close"
            buttonSize: 18
            iconSize: 10
            tooltipText: root.library.busy ? "Cancel" : "Dismiss"
            onClicked: root.library.busy ? root.library.cancel() : root.library.clearStatus()
        }
    }
    Rectangle {
        visible: root.library.busy
        Layout.fillWidth: true
        implicitHeight: 3
        radius: 1.5
        color: Theme.bgRecessed
        Rectangle {
            width: parent.width * Math.max(0.02, Math.min(1, root.library.progress))
            height: parent.height
            radius: parent.radius
            color: Theme.accent
        }
    }
}
