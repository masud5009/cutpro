import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// GPU face retouch, makeup, and optional body retouch for video clips.
StudioSectionCard {
    id: card
    required property var workspace
    readonly property var tools: card.workspace.videoTools
    readonly property bool working: card.tools.job === "beauty"

    property string activeColorSlot: ""

    visible: card.tools.isVideo
    title: "Retouch & Makeup"
    iconName: "wand"

    ColorDialog {
        id: makeupColorDialog
        title: "Select Makeup Shade"
        options: ColorDialog.NoAlphaChannel
        onAccepted: {
            const hex = selectedColor.toString()
            if (card.activeColorSlot === "lip") card.tools.lipstickColor = hex
            else if (card.activeColorSlot === "blush") card.tools.blushColor = hex
            else if (card.activeColorSlot === "shadow") card.tools.eyeShadowColor = hex
            else if (card.activeColorSlot === "brow") card.tools.eyebrowColor = hex
        }
    }

    headerRight: [
        StudioToggle {
            enabled: card.tools.canEditVideo
            checked: card.tools.beautyEnabled
            onToggled: function(on) { card.tools.beautyEnabled = on }
        },
        StudioIconButton {
            visible: !card.tools.beautyIsIdentity
            enabled: card.tools.canEditVideo && !card.working
            iconName: "reset"
            buttonSize: 20
            iconSize: 11
            tooltipText: "Reset Retouch & Makeup"
            onClicked: card.tools.resetBeauty()
        }
    ]

    RowLayout {
        Layout.fillWidth: true
        spacing: 6

        StudioButton {
            Layout.fillWidth: true
            controlHeight: 26
            primary: !card.tools.beautyHasTracks && !card.working
            danger: card.working
            iconName: card.working ? "close" : "target"
            enabled: card.working || (card.tools.canEditVideo && !card.tools.busy)
            text: card.working
                  ? "Stop"
                  : (card.tools.beautyHasTracks ? "Re-analyze Faces" : "Find & Follow Faces")
            onClicked: {
                if (card.working) card.tools.cancel()
                else card.tools.analyzeFacesForBeauty()
            }
        }

        StudioIconButton {
            visible: card.tools.beautyHasTracks && !card.working
            enabled: card.tools.canEditVideo && !card.tools.busy
            iconName: "trash"
            buttonSize: 26
            tooltipText: "Clear Face Tracks"
            onClicked: card.tools.clearBeautyTracks()
        }
    }

    ProgressBar {
        Layout.fillWidth: true
        visible: card.working
        from: 0.0
        to: 1.0
        value: card.tools.progress
    }

    StudioComboBox {
        Layout.fillWidth: true
        implicitHeight: 26
        visible: card.tools.beautyHasTracks
        enabled: card.tools.canEditVideo && !card.working
        model: card.tools.beautyFaceOptions
        textRole: "label"
        valueRole: "id"
        currentIndex: Math.max(0, indexOfValue(card.tools.beautyTargetFaceId))
        onActivated: function(idx) {
            void(idx)
            card.tools.beautyTargetFaceId = Number(currentValue)
        }
    }

    Text {
        Layout.fillWidth: true
        visible: card.working || (card.tools.statusFor === "beauty" && card.tools.statusText.length > 0)
        text: card.tools.statusText
        color: card.tools.statusIsError ? Theme.warning : Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeMicro
        wrapMode: Text.WordWrap
    }

    Text {
        Layout.fillWidth: true
        visible: !card.tools.beautyHasTracks && !card.working
        text: "Follow faces once to keep skin retouch, makeup and reshaping locked smoothly onto each person."
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeMicro
        wrapMode: Text.WordWrap
    }

    // ---- Face ----
    StudioSectionCard {
        title: "Face"
        iconName: "sliders"
        collapsible: true
        expanded: true
        opacity: card.tools.beautyEnabled ? 1.0 : 0.55

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6
            enabled: card.tools.canEditVideo

            StudioSlider {
                label: "Smooth Skin"
                value: card.tools.faceSmooth * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.faceSmooth = v / 100.0 }
            }
            StudioSlider {
                label: "Even Tone"
                value: card.tools.faceEvenTone * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.faceEvenTone = v / 100.0 }
            }
            StudioSlider {
                label: "Brighten Skin"
                value: card.tools.faceBrighten * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.faceBrighten = v / 100.0 }
            }
            StudioSlider {
                label: "Dark Circles"
                value: card.tools.faceDarkCircles * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.faceDarkCircles = v / 100.0 }
            }
            StudioSlider {
                label: "Brighter Eyes"
                value: card.tools.faceBrightenEyes * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.faceBrightenEyes = v / 100.0 }
            }
            StudioSlider {
                label: "Whiter Teeth"
                value: card.tools.faceWhitenTeeth * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.faceWhitenTeeth = v / 100.0 }
            }
            StudioSlider {
                label: "Slim Face"
                value: card.tools.faceSlimFace * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.faceSlimFace = v / 100.0 }
            }
            StudioSlider {
                label: "Eye Size"
                value: card.tools.faceEnlargeEyes * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.faceEnlargeEyes = v / 100.0 }
            }
            StudioSlider {
                Layout.columnSpan: 2
                label: "Nose Size"
                value: card.tools.faceNoseSize * 100.0
                minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.faceNoseSize = v / 100.0 }
            }
        }
    }

    // ---- Makeup ----
    StudioSectionCard {
        title: "Makeup"
        iconName: "effects"
        collapsible: true
        expanded: false
        opacity: card.tools.beautyEnabled ? 1.0 : 0.55

        StudioComboBox {
            Layout.fillWidth: true
            implicitHeight: 26
            enabled: card.tools.canEditVideo
            displayText: {
                const pid = card.tools.makeupPresetId
                if (!pid || pid.length === 0) return "Custom Look"
                const list = card.tools.makeupPresets
                for (var i = 0; i < list.length; ++i) {
                    if (list[i].id === pid) return list[i].name
                }
                return "Choose Look..."
            }
            model: card.tools.makeupPresets
            textRole: "name"
            valueRole: "id"
            currentIndex: Math.max(0, indexOfValue(card.tools.makeupPresetId))
            onActivated: function(idx) {
                void(idx)
                card.tools.applyMakeupPreset(String(currentValue))
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 6
            enabled: card.tools.canEditVideo

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Rectangle {
                    width: 22; height: 22; radius: Theme.radiusControl
                    color: card.tools.lipstickColor
                    border.color: Theme.borderStrong; border.width: 1
                    MouseArea {
                        anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            card.activeColorSlot = "lip"
                            makeupColorDialog.selectedColor = card.tools.lipstickColor
                            makeupColorDialog.open()
                        }
                    }
                }
                StudioSlider {
                    Layout.fillWidth: true
                    label: "Lipstick"
                    value: card.tools.lipstickStrength * 100.0
                    minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                    onDragStarted: card.tools.beginAdjust()
                    onDragEnded: card.tools.beginAdjust()
                    onEdited: function(v) { card.tools.lipstickStrength = v / 100.0 }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Rectangle {
                    width: 22; height: 22; radius: Theme.radiusControl
                    color: card.tools.blushColor
                    border.color: Theme.borderStrong; border.width: 1
                    MouseArea {
                        anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            card.activeColorSlot = "blush"
                            makeupColorDialog.selectedColor = card.tools.blushColor
                            makeupColorDialog.open()
                        }
                    }
                }
                StudioSlider {
                    Layout.fillWidth: true
                    label: "Blush"
                    value: card.tools.blushStrength * 100.0
                    minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                    onDragStarted: card.tools.beginAdjust()
                    onDragEnded: card.tools.beginAdjust()
                    onEdited: function(v) { card.tools.blushStrength = v / 100.0 }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Rectangle {
                    width: 22; height: 22; radius: Theme.radiusControl
                    color: card.tools.eyeShadowColor
                    border.color: Theme.borderStrong; border.width: 1
                    MouseArea {
                        anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            card.activeColorSlot = "shadow"
                            makeupColorDialog.selectedColor = card.tools.eyeShadowColor
                            makeupColorDialog.open()
                        }
                    }
                }
                StudioSlider {
                    Layout.fillWidth: true
                    label: "Eye Shadow"
                    value: card.tools.eyeShadowStrength * 100.0
                    minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                    onDragStarted: card.tools.beginAdjust()
                    onDragEnded: card.tools.beginAdjust()
                    onEdited: function(v) { card.tools.eyeShadowStrength = v / 100.0 }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Rectangle {
                    width: 22; height: 22; radius: Theme.radiusControl
                    color: card.tools.eyebrowColor
                    border.color: Theme.borderStrong; border.width: 1
                    MouseArea {
                        anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            card.activeColorSlot = "brow"
                            makeupColorDialog.selectedColor = card.tools.eyebrowColor
                            makeupColorDialog.open()
                        }
                    }
                }
                StudioSlider {
                    Layout.fillWidth: true
                    label: "Eyebrows"
                    value: card.tools.eyebrowStrength * 100.0
                    minVal: 0.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                    onDragStarted: card.tools.beginAdjust()
                    onDragEnded: card.tools.beginAdjust()
                    onEdited: function(v) { card.tools.eyebrowStrength = v / 100.0 }
                }
            }
        }
    }

    // ---- Body ----
    StudioSectionCard {
        title: "Body"
        iconName: "aspect-ratio"
        collapsible: true
        expanded: false
        opacity: card.tools.beautyEnabled ? 1.0 : 0.55

        Rectangle {
            Layout.fillWidth: true
            visible: card.tools.beautyHasTracks && !card.tools.beautyBodyAvailable
            implicitHeight: bodyNoteRow.implicitHeight + 10
            radius: Theme.radiusControl
            color: Theme.warningSubtle
            border.color: Theme.warning

            RowLayout {
                id: bodyNoteRow
                anchors.fill: parent
                anchors.margins: 5
                spacing: 6
                StudioIcon { name: "warning"; size: 12; iconColor: Theme.warning }
                Text {
                    Layout.fillWidth: true
                    text: card.tools.beautyBodyUnavailableReason.length > 0
                          ? card.tools.beautyBodyUnavailableReason
                          : "Body retouch is unavailable because the torso and legs are not reliably visible in this clip."
                    color: "#FEF3C7"
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    wrapMode: Text.WordWrap
                }
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6
            enabled: card.tools.canEditVideo && card.tools.beautyBodyAvailable

            StudioSlider {
                label: "Slim Body"
                value: card.tools.bodySlim * 100.0
                minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.bodySlim = v / 100.0 }
            }
            StudioSlider {
                label: "Slim Waist"
                value: card.tools.bodyWaist * 100.0
                minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.bodyWaist = v / 100.0 }
            }
            StudioSlider {
                label: "Longer Legs"
                value: card.tools.bodyLegs * 100.0
                minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.bodyLegs = v / 100.0 }
            }
            StudioSlider {
                label: "Shoulders"
                value: card.tools.bodyShoulders * 100.0
                minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onDragStarted: card.tools.beginAdjust()
                onDragEnded: card.tools.beginAdjust()
                onEdited: function(v) { card.tools.bodyShoulders = v / 100.0 }
            }
        }
    }
}
