import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Takes flicker and noise out of a video.
StudioSectionCard {
    id: card
    required property var workspace
    readonly property var tools: card.workspace.videoTools
    readonly property bool working: card.tools.job === "flicker"

    visible: card.tools.isVideo
    title: "Flicker and Noise"
    iconName: "wand"

    StudioToggle {
        Layout.fillWidth: true
        visible: !card.working
        enabled: card.tools.canEditVideo && !card.tools.busy
        label: "Remove Flicker"
        checked: card.tools.deflicker
        onToggled: function(on) { card.tools.deflicker = on }
    }

    StudioButton {
        Layout.fillWidth: true
        visible: card.working
        controlHeight: 26
        danger: true
        iconName: "close"
        text: "Stop"
        onClicked: card.tools.cancel()
    }

    ProgressBar {
        Layout.fillWidth: true
        visible: card.working
        from: 0.0; to: 1.0; value: card.tools.progress
    }

    StudioSlider {
        visible: card.tools.deflicker
        enabled: card.tools.canEditVideo
        label: "Flicker Strength"
        value: card.tools.deflickerStrength * 100.0
        minVal: 0.0; maxVal: 100.0; defaultValue: 100.0; decimals: 0; suffix: "%"
        onDragStarted: card.tools.beginAdjust()
        onDragEnded: card.tools.beginAdjust()
        onEdited: function(v) { card.tools.deflickerStrength = v / 100.0 }
    }

    StudioSlider {
        enabled: card.tools.canEditVideo
        label: "Reduce Noise"
        value: card.tools.noiseReduction * 100.0
        minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
        onDragStarted: card.tools.beginAdjust()
        onDragEnded: card.tools.beginAdjust()
        onEdited: function(v) { card.tools.noiseReduction = v / 100.0 }
    }

    Text {
        Layout.fillWidth: true
        visible: card.tools.statusFor === "flicker" && card.tools.statusText.length > 0
        text: card.tools.statusText
        color: card.tools.statusIsError ? Theme.warning : Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }
}
