import QtQuick
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Inspector "Audio" Tab: volume, pan and fades, voice tools, tone and loudness, beats, clip actions
ColumnLayout {
    id: tab
    required property var workspace
    readonly property var insp: tab.workspace.inspector
    readonly property var kg: tab.workspace.keyframeGraph
    readonly property var studio: tab.workspace.audioStudio
    readonly property var voice: tab.studio.voice

    Layout.fillWidth: true
    spacing: Theme.sp8

    component Note: Text {
        Layout.fillWidth: true
        color: Theme.textMuted
        textFormat: Text.PlainText
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }

    component VoiceSlider: StudioSlider {
        id: voiceSlider
        required property string field
        property bool percent: false
        value: Number(tab.voice[voiceSlider.field]) * (voiceSlider.percent ? 100 : 1)
        minVal: 0
        maxVal: 100
        decimals: 0
        suffix: "%"
        onDragStarted: tab.studio.beginVoiceDrag()
        onEdited: function(v) { tab.studio.setVoice(voiceSlider.field, voiceSlider.percent ? v / 100 : v) }
    }

    FileDialog {
        id: saveSoundDialog
        title: "Save Clip Audio"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "wav"
        nameFilters: ["WAV Audio (*.wav)"]
        onAccepted: tab.studio.saveSelectedSound(selectedFile)
    }

    // ---- Where the sound is ------------------------------------------------------------------
    StudioSectionCard {
        visible: tab.studio.soundIsOnLinkedClip
        title: "Sound on Linked Clip"
        iconName: "link"
        collapsible: false

        Note { text: "The sound of this video plays from its linked audio clip. Select that clip to change it." }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            StudioButton {
                Layout.fillWidth: true
                primary: true
                controlHeight: 26
                text: "Select audio clip"
                onClicked: tab.studio.selectLinkedAudio()
            }
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                iconName: "unlink"
                iconSize: 13
                text: "Detach audio"
                onClicked: tab.studio.detachSelectedAudio()
            }
        }
    }

    Note {
        visible: tab.studio.statusText.length > 0
        text: tab.studio.statusText
        color: tab.studio.statusIsError ? Theme.warning : Theme.textSecondary
    }

    StudioSectionCard {
        visible: !tab.studio.soundIsOnLinkedClip
        title: "Clip Audio"
        iconName: "volume"
        collapsible: false

        headerRight: [
            StudioToggle {
                label: "Mute"
                checked: tab.insp.clipMuted
                onToggled: function(on) { tab.insp.clipMuted = on }
            }
        ]

        StudioSlider {
            label: "Volume (Gain)"
            inspectorRef: tab.insp
            keyframeGraphRef: tab.kg
            keyframeChannelId: 10
            value: tab.insp.gainDb
            minVal: -48.0
            maxVal: 12.0
            defaultValue: 0.0
            decimals: 1
            suffix: " dB"
            onEdited: function(v) { tab.insp.gainDb = v }
        }

        StudioSlider {
            label: "Stereo Pan"
            inspectorRef: tab.insp
            keyframeGraphRef: tab.kg
            keyframeChannelId: 11
            value: tab.insp.pan
            minVal: -1.0
            maxVal: 1.0
            defaultValue: 0.0
            decimals: 2
            onEdited: function(v) { tab.insp.pan = v }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6

            StudioSlider {
                label: "Fade In"
                value: tab.insp.fadeInSeconds
                minVal: 0.0
                maxVal: 5.0
                defaultValue: 0.0
                decimals: 2
                suffix: " s"
                onEdited: function(v) { tab.insp.fadeInSeconds = v }
            }

            StudioSlider {
                label: "Fade Out"
                value: tab.insp.fadeOutSeconds
                minVal: 0.0
                maxVal: 5.0
                defaultValue: 0.0
                decimals: 2
                suffix: " s"
                onEdited: function(v) { tab.insp.fadeOutSeconds = v }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

        StudioButton {
            Layout.fillWidth: true
            controlHeight: 26
            iconName: "mixer"
            iconSize: 13
            activeState: tab.workspace.audioMixer.panelVisible
            text: "Open Track Mixer, EQ & Ducking"
            onClicked: tab.workspace.audioMixer.togglePanel()
        }
    }

    // ---- Voice and noise ---------------------------------------------------------------------
    StudioSectionCard {
        visible: tab.studio.hasSoundClip
        title: "Voice and Noise"
        iconName: "microphone"

        StudioToggle {
            label: "Reduce noise"
            checked: tab.voice.denoiseOn
            onToggled: function(on) { tab.studio.setVoice("denoiseOn", on) }
        }
        VoiceSlider {
            visible: tab.voice.denoiseOn
            label: "Spectral Noise Reduction"
            field: "denoiseStrength"
            percent: true
            defaultValue: 50
        }

        StudioToggle {
            label: "Enhance voice"
            checked: tab.voice.enhanceOn
            onToggled: function(on) { tab.studio.setVoice("enhanceOn", on) }
        }
        VoiceSlider {
            visible: tab.voice.enhanceOn
            label: "Enhancement"
            field: "enhanceAmount"
            percent: true
            defaultValue: 60
        }

        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.divider }

        StudioSegmentedControl {
            Layout.fillWidth: true
            controlHeight: 26
            currentValue: tab.voice.stem
            items: [
                { label: "Full sound", value: 0, tip: "Play everything" },
                { label: "Voice only", value: 1, tip: "Keep the voice, drop music and background" },
                { label: "No voice",   value: 2, tip: "Keep the music and background, drop the voice" }
            ]
            onSelected: function(value) { tab.studio.setVoice("stem", value) }
        }
        VoiceSlider {
            visible: tab.voice.stem !== 0
            label: "Separation"
            field: "stemStrength"
            percent: true
            defaultValue: 85
        }
        StudioButton {
            Layout.fillWidth: true
            controlHeight: 26
            enabled: tab.studio.canSplitVocals
            text: "Split into vocal and music clips"
            tooltipText: "Works best on stereo songs with the singer in the middle"
            onClicked: tab.studio.splitSelectedVocals()
        }
    }

    // ---- Voice changer -----------------------------------------------------------------------
    StudioSectionCard {
        visible: tab.studio.hasSoundClip
        title: "Voice Changer"
        iconName: "wand"

        Flow {
            Layout.fillWidth: true
            spacing: 5
            Repeater {
                model: tab.studio.voiceCharacters
                delegate: StudioButton {
                    required property var modelData
                    controlHeight: 24
                    fontPixelSize: Theme.sizeSection
                    text: modelData.name
                    tooltipText: modelData.description
                    activeState: tab.voice.character === modelData.value
                    onClicked: tab.studio.setVoice("character", modelData.value)
                }
            }
        }
        VoiceSlider {
            label: "Pitch"
            field: "pitch"
            minVal: -12
            maxVal: 12
            defaultValue: 0
            decimals: 1
            suffix: " st"
        }
        VoiceSlider {
            visible: tab.voice.character !== 0
            label: "Effect Amount"
            field: "voiceMix"
            percent: true
            defaultValue: 100
        }
    }

    // ---- Tone and loudness -------------------------------------------------------------------
    StudioSectionCard {
        visible: tab.studio.hasSoundClip
        title: "Tone and Loudness"
        iconName: "sliders"

        VoiceSlider { label: "Bass";   field: "bass";   minVal: -12; maxVal: 12; defaultValue: 0; decimals: 1; suffix: " dB" }
        VoiceSlider { label: "Mid";    field: "mid";    minVal: -12; maxVal: 12; defaultValue: 0; decimals: 1; suffix: " dB" }
        VoiceSlider { label: "Treble"; field: "treble"; minVal: -12; maxVal: 12; defaultValue: 0; decimals: 1; suffix: " dB" }

        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.divider }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            StudioComboBox {
                id: targetBox
                readonly property var targets: [-14, -16, -23]
                Layout.fillWidth: true
                implicitHeight: 26
                model: ["Online video (-14 LUFS)", "Podcast (-16 LUFS)", "Broadcast (-23 LUFS)"]
            }
            StudioButton {
                controlHeight: 26
                enabled: !tab.studio.busy
                text: "Normalize"
                tooltipText: "Bring the selected clips to the same loudness"
                onClicked: tab.studio.normalizeSelected(targetBox.targets[targetBox.currentIndex])
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: tab.voice.normalized
            spacing: 6
            Note { text: tab.studio.loudnessText }
            StudioIconButton {
                iconName: "reset"
                buttonSize: 22
                iconSize: 12
                tooltipText: "Remove normalization"
                onClicked: tab.studio.clearNormalization()
            }
        }
    }

    // ---- Beats -------------------------------------------------------------------------------
    StudioSectionCard {
        title: "Beats"
        iconName: "music"

        Note {
            text: tab.studio.beatCount > 0
                  ? tab.studio.beatCount + " beats at " + tab.studio.beatBpm.toFixed(1) + " BPM. Clips snap to them on the timeline."
                  : tab.studio.timelineHasBeats ? "The timeline has beats. Use them to cut or line up the selected clips."
                                                : "Select music and find its beats first."
        }
        RowLayout {
            Layout.fillWidth: true
            visible: tab.studio.hasSoundClip
            spacing: 6
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                enabled: !tab.studio.busy
                text: "Find beats"
                onClicked: tab.studio.findBeats()
            }
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                text: tab.studio.tapCount > 0 ? "Tap (" + tab.studio.tapCount + ")" : "Tap beat"
                tooltipText: "Play the music and tap along, then choose Apply"
                onClicked: tab.studio.tapBeat()
            }
            StudioButton {
                visible: tab.studio.tapCount > 0
                controlHeight: 26
                primary: true
                text: "Apply"
                onClicked: tab.studio.applyTaps()
            }
            StudioIconButton {
                visible: tab.studio.beatCount > 0
                iconName: "trash"
                buttonSize: 26
                iconSize: 13
                tooltipText: "Remove beats"
                onClicked: tab.studio.clearBeats()
            }
        }
        StudioComboBox {
            id: everyBox
            readonly property var steps: [1, 2, 4, 8]
            Layout.fillWidth: true
            implicitHeight: 26
            enabled: tab.studio.timelineHasBeats
            model: ["Every beat", "Every 2 beats", "Every 4 beats", "Every 8 beats"]
            currentIndex: 2
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                enabled: tab.studio.timelineHasBeats
                iconName: "scissors"
                iconSize: 13
                text: "Cut at beats"
                tooltipText: "Cut the selected clip at the beats"
                onClicked: tab.studio.cutAtBeats(everyBox.steps[everyBox.currentIndex])
            }
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                enabled: tab.studio.timelineHasBeats
                iconName: "magnet"
                iconSize: 13
                text: "Fit to beats"
                tooltipText: "Trim the selected video or photo clips so every cut lands on a beat"
                onClicked: tab.studio.fitClipsToBeats(everyBox.steps[everyBox.currentIndex])
            }
        }
    }

    // ---- Clip actions ------------------------------------------------------------------------
    StudioSectionCard {
        visible: tab.studio.hasSoundClip
        title: "Clip Actions"
        iconName: "scissors"

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 6
            rowSpacing: 6
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                enabled: tab.studio.canDetach
                text: "Detach audio"
                onClicked: tab.studio.detachSelectedAudio()
            }
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                enabled: tab.studio.mergeableCount > 1 && !tab.studio.busy
                text: tab.studio.mergeableCount > 1 ? "Merge " + tab.studio.mergeableCount + " clips" : "Merge clips"
                tooltipText: "Ctrl+click several audio clips, then merge them into one"
                onClicked: tab.studio.mergeSelectedAudio()
            }
            StudioButton {
                Layout.fillWidth: true
                Layout.columnSpan: 2
                controlHeight: 26
                enabled: !tab.studio.busy
                iconName: "export"
                iconSize: 13
                text: "Save audio as WAV..."
                tooltipText: "Saves the original sound of the part this clip uses"
                onClicked: saveSoundDialog.open()
            }
        }
    }
}
