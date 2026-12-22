import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

Rectangle {
    id: panel
    required property var workspace

    color: "#0C0E13"
    border.color: "#222736"
    border.width: 1

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Aspect-preserving studio canvas area
        Item {
            id: stageContainer
            Layout.fillWidth: true
            Layout.fillHeight: true

            readonly property double seqAspect: Math.max(0.2, panel.workspace.playback.sequenceAspectRatio)
            readonly property double padW: Math.max(32, stageContainer.width - 24)
            readonly property double padH: Math.max(32, stageContainer.height - 24)
            readonly property double fitW: (padW / padH > seqAspect) ? (padH * seqAspect) : padW
            readonly property double fitH: (padW / padH > seqAspect) ? padH : (padW / seqAspect)

            Rectangle {
                id: canvasFrame
                anchors.centerIn: parent
                width: Math.round(stageContainer.fitW)
                height: Math.round(stageContainer.fitH)
                color: "#060709"
                border.color: "#242A38"
                border.width: 1

                VideoViewportItem {
                    id: rhiViewport
                    anchors.fill: parent
                    anchors.margins: 1
                    playback: panel.workspace.playback
                }
            }
        }

        // Transport & Preview Quality Bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            color: "#12151D"
            border.color: "#222736"
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 8

                Rectangle {
                    radius: 4
                    color: "#0B0D12"
                    border.color: "#252B3B"
                    implicitWidth: 108
                    implicitHeight: 28

                    Text {
                        anchors.centerIn: parent
                        text: panel.workspace.playback.timecodeText
                        color: "#60A5FA"
                        font.family: "Consolas"
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                    }
                }

                Item { Layout.fillWidth: true }

                Button {
                    text: "|<"
                    implicitWidth: 32
                    implicitHeight: 28
                    ToolTip.visible: hovered
                    ToolTip.text: "Jump to Start (Home)"
                    onClicked: panel.workspace.playback.seekToStart()
                    background: Rectangle {
                        radius: 4
                        color: parent.hovered ? "#242B3D" : "#191E2B"
                        border.color: "#2D354A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#E5E7EB"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Button {
                    text: "-1f"
                    implicitWidth: 34
                    implicitHeight: 28
                    ToolTip.visible: hovered
                    ToolTip.text: "Step Back 1 Frame (Left)"
                    onClicked: panel.workspace.playback.stepFrames(-1)
                    background: Rectangle {
                        radius: 4
                        color: parent.hovered ? "#242B3D" : "#191E2B"
                        border.color: "#2D354A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#E5E7EB"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Button {
                    text: panel.workspace.playback.isPlaying ? "Pause" : "Play"
                    implicitWidth: 68
                    implicitHeight: 30
                    ToolTip.visible: hovered
                    ToolTip.text: "Play / Pause (Space)"
                    onClicked: panel.workspace.playback.togglePlayPause()
                    background: Rectangle {
                        radius: 5
                        color: panel.workspace.playback.isPlaying ? "#D97706" : "#2563EB"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#FFFFFF"
                        font.pixelSize: 12
                        font.weight: Font.Bold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Button {
                    text: "+1f"
                    implicitWidth: 34
                    implicitHeight: 28
                    ToolTip.visible: hovered
                    ToolTip.text: "Step Forward 1 Frame (Right)"
                    onClicked: panel.workspace.playback.stepFrames(1)
                    background: Rectangle {
                        radius: 4
                        color: parent.hovered ? "#242B3D" : "#191E2B"
                        border.color: "#2D354A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#E5E7EB"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Button {
                    text: ">|"
                    implicitWidth: 32
                    implicitHeight: 28
                    ToolTip.visible: hovered
                    ToolTip.text: "Jump to End (End)"
                    onClicked: panel.workspace.playback.seekToEnd()
                    background: Rectangle {
                        radius: 4
                        color: parent.hovered ? "#242B3D" : "#191E2B"
                        border.color: "#2D354A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#E5E7EB"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Item { Layout.fillWidth: true }

                Text {
                    text: "Quality:"
                    color: "#9CA3AF"
                    font.pixelSize: 11
                }

                ComboBox {
                    id: scaleCombo
                    implicitWidth: 78
                    implicitHeight: 26
                    model: ["Full", "1/2", "1/4"]
                    currentIndex: panel.workspace.playback.previewScaleIndex
                    onActivated: function(idx) {
                        panel.workspace.playback.previewScaleIndex = idx
                    }
                    contentItem: Text {
                        leftPadding: 8
                        text: scaleCombo.displayText
                        color: "#E5E7EB"
                        font.pixelSize: 11
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: 4
                        color: "#191E2B"
                        border.color: "#2D354A"
                    }
                }

                Button {
                    text: panel.workspace.playback.masterMuted ? "Muted" : "Vol"
                    implicitWidth: 46
                    implicitHeight: 26
                    onClicked: panel.workspace.playback.masterMuted = !panel.workspace.playback.masterMuted
                    background: Rectangle {
                        radius: 4
                        color: panel.workspace.playback.masterMuted ? "#451A1A" : "#191E2B"
                        border.color: panel.workspace.playback.masterMuted ? "#EF4444" : "#2D354A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: panel.workspace.playback.masterMuted ? "#FCA5A5" : "#D1D5DB"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Slider {
                    id: masterVolSlider
                    implicitWidth: 76
                    from: 0.0
                    to: 1.25
                    value: panel.workspace.playback.masterVolume
                    onMoved: panel.workspace.playback.masterVolume = value
                }
            }
        }
    }
}
