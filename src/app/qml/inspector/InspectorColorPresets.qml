import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Looks for the Color tab: built-in ones, and the user's own to save, share and delete.
StudioSectionCard {
    id: card
    required property var workspace
    readonly property var library: card.workspace.colorPresets
    property bool showMine: false
    readonly property var shown: card.showMine ? card.library.customPresets : card.library.builtInPresets

    title: "Presets"
    iconName: "wand"

    headerRight: [
        StudioIconButton {
            iconName: "folder"
            buttonSize: 22
            iconSize: 13
            tooltipText: "Import a preset (.cpcolor)"
            onClicked: importDialog.open()
        },
        StudioIconButton {
            iconName: "plus"
            buttonSize: 22
            iconSize: 13
            enabled: card.workspace.inspector.hasActiveColorGrade
            tooltipText: "Save this clip's colors as a preset"
            onClicked: saveDialog.open()
        }
    ]

    FileDialog {
        id: importDialog
        title: "Import Color Preset"
        fileMode: FileDialog.OpenFile
        nameFilters: ["CutPro Color Preset (*.cpcolor)"]
        onAccepted: {
            if (card.library.importUrl(selectedFile)) card.showMine = true
        }
    }

    FileDialog {
        id: exportDialog
        property string presetId: ""
        title: "Export Color Preset"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "cpcolor"
        nameFilters: ["CutPro Color Preset (*.cpcolor)"]
        onAccepted: card.library.exportToUrl(presetId, selectedFile)
    }

    StudioDialog {
        id: saveDialog
        title: "Save Color Preset"
        subtitle: "Keeps everything in the Color tab, with a copy of the LUT file."
        iconName: "color-wheels"
        width: 380
        onOpened: {
            nameField.text = ""
            nameField.forceActiveFocus()
        }

        function save() {
            if (nameField.text.trim().length > 0 && card.library.saveSelected(nameField.text)) {
                card.showMine = true
                saveDialog.close()
            }
        }

        StudioTextField {
            id: nameField
            Layout.fillWidth: true
            placeholderText: "Preset name"
            maximumLength: 80
            onAccepted: saveDialog.save()
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            StudioButton {
                text: "Cancel"
                onClicked: saveDialog.close()
            }
            StudioButton {
                primary: true
                text: "Save"
                enabled: nameField.text.trim().length > 0
                onClicked: saveDialog.save()
            }
        }
    }

    StudioDialog {
        id: deleteDialog
        property string presetId: ""
        property string presetName: ""
        title: "Delete Preset"
        subtitle: "\"" + deleteDialog.presetName + "\" is removed from your presets. Clips that use it keep their look."
        iconName: "trash"
        width: 380

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            StudioButton {
                text: "Cancel"
                onClicked: deleteDialog.close()
            }
            StudioButton {
                danger: true
                text: "Delete"
                onClicked: {
                    card.library.remove(deleteDialog.presetId)
                    deleteDialog.close()
                }
            }
        }
    }

    Menu {
        id: presetMenu
        property string presetId: ""
        property string presetName: ""
        width: 160
        topPadding: 4
        bottomPadding: 4
        background: Rectangle {
            radius: Theme.radiusControl
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }
        StudioMenuItem {
            text: "Export..."
            onTriggered: {
                exportDialog.presetId = presetMenu.presetId
                exportDialog.open()
            }
        }
        StudioMenuItem {
            text: "Delete..."
            onTriggered: {
                deleteDialog.presetId = presetMenu.presetId
                deleteDialog.presetName = presetMenu.presetName
                deleteDialog.open()
            }
        }
    }

    function openMenu(preset, item, x, y) {
        presetMenu.presetId = preset.id
        presetMenu.presetName = preset.name
        presetMenu.popup(item, x, y)
    }

    StudioSegmentedControl {
        Layout.fillWidth: true
        controlHeight: 24
        currentValue: card.showMine ? 1 : 0
        items: [
            { label: "Built-in", value: 0 },
            { label: "My presets", value: 1 }
        ]
        onSelected: function(value) { card.showMine = value === 1 }
    }

    Text {
        Layout.fillWidth: true
        visible: card.shown.length === 0
        text: "Change the colors of a clip, then click + to keep them here."
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }

    Flow {
        id: grid
        Layout.fillWidth: true
        visible: card.shown.length > 0
        spacing: 6
        readonly property real cellWidth: Math.max(0, Math.floor((width - 2 * spacing) / 3))

        Repeater {
            model: card.shown

            delegate: Rectangle {
                id: cell
                required property var modelData
                readonly property bool isMine: String(modelData.id).startsWith("custom:")
                readonly property bool isActive: card.library.activePresetId === modelData.id

                width: grid.cellWidth
                height: Math.max(0, Math.round((grid.cellWidth - 6) * 9 / 16)) + 24
                radius: Theme.radiusControl
                color: cell.isActive ? Theme.accentSubtle : (hover.hovered ? Theme.bgHover : Theme.bgElevated)
                border.width: 1
                border.color: cell.isActive ? Theme.accent : Theme.borderSubtle

                HoverHandler { id: hover }
                ToolTip.visible: hover.hovered && label.truncated
                ToolTip.delay: 380
                ToolTip.text: cell.modelData.name

                LibraryPreview {
                    id: picture
                    x: 3
                    y: 3
                    width: parent.width - 6
                    height: Math.round(width * 9 / 16)
                    kind: "color"
                    itemId: cell.modelData.id
                    revision: cell.modelData.revision
                }
                Text {
                    id: label
                    anchors.top: picture.bottom
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: 5
                    anchors.rightMargin: 5
                    text: cell.modelData.name
                    textFormat: Text.PlainText
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        if (mouse.button === Qt.LeftButton) {
                            card.library.apply(cell.modelData.id)
                        } else if (cell.isMine) {
                            card.openMenu(cell.modelData, cell, mouse.x, mouse.y)
                        }
                    }
                }
                StudioIconButton {
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.margins: 5
                    visible: cell.isMine && hover.hovered
                    iconName: "more-horizontal"
                    subtle: false
                    buttonSize: 20
                    iconSize: 12
                    onClicked: card.openMenu(cell.modelData, cell, x, y + height)
                }
            }
        }
    }

    Text {
        Layout.fillWidth: true
        visible: card.library.statusText.length > 0
        text: card.library.statusText
        textFormat: Text.PlainText
        color: card.library.statusIsError ? Theme.warning : Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeMicro
        wrapMode: Text.WordWrap
    }
}
