import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Sleek 28x16 pill toggle switch replacing heavy default OS checkboxes.
Item {
    id: root
    property string label: ""
    property bool checked: false
    signal toggled(bool isChecked)

    implicitHeight: 22
    implicitWidth: row.implicitWidth
    Accessible.role: Accessible.CheckBox
    Accessible.name: root.label
    Accessible.checked: root.checked
    Accessible.onPressAction: if (root.enabled) root.toggled(!root.checked)

    RowLayout {
        id: row
        anchors.fill: parent
        spacing: 8

        Text {
            visible: root.label.length > 0
            text: root.label
            color: root.enabled ? Theme.textSecondary : Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
            Layout.fillWidth: true
            elide: Text.ElideRight
        }

        Rectangle {
            id: track
            width: 28
            height: 16
            radius: 8
            color: !root.enabled
                   ? Theme.bgRecessed
                   : (root.checked ? Theme.accent : Theme.bgElevated)
            border.width: 1
            border.color: root.checked ? Theme.accent : Theme.borderStrong

            Behavior on color { ColorAnimation { duration: 110 } }

            Rectangle {
                width: 12
                height: 12
                radius: 6
                y: 2
                x: root.checked ? 14 : 2
                color: root.enabled ? "#FFFFFF" : Theme.textMuted

                Behavior on x { NumberAnimation { duration: 110; easing.type: Easing.OutQuad } }
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        enabled: root.enabled
        cursorShape: Qt.PointingHandCursor
        onClicked: function(mouse) {
            void(mouse)
            root.toggled(!root.checked)
        }
    }
}
