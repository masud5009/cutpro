import QtQuick
import CutPro.App

// One line of category chips that scrolls sideways when they do not fit.
Flickable {
    id: root
    property var model: []
    property string current: "All"
    signal selected(string name)

    implicitHeight: 26
    contentWidth: row.implicitWidth
    contentHeight: height
    clip: true
    boundsBehavior: Flickable.StopAtBounds

    WheelHandler {
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: function(event) {
            var most = Math.max(0, root.contentWidth - root.width)
            var delta = event.angleDelta.x !== 0 ? event.angleDelta.x : event.angleDelta.y
            root.contentX = Math.max(0, Math.min(most, root.contentX - delta * 0.5))
            event.accepted = true
        }
    }

    Row {
        id: row
        spacing: 5

        Repeater {
            model: root.model
            delegate: Rectangle {
                id: chip
                required property string modelData
                readonly property bool isSel: root.current === chip.modelData

                width: chipText.implicitWidth + 18
                height: 24
                y: 1
                radius: 12
                color: chip.isSel ? Theme.accentSubtle : (chipHover.hovered ? Theme.bgHover : Theme.bgElevated)
                border.width: 1
                border.color: chip.isSel ? Theme.accent : Theme.borderSubtle

                HoverHandler { id: chipHover }
                Text {
                    id: chipText
                    anchors.centerIn: parent
                    text: chip.modelData
                    color: chip.isSel ? "#DBEAFE" : Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    font.weight: chip.isSel ? Font.DemiBold : Font.Medium
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        root.selected(chip.modelData)
                    }
                }
            }
        }
    }
}
