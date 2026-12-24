import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Makes pictures from a description with a model that the user has put into the models folder.
ColumnLayout {
    id: root
    required property var workspace
    readonly property var images: root.workspace.images
    readonly property var models: root.images.generatorModels
    property int shape: 0

    spacing: Theme.sp8

    component Hint: Text {
        Layout.fillWidth: true
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeMicro
        textFormat: Text.PlainText
        wrapMode: Text.WordWrap
    }

    StudioSectionCard {
        Layout.fillWidth: true
        title: "Describe the picture"
        iconName: "wand"

        ScrollView {
            Layout.fillWidth: true
            implicitHeight: 84
            TextArea {
                id: prompt
                placeholderText: "A lighthouse at sunset, oil painting"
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
                    border.color: prompt.activeFocus ? Theme.borderFocus : Theme.borderSubtle
                }
            }
        }
        StudioTextField {
            id: avoid
            Layout.fillWidth: true
            placeholderText: "What should not be in it (optional)"
        }
        StudioSegmentedControl {
            Layout.fillWidth: true
            currentValue: root.shape
            items: [
                { label: "Square", value: 0 },
                { label: "Wide", value: 1 },
                { label: "Tall", value: 2 }
            ]
            onSelected: function(value) { root.shape = value }
        }
        StudioTextField {
            id: seed
            Layout.fillWidth: true
            placeholderText: "Number, to get the same picture again (optional)"
            validator: IntValidator { bottom: 0 }
        }
        StudioButton {
            Layout.fillWidth: true
            primary: true
            controlHeight: 30
            iconName: "wand"
            iconSize: 13
            enabled: root.images.canGenerate && !root.images.busy && prompt.text.trim().length > 0
            text: "Create picture"
            onClicked: root.images.generate(prompt.text, avoid.text, root.shape, seed.text.length > 0 ? Number(seed.text) : -1)
        }
    }

    StudioSectionCard {
        Layout.fillWidth: true
        title: "Model"
        iconName: "folder"

        Repeater {
            model: root.models
            delegate: StudioButton {
                id: modelButton
                required property var modelData
                Layout.fillWidth: true
                controlHeight: 28
                enabled: modelButton.modelData.problem.length === 0
                activeState: root.images.generatorModelId === modelButton.modelData.id
                text: modelButton.modelData.problem.length > 0 ? modelButton.modelData.id + ": " + modelButton.modelData.problem : modelButton.modelData.id
                onClicked: root.images.generatorModelId = modelButton.modelData.id
            }
        }
        Hint {
            text: root.models.length > 0
                  ? "Pictures are made on this computer. Check the model's license before you publish them."
                  : "No model is installed. Put a Stable Diffusion 1.x or LCM model in ONNX format into its own folder there, with text_encoder, unet, vae_decoder and tokenizer inside. Such models take 2 to 4 GB."
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                iconName: "folder"
                iconSize: 13
                text: "Open folder"
                onClicked: root.images.openModelsFolder(true)
            }
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                iconName: "sync"
                iconSize: 13
                text: "Look again"
                onClicked: root.images.refreshModels()
            }
        }
    }
    Item { Layout.fillHeight: true }
}
