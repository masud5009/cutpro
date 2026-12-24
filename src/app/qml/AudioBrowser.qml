import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Audio rail of the media bin: built-in music and sound effects, the project's own audio with its
// credits, and voiceover recording.
ColumnLayout {
    id: browser
    required property var workspace
    readonly property var studio: browser.workspace.audioStudio

    property bool onlyFavorites: false

    // 0 = Music, 1 = Sound effects, 2 = Project audio, 3 = Record
    property int tab: 0

    spacing: Theme.sp8

    onTabChanged: {
        browser.studio.stopPreview()
        if (browser.tab < 2) browser.studio.showEffects = browser.tab === 1
        if (browser.tab === 3) browser.studio.refreshMicrophones()
    }

    function clock(seconds) {
        var whole = Math.floor(seconds)
        var rest = whole % 60
        return Math.floor(whole / 60) + ":" + (rest < 10 ? "0" : "") + rest
    }

    FileDialog {
        id: importAudioDialog
        title: "Import Your Own Music or Sounds"
        fileMode: FileDialog.OpenFiles
        nameFilters: ["Audio Files (*.wav *.mp3 *.m4a *.aac *.flac *.ogg *.opus *.wma)", "All Files (*)"]
        onAccepted: browser.workspace.mediaBin.importUrls(selectedFiles)
    }

    FileDialog {
        id: extractAudioDialog
        title: "Extract Audio from a Video"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Video Files (*.mp4 *.mov *.mkv *.avi *.webm *.m4v)", "All Files (*)"]
        onAccepted: browser.studio.importSoundOf(selectedFile)
    }

    component Caption: Text {
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        textFormat: Text.PlainText
        wrapMode: Text.WordWrap
    }

    // Name, details and actions of one sound
    component SoundRow: Rectangle {
        id: row
        required property string soundId
        required property string title
        required property string details
        property string tooltip: ""
        property bool showBackground: true
        property bool canFavorite: false
        readonly property bool isPlaying: browser.studio.previewId === row.soundId
        signal addRequested()
        signal backgroundRequested()

        implicitHeight: 46
        radius: Theme.radiusCard
        color: row.isPlaying ? Theme.accentSubtle : (rowHover.hovered ? Theme.bgHover : Theme.bgElevated)
        border.width: 1
        border.color: row.isPlaying ? Theme.accentBorder : Theme.borderSubtle

        HoverHandler { id: rowHover }
        ToolTip.visible: rowHover.hovered && row.tooltip.length > 0 && !addBtn.hovered && !bgBtn.hovered && !playBtn.hovered
        ToolTip.delay: 600
        ToolTip.text: row.tooltip

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 6
            anchors.rightMargin: 6
            spacing: 6

            StudioIconButton {
                id: playBtn
                iconName: row.isPlaying ? "pause" : "play"
                iconFilled: true
                subtle: false
                buttonSize: 28
                iconSize: 13
                activeState: row.isPlaying
                tooltipText: row.isPlaying ? "Stop" : "Listen"
                onClicked: browser.studio.togglePreview(row.soundId)
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                Text {
                    Layout.fillWidth: true
                    text: row.title
                    textFormat: Text.PlainText
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeBody
                    font.weight: Font.Medium
                    elide: Text.ElideRight
                }
                Text {
                    Layout.fillWidth: true
                    text: row.isPlaying ? browser.clock(browser.studio.previewSeconds) + "  /  " + row.details : row.details
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    elide: Text.ElideRight
                }
            }
            FavoriteButton {
                Layout.preferredWidth: 20
                Layout.preferredHeight: 20
                favorites: browser.workspace.favorites
                kind: "sound"
                itemId: row.soundId
                cardHovered: row.canFavorite && rowHover.hovered
            }
            StudioIconButton {
                id: bgBtn
                visible: row.showBackground
                iconName: "music"
                buttonSize: 26
                iconSize: 14
                tooltipText: "Use as background music for the whole video"
                onClicked: row.backgroundRequested()
            }
            StudioIconButton {
                id: addBtn
                iconName: "plus"
                buttonSize: 26
                iconSize: 14
                tooltipText: "Add at the playhead"
                onClicked: row.addRequested()
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 6
        Text {
            Layout.fillWidth: true
            text: "AUDIO"
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            font.weight: Font.Bold
            font.letterSpacing: 0.8
        }
        StudioButton {
            primary: true
            controlHeight: 26
            iconName: "plus"
            iconSize: 13
            text: "Import"
            tooltipText: "Import your own music or sounds"
            onClicked: importAudioDialog.open()
        }
    }

    StudioSegmentedControl {
        Layout.fillWidth: true
        currentValue: browser.tab
        items: [
            { label: "Music",   value: 0 },
            { label: "Effects", value: 1 },
            { label: "Project", value: 2 },
            { label: "Record",  value: 3 }
        ]
        onSelected: function(value) { browser.tab = value }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 6
        visible: browser.studio.statusText.length > 0

        Text {
            Layout.fillWidth: true
            text: browser.studio.statusText
            textFormat: Text.PlainText
            color: browser.studio.statusIsError ? Theme.warning : Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            wrapMode: Text.WordWrap
        }
        StudioIconButton {
            iconName: "close"
            buttonSize: 18
            iconSize: 10
            tooltipText: browser.studio.busy ? "Cancel" : "Dismiss"
            onClicked: browser.studio.busy ? browser.studio.cancelJobs() : browser.studio.clearStatus()
        }
    }

    // ---- Built-in library --------------------------------------------------------------------
    ColumnLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        visible: browser.tab < 2
        spacing: Theme.sp8

        StudioTextField {
            Layout.fillWidth: true
            placeholderText: browser.tab === 0 ? "Search music..." : "Search sound effects..."
            text: browser.studio.searchQuery
            onTextEdited: browser.studio.searchQuery = text
        }

        Flow {
            Layout.fillWidth: true
            spacing: 5
            Repeater {
                model: [browser.studio.libraryCategories[0], "Favorites"].concat(browser.studio.libraryCategories.slice(1))
                delegate: Rectangle {
                    id: chip
                    required property string modelData
                    readonly property bool isSel: browser.onlyFavorites
                                                  ? chip.modelData === "Favorites"
                                                  : browser.studio.libraryCategory === chip.modelData
                    width: chipText.implicitWidth + 18
                    height: 24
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
                            browser.onlyFavorites = chip.modelData === "Favorites"
                            browser.studio.libraryCategory = browser.onlyFavorites ? "All" : chip.modelData
                        }
                    }
                }
            }
        }

        ListView {
            id: libraryList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 6
            model: browser.onlyFavorites && browser.workspace.favorites.revision >= 0
                   ? browser.workspace.favorites.pick("sound", browser.studio.libraryItems)
                   : browser.studio.libraryItems
            ScrollBar.vertical: StudioScrollBar {}

            Caption {
                anchors.centerIn: parent
                visible: libraryList.count === 0
                text: browser.onlyFavorites ? "Click the heart on a sound to keep it here" : "No matching sounds"
            }

            delegate: SoundRow {
                required property var modelData
                width: libraryList.width - 8
                soundId: modelData.id
                title: modelData.name
                details: modelData.category + "  /  " + modelData.durationText +
                         (modelData.isMusic ? "  /  " + Math.round(modelData.bpm) + " BPM" : "")
                tooltip: modelData.description
                showBackground: modelData.isMusic
                canFavorite: true
                onAddRequested: browser.studio.insertSound(modelData.id)
                onBackgroundRequested: browser.studio.useAsBackground(modelData.id)
            }
        }

        StudioToggle {
            visible: browser.tab === 0
            label: "Lower background music under speech"
            checked: browser.studio.duckMusic
            onToggled: function(on) { browser.studio.duckMusic = on }
        }

        Caption {
            Layout.fillWidth: true
            text: "Made by CutPro on this computer. Free to use in any video, no credit needed."
            font.pixelSize: Theme.sizeMicro
        }
    }

    // ---- Project audio and credits -----------------------------------------------------------
    ColumnLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        visible: browser.tab === 2
        spacing: Theme.sp8

        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                iconName: "media"
                iconSize: 13
                text: "From video"
                tooltipText: "Add only the sound of a video file"
                onClicked: extractAudioDialog.open()
            }
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                iconName: "copy"
                iconSize: 13
                text: "Copy credits"
                tooltipText: "Copy all credit notes, for a video description"
                onClicked: browser.studio.copyCredits()
            }
        }

        ListView {
            id: projectList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 8
            model: browser.studio.projectAudio
            ScrollBar.vertical: StudioScrollBar {}

            Caption {
                anchors.centerIn: parent
                width: parent.width - 24
                visible: projectList.count === 0
                horizontalAlignment: Text.AlignHCenter
                text: "Media with sound shows up here.\nImport your own music, or extract audio from a video."
            }

            delegate: ColumnLayout {
                id: projectRow
                required property var modelData
                width: projectList.width - 8
                spacing: 4

                SoundRow {
                    Layout.fillWidth: true
                    soundId: "asset:" + projectRow.modelData.id
                    title: projectRow.modelData.name
                    details: projectRow.modelData.durationText +
                             (projectRow.modelData.bpm > 0 ? "  /  " + Math.round(projectRow.modelData.bpm) + " BPM" : "")
                    onAddRequested: browser.studio.insertProjectAudio(projectRow.modelData.id)
                    onBackgroundRequested: browser.studio.useAssetAsBackground(projectRow.modelData.id)
                }
                StudioTextField {
                    Layout.fillWidth: true
                    implicitHeight: 24
                    font.pixelSize: Theme.sizeMicro
                    maximumLength: 500
                    placeholderText: "License or credit, e.g. artist and source"
                    text: projectRow.modelData.credit
                    onTextChanged: if (!activeFocus) cursorPosition = 0
                    onEditingFinished: browser.studio.setCredit(projectRow.modelData.id, text)
                }
            }
        }
    }

    // ---- Recording ---------------------------------------------------------------------------
    ColumnLayout {
        id: recordPane
        readonly property int state_: browser.studio.recordState
        readonly property bool isRecording: recordPane.state_ === 2

        Layout.fillWidth: true
        Layout.fillHeight: true
        visible: browser.tab === 3
        spacing: Theme.sp12

        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            StudioComboBox {
                Layout.fillWidth: true
                enabled: recordPane.state_ === 0
                model: browser.studio.microphones
                currentIndex: browser.studio.microphoneIndex
                onActivated: function(index) { browser.studio.microphoneIndex = index }
            }
            StudioIconButton {
                iconName: "sync"
                enabled: recordPane.state_ === 0
                tooltipText: "Look for microphones again"
                onClicked: browser.studio.refreshMicrophones()
            }
        }

        StudioToggle {
            label: "Play the timeline while recording"
            checked: browser.studio.playWhileRecording
            onToggled: function(on) { browser.studio.playWhileRecording = on }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 150
            radius: Theme.radiusCard
            color: Theme.bgRecessed
            border.width: 1
            border.color: recordPane.isRecording ? Theme.danger : Theme.borderSubtle

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.sp12
                spacing: Theme.sp8

                Text {
                    Layout.alignment: Qt.AlignHCenter
                    text: browser.clock(browser.studio.recordSeconds)
                    color: recordPane.isRecording ? Theme.textPrimary : Theme.textMuted
                    font.family: Theme.fontMono
                    font.pixelSize: 26
                }

                // Input level on a -60 to 0 dB scale
                Rectangle {
                    id: meter
                    readonly property real position:
                        browser.studio.recordLevel > 0.001
                        ? Math.max(0, 1 + 20 * Math.log(browser.studio.recordLevel) / Math.LN10 / 60) : 0
                    Layout.fillWidth: true
                    implicitHeight: 8
                    radius: 4
                    color: Theme.bgElevated
                    Rectangle {
                        width: parent.width * meter.position
                        height: parent.height
                        radius: 4
                        color: browser.studio.recordLevel > 0.95 ? Theme.danger
                               : browser.studio.recordLevel > 0.6 ? Theme.warning : Theme.success
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    StudioButton {
                        Layout.fillWidth: true
                        controlHeight: 32
                        primary: !recordPane.isRecording
                        danger: recordPane.isRecording
                        enabled: recordPane.state_ === 0 || recordPane.isRecording
                        iconName: recordPane.isRecording ? "stop" : "microphone"
                        text: recordPane.state_ === 1 ? "Opening microphone..."
                              : recordPane.isRecording ? "Stop and add"
                              : recordPane.state_ === 3 ? "Saving..." : "Record voiceover"
                        onClicked: recordPane.isRecording ? browser.studio.stopRecording()
                                                          : browser.studio.startRecording()
                    }
                    StudioIconButton {
                        visible: recordPane.isRecording
                        iconName: "trash"
                        buttonSize: 32
                        tooltipText: "Throw this take away"
                        onClicked: browser.studio.cancelRecording()
                    }
                }
            }
        }

        Caption {
            Layout.fillWidth: true
            text: "The recording starts at the playhead and goes to its own Voiceover track. " +
                  "Wear headphones when the timeline plays along, so the microphone does not pick it up."
        }
        Item { Layout.fillHeight: true }
    }
}
