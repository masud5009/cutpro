import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Menu entry with its keyboard shortcut at the right edge.
MenuItem {
    id: item
    property string keys: ""

    implicitWidth: 222
    implicitHeight: 27
    leftPadding: 8
    rightPadding: 8

    contentItem: RowLayout {
        spacing: 10
        Text {
            Layout.fillWidth: true
            text: item.text
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
            color: !item.enabled ? Theme.textMuted : (item.highlighted ? Theme.textPrimary : Theme.textSecondary)
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        Text {
            visible: item.keys.length > 0
            text: item.keys
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            color: Theme.textMuted
            verticalAlignment: Text.AlignVCenter
        }
    }

    background: Rectangle {
        radius: 4
        color: item.highlighted && item.enabled ? Theme.bgHover : "transparent"
    }
}
