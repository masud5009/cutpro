import QtQuick
import QtQuick.Layouts
import CutPro.App

Rectangle {
    id: badge
    required property string text
    property string iconName: ""
    property color pillColor: Theme.bgElevated
    property color pillBorder: Theme.borderSubtle
    property color labelColor: Theme.textSecondary
    property bool mono: false

    radius: Theme.radiusBadge
    color: badge.pillColor
    border.width: 1
    border.color: badge.pillBorder
    implicitHeight: 18
    implicitWidth: row.implicitWidth + 10

    RowLayout {
        id: row
        anchors.centerIn: parent
        spacing: 3

        StudioIcon {
            visible: badge.iconName.length > 0
            name: badge.iconName
            size: 10
            iconColor: badge.labelColor
        }

        Text {
            text: badge.text
            color: badge.labelColor
            font.family: badge.mono ? Theme.fontMono : Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            font.weight: Font.DemiBold
        }
    }
}
