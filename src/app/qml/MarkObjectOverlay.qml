import QtQuick
import QtQuick.Layouts
import CutPro.App

// The box over the preview that marks an object. Covers exactly the canvas.
Item {
    id: overlay
    required property var workspace
    readonly property var tools: overlay.workspace.videoTools
    readonly property rect box: overlay.tools.markBox

    function place(x, y, w, h) {
        overlay.tools.markBox = Qt.rect(x / overlay.width, y / overlay.height, w / overlay.width, h / overlay.height)
    }

    // Everything outside the box is dimmed. Dragging there draws a new box.
    Repeater {
        model: 4
        delegate: Rectangle {
            required property int index
            color: "#80000000"
            x: index === 3 ? frame.x + frame.width : 0
            y: index === 0 ? 0 : (index === 1 ? frame.y + frame.height : frame.y)
            width: index < 2 ? overlay.width : (index === 2 ? frame.x : overlay.width - x)
            height: index === 0 ? frame.y : (index === 1 ? overlay.height - y : frame.height)
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.CrossCursor
        property real startX: 0
        property real startY: 0
        property bool dragged: false
        onPressed: function(mouse) { startX = mouse.x; startY = mouse.y; dragged = false }
        onPositionChanged: function(mouse) {
            var mx = Math.max(0, Math.min(width, mouse.x))
            var my = Math.max(0, Math.min(height, mouse.y))
            if (Math.abs(mx - startX) < 6 && Math.abs(my - startY) < 6) return
            dragged = true
            overlay.place(Math.min(startX, mx), Math.min(startY, my), Math.abs(mx - startX), Math.abs(my - startY))
        }
        onReleased: {
            if (dragged && overlay.tools.marking === 3) {
                overlay.tools.commitObjectBoxMark()
            }
            dragged = false
        }
    }

    Rectangle {
        id: frame
        x: overlay.box.x * overlay.width
        y: overlay.box.y * overlay.height
        width: overlay.box.width * overlay.width
        height: overlay.box.height * overlay.height
        color: "transparent"
        border.color: overlay.tools.marking === 3 ? Theme.danger : Theme.accent
        border.width: 2

        MouseArea {
            anchors.fill: parent
            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.SizeAllCursor
            property real grabX: 0
            property real grabY: 0
            property bool movedBox: false
            onPressed: function(mouse) { grabX = mouse.x; grabY = mouse.y; movedBox = false }
            onPositionChanged: function(mouse) {
                movedBox = true
                overlay.place(frame.x + mouse.x - grabX, frame.y + mouse.y - grabY, frame.width, frame.height)
            }
            onReleased: {
                if (movedBox && overlay.tools.marking === 3) {
                    overlay.tools.commitObjectBoxMark()
                }
                movedBox = false
            }
        }

        Repeater {
            model: 4 // Top left, top right, bottom right, bottom left
            delegate: Rectangle {
                id: corner
                required property int index
                readonly property bool atRight: index === 1 || index === 2
                readonly property bool atBottom: index >= 2
                width: 12
                height: 12
                radius: 6
                x: (atRight ? frame.width : 0) - 6
                y: (atBottom ? frame.height : 0) - 6
                color: "#FFFFFF"
                border.color: overlay.tools.marking === 3 ? Theme.danger : Theme.accent
                border.width: 1.5

                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -6
                    cursorShape: corner.atRight === corner.atBottom ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
                    property bool resizedBox: false
                    onPressed: resizedBox = false
                    onPositionChanged: function(mouse) {
                        var p = mapToItem(overlay, mouse.x, mouse.y)
                        var smallest = 14
                        var left = frame.x, top = frame.y
                        var right = frame.x + frame.width, bottom = frame.y + frame.height
                        if (corner.atRight) right = Math.min(overlay.width, Math.max(left + smallest, p.x))
                        else left = Math.max(0, Math.min(right - smallest, p.x))
                        if (corner.atBottom) bottom = Math.min(overlay.height, Math.max(top + smallest, p.y))
                        else top = Math.max(0, Math.min(bottom - smallest, p.y))
                        resizedBox = true
                        overlay.place(left, top, right - left, bottom - top)
                    }
                    onReleased: {
                        if (resizedBox && overlay.tools.marking === 3) {
                            overlay.tools.commitObjectBoxMark()
                        }
                        resizedBox = false
                    }
                }
            }
        }
    }

    // At the top, or at the bottom when the box is up there
    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        y: overlay.box.y * overlay.height < height + 16 && (overlay.box.y + overlay.box.height) * overlay.height < overlay.height - height - 16
           ? overlay.height - height - 8 : 8
        width: buttons.implicitWidth + 16
        height: buttons.implicitHeight + 8
        radius: Theme.radiusControl
        color: "#EB12151C"
        border.color: overlay.tools.marking === 3 ? Theme.danger : Theme.accent

        // Clicks between the buttons do not reach the box
        MouseArea { anchors.fill: parent }

        RowLayout {
            id: buttons
            anchors.centerIn: parent
            spacing: 6

            StudioButton {
                visible: overlay.tools.marking !== 3
                controlHeight: 22
                fontPixelSize: Theme.sizeMicro
                iconName: "search"
                iconSize: 11
                enabled: !overlay.tools.busy
                text: "Find Face"
                onClicked: overlay.tools.findFace()
            }
            StudioButton {
                visible: overlay.tools.marking === 3
                controlHeight: 22
                fontPixelSize: Theme.sizeMicro
                iconName: "brush"
                iconSize: 11
                enabled: !overlay.tools.busy
                text: "Brush"
                onClicked: overlay.tools.objectMarkTool = 1
            }
            StudioButton {
                visible: overlay.tools.marking === 3
                controlHeight: 22
                fontPixelSize: Theme.sizeMicro
                iconName: "target"
                iconSize: 11
                enabled: !overlay.tools.busy
                text: "Follow"
                onClicked: overlay.tools.followObjectMarks()
            }
            StudioButton {
                visible: overlay.tools.marking === 3
                controlHeight: 22
                fontPixelSize: Theme.sizeMicro
                iconName: "play"
                iconSize: 11
                enabled: !overlay.tools.busy
                text: "Preview"
                onClicked: overlay.tools.previewObjectRemoval(1.5)
            }
            StudioButton {
                controlHeight: 22
                fontPixelSize: Theme.sizeMicro
                primary: true
                enabled: !overlay.tools.busy
                text: overlay.tools.marking === 3 ? "Remove" : "Start"
                onClicked: overlay.tools.startMarked()
            }
            StudioIconButton {
                iconName: "close"
                buttonSize: 20
                iconSize: 11
                tooltipText: overlay.tools.marking === 3 ? "Done" : "Cancel"
                onClicked: overlay.tools.cancelMarking()
            }
        }
    }
}
