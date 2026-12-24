import QtQuick
import QtQuick.Layouts
import CutPro.App

// Lies over the double picture of the stage: the cameras at the left, the program at the right.
Item {
    id: view
    required property var workspace
    readonly property var cam: view.workspace.multicam
    readonly property double paneWidth: Math.max(2, Math.floor(view.width * 0.5) - 1)

    component Pill: Rectangle {
        property alias text: pillText.text
        property bool strong: false
        implicitWidth: Math.min(pillText.implicitWidth, 150) + 12
        implicitHeight: 18
        radius: Theme.radiusBadge
        color: strong ? Theme.accent : "#D912151C"
        Text {
            id: pillText
            anchors.centerIn: parent
            width: Math.min(implicitWidth, 150)
            textFormat: Text.PlainText
            color: "#FFFFFF"
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }
    }

    Item {
        id: grid
        width: view.paneWidth
        height: view.height

        Rectangle {
            anchors.fill: parent
            visible: !view.cam.isOnClip
            color: Theme.bgCanvas
            Text {
                anchors.centerIn: parent
                width: parent.width - 40
                text: "Move the playhead onto a multi-camera clip to see its cameras"
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: Theme.textMuted
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeBody
            }
        }

        Repeater {
            model: view.cam.isOnClip ? view.cam.cameras : []
            delegate: Rectangle {
                id: cell
                required property var modelData
                readonly property bool isCurrent: Boolean(cell.modelData.isCurrent)
                readonly property bool isCovered: Boolean(cell.modelData.covered)

                x: Math.round(Number(cell.modelData.x) * grid.width)
                y: Math.round(Number(cell.modelData.y) * grid.height)
                width: Math.round(Number(cell.modelData.size) * grid.width)
                height: Math.round(Number(cell.modelData.size) * grid.height)
                color: cell.isCovered ? "transparent" : Theme.bgRecessed
                border.width: cell.isCurrent ? 2 : (area.containsMouse && cell.isCovered ? 1 : 0)
                border.color: cell.isCurrent ? Theme.accent : Theme.textSecondary

                Text {
                    anchors.centerIn: parent
                    visible: !cell.isCovered
                    text: "Not recording"
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                }
                MouseArea {
                    id: area
                    anchors.fill: parent
                    hoverEnabled: true
                    enabled: cell.isCovered
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        if ((mouse.modifiers & Qt.ControlModifier) !== 0) view.cam.changeTo(cell.modelData.number)
                        else view.cam.cutTo(cell.modelData.number)
                    }
                }
                Pill {
                    x: 5
                    y: 5
                    strong: cell.isCurrent
                    text: cell.modelData.number + "  " + cell.modelData.name
                }
                Row {
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: 4
                    visible: cellHover.hovered
                    spacing: 2
                    StudioIconButton {
                        iconName: "step-back"
                        buttonSize: 20
                        iconSize: 11
                        subtle: false
                        tooltipText: "Show this camera one frame earlier"
                        onClicked: view.cam.nudge(cell.modelData.number, -1)
                    }
                    StudioIconButton {
                        iconName: "step-forward"
                        buttonSize: 20
                        iconSize: 11
                        subtle: false
                        tooltipText: "Show this camera one frame later"
                        onClicked: view.cam.nudge(cell.modelData.number, 1)
                    }
                }
                HoverHandler { id: cellHover }
            }
        }
    }

    Rectangle {
        x: view.paneWidth
        width: 2
        height: view.height
        color: Theme.borderStrong
    }

    Pill {
        x: view.paneWidth + 10
        y: 8
        text: "PROGRAM"
    }

    Rectangle {
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 8
        radius: Theme.radiusControl
        color: "#EB12151C"
        border.color: Theme.borderStrong
        implicitWidth: barRow.implicitWidth + 16
        implicitHeight: 28

        RowLayout {
            id: barRow
            anchors.centerIn: parent
            spacing: 10
            StudioToggle {
                label: "Sound follows"
                checked: view.cam.soundFollows
                onToggled: function(on) { view.cam.soundFollows = on }
            }
            StudioIconButton {
                iconName: "close"
                buttonSize: 20
                iconSize: 11
                tooltipText: "Close the camera view"
                onClicked: view.cam.viewOpen = false
            }
        }
    }
}
