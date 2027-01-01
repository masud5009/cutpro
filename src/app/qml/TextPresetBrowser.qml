import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Text rail of the media bin: plain titles plus styles, title designs, lower thirds, animated and 3D
// titles, caption looks and the user's own `.cptext` presets.
ColumnLayout {
    id: browser
    required property var workspace
    readonly property var presets: browser.workspace.textPresets
    readonly property bool textSelected: browser.workspace.inspector.isTextClip

    spacing: Theme.sp8

    function useCard(card) {
        if (card.category === "Captions") browser.workspace.captions.applyTemplate(card.id)
        else browser.presets.insertPreset(card.id)
    }

    FileDialog {
        id: importDialog
        title: "Import Text Preset (.cptext)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["CutPro Text Preset (*.cptext)"]
        onAccepted: browser.presets.importPresetUrl(selectedFile)
    }

    FileDialog {
        id: exportDialog
        property string presetId: ""
        title: "Export Text Preset (.cptext)"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "cptext"
        nameFilters: ["CutPro Text Preset (*.cptext)"]
        onAccepted: browser.presets.exportPresetToUrl(presetId, selectedFile)
    }

    component PresetPopup: Popup {
        id: presetPopup
        required property string heading
        required property string message
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        width: 360
        padding: 16
        background: Rectangle {
            radius: Theme.radiusModal
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }
        default property alias body: popupBody.data

        contentItem: ColumnLayout {
            spacing: 12
            Text {
                Layout.fillWidth: true
                text: presetPopup.heading
                textFormat: Text.PlainText
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeHeading
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                text: presetPopup.message
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeBody
                wrapMode: Text.WordWrap
            }
            ColumnLayout {
                id: popupBody
                Layout.fillWidth: true
                spacing: 12
            }
        }
    }

    PresetPopup {
        id: deletePopup
        property string presetId: ""
        property string presetName: ""
        heading: "Delete '" + deletePopup.presetName + "'?"
        message: "The preset file is removed from your library. Text already on a timeline keeps its look."

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            StudioButton {
                text: "Cancel"
                onClicked: deletePopup.close()
            }
            StudioButton {
                danger: true
                text: "Delete"
                onClicked: {
                    browser.presets.deletePreset(deletePopup.presetId)
                    deletePopup.close()
                }
            }
        }
    }

    PresetPopup {
        id: savePopup
        heading: "Save text preset"
        message: "Saves the look, animation, position and sample wording of the selected text."
        onOpened: {
            presetNameField.text = ""
            presetNameField.forceActiveFocus()
        }

        function save() {
            if (browser.presets.saveSelectedAsPreset(presetNameField.text)) savePopup.close()
        }

        StudioTextField {
            id: presetNameField
            Layout.fillWidth: true
            placeholderText: "Preset name"
            maximumLength: 60
            onAccepted: savePopup.save()
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            StudioButton {
                text: "Cancel"
                onClicked: savePopup.close()
            }
            StudioButton {
                primary: true
                enabled: presetNameField.text.trim().length > 0
                text: "Save"
                onClicked: savePopup.save()
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 6

        Text {
            Layout.fillWidth: true
            text: "TEXT & TITLES"
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            font.weight: Font.Bold
            font.letterSpacing: 0.8
            elide: Text.ElideRight
        }
        StudioButton {
            primary: true
            controlHeight: 26
            iconName: "plus"
            iconSize: 13
            text: "Add Text"
            onClicked: browser.workspace.timeline.addTextClip("Title Text", -1.0, 3.0)
        }
    }

    StudioTextField {
        Layout.fillWidth: true
        implicitHeight: 28
        placeholderText: "Search text presets..."
        text: browser.presets.searchQuery
        onTextEdited: browser.presets.searchQuery = text
    }

    Flow {
        Layout.fillWidth: true
        spacing: 5

        Repeater {
            model: browser.presets.categories
            delegate: Rectangle {
                id: chip
                required property string modelData
                readonly property bool isSel: browser.presets.categoryFilter === chip.modelData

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
                    color: chip.isSel ? "#E0F7FA" : Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    font.weight: chip.isSel ? Font.DemiBold : Font.Medium
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        browser.presets.categoryFilter = chip.modelData
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 6

        Text {
            Layout.fillWidth: true
            text: browser.presets.statusText.length > 0
                  ? browser.presets.statusText
                  : (browser.presets.presets.length + " presets")
            textFormat: Text.PlainText
            color: browser.presets.statusIsError ? Theme.warning : Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            elide: Text.ElideRight
        }
        StudioIconButton {
            visible: browser.presets.statusText.length > 0
            iconName: "close"
            buttonSize: 18
            iconSize: 10
            tooltipText: "Dismiss"
            onClicked: browser.presets.clearStatus()
        }
        StudioButton {
            controlHeight: 22
            fontPixelSize: Theme.sizeMicro
            enabled: browser.textSelected
            text: "Save selected"
            onClicked: savePopup.open()
        }
        StudioButton {
            controlHeight: 22
            fontPixelSize: Theme.sizeMicro
            text: "Import"
            tooltipText: "Import a .cptext preset"
            onClicked: importDialog.open()
        }
    }

    // GridView only creates the cards in view
    GridView {
        id: grid
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        cellWidth: Math.floor(width / 2)
        cellHeight: 92
        model: browser.presets.presets
        ScrollBar.vertical: StudioScrollBar {}

        Text {
            anchors.centerIn: parent
            width: parent.width - 20
            visible: grid.count === 0
            text: browser.presets.categoryFilter === "My Presets" && browser.presets.searchQuery.length === 0
                  ? "No saved presets yet.\nSelect a text clip and choose Save selected."
                  : "No matching presets"
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
        }

        delegate: Item {
            id: cell
            required property var modelData
            readonly property bool isCaptionLook: cell.modelData.category === "Captions"
            width: grid.cellWidth
            height: grid.cellHeight

            Rectangle {
                anchors.fill: parent
                anchors.rightMargin: 8
                anchors.bottomMargin: 8
                radius: Theme.radiusCard
                color: cardHover.hovered ? Theme.bgHover : Theme.bgElevated
                border.color: cardHover.hovered ? Theme.borderStrong : Theme.borderSubtle
                border.width: 1

                HoverHandler { id: cardHover }
                ToolTip.visible: cardHover.hovered && !cardButtons.hovered
                ToolTip.delay: 600
                ToolTip.text: cell.isCaptionLook ? "Restyle all captions" : "Add at the playhead"

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        browser.useCard(cell.modelData)
                    }
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 6
                    spacing: 5

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: 4
                        color: "#3A4150" // Mid gray, so dark and light looks both stay readable

                        Image {
                            id: preview
                            anchors.fill: parent
                            anchors.margins: 4
                            asynchronous: true
                            fillMode: Image.PreserveAspectFit
                            sourceSize: Qt.size(Math.ceil(preview.width * Screen.devicePixelRatio),
                                                Math.ceil(preview.height * Screen.devicePixelRatio))
                            source: preview.width > 0 ? cell.modelData.previewSource : ""
                        }

                        Row {
                            id: cardButtons
                            readonly property bool hovered:
                                applyBtn.hovered || exportBtn.hovered || deleteBtn.hovered
                            visible: cardHover.hovered
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 2
                            spacing: 2

                            StudioIconButton {
                                id: applyBtn
                                visible: browser.textSelected
                                iconName: "wand"
                                subtle: false
                                buttonSize: 20
                                iconSize: 11
                                tooltipText: "Apply this look to the selected text"
                                onClicked: browser.presets.applyPresetToSelection(cell.modelData.id)
                            }
                            StudioIconButton {
                                id: exportBtn
                                visible: cell.modelData.isCustom
                                iconName: "export"
                                subtle: false
                                buttonSize: 20
                                iconSize: 11
                                tooltipText: "Export .cptext..."
                                onClicked: {
                                    exportDialog.presetId = cell.modelData.id
                                    exportDialog.open()
                                }
                            }
                            StudioIconButton {
                                id: deleteBtn
                                visible: cell.modelData.isCustom
                                iconName: "trash"
                                subtle: false
                                buttonSize: 20
                                iconSize: 11
                                tooltipText: "Delete preset"
                                onClicked: {
                                    deletePopup.presetId = cell.modelData.id
                                    deletePopup.presetName = cell.modelData.name
                                    deletePopup.open()
                                }
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: cell.modelData.name
                        textFormat: Text.PlainText
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeMicro
                        elide: Text.ElideRight
                    }
                }
            }
        }
    }
}
