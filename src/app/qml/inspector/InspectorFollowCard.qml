import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Makes a text, sticker or overlay move along with something in the video behind it.
StudioSectionCard {
    id: card
    required property var workspace
    readonly property var tools: card.workspace.videoTools
    readonly property bool working: card.tools.job === "follow"

    visible: card.tools.showFollow
    title: "Follow an Object"
    iconName: "target"

    Text {
        Layout.fillWidth: true
        visible: text.length > 0
        text: card.tools.marking === 1
              ? "Put the box in the preview around the object."
              : (card.tools.followHint.length > 0 ? card.tools.followHint
                 : (card.tools.following ? "" : "This clip moves along with something in the video."))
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
            primary: !card.working && !card.tools.following
            danger: card.working
            iconName: card.working ? "close" : "target"
            enabled: card.working || (!card.tools.busy && card.tools.canFollow)
            text: card.working ? "Stop"
                  : (card.tools.marking === 1 ? "Start Following"
                     : (card.tools.following ? "Follow Something Else" : "Mark the Object"))
            onClicked: {
                if (card.working) card.tools.cancel()
                else if (card.tools.marking === 1) card.tools.startMarked()
                else card.tools.markForFollow()
            }
        }

        StudioIconButton {
            visible: card.tools.following && !card.working && card.tools.marking !== 1
            iconName: "unlink"
            buttonSize: 26
            tooltipText: "Stop Following"
            onClicked: card.tools.stopFollowing()
        }
    }

    ProgressBar {
        Layout.fillWidth: true
        visible: card.working
        from: 0.0; to: 1.0; value: card.tools.progress
    }

    StudioToggle {
        Layout.fillWidth: true
        label: "Grow and Shrink with It"
        enabled: !card.tools.busy
        checked: card.tools.followSize
        onToggled: function(on) { card.tools.followSize = on }
    }

    StudioToggle {
        Layout.fillWidth: true
        label: "Turn with It"
        enabled: !card.tools.busy
        checked: card.tools.followRotation
        onToggled: function(on) { card.tools.followRotation = on }
    }

    StudioToggle {
        Layout.fillWidth: true
        label: "Place on Top of It"
        enabled: !card.tools.busy
        checked: card.tools.followCentered
        onToggled: function(on) { card.tools.followCentered = on }
    }

    StudioSlider {
        id: smooth
        property double shown: card.tools.followSmoothness * 100.0
        property bool dragging: false
        label: "Smoothness"
        enabled: !card.tools.busy
        value: smooth.shown
        minVal: 0.0; maxVal: 100.0; defaultValue: 25.0; decimals: 0; suffix: "%"
        onDragStarted: smooth.dragging = true
        // One change for the whole drag
        onDragEnded: {
            smooth.dragging = false
            card.tools.followSmoothness = smooth.shown / 100.0
            smooth.shown = Qt.binding(function() { return card.tools.followSmoothness * 100.0 })
        }
        onEdited: function(v) {
            smooth.shown = v
            if (!smooth.dragging) card.tools.followSmoothness = v / 100.0
        }
    }

    Text {
        Layout.fillWidth: true
        visible: card.tools.statusFor === "follow" && card.tools.statusText.length > 0
        text: card.tools.statusText
        color: card.tools.statusIsError ? Theme.warning : Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }
}
