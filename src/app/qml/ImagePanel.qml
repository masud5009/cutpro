import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Images rail of the media bin: photo editing, retouching, cutouts, designs and picture generation.
ColumnLayout {
    id: root
    required property var workspace
    readonly property var images: root.workspace.images
    readonly property var recipe: root.images.recipe
    readonly property int background: Number(root.recipe.backgroundMode)

    // 0 = Edit, 1 = Retouch, 2 = Cutout, 3 = Design, 4 = Create
    property int section: 0

    spacing: Theme.sp8

    onSectionChanged: {
        root.images.brushMode = 0
        root.images.refreshModels()
    }
    onVisibleChanged: {
        if (root.visible) root.images.refreshModels()
        else root.images.brushMode = 0
    }

    readonly property var pictureFilters: ["Pictures (*.png *.jpg *.jpeg *.bmp *.webp *.tif *.tiff)", "All Files (*)"]

    FileDialog {
        id: openDialog
        title: "Open a Picture"
        fileMode: FileDialog.OpenFile
        nameFilters: root.pictureFilters
        onAccepted: root.images.openPicture(selectedFile)
    }
    FileDialog {
        id: backdropDialog
        title: "Choose a Background Picture"
        fileMode: FileDialog.OpenFile
        nameFilters: root.pictureFilters
        onAccepted: root.images.setBackgroundPicture(selectedFile)
    }
    FileDialog {
        id: saveDialog
        title: "Save the Edited Picture"
        fileMode: FileDialog.SaveFile
        nameFilters: ["PNG Picture (*.png)", "JPEG Picture (*.jpg)"]
        defaultSuffix: "png"
        onAccepted: root.images.savePicture(selectedFile)
    }

    component Hint: Text {
        Layout.fillWidth: true
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeMicro
        textFormat: Text.PlainText
        wrapMode: Text.WordWrap
    }

    // A slider for one amount of the recipe, shown in percent
    component Amount: StudioSlider {
        id: amount
        required property string name
        Layout.fillWidth: true
        value: Number(root.recipe[amount.name]) * 100
        minVal: 0
        maxVal: 100
        defaultValue: 0
        decimals: 0
        suffix: "%"
        onDragStarted: root.images.beginAdjust()
        onEdited: function(v) { root.images.setAmount(amount.name, v / 100) }
    }

    component BrushRow: RowLayout {
        id: brushRow
        required property int mode
        required property string label
        required property string tip
        property int count: 0
        spacing: 6
        StudioButton {
            Layout.fillWidth: true
            controlHeight: 26
            iconName: "brush"
            iconSize: 13
            text: brushRow.count > 0 ? brushRow.label + " (" + brushRow.count + ")" : brushRow.label
            tooltipText: brushRow.tip
            activeState: root.images.brushMode === brushRow.mode
            onClicked: root.images.brushMode = root.images.brushMode === brushRow.mode ? 0 : brushRow.mode
        }
    }

    component BrushSize: ColumnLayout {
        Layout.fillWidth: true
        visible: root.images.brushMode > 0
        spacing: 4
        StudioSlider {
            Layout.fillWidth: true
            label: "Brush size"
            value: root.images.brushSize * 100
            minVal: 0.4
            maxVal: 15
            defaultValue: 3
            suffix: "%"
            onEdited: function(v) { root.images.brushSize = v / 100 }
        }
        Hint {
            text: root.images.brushHint
            color: Theme.textSecondary
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 6
        Text {
            Layout.fillWidth: true
            text: "IMAGES"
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
            text: "Open"
            tooltipText: "Open a picture on a canvas of its own size"
            onClicked: openDialog.open()
        }
    }

    StudioSegmentedControl {
        Layout.fillWidth: true
        currentValue: root.section
        items: [
            { label: "Edit",    value: 0 },
            { label: "Retouch", value: 1 },
            { label: "Cutout",  value: 2 },
            { label: "Design",  value: 3 },
            { label: "Create",  value: 4 }
        ]
        onSelected: function(value) { root.section = value }
    }

    // ---- What is going on --------------------------------------------------------------------
    RowLayout {
        Layout.fillWidth: true
        spacing: 6
        visible: root.images.statusText.length > 0 || root.images.busy

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            Text {
                Layout.fillWidth: true
                text: root.images.statusText.length > 0 ? root.images.statusText : "Working on the picture..."
                textFormat: Text.PlainText
                color: root.images.statusIsError ? Theme.warning : Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                wrapMode: Text.WordWrap
            }
            Rectangle {
                Layout.fillWidth: true
                visible: root.images.busy
                implicitHeight: 3
                radius: 1.5
                color: Theme.bgRecessed
                Rectangle {
                    width: parent.width * Math.max(0.03, Math.min(1, root.images.progress))
                    height: parent.height
                    radius: 1.5
                    color: Theme.accent
                }
            }
        }
        StudioIconButton {
            iconName: "close"
            buttonSize: 18
            iconSize: 10
            tooltipText: root.images.busy ? "Cancel" : "Dismiss"
            onClicked: root.images.busy ? root.images.cancel() : root.images.clearStatus()
        }
    }

    // ---- The selected picture ----------------------------------------------------------------
    Rectangle {
        Layout.fillWidth: true
        visible: root.section < 3
        implicitHeight: pictureRow.implicitHeight + 12
        radius: Theme.radiusCard
        color: Theme.bgElevated
        border.width: 1
        border.color: Theme.borderSubtle

        RowLayout {
            id: pictureRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.leftMargin: 8
            anchors.rightMargin: 6
            spacing: 6
            StudioIcon {
                name: "image"
                size: 16
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                Text {
                    Layout.fillWidth: true
                    text: root.images.hasPicture ? root.images.pictureName : "No picture selected"
                    textFormat: Text.PlainText
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeBody
                    elide: Text.ElideMiddle
                }
                Hint {
                    text: root.images.hasPicture ? root.images.sizeText : "Select a picture on the timeline or open one"
                }
            }
            StudioIconButton {
                visible: root.images.hasPicture
                enabled: root.images.isEdited
                iconName: "reset"
                buttonSize: 26
                iconSize: 13
                tooltipText: "Back to the original picture"
                onClicked: root.images.resetPicture()
            }
            StudioIconButton {
                visible: root.images.hasPicture
                iconName: "export"
                buttonSize: 26
                iconSize: 13
                tooltipText: "Save this picture as a file"
                onClicked: saveDialog.open()
            }
        }
    }

    ScrollView {
        id: scroller
        Layout.fillWidth: true
        Layout.fillHeight: true
        visible: root.section < 3
        enabled: root.images.hasPicture
        opacity: enabled ? 1.0 : 0.45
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

            // ---- Edit ----
            StudioSectionCard {
                Layout.fillWidth: true
                visible: root.section === 0
                title: "Enhance"
                iconName: "wand"
                StudioButton {
                    Layout.fillWidth: true
                    controlHeight: 28
                    iconName: "wand"
                    iconSize: 13
                    text: "Enhance automatically"
                    onClicked: root.images.enhanceAutomatically()
                }
                Amount { name: "autoTone"; label: "Light and color" }
                Amount { name: "lowLight"; label: "Brighten shadows" }
                Amount { name: "denoise"; label: "Remove noise" }
                Amount { name: "detail"; label: "Detail" }
            }
            StudioSectionCard {
                Layout.fillWidth: true
                visible: root.section === 0
                title: "Remove"
                iconName: "brush"
                BrushRow {
                    Layout.fillWidth: true
                    mode: 1
                    label: "Remove objects"
                    tip: "Paint over an object in the preview to remove it"
                    count: Number(root.recipe.removeStrokeCount)
                }
                BrushSize { visible: root.images.brushMode === 1 }
                StudioButton {
                    Layout.fillWidth: true
                    visible: Number(root.recipe.removeStrokeCount) > 0
                    ghost: true
                    controlHeight: 24
                    text: "Bring back all objects"
                    onClicked: root.images.clearStrokes(1)
                }
                StudioToggle {
                    label: "Remove all text"
                    checked: Boolean(root.recipe.removeText)
                    onToggled: function(on) { root.images.setRemoveText(on) }
                }
                Hint {
                    text: root.images.hasRemovalModel ? "Uses the removal model in your models folder."
                                                      : "Fills the area from its surroundings. Works best on walls, sky, grass and other patterns."
                }
            }
            StudioSectionCard {
                Layout.fillWidth: true
                visible: root.section === 0
                title: "Size"
                iconName: "aspect-ratio"
                StudioSegmentedControl {
                    Layout.fillWidth: true
                    currentValue: Number(root.recipe.resizeWidth) + Number(root.recipe.resizeHeight) > 0 ? 0 : Number(root.recipe.upscale)
                    items: [
                        { label: "Original", value: 1 },
                        { label: "2x", value: 2, tip: "Upscale to twice the size" },
                        { label: "3x", value: 3, tip: "Upscale to three times the size" },
                        { label: "4x", value: 4, tip: "Upscale to four times the size" }
                    ]
                    onSelected: function(value) {
                        if (value === 1) root.images.setPictureSize(0, 0)
                        root.images.setUpscale(value)
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    StudioTextField {
                        id: widthField
                        Layout.fillWidth: true
                        placeholderText: "Width"
                        text: Number(root.recipe.resizeWidth) > 0 ? String(root.recipe.resizeWidth) : ""
                        validator: IntValidator { bottom: 0; top: 7680 }
                    }
                    Text {
                        text: "x"
                        color: Theme.textMuted
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeBody
                    }
                    StudioTextField {
                        id: heightField
                        Layout.fillWidth: true
                        placeholderText: "Height"
                        text: Number(root.recipe.resizeHeight) > 0 ? String(root.recipe.resizeHeight) : ""
                        validator: IntValidator { bottom: 0; top: 7680 }
                    }
                    StudioButton {
                        controlHeight: 26
                        text: "Resize"
                        onClicked: root.images.setPictureSize(Number(widthField.text), Number(heightField.text))
                    }
                }
                Hint { text: "With one side empty, the shape is kept. Crop, rotate and flip are in the inspector's Basic tab, filters and color in its Color tab." }
            }

            // ---- Retouch ----
            StudioSectionCard {
                Layout.fillWidth: true
                visible: root.section === 1
                title: "Face"
                iconName: "circle-shape"
                Amount { name: "smooth"; label: "Smooth skin" }
                Amount { name: "evenTone"; label: "Even skin tone" }
                Amount { name: "brighten"; label: "Brighten face" }
                Amount { name: "whitenTeeth"; label: "Whiten teeth" }
                Amount { name: "brightenEyes"; label: "Brighten eyes" }
                Amount { name: "enlargeEyes"; label: "Larger eyes" }
                Amount { name: "slimFace"; label: "Slimmer face" }
            }
            StudioSectionCard {
                Layout.fillWidth: true
                visible: root.section === 1
                title: "Body"
                iconName: "sliders"
                Amount { name: "slim"; label: "Slim"; minVal: -100 }
                Amount { name: "waist"; label: "Waist"; minVal: -100 }
                Amount { name: "shoulders"; label: "Shoulders"; minVal: -100 }
                Amount { name: "legs"; label: "Leg length"; minVal: -100 }
                Hint { text: "Faces are found on this computer. The body is located from the largest face, so it works for people who stand upright and face the camera. Straight lines close to the body can bend." }
            }

            // ---- Cutout ----
            StudioSectionCard {
                Layout.fillWidth: true
                visible: root.section === 2
                title: "Background"
                iconName: "scissors"
                GridLayout {
                    Layout.fillWidth: true
                    columns: 3
                    columnSpacing: 5
                    rowSpacing: 5
                    Repeater {
                        model: [
                            { label: "Keep", value: 0 }, { label: "Remove", value: 1 }, { label: "Blur", value: 4 },
                            { label: "Color", value: 2 }, { label: "Gradient", value: 3 }, { label: "Picture", value: 5 }
                        ]
                        delegate: StudioButton {
                            id: modeBtn
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            controlHeight: 28
                            text: modeBtn.modelData.label
                            activeState: root.background === modeBtn.modelData.value
                            onClicked: {
                                if (modeBtn.modelData.value === 5) backdropDialog.open()
                                else root.images.setBackgroundMode(modeBtn.modelData.value)
                            }
                        }
                    }
                }
                ImageColorRow {
                    visible: root.background === 2 || root.background === 3
                    label: root.background === 3 ? "Top" : "Color"
                    current: String(root.recipe.backgroundColor)
                    onPicked: function(hex) { root.images.setBackgroundColor(0, hex) }
                }
                ImageColorRow {
                    visible: root.background === 3
                    label: "Bottom"
                    current: String(root.recipe.backgroundColor2)
                    onPicked: function(hex) { root.images.setBackgroundColor(1, hex) }
                }
                Amount { visible: root.background === 4; name: "backgroundBlur"; label: "Blur"; defaultValue: 50 }
                Amount { visible: root.background > 0; name: "backgroundFeather"; label: "Soft edge"; defaultValue: 20 }
                Hint {
                    visible: root.background === 5
                    text: "Background: " + String(root.recipe.backgroundPicture)
                }
            }
            StudioSectionCard {
                Layout.fillWidth: true
                visible: root.section === 2
                title: "Cut out"
                iconName: "mask"
                StudioSegmentedControl {
                    Layout.fillWidth: true
                    currentValue: root.background > 0 ? Number(root.recipe.backgroundSubject) : -1
                    items: [
                        { label: "Whole subject", value: 0 },
                        { label: "Face only", value: 1, tip: "Cuts out the largest face along an oval" }
                    ]
                    onSelected: function(value) {
                        if (root.background === 0 && value === 0) root.images.setBackgroundMode(1)
                        root.images.setBackgroundSubject(value)
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    BrushRow {
                        Layout.fillWidth: true
                        mode: 2
                        label: "Keep"
                        tip: "Paint over parts that belong to the subject"
                        count: Number(root.recipe.keepStrokeCount)
                    }
                    BrushRow {
                        Layout.fillWidth: true
                        mode: 3
                        label: "Drop"
                        tip: "Paint over parts that belong to the background"
                        count: Number(root.recipe.dropStrokeCount)
                    }
                }
                BrushSize { visible: root.images.brushMode > 1 }
                StudioButton {
                    Layout.fillWidth: true
                    visible: Number(root.recipe.keepStrokeCount) + Number(root.recipe.dropStrokeCount) > 0
                    ghost: true
                    controlHeight: 24
                    text: "Clear corrections"
                    onClicked: root.images.clearStrokes(2)
                }
                Hint {
                    text: root.workspace.bgRemoval.selectedModelAvailable
                          ? "Uses the matting model chosen for background removal."
                          : "Tells the subject from the background by its colors. Correct it with the brushes, or install a matting model for hair and busy backgrounds."
                }
            }
        }
    }

    // ---- Design ----
    ImageDesigns {
        Layout.fillWidth: true
        Layout.fillHeight: true
        visible: root.section === 3
        workspace: root.workspace
    }

    // ---- Create ----
    ImageGenerator {
        Layout.fillWidth: true
        Layout.fillHeight: true
        visible: root.section === 4
        workspace: root.workspace
    }
}
