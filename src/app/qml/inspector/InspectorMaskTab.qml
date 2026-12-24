import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Inspector "Mask" Tab: Rect / Ellipse / Bezier Pen Masks & Planar Motion Tracker
ColumnLayout {
    id: tab
    required property var workspace
    readonly property var msk: tab.workspace.masks

    Layout.fillWidth: true
    spacing: Theme.sp8

    StudioSectionCard {
        title: "Bezier & Shape Masks"
        iconName: "mask"
        collapsible: false

        headerRight: [
            StudioBadge {
                visible: tab.msk.maskCount > 0
                mono: true
                text: String(tab.msk.maskCount)
                pillColor: Theme.tealSubtle
                pillBorder: "#115E59"
                labelColor: "#5EEAD4"
            }
        ]

        // Shape Creation Bar (Monochrome SVG Icons — zero emojis)
        RowLayout {
            Layout.fillWidth: true
            spacing: 4

            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "rect-shape"
                iconSize: 13
                text: "Rect"
                onClicked: tab.msk.addRectMask()
            }

            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "circle-shape"
                iconSize: 13
                text: "Ellipse"
                onClicked: tab.msk.addEllipseMask()
            }

            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: tab.msk.isPenToolActive ? "check" : "pen-tool"
                iconSize: 13
                activeState: tab.msk.isPenToolActive
                text: tab.msk.isPenToolActive ? "Done" : "Pen"
                tooltipText: "Draw curved Bezier points in Viewport; click start or Enter to close"
                onClicked: {
                    if (tab.msk.isPenToolActive) tab.msk.finishPenPath(true)
                    else tab.msk.startPenBezierMask()
                }
            }

            StudioIconButton {
                iconName: "polygon-shape"
                subtle: false
                buttonSize: 26
                iconSize: 13
                tooltipText: "Add 4-Point Editable Polygon Mask"
                onClicked: tab.msk.addPolygonBezierMask()
            }
        }

        // Viewport Overlay Mode Selector
        StudioSegmentedControl {
            Layout.fillWidth: true
            controlHeight: 24
            currentValue: (tab.msk.overlayMode === 2) ? 1 : tab.msk.overlayMode
            items: [
                { label: "Transform", value: 0 },
                { label: "Mask Edit", value: 1 },
                { label: "Tracker ROI", value: 3 }
            ]
            onSelected: function(v) { tab.msk.overlayMode = v }
        }

        // Mask Stack List
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            visible: tab.msk.maskCount > 0

            Repeater {
                model: tab.msk.masks
                delegate: Rectangle {
                    id: maskItemRow
                    required property var modelData
                    readonly property bool isSel: Boolean(modelData.selected)
                    Layout.fillWidth: true
                    height: 28
                    radius: Theme.radiusControl
                    color: isSel ? Theme.tealSubtle : Theme.bgRecessed
                    border.width: 1
                    border.color: isSel ? Theme.teal : Theme.borderSubtle

                    MouseArea {
                        anchors.fill: parent
                        onClicked: function(mouse) {
                            void(mouse)
                            tab.msk.selectedMaskIndex = Number(maskItemRow.modelData.index)
                            if (tab.msk.overlayMode === 0) tab.msk.overlayMode = 1
                        }
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 6
                        anchors.rightMargin: 4
                        spacing: 5

                        StudioToggle {
                            checked: Boolean(maskItemRow.modelData.enabled)
                            onToggled: function(on) {
                                tab.msk.selectedMaskIndex = Number(maskItemRow.modelData.index)
                                tab.msk.maskEnabled = on
                            }
                        }

                        StudioIcon {
                            name: {
                                var st = Number(maskItemRow.modelData.shapeType)
                                return st === 2 ? "pen-tool" : (st === 1 ? "circle-shape" : "rect-shape")
                            }
                            size: 12
                            iconColor: Theme.teal
                        }

                        Text {
                            text: String(maskItemRow.modelData.name)
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeSection
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }

                        StudioIcon {
                            visible: Boolean(maskItemRow.modelData.hasKeyframes)
                            name: "keyframe"
                            size: 10
                            filled: true
                            iconColor: Theme.warning
                        }

                        StudioIconButton {
                            iconName: "chevron-up"
                            buttonSize: 18; iconSize: 11
                            enabled: Number(maskItemRow.modelData.index) > 0
                            tooltipText: "Move Up"
                            onClicked: tab.msk.moveMaskOrder(
                                Number(maskItemRow.modelData.index),
                                Number(maskItemRow.modelData.index) - 1)
                        }

                        StudioIconButton {
                            iconName: "chevron-down"
                            buttonSize: 18; iconSize: 11
                            enabled: Number(maskItemRow.modelData.index) + 1 < tab.msk.maskCount
                            tooltipText: "Move Down"
                            onClicked: tab.msk.moveMaskOrder(
                                Number(maskItemRow.modelData.index),
                                Number(maskItemRow.modelData.index) + 1)
                        }

                        StudioIconButton {
                            iconName: "copy"
                            buttonSize: 18; iconSize: 11
                            tooltipText: "Duplicate Mask"
                            onClicked: tab.msk.duplicateMask(Number(maskItemRow.modelData.index))
                        }

                        StudioIconButton {
                            iconName: "trash"
                            buttonSize: 18; iconSize: 11
                            tooltipText: "Delete Mask"
                            onClicked: tab.msk.deleteMask(Number(maskItemRow.modelData.index))
                        }
                    }
                }
            }
        }

        // Selected Mask Properties
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 6
            visible: tab.msk.hasSelectedMask

            Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                StudioTextField {
                    Layout.fillWidth: true
                    implicitHeight: 26
                    text: tab.msk.maskName
                    onEditingFinished: tab.msk.maskName = text
                }

                StudioToggle {
                    label: "Invert"
                    checked: tab.msk.maskInverted
                    onToggled: function(on) { tab.msk.maskInverted = on }
                }

                StudioToggle {
                    visible: tab.msk.maskShapeType === 2
                    label: "Closed"
                    checked: tab.msk.maskClosed
                    onToggled: function(on) { tab.msk.maskClosed = on }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Text {
                    text: "Combine"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                }

                StudioComboBox {
                    Layout.fillWidth: true
                    implicitHeight: 24
                    model: ["Add", "Subtract", "Intersect"]
                    currentIndex: Math.max(0, Math.min(2, tab.msk.maskCombineMode))
                    onActivated: function(idx) { tab.msk.maskCombineMode = idx }
                }

                // Mask Shape Path Keyframe Navigator (`channelCode = 0`)
                RowLayout {
                    id: shpKfRow
                    spacing: 1
                    readonly property bool shpAnim: {
                        void(tab.msk.stateRevision)
                        return tab.msk.isMaskChannelAnimated(0)
                    }
                    readonly property bool shpAtKf: {
                        void(tab.msk.stateRevision)
                        return tab.msk.isMaskChannelAtKeyframe(0)
                    }
                    readonly property bool shpPrev: {
                        void(tab.msk.stateRevision)
                        return tab.msk.hasPrevMaskKeyframe(0)
                    }
                    readonly property bool shpNext: {
                        void(tab.msk.stateRevision)
                        return tab.msk.hasNextMaskKeyframe(0)
                    }

                    Text {
                        text: "Path"
                        color: shpKfRow.shpAnim ? Theme.teal : Theme.textMuted
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeMicro
                    }

                    StudioIconButton {
                        iconName: "chevron-left"
                        buttonSize: 16; iconSize: 11
                        enabled: shpKfRow.shpPrev
                        onClicked: tab.msk.seekPrevMaskKeyframe(0)
                    }

                    StudioIconButton {
                        iconName: "keyframe"
                        buttonSize: 18; iconSize: 11
                        iconFilled: shpKfRow.shpAtKf || shpKfRow.shpAnim
                        activeState: shpKfRow.shpAtKf
                        activeAccent: Theme.warning
                        activeBg: Theme.warningSubtle
                        tooltipText: "Toggle Mask Shape Keyframe"
                        onClicked: tab.msk.toggleMaskChannelKeyframe(0)
                    }

                    StudioIconButton {
                        iconName: "chevron-right"
                        buttonSize: 16; iconSize: 11
                        enabled: shpKfRow.shpNext
                        onClicked: tab.msk.seekNextMaskKeyframe(0)
                    }
                }
            }

            StudioSlider {
                label: "Feather"
                masksRef: tab.msk
                maskChannelCode: 1
                value: tab.msk.maskFeather
                minVal: 0.0; maxVal: 300.0; defaultValue: 0.0
                decimals: 1; suffix: " px"
                onDragStarted: tab.msk.beginViewportDrag()
                onDragEnded: tab.msk.endViewportDrag()
                onEdited: function(v) { tab.msk.maskFeather = v }
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 8
                rowSpacing: 6

                StudioSlider {
                    label: "Expansion"
                    masksRef: tab.msk
                    maskChannelCode: 2
                    value: tab.msk.maskExpansion
                    minVal: -200.0; maxVal: 200.0; defaultValue: 0.0
                    decimals: 1; suffix: " px"
                    onDragStarted: tab.msk.beginViewportDrag()
                    onDragEnded: tab.msk.endViewportDrag()
                    onEdited: function(v) { tab.msk.maskExpansion = v }
                }

                StudioSlider {
                    label: "Opacity"
                    masksRef: tab.msk
                    maskChannelCode: 3
                    value: tab.msk.maskOpacity * 100.0
                    minVal: 0.0; maxVal: 100.0; defaultValue: 100.0
                    decimals: 0; suffix: "%"
                    onDragStarted: tab.msk.beginViewportDrag()
                    onDragEnded: tab.msk.endViewportDrag()
                    onEdited: function(v) { tab.msk.maskOpacity = v / 100.0 }
                }
            }
        }
    }

    // Planar Motion Tracker
    StudioSectionCard {
        visible: tab.msk.canTrackSelectedClip
        title: "Motion Tracker"
        iconName: "target"

        headerRight: [
            StudioBadge {
                mono: true
                text: Math.round(tab.msk.lastConfidence * 100) + "%"
                pillColor: tab.msk.lastConfidence >= 0.70 ? Theme.successSubtle : Theme.warningSubtle
                pillBorder: tab.msk.lastConfidence >= 0.70 ? "#166534" : Theme.warning
                labelColor: tab.msk.lastConfidence >= 0.70 ? "#86EFAC" : "#FDE68A"
            }
        ]

        StudioSegmentedControl {
            Layout.fillWidth: true
            controlHeight: 24
            currentValue: tab.msk.trackerTargetMode
            items: [
                { label: "Track Mask", value: 0 },
                { label: "Attach Clip", value: 1 }
            ]
            onSelected: function(v) { tab.msk.trackerTargetMode = v }
        }

        StudioComboBox {
            visible: tab.msk.trackerTargetMode === 1
            Layout.fillWidth: true
            implicitHeight: 24
            model: tab.msk.attachableClips
            textRole: "label"
            valueRole: "clipId"
            currentIndex: Math.max(0, indexOfValue(tab.msk.attachedClipId))
            onActivated: function(idx) {
                void(idx)
                tab.msk.attachedClipId = String(currentValue)
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            StudioComboBox {
                Layout.fillWidth: true
                implicitHeight: 24
                model: ["Position", "Pos + Scale", "Pos + Scale + Rot"]
                currentIndex: tab.msk.trackerMotionMode
                onActivated: function(idx) { tab.msk.trackerMotionMode = idx }
            }

            StudioButton {
                visible: tab.msk.hasSelectedMask
                controlHeight: 24
                fontPixelSize: Theme.sizeMicro
                iconName: "target"
                iconSize: 11
                text: "Snap ROI"
                onClicked: {
                    tab.msk.snapTrackerRoiToSelectedMask()
                    tab.msk.overlayMode = 3
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 4

            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "step-back"
                iconSize: 12
                enabled: !tab.msk.isTracking
                text: "Track"
                onClicked: tab.msk.startTrackBackward()
            }

            StudioButton {
                controlHeight: 26
                fontPixelSize: Theme.sizeMicro
                enabled: !tab.msk.isTracking
                text: "-1f"
                onClicked: tab.msk.stepTrackBackward()
            }

            StudioButton {
                controlHeight: 26
                fontPixelSize: Theme.sizeMicro
                enabled: !tab.msk.isTracking
                text: "+1f"
                onClicked: tab.msk.stepTrackForward()
            }

            StudioButton {
                Layout.fillWidth: true
                primary: !tab.msk.isTracking
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "step-forward"
                iconSize: 12
                enabled: !tab.msk.isTracking
                text: "Track"
                onClicked: tab.msk.startTrackForward()
            }

            StudioButton {
                visible: tab.msk.isTracking
                danger: true
                controlHeight: 26
                text: "Stop"
                onClicked: tab.msk.stopTracking()
            }

            StudioIconButton {
                visible: !tab.msk.isTracking
                iconName: "reset"
                subtle: false
                buttonSize: 26
                tooltipText: "Reset Track"
                onClicked: tab.msk.resetTrack()
            }
        }

        ProgressBar {
            Layout.fillWidth: true
            visible: tab.msk.isTracking
            from: 0.0; to: 1.0; value: tab.msk.trackingProgress
        }

        Text {
            Layout.fillWidth: true
            text: tab.msk.trackerStatusText
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            elide: Text.ElideRight
        }
    }
}
