import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Collages, combined pictures, posters, thumbnails, memes and logos.
ColumnLayout {
    id: root
    required property var workspace
    readonly property var images: root.workspace.images
    property int kind: 0
    property bool transparent: false

    spacing: Theme.sp8

    FileDialog {
        id: photosDialog
        title: "Add Photos to the Design"
        fileMode: FileDialog.OpenFiles
        nameFilters: ["Pictures (*.png *.jpg *.jpeg *.bmp *.webp *.tif *.tiff)", "All Files (*)"]
        onAccepted: root.images.addPhotos(selectedFiles)
    }
    FileDialog {
        id: exportDialog
        title: "Save the Design as a Picture"
        fileMode: FileDialog.SaveFile
        nameFilters: root.transparent ? ["PNG Picture (*.png)"] : ["PNG Picture (*.png)", "JPEG Picture (*.jpg)"]
        defaultSuffix: "png"
        onAccepted: root.images.exportDesign(selectedFile, root.transparent, sizeControl.currentValue)
    }

    Flow {
        Layout.fillWidth: true
        spacing: 5
        Repeater {
            model: root.images.designKinds
            delegate: Rectangle {
                id: chip
                required property var modelData
                readonly property bool isSel: root.kind === chip.modelData.value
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
                    text: chip.modelData.label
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
                        root.kind = chip.modelData.value
                    }
                }
            }
        }
    }

    ScrollView {
        id: scroller
        Layout.fillWidth: true
        Layout.fillHeight: true
        contentWidth: availableWidth
        clip: true
        ScrollBar.vertical: StudioScrollBar {
            parent: scroller
            x: scroller.width - width
            height: scroller.availableHeight
        }

        ColumnLayout {
            width: scroller.availableWidth - 8
            spacing: Theme.sp8

            GridLayout {
                id: grid
                Layout.fillWidth: true
                columns: 3
                columnSpacing: 6
                rowSpacing: 6
                Repeater {
                    model: root.images.designTemplates(root.kind)
                    delegate: Rectangle {
                        id: card
                        required property var modelData
                        readonly property bool isCur: root.images.designTemplateId === card.modelData.id
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        implicitHeight: 92
                        radius: Theme.radiusCard
                        color: cardHover.hovered ? Theme.bgHover : Theme.bgElevated
                        border.width: card.isCur ? 2 : 1
                        border.color: card.isCur ? Theme.accent : Theme.borderSubtle
                        HoverHandler { id: cardHover }
                        ToolTip.visible: cardHover.hovered
                        ToolTip.delay: 600
                        ToolTip.text: root.images.isDesign && !card.isCur ? "Click: change this design. Double-click: start a new one" : "Start a new design"

                        ImageDesignPreview {
                            anchors.horizontalCenter: parent.horizontalCenter
                            y: 7 + (60 - height) / 2
                            design: card.modelData
                            readonly property real fit: Math.min((card.width - 14) / card.modelData.width, 60 / card.modelData.height)
                            width: card.modelData.width * fit
                            height: card.modelData.height * fit
                        }
                        Text {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: 6
                            horizontalAlignment: Text.AlignHCenter
                            text: card.modelData.name
                            color: Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeMicro
                            elide: Text.ElideRight
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: function(mouse) {
                                void(mouse)
                                if (root.images.isDesign && !card.isCur) root.images.changeTemplate(card.modelData.id)
                                else if (!root.images.isDesign) root.images.createDesign(card.modelData.id)
                            }
                            onDoubleClicked: function(mouse) {
                                void(mouse)
                                root.images.createDesign(card.modelData.id)
                            }
                        }
                    }
                }
            }

            StudioSectionCard {
                Layout.fillWidth: true
                visible: root.images.isDesign && root.images.designPhotoCount > 0
                title: "Photos"
                iconName: "image"
                StudioButton {
                    Layout.fillWidth: true
                    primary: root.images.openPhotoCount > 0
                    controlHeight: 28
                    iconName: "plus"
                    iconSize: 13
                    text: root.images.openPhotoCount > 0 ? "Add photos (" + root.images.openPhotoCount + " open)" : "Replace the selected photo"
                    onClicked: photosDialog.open()
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: 5
                    visible: root.images.projectPictures.length > 0
                    Repeater {
                        model: root.images.projectPictures
                        delegate: Rectangle {
                            id: thumb
                            required property var modelData
                            width: 46
                            height: 46
                            radius: 5
                            color: Theme.bgRecessed
                            border.width: 1
                            border.color: thumbHover.hovered ? Theme.accent : Theme.borderSubtle
                            HoverHandler { id: thumbHover }
                            ToolTip.visible: thumbHover.hovered
                            ToolTip.delay: 600
                            ToolTip.text: thumb.modelData.name
                            Image {
                                anchors.fill: parent
                                anchors.margins: 2
                                source: thumb.modelData.url
                                sourceSize.width: 92
                                sourceSize.height: 92
                                fillMode: Image.PreserveAspectCrop
                                autoTransform: true
                                asynchronous: true
                            }
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: function(mouse) {
                                    void(mouse)
                                    root.images.placePhoto(thumb.modelData.id)
                                }
                            }
                        }
                    }
                }
                StudioSlider {
                    Layout.fillWidth: true
                    label: "Spacing"
                    value: root.images.designGap * 100
                    minVal: 0
                    maxVal: 12
                    defaultValue: 2
                    suffix: "%"
                    onDragStarted: root.images.beginAdjust()
                    onEdited: function(v) { root.images.setGap(v / 100) }
                }
                StudioSlider {
                    Layout.fillWidth: true
                    label: "Round corners"
                    value: root.images.designCorner * 100
                    minVal: 0
                    maxVal: 50
                    defaultValue: 0
                    suffix: "%"
                    onDragStarted: root.images.beginAdjust()
                    onEdited: function(v) { root.images.setCorner(v / 100) }
                }
            }

            StudioSectionCard {
                Layout.fillWidth: true
                visible: root.images.isDesign && root.images.designTexts.length > 0
                title: "Texts"
                iconName: "text"
                Repeater {
                    model: root.images.designTexts.length
                    delegate: StudioTextField {
                        id: textField
                        required property int index
                        Layout.fillWidth: true
                        // Not while typing: the design may show the sample text or capitals instead
                        Binding on text {
                            when: !textField.activeFocus
                            value: root.images.designTexts[textField.index] || ""
                            restoreMode: Binding.RestoreNone
                        }
                        placeholderText: "Text " + (textField.index + 1)
                        onTextEdited: root.images.setDesignText(textField.index, text)
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: "Select a layer in the preview to move it or change its look in the inspector."
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    wrapMode: Text.WordWrap
                }
            }

            StudioSectionCard {
                Layout.fillWidth: true
                visible: root.images.isDesign
                title: "Colors"
                iconName: "pipette"
                Flow {
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: root.images.palettes
                        delegate: Rectangle {
                            id: palette
                            required property var modelData
                            width: 52
                            height: 26
                            radius: 6
                            color: palette.modelData.background
                            border.width: root.images.designPaletteId === palette.modelData.id ? 2 : 1
                            border.color: root.images.designPaletteId === palette.modelData.id ? Theme.accent : Theme.borderStrong
                            HoverHandler { id: paletteHover }
                            ToolTip.visible: paletteHover.hovered
                            ToolTip.delay: 600
                            ToolTip.text: palette.modelData.name
                            Row {
                                anchors.centerIn: parent
                                spacing: 5
                                Rectangle { width: 11; height: 11; radius: 5.5; color: palette.modelData.primary }
                                Rectangle { width: 11; height: 11; radius: 5.5; color: palette.modelData.accent }
                            }
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: function(mouse) {
                                    void(mouse)
                                    root.images.setPalette(palette.modelData.id)
                                }
                            }
                        }
                    }
                }
            }

            StudioSectionCard {
                Layout.fillWidth: true
                title: "Save as picture"
                iconName: "export"
                StudioSegmentedControl {
                    id: sizeControl
                    Layout.fillWidth: true
                    currentValue: 1
                    items: [
                        { label: "Canvas size", value: 1 },
                        { label: "2x", value: 2 },
                        { label: "3x", value: 3 }
                    ]
                    onSelected: function(value) { sizeControl.currentValue = value }
                }
                StudioToggle {
                    label: "Transparent background (PNG)"
                    checked: root.transparent
                    onToggled: function(on) { root.transparent = on }
                }
                StudioButton {
                    Layout.fillWidth: true
                    controlHeight: 28
                    iconName: "export"
                    iconSize: 13
                    text: "Save picture"
                    onClicked: exportDialog.open()
                }
            }
        }
    }
}
