import QtQuick
import QtQuick.Layouts
import CutPro.App

// Under the source picture: its own ruler with the marked part, and the buttons that use it
Rectangle {
    id: bar
    required property var workspace
    readonly property var source: bar.workspace.source
    readonly property double length: Math.max(0.001, bar.source.lengthSeconds)

    function withKeys(text, actionId) {
        var keys = bar.workspace.shortcuts.labels[actionId]
        return keys ? text + " (" + keys + ")" : text
    }

    implicitHeight: 72
    color: Theme.bgPanel

    Rectangle {
        width: parent.width
        height: 1
        color: Theme.borderSubtle
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.sp12
        anchors.rightMargin: Theme.sp12
        anchors.topMargin: 7
        anchors.bottomMargin: 5
        spacing: 5

        Rectangle {
            id: track
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Theme.radiusBadge
            color: Theme.bgRecessed
            border.color: Theme.borderSubtle
            clip: true

            // The part that is used
            Rectangle {
                x: bar.source.fromSeconds / bar.length * track.width
                width: Math.max(2, (bar.source.toSeconds - bar.source.fromSeconds) / bar.length * track.width)
                height: parent.height
                color: Theme.accentSubtle
            }

            Canvas {
                id: wave
                anchors.fill: parent
                anchors.margins: 2
                readonly property var peaks: bar.source.waveform
                onPeaksChanged: wave.requestPaint()
                onWidthChanged: wave.requestPaint()
                onHeightChanged: wave.requestPaint()
                onPaint: {
                    var ctx = wave.getContext("2d")
                    ctx.reset()
                    var count = wave.peaks.length
                    if (count === 0) return
                    ctx.fillStyle = "#665EEAD4"
                    var step = wave.width / count
                    for (var i = 0; i < count; ++i) {
                        var h = Math.max(1, wave.peaks[i] * wave.height)
                        ctx.fillRect(i * step, (wave.height - h) / 2, Math.max(1, step - 1), h)
                    }
                }
            }

            Repeater {
                model: [
                    { set: bar.source.hasIn, at: bar.source.fromSeconds, isIn: true },
                    { set: bar.source.hasOut, at: bar.source.toSeconds, isIn: false }
                ]
                delegate: Item {
                    id: mark
                    required property var modelData
                    visible: Boolean(mark.modelData.set)
                    x: Number(mark.modelData.at) / bar.length * track.width - (mark.modelData.isIn ? 0 : width)
                    width: 6
                    height: track.height
                    Rectangle {
                        x: mark.modelData.isIn ? 0 : parent.width - width
                        width: 2
                        height: parent.height
                        color: Theme.accent
                    }
                    Rectangle { width: parent.width; height: 2; color: Theme.accent }
                    Rectangle { y: parent.height - 2; width: parent.width; height: 2; color: Theme.accent }
                }
            }

            Rectangle {
                x: Math.min(track.width - 2, Math.round(bar.workspace.playback.sourceSeconds / bar.length * track.width))
                width: 2
                height: parent.height
                color: Theme.playhead
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                function go(x) {
                    bar.source.seek(Math.max(0, Math.min(1, x / track.width)) * bar.length)
                }
                onPressed: function(mouse) { go(mouse.x) }
                onPositionChanged: function(mouse) { go(mouse.x) }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 26
            Layout.maximumHeight: 26
            spacing: 3

            StudioIconButton {
                iconName: "mark-in"
                buttonSize: 26
                iconSize: 14
                activeState: bar.source.hasIn
                enabled: bar.workspace.playback.sourceActive
                tooltipText: bar.withKeys("Start the part here", "source.markIn")
                onClicked: bar.source.markIn()
            }
            StudioIconButton {
                iconName: "mark-out"
                buttonSize: 26
                iconSize: 14
                activeState: bar.source.hasOut
                enabled: bar.workspace.playback.sourceActive
                tooltipText: bar.withKeys("End the part here", "source.markOut")
                onClicked: bar.source.markOut()
            }
            StudioIconButton {
                iconName: "skip-start"
                buttonSize: 26
                iconSize: 12
                tooltipText: bar.withKeys("Go to the start of the part", "source.goToIn")
                onClicked: bar.source.goToIn()
            }
            StudioIconButton {
                iconName: "skip-end"
                buttonSize: 26
                iconSize: 12
                tooltipText: bar.withKeys("Go to the end of the part", "source.goToOut")
                onClicked: bar.source.goToOut()
            }
            StudioIconButton {
                iconName: "reset"
                buttonSize: 26
                iconSize: 13
                enabled: bar.source.hasIn || bar.source.hasOut
                tooltipText: bar.withKeys("Use the whole file", "source.clearMarks")
                onClicked: bar.source.clearMarks()
            }
            Text {
                Layout.leftMargin: 5
                Layout.fillWidth: true
                text: bar.source.markedText
                color: bar.source.hasIn || bar.source.hasOut ? Theme.accent : Theme.textMuted
                font.family: Theme.fontMono
                font.pixelSize: Theme.sizeSection
                elide: Text.ElideRight
            }
            StudioButton {
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "insert"
                iconSize: 14
                text: bar.width > 420 ? "Insert" : ""
                tooltipText: bar.withKeys("Insert at the playhead and move the rest to the right", "source.insert")
                onClicked: bar.source.insert()
            }
            StudioButton {
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "overwrite"
                iconSize: 14
                text: bar.width > 420 ? "Overwrite" : ""
                tooltipText: bar.withKeys("Put it at the playhead, over what is there", "source.overwrite")
                onClicked: bar.source.overwrite()
            }
        }
    }
}
