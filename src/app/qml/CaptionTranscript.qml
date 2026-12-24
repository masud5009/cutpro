import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// The captions as running text. Deleting words here cuts them out of the video.
ColumnLayout {
    id: root
    required property var workspace
    readonly property var captions: root.workspace.captions

    // Selected words, counted through the whole transcript; -1 without a selection
    property int anchorWord: -1
    property int endWord: -1
    readonly property int firstWord: Math.min(root.anchorWord, root.endWord)
    readonly property int lastWord: Math.max(root.anchorWord, root.endWord)
    readonly property bool hasSelection: root.firstWord >= 0
    readonly property bool singleWord: root.hasSelection && root.firstWord === root.lastWord
    property double wordStart: 0
    property double wordEnd: 0
    property bool selectionMarked: false
    readonly property int pauses: {
        void(root.captions.captionCues) // Counted again when the captions change
        return root.captions.pauseCount(1.0)
    }

    spacing: Theme.sp8

    function select(word, extend, marked, startSec, endSec) {
        if (extend && root.anchorWord >= 0) {
            root.endWord = word
        } else {
            root.anchorWord = word
            root.endWord = word
            root.selectionMarked = marked
            root.wordStart = startSec
            root.wordEnd = endSec
            root.captions.seekToWord(word)
        }
    }
    function setTiming(startSec, endSec) {
        var word = root.firstWord
        if (root.captions.setWordTiming(word, startSec, endSec)) {
            // The list was filled again. The word stays selected, with the times it was given
            for (var i = 0; i < root.captions.captionCues.length; ++i) {
                var words = root.captions.cueWords(root.captions.captionCues[i].clipId)
                for (var k = 0; k < words.length; ++k) {
                    if (words[k].index === word) {
                        root.wordStart = words[k].startSec
                        root.wordEnd = words[k].endSec
                    }
                }
            }
            root.anchorWord = word
            root.endWord = word
        }
    }
    function clearSelection() {
        root.anchorWord = -1
        root.endWord = -1
    }
    function reload() {
        var top = list.indexAt(1, list.contentY + 1)
        root.clearSelection()
        list.model = root.captions.captionCues
        if (top > 0) list.positionViewAtIndex(Math.min(top, list.count - 1), ListView.Beginning)
    }
    Component.onCompleted: root.reload()
    Connections {
        target: root.captions
        function onCuesChanged() { root.reload() }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 4
        StudioButton {
            Layout.fillWidth: true
            controlHeight: 26
            fontPixelSize: Theme.sizeSection
            danger: root.hasSelection
            enabled: root.hasSelection
            iconName: "scissors"
            text: "Cut from video"
            tooltipText: "Removes the time in which these words are spoken from every track"
            onClicked: root.captions.deleteWords(root.firstWord, root.lastWord)
        }
        StudioButton {
            controlHeight: 26
            fontPixelSize: Theme.sizeSection
            enabled: root.hasSelection
            text: root.selectionMarked ? "Unmark" : "Highlight"
            tooltipText: "Shows these words in the keyword color"
            onClicked: root.captions.setWordsHighlighted(root.firstWord, root.lastWord, !root.selectionMarked)
        }
        StudioButton {
            controlHeight: 26
            fontPixelSize: Theme.sizeSection
            enabled: root.singleWord
            text: "Split"
            tooltipText: "Starts a new caption at this word"
            onClicked: root.captions.splitCueAtWord(root.firstWord)
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 4
        StudioButton {
            Layout.fillWidth: true
            controlHeight: 24
            fontPixelSize: Theme.sizeSection
            enabled: root.captions.fillerCount > 0
            text: root.captions.fillerCount > 0 ? "Remove fillers (" + root.captions.fillerCount + ")" : "No fillers"
            tooltipText: "Cuts every \"um\", \"uh\" and the like out of the video"
            onClicked: root.captions.deleteFillers()
        }
        StudioButton {
            Layout.fillWidth: true
            controlHeight: 24
            fontPixelSize: Theme.sizeSection
            enabled: root.pauses > 0
            text: root.pauses > 0 ? "Shorten pauses (" + root.pauses + ")" : "No long pauses"
            tooltipText: "Cuts silences between words that are longer than a second"
            onClicked: root.captions.deletePauses(1.0)
        }
    }

    Item {
        Layout.fillWidth: true
        Layout.fillHeight: true

        Text {
            anchors.centerIn: parent
            width: parent.width - 20
            visible: root.captions.cueCount === 0
            text: "The words of your captions appear here.\nGenerate captions first."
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
            spacing: 4
            ScrollBar.vertical: StudioScrollBar {}

            delegate: Item {
                id: paragraph
                required property var modelData
                width: list.width
                height: words.implicitHeight

                Flow {
                    id: words
                    width: parent.width - 10
                    spacing: 1

                    Repeater {
                        model: root.captions.cueWords(paragraph.modelData.clipId)
                        delegate: Rectangle {
                            id: wordBox
                            required property var modelData
                            readonly property bool isSelected:
                                root.hasSelection && wordBox.modelData.index >= root.firstWord &&
                                wordBox.modelData.index <= root.lastWord
                            readonly property bool isSpoken:
                                root.workspace.playback.playheadSeconds >= wordBox.modelData.startSec &&
                                root.workspace.playback.playheadSeconds < wordBox.modelData.endSec
                            implicitWidth: wordText.implicitWidth + 6
                            implicitHeight: 21
                            radius: 3
                            color: wordBox.isSelected ? Theme.accentPressed
                                   : (wordBox.isSpoken ? Theme.bgActive
                                      : (wordHover.hovered ? Theme.bgHover : "transparent"))

                            Text {
                                id: wordText
                                anchors.centerIn: parent
                                text: wordBox.modelData.text
                                textFormat: Text.PlainText
                                color: wordBox.isSelected ? Theme.textOnAccent
                                       : (wordBox.modelData.emphasized ? root.captions.keywordColorHex
                                          : (wordBox.modelData.filler ? Theme.warning : Theme.textPrimary))
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeTitle
                                font.weight: wordBox.modelData.emphasized ? Font.DemiBold : Font.Normal
                                font.strikeout: wordBox.modelData.filler
                            }
                            HoverHandler { id: wordHover; cursorShape: Qt.PointingHandCursor }
                            TapHandler {
                                onTapped: root.select(wordBox.modelData.index,
                                                      (point.modifiers & Qt.ShiftModifier) !== 0,
                                                      wordBox.modelData.emphasized,
                                                      wordBox.modelData.startSec, wordBox.modelData.endSec)
                            }
                        }
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        visible: root.singleWord
        spacing: 6
        Text {
            Layout.fillWidth: true
            text: "Word is spoken from / to"
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            elide: Text.ElideRight
        }
        CaptionTimeField {
            seconds: root.wordStart
            onTimeEntered: function(newSeconds) { root.setTiming(newSeconds, root.wordEnd) }
        }
        CaptionTimeField {
            seconds: root.wordEnd
            onTimeEntered: function(newSeconds) { root.setTiming(root.wordStart, newSeconds) }
        }
    }

    Text {
        Layout.fillWidth: true
        visible: root.captions.cueCount > 0 && !root.singleWord
        text: "Click a word to go there. Shift-click selects up to it."
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeMicro
        wrapMode: Text.WordWrap
    }
}
