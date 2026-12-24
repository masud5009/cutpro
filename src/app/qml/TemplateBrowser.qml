import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Ready-made videos by occasion, the user's own `.cptpl` files and the open places of the template
// in use.
ColumnLayout {
    id: browser
    required property var workspace
    readonly property var templates: browser.workspace.templates
    property string category: "All"
    property bool withMusic: true
    signal saveRequested()
    signal mediaRequested()

    spacing: Theme.sp8

    function useTemplate(id) {
        if (!browser.templates.applyTemplate(id)) return
        if (browser.withMusic && browser.templates.musicId.length > 0) {
            browser.workspace.audioStudio.useAsBackground(browser.templates.musicId)
        }
    }

    // `availableTemplates` is read so that the cards follow imports and saved templates
    property int revision: 0
    readonly property var cards: {
        void(browser.templates.availableTemplates)
        return browser.templates.queryTemplates(browser.category, searchField.text)
    }
    Connections {
        target: browser.templates
        function onTemplatesChanged() { browser.revision++ }
    }

    Popup {
        id: confirmApplyTemplatePopup
        property string pendingTemplateId: ""
        property string pendingTemplateName: ""

        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        width: 390
        padding: 16

        background: Rectangle {
            radius: Theme.radiusModal
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 12

            Text {
                textFormat: Text.PlainText
                text: "Apply Template '" + confirmApplyTemplatePopup.pendingTemplateName + "'?"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeHeading
                font.weight: Font.DemiBold
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }

            Text {
                text: "Your current project has unsaved edits. Applying a template starts a fresh timeline from this template."
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeBody
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }

                StudioButton {
                    text: "Cancel"
                    onClicked: confirmApplyTemplatePopup.close()
                }

                StudioButton {
                    primary: true
                    text: "Apply Template"
                    onClicked: {
                        browser.useTemplate(confirmApplyTemplatePopup.pendingTemplateId)
                        confirmApplyTemplatePopup.close()
                    }
                }
            }
        }
    }

    FileDialog {
        id: importTemplateDialog
        title: "Import CutPro Template (.cptpl)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["CutPro Template (*.cptpl)", "All Files (*)"]
        onAccepted: browser.templates.importTemplateUrl(selectedFile)
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 6

        Text {
            Layout.fillWidth: true
            text: "TEMPLATES"
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            font.weight: Font.Bold
            font.letterSpacing: 0.8
        }
        StudioButton {
            controlHeight: 26
            iconName: "folder"
            iconSize: 13
            text: "Import"
            tooltipText: "Import a .cptpl template"
            onClicked: importTemplateDialog.open()
        }
        StudioButton {
            controlHeight: 26
            iconName: "templates"
            iconSize: 13
            text: "Save"
            tooltipText: "Save this project as a template"
            onClicked: browser.saveRequested()
        }
    }

    // Active Project Placeholder Slots Drawer
    StudioSectionCard {
        visible: browser.templates.activeProjectHasPlaceholders
        // Makes room for the cards once every place is filled
        readonly property bool allFilled: browser.templates.unfilledSlotCount === 0
        onAllFilledChanged: expanded = !allFilled
        title: "Active Slots (" + browser.templates.filledSlotCount + "/" +
               browser.templates.totalSlotCount + ")"
        iconName: "templates"

        headerRight: [
            StudioSegmentedControl {
                controlHeight: 22
                currentValue: browser.templates.durationPolicyIndex
                items: [
                    { label: "Trim", value: 0 },
                    { label: "Speed", value: 1 }
                ]
                onSelected: function(v) { browser.templates.durationPolicyIndex = v }
            }
        ]

        RowLayout {
            visible: browser.templates.lastSwapWarning.length > 0
            Layout.fillWidth: true
            spacing: 5
            StudioIcon { name: "warning"; size: 12; iconColor: Theme.warning }
            Text {
                Layout.fillWidth: true
                text: browser.templates.lastSwapWarning
                color: "#FDE68A"
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                wrapMode: Text.WordWrap
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: browser.templates.unfilledSlotCount > 0
            spacing: 6
            StudioButton {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                controlHeight: 24
                fontPixelSize: Theme.sizeMicro
                text: "Fill from media"
                tooltipText: "Put your photos and videos into the open places, in order"
                onClicked: {
                    if (browser.workspace.mediaBin.count === 0) browser.mediaRequested()
                    else browser.templates.fillEmptySlots()
                }
            }
            StudioButton {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                controlHeight: 24
                fontPixelSize: Theme.sizeMicro
                enabled: !browser.workspace.library.busy
                text: "Fill with samples"
                tooltipText: "Try the template with built-in stock pictures"
                onClicked: browser.workspace.library.fillTemplateWithSamples()
            }
        }

        StudioButton {
            visible: browser.templates.musicId.length > 0
            enabled: !browser.workspace.audioStudio.busy
            Layout.fillWidth: true
            controlHeight: 24
            fontPixelSize: Theme.sizeMicro
            iconName: "music"
            iconSize: 12
            text: "Add its music: " + browser.templates.musicName
            onClicked: browser.workspace.audioStudio.useAsBackground(browser.templates.musicId)
        }

        ListView {
            id: activeSlotsList
            Layout.fillWidth: true
            implicitHeight: Math.min(168, contentHeight)
            clip: true
            spacing: 5
            model: browser.templates.activePlaceholderSlots
            ScrollBar.vertical: StudioScrollBar {}

            delegate: Rectangle {
                id: slotCard
                required property var modelData
                width: activeSlotsList.width
                height: 46
                radius: Theme.radiusControl
                color: slotDropArea.containsDrag
                       ? Theme.accentSubtle
                       : (slotCard.modelData.filled ? Theme.successSubtle : Theme.bgElevated)
                border.width: 1
                border.color: slotDropArea.containsDrag
                              ? Theme.accent
                              : (slotCard.modelData.filled ? "#166534" : Theme.borderStrong)

                DropArea {
                    id: slotDropArea
                    anchors.fill: parent
                    keys: ["text/x-cutpro-asset-id"]
                    onDropped: function(drop) {
                        var aid = (drop.source && drop.source.cutproAssetId)
                                  ? drop.source.cutproAssetId
                                  : ""
                        if (aid.length > 0) {
                            browser.templates.replacePlaceholderSlot(
                                slotCard.modelData.slotId, aid, -1)
                            drop.acceptProposedAction()
                        }
                    }
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    spacing: 6

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Text {
                            Layout.fillWidth: true
                            text: String(slotCard.modelData.label)
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeSection
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }

                        Text {
                            Layout.fillWidth: true
                            text: slotCard.modelData.expectedType + " / " + slotCard.modelData.durationText
                            color: Theme.textSecondary
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.sizeMicro
                            elide: Text.ElideRight
                        }
                    }

                    StudioButton {
                        controlHeight: 24
                        fontPixelSize: Theme.sizeMicro
                        text: "Replace"
                        onClicked: {
                            if (browser.workspace.mediaBin.count === 0) {
                                browser.mediaRequested()
                            } else {
                                browser.templates.replacePlaceholderSlot(
                                    slotCard.modelData.slotId, "", -1)
                            }
                        }
                    }
                }
            }
        }
    }

    LibraryStatus {
        Layout.fillWidth: true
        library: browser.workspace.library
    }

    StudioTextField {
        id: searchField
        Layout.fillWidth: true
        placeholderText: "Search templates..."
    }

    StudioChips {
        Layout.fillWidth: true
        model: browser.templates.categories
        current: browser.category
        onSelected: function(name) { browser.category = name }
    }

    GridView {
        id: grid
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        cellWidth: Math.floor(width / 2)
        cellHeight: 186
        model: browser.cards
        ScrollBar.vertical: StudioScrollBar {}

        Text {
            anchors.centerIn: parent
            width: parent.width - 20
            visible: grid.count === 0
            text: browser.category === "My Templates" && searchField.text.length === 0
                  ? "No templates of your own yet.\nSave a project as a template or import a .cptpl file."
                  : "No matching templates"
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
        }

        delegate: Item {
            id: cell
            required property var modelData
            width: grid.cellWidth
            height: grid.cellHeight

            Rectangle {
                anchors.fill: parent
                anchors.rightMargin: 8
                anchors.bottomMargin: 8
                radius: Theme.radiusCard
                color: hover.hovered ? Theme.bgHover : Theme.bgElevated
                border.color: hover.hovered ? Theme.borderStrong : Theme.borderSubtle
                border.width: 1

                HoverHandler { id: hover }
                ToolTip.visible: hover.hovered && cell.modelData.description.length > 0
                ToolTip.delay: 700
                ToolTip.text: cell.modelData.description

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        if (browser.workspace.project.isDirty) {
                            confirmApplyTemplatePopup.pendingTemplateId = cell.modelData.templateId
                            confirmApplyTemplatePopup.pendingTemplateName = cell.modelData.name
                            confirmApplyTemplatePopup.open()
                        } else {
                            browser.useTemplate(cell.modelData.templateId)
                        }
                    }
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 6
                    spacing: 4

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: 4
                        color: Theme.bgCanvas

                        LibraryPreview {
                            anchors.fill: parent
                            kind: "template"
                            itemId: cell.modelData.templateId
                            aspect: cell.modelData.aspect
                            playing: hover.hovered
                            frameMs: 260
                            revision: cell.modelData.isBuiltIn ? 0 : browser.revision
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: cell.modelData.name
                        textFormat: Text.PlainText
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeSection
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: cell.modelData.aspectLabel + "  /  " + cell.modelData.durationText + "  /  " +
                              cell.modelData.slotCount + (cell.modelData.slotCount === 1 ? " place" : " places")
                        color: Theme.textMuted
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeMicro
                        elide: Text.ElideRight
                    }
                }
            }
        }
    }

    StudioToggle {
        Layout.fillWidth: true
        label: "Add the matching music"
        checked: browser.withMusic
        onToggled: function(on) { browser.withMusic = on }
    }
}
