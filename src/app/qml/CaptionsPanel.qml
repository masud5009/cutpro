import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtQuick.Window
import CutPro.App

// Captions rail of the media bin.
ColumnLayout {
    id: root
    required property var workspace
    readonly property var captions: root.workspace.captions
    readonly property var speech: root.workspace.speech
    readonly property bool working: root.captions.isTranscribing || root.captions.busy

    // 0 = Create, 1 = Edit, 2 = Style, 3 = Translate, 4 = Voice
    property int section: 0
    // Edit: 0 = captions, 1 = transcript
    property int editView: 0

    spacing: Theme.sp8

    onSectionChanged: {
        if (root.section === 3) root.captions.refreshTranslationModels()
        if (root.section === 4) root.speech.refreshVoices()
    }

    FileDialog {
        id: browseWhisperModelDialog
        title: "Select Local Whisper GGML Model (.bin)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Whisper GGML Models (*.bin)", "All Files (*)"]
        onAccepted: root.captions.setCustomModelFileUrl(selectedFile)
    }
    FileDialog {
        id: importSubtitlesDialog
        title: "Import Subtitles (.srt / .vtt)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Subtitles (*.srt *.vtt)", "All Files (*)"]
        onAccepted: root.captions.importSubtitlesUrl(selectedFile)
    }
    FileDialog {
        id: importTranslationDialog
        title: "Import Subtitles in Another Language (.srt / .vtt)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Subtitles (*.srt *.vtt)", "All Files (*)"]
        onAccepted: root.captions.importTranslationUrl(selectedFile)
    }
    FileDialog {
        id: exportSrtDialog
        title: "Export SubRip Subtitles (.srt)"
        fileMode: FileDialog.SaveFile
        nameFilters: ["SubRip Subtitles (*.srt)"]
        defaultSuffix: "srt"
        onAccepted: root.captions.exportSubtitlesUrl(selectedFile)
    }
    FileDialog {
        id: exportVttDialog
        title: "Export WebVTT Subtitles (.vtt)"
        fileMode: FileDialog.SaveFile
        nameFilters: ["WebVTT Subtitles (*.vtt)"]
        defaultSuffix: "vtt"
        onAccepted: root.captions.exportSubtitlesUrl(selectedFile)
    }
    FileDialog {
        id: exportTextDialog
        title: "Export Transcript (.txt)"
        fileMode: FileDialog.SaveFile
        nameFilters: ["Plain Text (*.txt)"]
        defaultSuffix: "txt"
        onAccepted: root.captions.exportSubtitlesUrl(selectedFile)
    }

    // Shows the entry of `list` with this value. The box resets itself when its list changes, so this
    // runs after that.
    function showEntry(box, list, role, value) {
        Qt.callLater(function() {
            for (var i = 0; i < list.length; ++i) {
                if (list[i][role] === value) {
                    box.currentIndex = i
                    return
                }
            }
            box.currentIndex = -1
        })
    }

    component Hint: Text {
        Layout.fillWidth: true
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeMicro
        textFormat: Text.PlainText
        wrapMode: Text.WordWrap
    }

    component Notes: ScrollView {
        id: notes
        property alias text: area.text
        property alias placeholderText: area.placeholderText
        Layout.fillWidth: true
        implicitHeight: 84
        TextArea {
            id: area
            color: Theme.textPrimary
            placeholderTextColor: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
            textFormat: TextEdit.PlainText
            wrapMode: TextEdit.Wrap
            selectByMouse: true
            selectionColor: Theme.accent
            background: Rectangle {
                radius: Theme.radiusControl
                color: Theme.bgRecessed
                border.width: 1
                border.color: area.activeFocus ? Theme.borderFocus : Theme.borderSubtle
            }
        }
    }

    component Swatches: RowLayout {
        id: swatches
        required property var colors
        required property string current
        signal picked(string hex)
        spacing: 5
        Repeater {
            model: swatches.colors
            delegate: Rectangle {
                id: swatch
                required property string modelData
                readonly property bool isCur: swatches.current === swatch.modelData
                implicitWidth: 16
                implicitHeight: 16
                radius: 8
                color: swatch.modelData
                border.width: swatch.isCur ? 2 : 1
                border.color: swatch.isCur ? Theme.accent : Theme.borderStrong
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        swatches.picked(swatch.modelData)
                    }
                }
            }
        }
    }

    // One scrolling section
    component Page: Flickable {
        id: page
        default property alias content: column.data
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        contentWidth: width
        contentHeight: column.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: StudioScrollBar {}
        ColumnLayout {
            id: column
            width: page.width - 10
            spacing: Theme.sp8
        }
    }

    StudioSegmentedControl {
        Layout.fillWidth: true
        currentValue: root.section
        items: [
            { label: "Create", value: 0 },
            { label: "Edit", value: 1 },
            { label: "Style", value: 2 },
            { label: "Translate", value: 3 },
            { label: "Voice", value: 4 }
        ]
        onSelected: function(v) { root.section = v }
    }

    RowLayout {
        Layout.fillWidth: true
        visible: root.working
        spacing: 6
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 3
            Hint {
                text: root.captions.isTranscribing ? root.captions.phaseText : root.workspace.project.statusMessage
                color: Theme.textSecondary
                elide: Text.ElideRight
                wrapMode: Text.NoWrap
            }
            ProgressBar {
                Layout.fillWidth: true
                from: 0.0
                to: 1.0
                value: root.captions.isTranscribing ? root.captions.progress : root.captions.jobProgress
            }
        }
        StudioIconButton {
            iconName: "close"
            buttonSize: 24
            tooltipText: "Cancel"
            onClicked: {
                root.captions.cancelAutoCaptions()
                root.captions.cancelJobs()
            }
        }
    }

    // ---- Create ----
    Page {
        visible: root.section === 0

        StudioSectionCard {
            title: "Auto Captions (Whisper)"
            iconName: "captions"
            collapsible: false
            headerRight: [
                StudioBadge {
                    mono: true
                    text: root.captions.modelCurrentlyLoaded
                          ? (Math.round(root.captions.loadedModelMegabytes) + " MB")
                          : "0 MB Idle"
                    pillColor: root.captions.modelCurrentlyLoaded ? Theme.warningSubtle : Theme.successSubtle
                    pillBorder: root.captions.modelCurrentlyLoaded ? Theme.warning : "#166534"
                    labelColor: root.captions.modelCurrentlyLoaded ? "#FDE68A" : "#86EFAC"
                }
            ]

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                StudioComboBox {
                    Layout.fillWidth: true
                    enabled: !root.captions.isTranscribing
                    model: root.captions.modelPresets
                    textRole: "name"
                    valueRole: "id"
                    Component.onCompleted: currentIndex = Math.max(0, indexOfValue(root.captions.selectedModelId))
                    onActivated: function(idx) {
                        void(idx)
                        root.captions.selectedModelId = currentValue
                    }
                }
                StudioIconButton {
                    iconName: "folder"
                    subtle: false
                    enabled: !root.captions.isTranscribing
                    tooltipText: "Select local Whisper .bin model file"
                    onClicked: browseWhisperModelDialog.open()
                }
            }
            Hint {
                text: root.captions.modelStatusHint
                color: root.captions.selectedModelAvailable ? Theme.success : Theme.textMuted
                elide: Text.ElideMiddle
                wrapMode: Text.NoWrap
            }
            StudioComboBox {
                Layout.fillWidth: true
                enabled: !root.captions.isTranscribing
                model: root.captions.supportedLanguages
                textRole: "label"
                valueRole: "code"
                Component.onCompleted: currentIndex = Math.max(0, indexOfValue(root.captions.selectedLanguage))
                onActivated: function(idx) {
                    void(idx)
                    root.captions.selectedLanguage = currentValue
                }
            }
            StudioSegmentedControl {
                Layout.fillWidth: true
                controlHeight: 26
                enabled: !root.captions.isTranscribing
                currentValue: root.captions.sourceMode
                items: [
                    { label: "Whole timeline", value: 0 },
                    { label: "Selected clip", value: 1 }
                ]
                onSelected: function(v) { root.captions.sourceMode = v }
            }
            StudioButton {
                Layout.fillWidth: true
                primary: true
                enabled: !root.captions.isTranscribing
                iconName: "wand"
                text: "Generate Auto Captions"
                onClicked: root.captions.startAutoCaptions()
            }
        }

        StudioSectionCard {
            title: "Type a Caption"
            iconName: "text"
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                StudioTextField {
                    id: manualText
                    Layout.fillWidth: true
                    placeholderText: "Text at the playhead"
                    onAccepted: addManual.clicked()
                }
                StudioButton {
                    id: addManual
                    enabled: manualText.text.trim().length > 0
                    iconName: "plus"
                    text: "Add"
                    onClicked: if (root.captions.addCaption(manualText.text)) manualText.clear()
                }
            }
        }

        StudioSectionCard {
            title: "Song Lyrics"
            iconName: "music"
            Notes {
                id: lyricsText
                placeholderText: "Paste the lyrics, one line per caption (optional)"
            }
            StudioButton {
                Layout.fillWidth: true
                enabled: !root.captions.isTranscribing
                iconName: "music"
                text: lyricsText.text.trim().length > 0 ? "Sync Lyrics to Selected Song" : "Find Lyrics in Selected Song"
                onClicked: root.captions.startLyrics(lyricsText.text)
            }
            Hint { text: "Uses the Whisper model above. With pasted lyrics the wording stays yours and only the timing is detected." }
        }

        StudioSectionCard {
            title: "Subtitle Files"
            iconName: "folder"
            StudioButton {
                Layout.fillWidth: true
                iconName: "folder"
                text: "Import .srt / .vtt"
                onClicked: importSubtitlesDialog.open()
            }
            StudioSegmentedControl {
                Layout.fillWidth: true
                controlHeight: 24
                visible: root.captions.hasTranslations
                currentValue: root.captions.exportLanguages
                items: [
                    { label: "Both", value: 0 },
                    { label: "Original", value: 1 },
                    { label: "Translation", value: 2 }
                ]
                onSelected: function(v) { root.captions.exportLanguages = v }
            }
            StudioToggle {
                label: "Word times in .vtt"
                checked: root.captions.exportWordTimes
                onToggled: function(on) { root.captions.exportWordTimes = on }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                enabled: root.captions.cueCount > 0
                StudioButton { Layout.fillWidth: true; text: "Save .srt"; onClicked: exportSrtDialog.open() }
                StudioButton { Layout.fillWidth: true; text: "Save .vtt"; onClicked: exportVttDialog.open() }
                StudioButton { Layout.fillWidth: true; text: "Save .txt"; onClicked: exportTextDialog.open() }
            }
        }
    }

    // ---- Edit ----
    ColumnLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        visible: root.section === 1
        spacing: Theme.sp8

        StudioSegmentedControl {
            Layout.fillWidth: true
            controlHeight: 26
            currentValue: root.editView
            items: [
                { label: "Captions", value: 0 },
                { label: "Transcript", value: 1 }
            ]
            onSelected: function(v) { root.editView = v }
        }

        StudioSectionCard {
            title: "Timing"
            iconName: "sync"
            expanded: false
            visible: root.editView === 0
            enabled: root.captions.cueCount > 0

            RowLayout {
                Layout.fillWidth: true
                spacing: 4
                Hint { text: "Words per caption"; Layout.fillWidth: true }
                Repeater {
                    model: [1, 3, 5, 7]
                    delegate: StudioButton {
                        required property int modelData
                        controlHeight: 24
                        fontPixelSize: Theme.sizeSection
                        text: String(modelData)
                        onClicked: root.captions.regroup(modelData)
                    }
                }
            }
            StudioToggle {
                id: shiftFromPlayhead
                label: "Shift only captions after the playhead"
                onToggled: function(on) { shiftFromPlayhead.checked = on }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 4
                Hint { text: "Shift (s)" }
                Repeater {
                    model: [-0.5, -0.1, 0.1, 0.5]
                    delegate: StudioButton {
                        required property double modelData
                        controlHeight: 24
                        fontPixelSize: Theme.sizeSection
                        text: (modelData > 0 ? "+" : "") + modelData
                        tooltipText: "Shift the captions by " + modelData + " s"
                        onClicked: root.captions.shiftCaptions(modelData, shiftFromPlayhead.checked)
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 4
                StudioButton {
                    Layout.fillWidth: true
                    controlHeight: 26
                    fontPixelSize: Theme.sizeSection
                    text: "First one here"
                    tooltipText: "Moves all captions so that the first one starts at the playhead"
                    onClicked: root.captions.moveFirstCueToPlayhead()
                }
                StudioButton {
                    Layout.fillWidth: true
                    controlHeight: 26
                    fontPixelSize: Theme.sizeSection
                    text: "Last one here"
                    tooltipText: "Stretches the captions so that the last one starts at the playhead"
                    onClicked: root.captions.stretchLastCueToPlayhead()
                }
            }
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                enabled: !root.captions.isTranscribing
                iconName: "sync"
                text: "Sync to Speech"
                tooltipText: "Listens to the video with the Whisper model and moves the captions to the spoken words"
                onClicked: root.captions.syncToSpeech()
            }
        }

        CaptionCueList {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.editView === 0
            workspace: root.workspace
        }
        CaptionTranscript {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.editView === 1
            workspace: root.workspace
        }
    }

    // ---- Style ----
    Page {
        visible: root.section === 2

        StudioSectionCard {
            title: "Subtitle Style"
            iconName: "text"

                    // Restyles every caption; with no captions yet it sets the look of the next ones
                    ListView {
                        id: captionLooks
                        Layout.fillWidth: true
                        implicitHeight: 58
                        clip: true
                        orientation: ListView.Horizontal
                        spacing: 6
                        model: root.workspace.textPresets.captionPresets
                        ScrollBar.horizontal: StudioScrollBar {}

                        WheelHandler {
                            onWheel: function(event) {
                                var maxScroll = Math.max(0.0, captionLooks.contentWidth - captionLooks.width)
                                var delta = (event.angleDelta.x !== 0) ? event.angleDelta.x : event.angleDelta.y
                                captionLooks.contentX =
                                    Math.max(0.0, Math.min(maxScroll, captionLooks.contentX - delta * 0.5))
                                event.accepted = true
                            }
                        }

                        delegate: Rectangle {
                            id: lookCard
                            required property var modelData
                            readonly property bool isCur:
                                root.workspace.captions.activeTemplateId === lookCard.modelData.id
                            width: 104
                            height: 50
                            radius: Theme.radiusControl
                            color: "#3A4150"
                            border.width: lookCard.isCur ? 2 : 1
                            border.color: lookCard.isCur
                                          ? Theme.accent
                                          : (lookHover.hovered ? Theme.borderStrong : Theme.borderSubtle)

                            HoverHandler { id: lookHover }
                            ToolTip.visible: lookHover.hovered
                            ToolTip.delay: 350
                            ToolTip.text: lookCard.modelData.name

                            Image {
                                anchors.fill: parent
                                anchors.margins: 5
                                asynchronous: true
                                fillMode: Image.PreserveAspectFit
                                sourceSize: Qt.size(Math.ceil(94 * Screen.devicePixelRatio),
                                                    Math.ceil(40 * Screen.devicePixelRatio))
                                source: lookCard.modelData.previewSource
                            }
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: function(mouse) {
                                    void(mouse)
                                    root.workspace.captions.applyTemplate(lookCard.modelData.id)
                                }
                            }
                        }
                    }

            StudioSlider {
                label: "Size"
                value: root.captions.captionFontSize
                minVal: 24.0; maxVal: 140.0; defaultValue: 52.0
                decimals: 0; suffix: " px"
                onEdited: function(v) { root.captions.captionFontSize = v }
            }
            StudioSegmentedControl {
                Layout.fillWidth: true
                controlHeight: 24
                currentValue: root.captions.captionPlacement
                items: [
                    { label: "Top", value: 0 },
                    { label: "Middle", value: 1 },
                    { label: "Bottom", value: 2 }
                ]
                onSelected: function(v) { root.captions.captionPlacement = v }
            }
        }

        StudioSectionCard {
            title: "Spoken Word"
            iconName: "speed"
            RowLayout {
                Layout.fillWidth: true
                spacing: 4
                StudioToggle {
                    label: "Highlight"
                    checked: root.captions.wordHighlightEnabled
                    onToggled: function(on) { root.captions.wordHighlightEnabled = on }
                }
                StudioToggle {
                    label: "Pill"
                    enabled: root.captions.wordHighlightEnabled
                    checked: root.captions.wordHighlightPillEnabled
                    onToggled: function(on) { root.captions.wordHighlightPillEnabled = on }
                }
                Item { Layout.fillWidth: true }
                Swatches {
                    colors: ["#FFD91A", "#38BDF8", "#4ADE80", "#F472B6"]
                    current: root.captions.highlightColorHex
                    onPicked: function(hex) { root.captions.highlightColorHex = hex }
                }
            }
        }

        StudioSectionCard {
            title: "Keywords"
            iconName: "target"
            enabled: root.captions.cueCount > 0
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                StudioTextField {
                    id: keywordField
                    Layout.fillWidth: true
                    placeholderText: "Words or phrases, separated by commas"
                    text: root.captions.keywords
                    onAccepted: root.captions.setKeywords(text)
                    Connections {
                        target: root.captions
                        function onCuesChanged() { keywordField.text = root.captions.keywords }
                    }
                }
                StudioButton {
                    text: "Apply"
                    onClicked: root.captions.setKeywords(keywordField.text)
                }
            }
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "wand"
                text: "Suggest Keywords"
                tooltipText: "Fills in frequent words, names and numbers. Apply marks them."
                onClicked: keywordField.text = root.captions.suggestedKeywords()
            }
            RowLayout {
                Layout.fillWidth: true
                StudioToggle {
                    label: "Show keywords"
                    checked: root.captions.keywordStyleEnabled
                    onToggled: function(on) { root.captions.keywordStyleEnabled = on }
                }
                Item { Layout.fillWidth: true }
                Swatches {
                    colors: ["#FF6B5C", "#FFD91A", "#4ADE80", "#38BDF8", "#C084FC"]
                    current: root.captions.keywordColorHex
                    onPicked: function(hex) { root.captions.keywordColorHex = hex }
                }
            }
            StudioSlider {
                label: "Size"
                value: root.captions.keywordScale * 100
                minVal: 100.0; maxVal: 160.0; defaultValue: 100.0
                decimals: 0; suffix: " %"
                onEdited: function(v) { root.captions.keywordScale = v / 100 }
            }
        }
    }

    // ---- Translate ----
    Page {
        id: translatePage
        visible: root.section === 3
        readonly property var currentModel: {
            var models = root.captions.translationModels
            for (var i = 0; i < models.length; ++i) {
                if (models[i].id === root.captions.translationModelId) return models[i]
            }
            return null
        }

        StudioSectionCard {
            title: "Translate Captions"
            iconName: "text"
            collapsible: false

            StudioComboBox {
                id: modelBox
                Layout.fillWidth: true
                visible: root.captions.translationModels.length > 0
                model: root.captions.translationModels
                textRole: "name"
                valueRole: "id"
                onModelChanged: root.showEntry(modelBox, root.captions.translationModels, "id", root.captions.translationModelId)
                onActivated: function(idx) {
                    void(idx)
                    root.captions.translationModelId = currentValue
                }
            }
            StudioComboBox {
                Layout.fillWidth: true
                id: targetBox
                visible: translatePage.currentModel !== null && translatePage.currentModel.targets.length > 1
                model: translatePage.currentModel !== null ? translatePage.currentModel.targets : []
                textRole: "label"
                valueRole: "code"
                onModelChanged: root.showEntry(targetBox, translatePage.currentModel !== null ? translatePage.currentModel.targets : [],
                                               "code", root.captions.translationTarget)
                onActivated: function(idx) {
                    void(idx)
                    root.captions.translationTarget = currentValue
                }
            }
            Hint {
                visible: translatePage.currentModel !== null && translatePage.currentModel.problem.length > 0
                color: Theme.warning
                text: translatePage.currentModel !== null ? translatePage.currentModel.problem : ""
            }
            StudioButton {
                Layout.fillWidth: true
                primary: true
                enabled: !root.working && root.captions.cueCount > 0 && translatePage.currentModel !== null
                         && translatePage.currentModel.problem.length === 0
                iconName: "wand"
                text: "Translate"
                onClicked: root.captions.translateCaptions()
            }
            Hint {
                visible: root.captions.translationModels.length === 0
                text: "Offline translation needs a model. Put a folder with an OPUS-MT model in ONNX format "
                      + "(encoder_model.onnx, decoder_model.onnx, source.spm, vocab.json) into:"
            }
            RowLayout {
                Layout.fillWidth: true
                Hint {
                    text: root.captions.translationFolder
                    font.family: Theme.fontMono
                    elide: Text.ElideMiddle
                    wrapMode: Text.NoWrap
                }
                StudioIconButton {
                    iconName: "folder"
                    buttonSize: 24
                    tooltipText: "Open this folder"
                    onClicked: root.captions.openTranslationFolder()
                }
                StudioIconButton {
                    iconName: "sync"
                    buttonSize: 24
                    tooltipText: "Look for models again"
                    onClicked: root.captions.refreshTranslationModels()
                }
            }
        }

        StudioSectionCard {
            title: "Other Ways"
            iconName: "sync"
            StudioButton {
                Layout.fillWidth: true
                enabled: !root.working && root.captions.cueCount > 0
                text: "Translate Speech to English"
                tooltipText: "Uses the Whisper model chosen under Create"
                onClicked: root.captions.translateSpeechToEnglish()
            }
            StudioButton {
                Layout.fillWidth: true
                enabled: !root.working && root.captions.cueCount > 0
                iconName: "folder"
                text: "Import Translated Subtitles"
                tooltipText: "A .srt or .vtt file in another language, matched by time"
                onClicked: importTranslationDialog.open()
            }
            Hint { text: "Single translations can be typed or corrected under Edit." }
        }

        StudioSectionCard {
            title: "Bilingual Captions"
            iconName: "captions"
            enabled: root.captions.hasTranslations
            StudioSegmentedControl {
                Layout.fillWidth: true
                controlHeight: 26
                currentValue: root.captions.captionLanguages
                items: [
                    { label: "Both", value: 0 },
                    { label: "Original", value: 1 },
                    { label: "Translation", value: 2 }
                ]
                onSelected: function(v) { root.captions.captionLanguages = v }
            }
            StudioSlider {
                label: "2nd size"
                value: root.captions.translationScale * 100
                minVal: 40.0; maxVal: 120.0; defaultValue: 72.0
                decimals: 0; suffix: " %"
                onEdited: function(v) { root.captions.translationScale = v / 100 }
            }
            RowLayout {
                Layout.fillWidth: true
                Hint { text: "Color of the second language" }
                Swatches {
                    colors: ["#CCD6EB", "#FFFFFF", "#FFD91A", "#38BDF8", "#475569"]
                    current: root.captions.translationColorHex
                    onPicked: function(hex) { root.captions.translationColorHex = hex }
                }
            }
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "trash"
                text: "Remove Translations"
                onClicked: root.captions.clearTranslations()
            }
        }
    }

    // ---- Voice ----
    Page {
        visible: root.section === 4

        StudioSectionCard {
            title: "Voice"
            iconName: "volume"
            collapsible: false
            StudioComboBox {
                Layout.fillWidth: true
                id: voiceBox
                enabled: !root.speech.busy
                model: root.speech.voices
                textRole: "name"
                valueRole: "id"
                onModelChanged: root.showEntry(voiceBox, root.speech.voices, "id", root.speech.voiceId)
                onActivated: function(idx) {
                    void(idx)
                    root.speech.voiceId = currentValue
                }
            }
            StudioSlider {
                label: "Speed"
                value: root.speech.rate * 100
                minVal: 50.0; maxVal: 200.0; defaultValue: 100.0
                decimals: 0; suffix: " %"
                onEdited: function(v) { root.speech.rate = v / 100 }
            }
            StudioSlider {
                label: "Pitch"
                value: root.speech.pitch * 100
                minVal: 50.0; maxVal: 150.0; defaultValue: 100.0
                decimals: 0; suffix: " %"
                onEdited: function(v) { root.speech.pitch = v / 100 }
            }
            Hint { text: "These are the voices installed in Windows. Settings > Time & language > Speech adds more languages." }
        }

        StudioSectionCard {
            title: "Text to Speech"
            iconName: "microphone"
            Notes {
                id: speechText
                placeholderText: "Text to be spoken"
            }
            StudioToggle {
                label: "Add captions too"
                checked: root.speech.addCaptions
                onToggled: function(on) { root.speech.addCaptions = on }
            }
            Hint {
                visible: root.speech.addCaptions
                text: "They replace captions that are already at that time."
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                StudioButton {
                    enabled: root.speech.previewing || (speechText.text.trim().length > 0 && !root.speech.busy)
                    iconName: root.speech.previewing ? "stop" : "play"
                    text: root.speech.previewing ? "Stop" : "Listen"
                    onClicked: root.speech.togglePreview(speechText.text)
                }
                StudioButton {
                    Layout.fillWidth: true
                    primary: true
                    enabled: speechText.text.trim().length > 0 && !root.speech.busy
                    iconName: "plus"
                    text: "Add at Playhead"
                    onClicked: root.speech.speakText(speechText.text)
                }
            }
        }

        StudioSectionCard {
            title: "Read the Captions Aloud"
            iconName: "captions"
            enabled: root.captions.cueCount > 0
            StudioToggle {
                label: "Read the translation"
                enabled: root.captions.hasTranslations
                checked: root.speech.readTranslation
                onToggled: function(on) { root.speech.readTranslation = on }
            }
            StudioButton {
                Layout.fillWidth: true
                enabled: !root.speech.busy
                iconName: "volume"
                text: "Create Narration"
                onClicked: root.speech.speakCaptions()
            }
            Hint { text: "Every caption is read at its own time, a little faster where the next one comes soon." }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: root.speech.busy
            ProgressBar {
                Layout.fillWidth: true
                from: 0.0
                to: 1.0
                value: root.speech.progress
            }
            StudioIconButton {
                iconName: "close"
                buttonSize: 24
                tooltipText: "Cancel"
                onClicked: root.speech.cancel()
            }
        }
        Hint {
            visible: root.speech.statusText.length > 0
            text: root.speech.statusText
            color: root.speech.statusIsError ? Theme.warning : Theme.textSecondary
            font.pixelSize: Theme.sizeSection
        }
    }

    Hint {
        visible: !root.working && root.section !== 4 && text.length > 0
        text: root.workspace.project.statusMessage
        elide: Text.ElideRight
        wrapMode: Text.NoWrap
    }
}
