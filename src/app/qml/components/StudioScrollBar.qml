import QtQuick
import QtQuick.Controls
import CutPro.App

ScrollBar {
    id: bar
    policy: ScrollBar.AsNeeded
    implicitWidth: bar.orientation === Qt.Vertical ? 6 : 40
    implicitHeight: bar.orientation === Qt.Horizontal ? 6 : 40
    padding: 1

    contentItem: Rectangle {
        implicitWidth: bar.orientation === Qt.Vertical ? 4 : 24
        implicitHeight: bar.orientation === Qt.Horizontal ? 4 : 24
        radius: 2
        color: bar.pressed ? Theme.textSecondary : Theme.borderStrong
        opacity: (bar.active || bar.hovered || bar.pressed) ? 0.85 : 0.0

        Behavior on opacity { NumberAnimation { duration: 140 } }
    }

    background: Item {}
}
