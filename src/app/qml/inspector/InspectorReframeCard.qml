import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Keeps the subject in the picture when a video is shown in another shape, or closer.
StudioSectionCard {
    id: card
    required property var workspace
    readonly property var tools: card.workspace.videoTools
    readonly property bool working: card.tools.job === "camera"

    visible: card.tools.isVideo
    title: "Auto Reframe"
    iconName: "camera"

    headerRight: [
        StudioToggle {
            visible: card.tools.hasCamera
            enabled: card.tools.canEditVideo
            checked: card.tools.cameraOn
            onToggled: function(on) { card.tools.cameraOn = on }
        }
    ]

    StudioSegmentedControl {
        Layout.fillWidth: true
        controlHeight: 26
        currentValue: card.tools.cameraTarget
        items: [
            { label: "Auto",   value: 0, tip: "Faces, or else what moves and stands out" },
            { label: "Face",   value: 1, tip: "Always follow the face" },
            { label: "Object", value: 2, tip: "Follow something you mark with a box" }
        ]
        onSelected: function(v) { card.tools.cameraTarget = v }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 4

        Repeater {
            model: [
                { id: "16x9_1080p", label: "16:9", w: 1920, h: 1080 },
                { id: "9x16_1080p", label: "9:16", w: 1080, h: 1920 },
                { id: "1x1_1080p",  label: "1:1",  w: 1080, h: 1080 },
                { id: "4x5_1080p",  label: "4:5",  w: 1080, h: 1350 }
            ]
            delegate: StudioButton {
                required property var modelData
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                controlHeight: 24
                fontPixelSize: Theme.sizeSection
                activeState: card.workspace.project.sequenceWidth * modelData.h ===
                             card.workspace.project.sequenceHeight * modelData.w
                text: String(modelData.label)
                onClicked: card.workspace.project.applyCanvasPreset(String(modelData.id))
            }
        }
    }

    Text {
        Layout.fillWidth: true
        visible: card.tools.marking === 2
        text: "Put the box in the preview around the object."
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 6

        StudioButton {
            Layout.fillWidth: true
            controlHeight: 26
            primary: !card.working && !card.tools.hasCamera
            danger: card.working
            iconName: card.working ? "close" : (card.tools.cameraTarget === 2 ? "target" : "camera")
            enabled: card.working || (!card.tools.busy && card.tools.canEditVideo)
            text: card.working ? "Stop"
                  : (card.tools.marking === 2 ? "Start Following"
                     : (card.tools.cameraTarget === 2 ? "Mark the Object"
                        : (card.tools.hasCamera ? "Reframe Again" : "Reframe Clip")))
            onClicked: {
                if (card.working) card.tools.cancel()
                else if (card.tools.marking === 2) card.tools.startMarked()
                else card.tools.startCamera()
            }
        }

        StudioButton {
            visible: !card.working && card.tools.videoClipCount > 1 && card.tools.cameraTarget !== 2
            controlHeight: 26
            enabled: !card.tools.busy
            text: "All " + card.tools.videoClipCount + " Clips"
            onClicked: card.tools.startCameraOnAll()
        }

        StudioIconButton {
            visible: card.tools.hasCamera && !card.working
            enabled: card.tools.canEditVideo
            iconName: "trash"
            buttonSize: 26
            tooltipText: "Remove Auto Reframe"
            onClicked: card.tools.removeCamera()
        }
    }

    ProgressBar {
        Layout.fillWidth: true
        visible: card.working
        from: 0.0; to: 1.0; value: card.tools.progress
    }

    GridLayout {
        Layout.fillWidth: true
        visible: card.tools.hasCamera
        enabled: card.tools.canEditVideo
        columns: 2
        columnSpacing: 8
        rowSpacing: 6

        StudioSlider {
            label: "Smoothness"
            value: card.tools.cameraSmoothness * 100.0
            minVal: 0.0; maxVal: 100.0; defaultValue: 50.0; decimals: 0; suffix: "%"
            onDragStarted: card.tools.beginAdjust()
            onDragEnded: card.tools.beginAdjust()
            onEdited: function(v) { card.tools.cameraSmoothness = v / 100.0 }
        }

        StudioSlider {
            label: "Zoom"
            value: card.tools.cameraZoom
            minVal: 1.0; maxVal: 4.0; defaultValue: 1.0; decimals: 2; suffix: "x"
            onDragStarted: card.tools.beginAdjust()
            onDragEnded: card.tools.beginAdjust()
            onEdited: function(v) { card.tools.cameraZoom = v }
        }
    }

    StudioToggle {
        Layout.fillWidth: true
        visible: card.tools.canKeepSize
        enabled: card.tools.canEditVideo
        label: "Keep the Subject the Same Size"
        checked: card.tools.cameraKeepSize
        onToggled: function(on) { card.tools.cameraKeepSize = on }
    }

    Text {
        Layout.fillWidth: true
        visible: card.tools.statusFor === "camera" && card.tools.statusText.length > 0
        text: card.tools.statusText
        color: card.tools.statusIsError ? Theme.warning : Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }
}
