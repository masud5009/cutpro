import QtQuick
import QtQuick.Layouts
import CutPro.App

// Inspector "Basic" Tab: Spatial Transform2D, Blend Mode, Flip H/V, Motion Blur & Crop
ColumnLayout {
    id: tab
    required property var workspace
    readonly property var insp: tab.workspace.inspector
    readonly property var kg: tab.workspace.keyframeGraph

    Layout.fillWidth: true
    spacing: Theme.sp8

    StudioSectionCard {
        title: "Transform & Compositing"
        iconName: "sliders"
        collapsible: false

        headerRight: [
            StudioIconButton {
                iconName: "curve"
                buttonSize: 22
                iconSize: 13
                activeState: tab.kg.panelVisible
                tooltipText: "Toggle Keyframe Curve Editor (Shift+K)"
                onClicked: tab.kg.togglePanel()
            },
            StudioIconButton {
                iconName: "reset"
                buttonSize: 22
                iconSize: 13
                tooltipText: "Reset Transform & Crop"
                onClicked: tab.insp.resetTransform()
            }
        ]

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Text {
                text: "Blend"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                Layout.preferredWidth: 52
            }

            StudioComboBox {
                Layout.fillWidth: true
                implicitHeight: 26
                model: tab.insp.blendModes
                textRole: "label"
                valueRole: "mode"
                currentIndex: Math.max(0, indexOfValue(tab.insp.blendMode))
                onActivated: function(idx) {
                    void(idx)
                    tab.insp.blendMode = Number(currentValue)
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Text {
                text: "Mirror"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                Layout.preferredWidth: 52
            }

            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "flip-h"
                iconSize: 13
                activeState: tab.insp.flipHorizontal
                text: "Flip H"
                tooltipText: "Mirror clip horizontally around center"
                onClicked: tab.insp.toggleFlipHorizontal()
            }

            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "flip-v"
                iconSize: 13
                activeState: tab.insp.flipVertical
                text: "Flip V"
                tooltipText: "Mirror clip vertically around center"
                onClicked: tab.insp.toggleFlipVertical()
            }
        }

        StudioSlider {
            label: "Scale"
            inspectorRef: tab.insp
            keyframeGraphRef: tab.kg
            keyframeChannelId: 3
            uniformScaleChannel: true
            value: tab.insp.scale * 100.0
            minVal: 10.0
            maxVal: 300.0
            defaultValue: 100.0
            decimals: 0
            suffix: "%"
            onEdited: function(v) { tab.insp.scale = v / 100.0 }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6

            StudioSlider {
                label: "Pos X"
                inspectorRef: tab.insp
                keyframeGraphRef: tab.kg
                keyframeChannelId: 1
                value: tab.insp.posX
                minVal: -1.5
                maxVal: 1.5
                defaultValue: 0.0
                decimals: 2
                onEdited: function(v) { tab.insp.posX = v }
            }

            StudioSlider {
                label: "Pos Y"
                inspectorRef: tab.insp
                keyframeGraphRef: tab.kg
                keyframeChannelId: 2
                value: tab.insp.posY
                minVal: -1.5
                maxVal: 1.5
                defaultValue: 0.0
                decimals: 2
                onEdited: function(v) { tab.insp.posY = v }
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6

            StudioSlider {
                label: "Rotation"
                inspectorRef: tab.insp
                keyframeGraphRef: tab.kg
                keyframeChannelId: 5
                value: tab.insp.rotationDegrees
                minVal: -180.0
                maxVal: 180.0
                defaultValue: 0.0
                decimals: 1
                suffix: "°"
                onEdited: function(v) { tab.insp.rotationDegrees = v }
            }

            StudioSlider {
                label: "Opacity"
                inspectorRef: tab.insp
                keyframeGraphRef: tab.kg
                keyframeChannelId: 0
                value: tab.insp.opacity * 100.0
                minVal: 0.0
                maxVal: 100.0
                defaultValue: 100.0
                decimals: 0
                suffix: "%"
                onEdited: function(v) { tab.insp.opacity = v / 100.0 }
            }
        }
    }

    // Velocity-Weighted GPU Motion Blur
    StudioSectionCard {
        visible: !tab.insp.isAdjustmentClip
        title: "Motion Blur"
        iconName: "wand"
        expanded: tab.insp.motionBlurEnabled

        headerRight: [
            StudioToggle {
                checked: tab.insp.motionBlurEnabled
                onToggled: function(on) { tab.insp.motionBlurEnabled = on }
            }
        ]

        StudioSlider {
            enabled: tab.insp.motionBlurEnabled
            label: "Shutter Angle"
            value: tab.insp.motionBlurShutterAngle
            minVal: 0.0
            maxVal: 360.0
            defaultValue: 180.0
            decimals: 0
            suffix: "°"
            onEdited: function(v) { tab.insp.motionBlurShutterAngle = v }
        }

        RowLayout {
            Layout.fillWidth: true
            enabled: tab.insp.motionBlurEnabled
            spacing: 8

            Text {
                text: "Samples"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
            }

            StudioSegmentedControl {
                Layout.fillWidth: true
                controlHeight: 24
                currentValue: tab.insp.motionBlurSamples
                items: [
                    { label: "4x", value: 4 },
                    { label: "8x", value: 8 },
                    { label: "12x", value: 12 },
                    { label: "16x", value: 16 }
                ]
                onSelected: function(v) { tab.insp.motionBlurSamples = v }
            }
        }
    }

    InspectorReframeCard { workspace: tab.workspace }

    // Edge Crop (collapsed by default unless active to keep Basic clean)
    StudioSectionCard {
        title: "Crop"
        iconName: "aspect-ratio"
        expanded: (tab.insp.cropLeft > 0.001 || tab.insp.cropRight > 0.001 ||
                   tab.insp.cropTop > 0.001 || tab.insp.cropBottom > 0.001)

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6

            StudioSlider {
                label: "Left"
                inspectorRef: tab.insp
                keyframeGraphRef: tab.kg
                keyframeChannelId: 6
                value: tab.insp.cropLeft * 100.0
                minVal: 0.0
                maxVal: 80.0
                defaultValue: 0.0
                decimals: 0
                suffix: "%"
                onEdited: function(v) { tab.insp.cropLeft = v / 100.0 }
            }

            StudioSlider {
                label: "Right"
                inspectorRef: tab.insp
                keyframeGraphRef: tab.kg
                keyframeChannelId: 8
                value: tab.insp.cropRight * 100.0
                minVal: 0.0
                maxVal: 80.0
                defaultValue: 0.0
                decimals: 0
                suffix: "%"
                onEdited: function(v) { tab.insp.cropRight = v / 100.0 }
            }

            StudioSlider {
                label: "Top"
                inspectorRef: tab.insp
                keyframeGraphRef: tab.kg
                keyframeChannelId: 7
                value: tab.insp.cropTop * 100.0
                minVal: 0.0
                maxVal: 80.0
                defaultValue: 0.0
                decimals: 0
                suffix: "%"
                onEdited: function(v) { tab.insp.cropTop = v / 100.0 }
            }

            StudioSlider {
                label: "Bottom"
                inspectorRef: tab.insp
                keyframeGraphRef: tab.kg
                keyframeChannelId: 9
                value: tab.insp.cropBottom * 100.0
                minVal: 0.0
                maxVal: 80.0
                defaultValue: 0.0
                decimals: 0
                suffix: "%"
                onEdited: function(v) { tab.insp.cropBottom = v / 100.0 }
            }
        }
    }
}
