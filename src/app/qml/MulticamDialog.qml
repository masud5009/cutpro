import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Picks the recordings of one event and how to line them up.
StudioDialog {
    id: dlg
    required property var workspace
    readonly property var cam: dlg.workspace.multicam

    title: "Multi-Camera Clip"
    subtitle: "Choose two or more videos of the same event, and a sound recording if you have one."
    iconName: "multicam"
    width: 560

    Connections {
        target: dlg.cam
        function onCreated() {
            if (!dlg.cam.statusIsError) dlg.close()
        }
    }

    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 250
        radius: Theme.radiusCard
        color: Theme.bgRecessed
        border.color: Theme.borderSubtle
        border.width: 1

        Text {
            anchors.centerIn: parent
            visible: list.count === 0
            text: "Import the recordings into the project first."
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
        }

        ListView {
            id: list
            anchors.fill: parent
            anchors.margins: 6
            clip: true
            spacing: 4
            model: dlg.cam.recordings
            enabled: !dlg.cam.busy
            // The list is made anew with every change; stay where it was
            property double keptY: 0
            onMovementEnded: keptY = contentY
            onModelChanged: contentY = Math.min(keptY, Math.max(0, contentHeight - height))
            ScrollBar.vertical: StudioScrollBar {}

            delegate: Rectangle {
                id: row
                required property var modelData
                readonly property bool isChosen: Boolean(row.modelData.isChosen)
                readonly property bool isSound: dlg.cam.soundSourceId === String(row.modelData.id)

                width: list.width - 10
                height: 44
                radius: Theme.radiusControl
                color: row.isChosen ? Theme.accentSubtle : (rowHover.hovered ? Theme.bgHover : Theme.bgElevated)
                border.width: 1
                border.color: row.isChosen ? Theme.accentBorder : Theme.borderSubtle
                HoverHandler { id: rowHover }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        dlg.cam.choose(row.modelData.id, !row.isChosen)
                    }
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 4
                    anchors.rightMargin: 8
                    spacing: 10

                    Rectangle {
                        Layout.preferredWidth: 62
                        Layout.fillHeight: true
                        radius: 4
                        color: Theme.bgCanvas
                        clip: true
                        Image {
                            anchors.fill: parent
                            source: String(row.modelData.thumbnailUrl)
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                        }
                        StudioIcon {
                            anchors.centerIn: parent
                            visible: String(row.modelData.thumbnailUrl).length === 0
                            name: row.modelData.isCamera ? "camera" : "microphone"
                            size: 14
                            iconColor: Theme.textMuted
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        Text {
                            Layout.fillWidth: true
                            text: String(row.modelData.name)
                            textFormat: Text.PlainText
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                            elide: Text.ElideMiddle
                        }
                        Text {
                            text: (row.modelData.isCamera ? "Camera" : "Sound recording") + "  /  " +
                                  row.modelData.durationText + (row.modelData.hasSound ? "" : "  /  no sound")
                            color: Theme.textMuted
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeMicro
                        }
                    }
                    StudioButton {
                        visible: row.isChosen && Boolean(row.modelData.hasSound)
                        controlHeight: 22
                        fontPixelSize: Theme.sizeMicro
                        iconName: "volume"
                        iconSize: 11
                        activeState: row.isSound
                        text: row.isSound ? "Plays this sound" : "Use this sound"
                        onClicked: dlg.cam.soundSourceId = row.modelData.id
                    }
                    StudioToggle {
                        checked: row.isChosen
                        onToggled: function(on) { dlg.cam.choose(row.modelData.id, on) }
                    }
                }
            }
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: 6
        Text {
            text: "LINE UP"
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            font.weight: Font.Bold
            font.letterSpacing: 0.7
        }
        StudioSegmentedControl {
            Layout.fillWidth: true
            enabled: !dlg.cam.busy
            currentValue: dlg.cam.syncMode
            items: dlg.cam.canUseTimeline
                   ? [{ label: "By their sound", value: 0 }, { label: "Same start", value: 1 }, { label: "As on the timeline", value: 2 }]
                   : [{ label: "By their sound", value: 0 }, { label: "Same start", value: 1 }]
            onSelected: function(value) { dlg.cam.syncMode = value }
        }
        Text {
            Layout.fillWidth: true
            text: dlg.cam.syncMode === 0
                  ? "Finds the moment when every microphone hears the same thing. The cameras can start and stop at any time."
                  : (dlg.cam.syncMode === 1
                     ? "For recordings that were all started together."
                     : "Keeps the way you placed the selected clips against each other.")
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            wrapMode: Text.WordWrap
        }
    }

    Text {
        Layout.fillWidth: true
        visible: dlg.cam.statusText.length > 0
        text: dlg.cam.statusText
        textFormat: Text.PlainText
        color: dlg.cam.statusIsError ? Theme.warning : Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        Text {
            Layout.fillWidth: true
            text: dlg.cam.replacesClips ? "Takes the place of the selected clips" : "Goes to the playhead"
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            elide: Text.ElideRight
        }
        StudioButton {
            text: dlg.cam.busy ? "Stop" : "Cancel"
            controlHeight: 30
            onClicked: {
                if (dlg.cam.busy) dlg.cam.cancel()
                else dlg.close()
            }
        }
        StudioButton {
            primary: true
            text: dlg.cam.busy ? "Working..." : "Create"
            iconName: "check"
            controlHeight: 30
            enabled: dlg.cam.canCreate
            onClicked: dlg.cam.create()
        }
    }
}
