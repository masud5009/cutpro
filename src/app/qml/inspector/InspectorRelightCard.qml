import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// GPU virtual relighting card with movable 2D key light pad, color tint, softness, ambient,
// cutout matte subject weighting, and keyframes for position & strength.
StudioSectionCard {
    id: card
    required property var workspace
    readonly property var tools: card.workspace.videoTools

    visible: card.tools.isVideo
    title: "Relight"
    iconName: "effects"

    ColorDialog {
        id: lightColorDialog
        title: "Select Light Color"
        options: ColorDialog.NoAlphaChannel
        onAccepted: card.tools.relightColor = selectedColor.toString()
    }

    headerRight: [
        StudioToggle {
            enabled: card.tools.canEditVideo
            checked: card.tools.relightEnabled
            onToggled: function(on) { card.tools.relightEnabled = on }
        },
        StudioIconButton {
            visible: !card.tools.relightIsIdentity
            enabled: card.tools.canEditVideo
            iconName: "reset"
            buttonSize: 20
            iconSize: 11
            tooltipText: "Reset Relight"
            onClicked: card.tools.resetRelight()
        }
    ]

    // Interactive 2D light placement pad ([0 .. 1]^2 frame coordinates)
    Rectangle {
        id: lightPad
        Layout.fillWidth: true
        implicitHeight: 96
        radius: Theme.radiusControl
        color: "#0D1016"
        border.color: Theme.borderStrong
        border.width: 1
        clip: true
        opacity: card.tools.relightEnabled ? 1.0 : 0.50

        // Soft radial glow matching current light color & size
        Rectangle {
            readonly property real glowSize: Math.max(36, Math.min(180, card.tools.relightSize * 150))
            width: glowSize
            height: glowSize
            radius: glowSize * 0.5
            x: Math.max(-0.2, Math.min(1.2, card.tools.relightPosX)) * lightPad.width - width * 0.5
            y: Math.max(-0.2, Math.min(1.2, card.tools.relightPosY)) * lightPad.height - height * 0.5
            color: card.tools.relightColor
            opacity: 0.14 + 0.30 * card.tools.relightStrength
        }

        // Crosshair guide lines
        Rectangle {
            x: lightPad.width * 0.5; y: 0; width: 1; height: lightPad.height
            color: "#1F2633"
        }
        Rectangle {
            x: 0; y: lightPad.height * 0.5; width: lightPad.width; height: 1
            color: "#1F2633"
        }

        // Draggable light handle
        Rectangle {
            width: 14
            height: 14
            radius: 7
            x: Math.max(0.0, Math.min(1.0, card.tools.relightPosX)) * (lightPad.width - width)
            y: Math.max(0.0, Math.min(1.0, card.tools.relightPosY)) * (lightPad.height - height)
            color: card.tools.relightColor
            border.color: "#FFFFFF"
            border.width: 1.5
        }

        Text {
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            anchors.margins: 5
            text: "Drag to move light"
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
        }

        MouseArea {
            anchors.fill: parent
            enabled: card.tools.canEditVideo && card.tools.relightEnabled
            cursorShape: Qt.CrossCursor
            function updateFromMouse(mx, my) {
                const nx = Math.max(0.0, Math.min(1.0, mx / Math.max(1.0, lightPad.width)))
                const ny = Math.max(0.0, Math.min(1.0, my / Math.max(1.0, lightPad.height)))
                card.tools.setRelightPosition(nx, ny)
            }
            onPressed: function(mouse) {
                card.tools.beginAdjust()
                updateFromMouse(mouse.x, mouse.y)
            }
            onPositionChanged: function(mouse) {
                if (pressed) updateFromMouse(mouse.x, mouse.y)
            }
            onReleased: card.tools.beginAdjust()
        }
    }

    // Strength with keyframe button
    RowLayout {
        Layout.fillWidth: true
        spacing: 4
        enabled: card.tools.canEditVideo && card.tools.relightEnabled

        StudioSlider {
            Layout.fillWidth: true
            label: "Strength"
            value: card.tools.relightStrength * 100.0
            minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
            onDragStarted: card.tools.beginAdjust()
            onDragEnded: card.tools.beginAdjust()
            onEdited: function(v) { card.tools.relightStrength = v / 100.0 }
        }

        StudioIconButton {
            iconName: "keyframe"
            buttonSize: 22
            iconSize: 12
            activeState: card.tools.relightAtStrengthKeyframe
            tooltipText: card.tools.relightAtStrengthKeyframe
                         ? "Remove Strength Keyframe"
                         : (card.tools.relightHasStrengthKeyframes
                            ? "Add Strength Keyframe"
                            : "Animate Strength")
            onClicked: card.tools.toggleRelightStrengthKeyframe()
        }
    }

    // Position X/Y with keyframe button
    RowLayout {
        Layout.fillWidth: true
        spacing: 6
        enabled: card.tools.canEditVideo && card.tools.relightEnabled

        StudioSlider {
            Layout.fillWidth: true
            label: "Light X"
            value: card.tools.relightPosX * 100.0
            minVal: -50.0; maxVal: 150.0; defaultValue: 50.0; decimals: 0; suffix: "%"
            onDragStarted: card.tools.beginAdjust()
            onDragEnded: card.tools.beginAdjust()
            onEdited: function(v) { card.tools.relightPosX = v / 100.0 }
        }
        StudioSlider {
            Layout.fillWidth: true
            label: "Light Y"
            value: card.tools.relightPosY * 100.0
            minVal: -50.0; maxVal: 150.0; defaultValue: 30.0; decimals: 0; suffix: "%"
            onDragStarted: card.tools.beginAdjust()
            onDragEnded: card.tools.beginAdjust()
            onEdited: function(v) { card.tools.relightPosY = v / 100.0 }
        }

        StudioIconButton {
            iconName: "keyframe"
            buttonSize: 22
            iconSize: 12
            activeState: card.tools.relightAtPositionKeyframe
            tooltipText: card.tools.relightAtPositionKeyframe
                         ? "Remove Position Keyframe"
                         : (card.tools.relightHasPositionKeyframes
                            ? "Add Position Keyframe"
                            : "Animate Position")
            onClicked: card.tools.toggleRelightPositionKeyframe()
        }
    }

    // Color picker & quick temperature swatches
    RowLayout {
        Layout.fillWidth: true
        spacing: 6
        enabled: card.tools.canEditVideo && card.tools.relightEnabled

        Rectangle {
            width: 24
            height: 24
            radius: Theme.radiusControl
            color: card.tools.relightColor
            border.color: Theme.borderStrong
            border.width: 1
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    lightColorDialog.selectedColor = card.tools.relightColor
                    lightColorDialog.open()
                }
            }
        }

        Text {
            text: card.tools.relightColor
            color: Theme.textSecondary
            font.family: Theme.fontMono
            font.pixelSize: Theme.sizeSection
            Layout.fillWidth: true
        }

        Repeater {
            model: ["#FFF0D9", "#FFFFFF", "#CBE0FF", "#FFB980", "#E8B4FF"]
            delegate: Rectangle {
                required property string modelData
                width: 18
                height: 18
                radius: 4
                color: modelData
                border.color: card.tools.relightColor === modelData ? "#FFFFFF" : Theme.borderStrong
                border.width: card.tools.relightColor === modelData ? 1.5 : 1
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: card.tools.relightColor = modelData
                }
            }
        }
    }

    GridLayout {
        Layout.fillWidth: true
        columns: 2
        columnSpacing: 8
        rowSpacing: 6
        enabled: card.tools.canEditVideo && card.tools.relightEnabled

        StudioSlider {
            label: "Size"
            value: card.tools.relightSize * 100.0
            minVal: 5.0; maxVal: 200.0; defaultValue: 45.0; decimals: 0; suffix: "%"
            onDragStarted: card.tools.beginAdjust()
            onDragEnded: card.tools.beginAdjust()
            onEdited: function(v) { card.tools.relightSize = v / 100.0 }
        }
        StudioSlider {
            label: "Softness"
            value: card.tools.relightSoftness * 100.0
            minVal: 0.0; maxVal: 100.0; defaultValue: 65.0; decimals: 0; suffix: "%"
            onDragStarted: card.tools.beginAdjust()
            onDragEnded: card.tools.beginAdjust()
            onEdited: function(v) { card.tools.relightSoftness = v / 100.0 }
        }
        StudioSlider {
            label: "Ambient"
            value: card.tools.relightAmbient * 100.0
            minVal: 0.0; maxVal: 150.0; defaultValue: 65.0; decimals: 0; suffix: "%"
            onDragStarted: card.tools.beginAdjust()
            onDragEnded: card.tools.beginAdjust()
            onEdited: function(v) { card.tools.relightAmbient = v / 100.0 }
        }
        StudioSlider {
            label: "Subject Focus"
            value: card.tools.relightSubjectBoost * 100.0
            minVal: 0.0; maxVal: 100.0; defaultValue: 70.0; decimals: 0; suffix: "%"
            enabled: card.tools.canEditVideo && card.tools.relightHasMatte
            onDragStarted: card.tools.beginAdjust()
            onDragEnded: card.tools.beginAdjust()
            onEdited: function(v) { card.tools.relightSubjectBoost = v / 100.0 }
        }
    }

    Text {
        Layout.fillWidth: true
        text: card.tools.relightHasMatte
              ? "Cutout matte active: light focuses more strongly on the person than the background."
              : "Tip: generate an AI Matte above to light the person more than the background."
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeMicro
        wrapMode: Text.WordWrap
    }
}
