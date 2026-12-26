import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Marker flags on the ruler, with a thin line through the tracks and a small editor.
Item {
    id: lane
    required property var workspace
    required property double pps
    property double startInsetPx: 0.0
    required property int rulerHeight
    // Visible part, to leave out flags that are far away
    required property double viewX
    required property double viewWidth
    readonly property var markers: lane.workspace.markers

    function edit(id) {
        var all = lane.markers.markers
        for (var i = 0; i < all.length; ++i) {
            if (all[i].id === id) {
                editor.show(all[i])
                return
            }
        }
    }

    Repeater {
        model: lane.markers.markers
        delegate: Item {
            id: flag
            required property var modelData
            property double dragSeconds: -1.0
            readonly property double at: flag.dragSeconds >= 0 ? flag.dragSeconds : Number(flag.modelData.seconds)
            readonly property string name: String(flag.modelData.name)

            x: Math.round(lane.startInsetPx + flag.at * lane.pps)
            width: 1
            height: lane.height
            visible: flag.x > lane.viewX - 200 && flag.x < lane.viewX + lane.viewWidth + 20

            Rectangle {
                y: lane.rulerHeight
                width: 1
                height: Math.max(0, flag.height - lane.rulerHeight)
                color: flag.modelData.color
                opacity: 0.35
            }
            Rectangle {
                id: body
                x: -5
                y: lane.rulerHeight - 13
                width: flag.name.length > 0 ? Math.min(110, nameText.implicitWidth + 9) : 10
                height: 12
                radius: 2
                color: flag.modelData.color
                border.width: area.containsMouse || area.pressed ? 1 : 0
                border.color: "#FFFFFF"

                Text {
                    id: nameText
                    anchors.fill: parent
                    anchors.leftMargin: 5
                    anchors.rightMargin: 3
                    visible: flag.name.length > 0
                    text: flag.name
                    textFormat: Text.PlainText
                    color: "#0B0D11"
                    font.family: Theme.fontUi
                    font.pixelSize: 9
                    font.weight: Font.DemiBold
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
                MouseArea {
                    id: area
                    anchors.fill: parent
                    anchors.margins: -2
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    preventStealing: true
                    cursorShape: Qt.PointingHandCursor
                    property double pressX: 0
                    property bool moved: false

                    onPressed: function(mouse) {
                        pressX = area.mapToItem(lane, mouse.x, 0).x
                        moved = false
                    }
                    onPositionChanged: function(mouse) {
                        if (!pressed || (mouse.buttons & Qt.LeftButton) === 0) return
                        var x = area.mapToItem(lane, mouse.x, 0).x
                        if (!moved && Math.abs(x - pressX) < 4) return
                        moved = true
                        flag.dragSeconds = lane.workspace.timeline.previewSnapSeconds(
                            Math.max(0.0, Number(flag.modelData.seconds) + (x - pressX) / lane.pps), "", 8.0)
                    }
                    onReleased: function(mouse) {
                        lane.workspace.timeline.clearSnapGuide()
                        if (moved) {
                            var target = flag.dragSeconds
                            var id = String(flag.modelData.id)
                            flag.dragSeconds = -1.0
                            lane.markers.move(id, target)
                        } else if (mouse.button === Qt.RightButton) {
                            lane.edit(String(flag.modelData.id))
                        } else {
                            lane.workspace.playback.seekSeconds(Number(flag.modelData.seconds))
                        }
                    }
                    onDoubleClicked: lane.edit(String(flag.modelData.id))
                    onCanceled: {
                        flag.dragSeconds = -1.0
                        lane.workspace.timeline.clearSnapGuide()
                    }

                    ToolTip.visible: area.containsMouse && !area.pressed && !editor.visible
                    ToolTip.delay: 400
                    ToolTip.text: (flag.name.length > 0 ? flag.name : "Marker") +
                                  (String(flag.modelData.note).length > 0 ? "\n" + flag.modelData.note : "") +
                                  "\nDouble-click to edit, drag to move"
                }
            }
        }
    }

    Popup {
        id: editor
        property string markerId: ""
        property int colorIndex: 0
        property bool deleted: false

        function show(marker) {
            editor.markerId = String(marker.id)
            editor.colorIndex = Number(marker.colorIndex)
            editor.deleted = false
            nameField.text = String(marker.name)
            noteField.text = String(marker.note)
            editor.x = Math.max(lane.viewX + 4, Math.min(lane.viewX + lane.viewWidth - editor.width - 4,
                                                         lane.startInsetPx + Number(marker.seconds) * lane.pps + 10))
            editor.y = lane.rulerHeight + 4
            editor.open()
            nameField.forceActiveFocus()
            nameField.selectAll()
        }

        width: 252
        padding: 12
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onClosed: {
            if (!editor.deleted) lane.markers.edit(editor.markerId, nameField.text, noteField.text, editor.colorIndex)
        }

        background: Rectangle {
            radius: Theme.radiusCard
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 8
            StudioTextField {
                id: nameField
                Layout.fillWidth: true
                maximumLength: 120
                placeholderText: "Marker name"
                onAccepted: editor.close()
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 58
                TextArea {
                    id: noteField
                    placeholderText: "Note"
                    placeholderTextColor: Theme.textMuted
                    wrapMode: TextArea.Wrap
                    selectByMouse: true
                    color: Theme.textPrimary
                    selectionColor: Theme.accent
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeBody
                    background: Rectangle {
                        radius: Theme.radiusControl
                        color: Theme.bgRecessed
                        border.color: noteField.activeFocus ? Theme.borderFocus : Theme.borderSubtle
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: lane.markers.colors
                    delegate: Rectangle {
                        id: swatch
                        required property int index
                        required property string modelData
                        implicitWidth: 18
                        implicitHeight: 18
                        radius: 9
                        color: swatch.modelData
                        border.width: editor.colorIndex === swatch.index ? 2 : 0
                        border.color: "#FFFFFF"
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: function(mouse) {
                                void(mouse)
                                editor.colorIndex = swatch.index
                            }
                        }
                    }
                }
                Item { Layout.fillWidth: true }
                StudioIconButton {
                    iconName: "trash"
                    buttonSize: 24
                    iconSize: 13
                    tooltipText: "Delete marker"
                    onClicked: {
                        editor.deleted = true
                        lane.markers.remove(editor.markerId)
                        editor.close()
                    }
                }
            }
        }
    }
}
