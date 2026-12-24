import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// The captions as a list: text, translation and times of each one can be edited in place.
Item {
    id: root
    required property var workspace
    readonly property var captions: root.workspace.captions

    // A new list starts at the top, so the place in it is kept here
    function reload() {
        var y = list.contentY
        list.model = root.captions.captionCues
        list.forceLayout()
        list.contentY = Math.max(0, Math.min(y, list.contentHeight - list.height))
    }
    Component.onCompleted: root.reload()
    Connections {
        target: root.captions
        function onCuesChanged() { root.reload() }
    }

    Text {
        anchors.centerIn: parent
        width: parent.width - 20
        visible: root.captions.cueCount === 0
        text: "No captions yet.\nGenerate, type or import them under Create."
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
    }

    ListView {
        id: list
        anchors.fill: parent
        clip: true
        spacing: 6
        ScrollBar.vertical: StudioScrollBar {}

        delegate: Rectangle {
            id: cueRow
            required property var modelData
            required property int index
            readonly property bool activeAtPlayhead:
                root.workspace.playback.playheadSeconds >= cueRow.modelData.startSec &&
                root.workspace.playback.playheadSeconds < cueRow.modelData.endSec

            width: list.width
            height: root.captions.hasTranslations ? 90 : 62
            radius: Theme.radiusControl
            color: cueRow.activeAtPlayhead ? Theme.accentSubtle : Theme.bgElevated
            border.width: 1
            border.color: cueRow.activeAtPlayhead ? Theme.accent : Theme.borderSubtle

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 6
                spacing: 4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 4

                    StudioIconButton {
                        iconName: "play"
                        iconFilled: true
                        buttonSize: 20
                        iconSize: 10
                        tooltipText: "Go to this caption"
                        onClicked: root.captions.seekToCue(cueRow.modelData.clipId)
                    }
                    CaptionTimeField {
                        seconds: cueRow.modelData.startSec
                        onTimeEntered: function(newSeconds) {
                            root.captions.updateCueTiming(cueRow.modelData.clipId, newSeconds,
                                                          cueRow.modelData.endSec - newSeconds)
                        }
                    }
                    CaptionTimeField {
                        seconds: cueRow.modelData.endSec
                        onTimeEntered: function(newSeconds) {
                            root.captions.updateCueTiming(cueRow.modelData.clipId, cueRow.modelData.startSec,
                                                          newSeconds - cueRow.modelData.startSec)
                        }
                    }
                    Item { Layout.fillWidth: true }
                    StudioIconButton {
                        enabled: cueRow.index + 1 < list.count
                        iconName: "link"
                        buttonSize: 20
                        iconSize: 11
                        tooltipText: "Merge with the next caption"
                        onClicked: root.captions.mergeCueWithNext(cueRow.modelData.clipId)
                    }
                    StudioIconButton {
                        iconName: "trash"
                        buttonSize: 20
                        iconSize: 11
                        tooltipText: "Delete this caption"
                        onClicked: root.captions.deleteCue(cueRow.modelData.clipId)
                    }
                }

                StudioTextField {
                    Layout.fillWidth: true
                    implicitHeight: 24
                    text: cueRow.modelData.text
                    onEditingFinished: {
                        if (text !== cueRow.modelData.text) {
                            root.captions.updateCueText(cueRow.modelData.clipId, text)
                        }
                    }
                }
                StudioTextField {
                    Layout.fillWidth: true
                    implicitHeight: 24
                    visible: root.captions.hasTranslations
                    placeholderText: "Translation"
                    text: cueRow.modelData.translation
                    onEditingFinished: {
                        if (text !== cueRow.modelData.translation) {
                            root.captions.setCueTranslation(cueRow.modelData.clipId, text)
                        }
                    }
                }
            }
        }
    }
}
