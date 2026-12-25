import QtQuick
import QtQuick.Layouts
import CutPro.App

// Over the stage while a source is open: which side is shown, and how
Rectangle {
    id: header
    required property var workspace
    readonly property var player: header.workspace.playback

    implicitHeight: 32
    color: Theme.bgPanelHeader

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: Theme.borderSubtle
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.sp12
        anchors.rightMargin: Theme.sp8
        spacing: Theme.sp8

        StudioSegmentedControl {
            controlHeight: 24
            items: [
                { label: "Source", value: 0, tip: "The file from the media panel" },
                { label: "Timeline", value: 1, tip: "Your edit" }
            ]
            currentValue: header.player.sourceActive ? 0 : 1
            onSelected: function(value) { header.player.sourceActive = value === 0 }
        }

        Text {
            Layout.fillWidth: true
            text: header.workspace.source.name
            textFormat: Text.PlainText
            color: header.player.sourceActive ? Theme.textPrimary : Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            elide: Text.ElideMiddle
        }

        StudioIconButton {
            iconName: "side-by-side"
            buttonSize: 24
            iconSize: 14
            activeState: header.player.sideBySide
            tooltipText: "Show the source and the timeline side by side"
            onClicked: header.player.sideBySide = !header.player.sideBySide
        }

        StudioIconButton {
            iconName: "close"
            buttonSize: 24
            iconSize: 12
            tooltipText: "Close the source"
            onClicked: header.workspace.source.close()
        }
    }
}
