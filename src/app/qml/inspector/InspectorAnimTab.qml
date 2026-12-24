import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Studio Inspector "Anim" Tab: Universal In / Out / Combo & Camera Motion / 3D Perspective & Motion Path
ColumnLayout {
    id: tab
    required property var workspace
    readonly property var insp: tab.workspace.inspector

    // 0 = In, 1 = Out, 2 = Combo, 3 = 3D
    property int animSubTab: 0

    function iconForCategory(cat) {
        var c = String(cat || "")
        if (c.indexOf("3D") >= 0) return "aspect-ratio"
        if (c.indexOf("Camera") >= 0) return "camera"
        if (c.indexOf("Spring") >= 0) return "speed"
        return "wand"
    }

    Layout.fillWidth: true
    spacing: Theme.sp8

    InspectorFollowCard { workspace: tab.workspace }

    StudioSegmentedControl {
        Layout.fillWidth: true
        currentValue: tab.animSubTab
        items: [
            { label: "In",    value: 0 },
            { label: "Out",   value: 1 },
            { label: "Combo", value: 2 },
            { label: "3D",    value: 3 }
        ]
        onSelected: function(val) { tab.animSubTab = val }
    }

    // =========================================================
    // SUB-TAB 0: ENTRY (`IN`) ANIMATIONS
    // =========================================================
    StudioSectionCard {
        visible: tab.animSubTab === 0
        title: "Entry Animation"
        iconName: "wand"
        collapsible: false

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: tab.insp.inAnimationType === 0 ? "No entrance motion" : "Active on clip start"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                Layout.fillWidth: true
            }
            StudioButton {
                visible: tab.insp.hasActiveClipAnimation
                controlHeight: 22
                fontPixelSize: Theme.sizeMicro
                iconName: "reset"
                iconSize: 11
                text: "Reset All"
                onClicked: tab.insp.resetClipAnimations()
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: 6
            columnSpacing: 6

            Repeater {
                model: tab.insp.inOutAnimationPresets

                delegate: Rectangle {
                    id: inCard
                    required property var modelData
                    readonly property int code: Number(modelData.code)
                    readonly property bool isCur: tab.insp.inAnimationType === code
                    readonly property bool showCard:
                        code === 0 || Boolean(modelData.forIn) || isCur

                    visible: showCard
                    Layout.fillWidth: true
                    height: 36
                    radius: Theme.radiusControl
                    color: inCard.isCur
                           ? Theme.accentSubtle
                           : (inHov.hovered ? Theme.bgHover : Theme.bgElevated)
                    border.width: inCard.isCur ? 1.5 : 1
                    border.color: inCard.isCur ? Theme.accent : Theme.borderSubtle

                    HoverHandler { id: inHov }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 7
                        spacing: 6

                        StudioIcon {
                            name: code === 0 ? "close" : tab.iconForCategory(inCard.modelData.category)
                            size: 12
                            iconColor: inCard.isCur ? Theme.accent : Theme.textMuted
                        }

                        Text {
                            Layout.fillWidth: true
                            text: String(inCard.modelData.name)
                            color: inCard.isCur ? Theme.textPrimary : Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeSection
                            font.weight: inCard.isCur ? Font.DemiBold : Font.Medium
                            elide: Text.ElideRight
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: function(mouse) {
                            void(mouse)
                            tab.insp.inAnimationType = inCard.code
                        }
                    }
                }
            }
        }

        StudioSlider {
            visible: tab.insp.inAnimationType > 0
            label: "In Duration"
            value: tab.insp.inAnimationDuration
            minVal: 0.05; maxVal: 3.5; defaultValue: 0.50
            decimals: 2; suffix: " s"
            onDragStarted: tab.insp.beginAnimDrag()
            onDragEnded: tab.insp.endAnimDrag()
            onEdited: function(v) { tab.insp.inAnimationDuration = v }
        }

        StudioSlider {
            visible: tab.insp.inAnimationType > 0
            label: "Intensity"
            value: tab.insp.inAnimationIntensity * 100.0
            minVal: 0.0; maxVal: 100.0; defaultValue: 100.0
            decimals: 0; suffix: "%"
            onDragStarted: tab.insp.beginAnimDrag()
            onDragEnded: tab.insp.endAnimDrag()
            onEdited: function(v) { tab.insp.inAnimationIntensity = v / 100.0 }
        }
    }

    // =========================================================
    // SUB-TAB 1: EXIT (`OUT`) ANIMATIONS
    // =========================================================
    StudioSectionCard {
        visible: tab.animSubTab === 1
        title: "Exit Animation"
        iconName: "wand"
        collapsible: false

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: tab.insp.outAnimationType === 0 ? "No exit motion" : "Active on clip tail"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                Layout.fillWidth: true
            }
            StudioButton {
                visible: tab.insp.hasActiveClipAnimation
                controlHeight: 22
                fontPixelSize: Theme.sizeMicro
                iconName: "reset"
                iconSize: 11
                text: "Reset All"
                onClicked: tab.insp.resetClipAnimations()
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: 6
            columnSpacing: 6

            Repeater {
                model: tab.insp.inOutAnimationPresets

                delegate: Rectangle {
                    id: outCard
                    required property var modelData
                    readonly property int code: Number(modelData.code)
                    readonly property bool isCur: tab.insp.outAnimationType === code
                    readonly property bool showCard:
                        code === 0 || Boolean(modelData.forOut) || isCur

                    visible: showCard
                    Layout.fillWidth: true
                    height: 36
                    radius: Theme.radiusControl
                    color: outCard.isCur
                           ? Theme.accentSubtle
                           : (outHov.hovered ? Theme.bgHover : Theme.bgElevated)
                    border.width: outCard.isCur ? 1.5 : 1
                    border.color: outCard.isCur ? Theme.accent : Theme.borderSubtle

                    HoverHandler { id: outHov }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 7
                        spacing: 6

                        StudioIcon {
                            name: code === 0 ? "close" : tab.iconForCategory(outCard.modelData.category)
                            size: 12
                            iconColor: outCard.isCur ? Theme.accent : Theme.textMuted
                        }

                        Text {
                            Layout.fillWidth: true
                            text: String(outCard.modelData.name)
                            color: outCard.isCur ? Theme.textPrimary : Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeSection
                            font.weight: outCard.isCur ? Font.DemiBold : Font.Medium
                            elide: Text.ElideRight
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: function(mouse) {
                            void(mouse)
                            tab.insp.outAnimationType = outCard.code
                        }
                    }
                }
            }
        }

        StudioSlider {
            visible: tab.insp.outAnimationType > 0
            label: "Out Duration"
            value: tab.insp.outAnimationDuration
            minVal: 0.05; maxVal: 3.5; defaultValue: 0.50
            decimals: 2; suffix: " s"
            onDragStarted: tab.insp.beginAnimDrag()
            onDragEnded: tab.insp.endAnimDrag()
            onEdited: function(v) { tab.insp.outAnimationDuration = v }
        }

        StudioSlider {
            visible: tab.insp.outAnimationType > 0
            label: "Intensity"
            value: tab.insp.outAnimationIntensity * 100.0
            minVal: 0.0; maxVal: 100.0; defaultValue: 100.0
            decimals: 0; suffix: "%"
            onDragStarted: tab.insp.beginAnimDrag()
            onDragEnded: tab.insp.endAnimDrag()
            onEdited: function(v) { tab.insp.outAnimationIntensity = v / 100.0 }
        }
    }

    // =========================================================
    // SUB-TAB 2: COMBO, LOOP & CAMERA MOVEMENT PRESETS
    // =========================================================
    StudioSectionCard {
        visible: tab.animSubTab === 2
        title: "Combo & Camera Motion"
        iconName: "camera"
        collapsible: false

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: "Continuous loop, handheld sway & 3D zoom"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            StudioButton {
                visible: tab.insp.hasActiveClipAnimation
                controlHeight: 22
                fontPixelSize: Theme.sizeMicro
                iconName: "reset"
                iconSize: 11
                text: "Reset"
                onClicked: tab.insp.resetClipAnimations()
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: 6
            columnSpacing: 6

            Repeater {
                model: tab.insp.comboAnimationPresets

                delegate: Rectangle {
                    id: comboCard
                    required property var modelData
                    readonly property int code: Number(modelData.code)
                    readonly property bool isCur: tab.insp.loopAnimationType === code

                    Layout.fillWidth: true
                    height: 38
                    radius: Theme.radiusControl
                    color: comboCard.isCur
                           ? Theme.accentSubtle
                           : (cmbHov.hovered ? Theme.bgHover : Theme.bgElevated)
                    border.width: comboCard.isCur ? 1.5 : 1
                    border.color: comboCard.isCur ? Theme.accent : Theme.borderSubtle

                    HoverHandler { id: cmbHov }

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 6
                        anchors.topMargin: 4
                        anchors.bottomMargin: 4
                        spacing: 1

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 5

                            StudioIcon {
                                name: code === 0 ? "close" : tab.iconForCategory(comboCard.modelData.category)
                                size: 12
                                iconColor: comboCard.isCur ? Theme.accent : Theme.textMuted
                            }

                            Text {
                                Layout.fillWidth: true
                                text: String(comboCard.modelData.name)
                                color: comboCard.isCur ? Theme.textPrimary : Theme.textSecondary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeSection
                                font.weight: comboCard.isCur ? Font.DemiBold : Font.Medium
                                elide: Text.ElideRight
                            }
                        }

                        Text {
                            visible: code > 0
                            text: String(comboCard.modelData.category)
                            color: Theme.textMuted
                            font.family: Theme.fontMono
                            font.pixelSize: 8
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: function(mouse) {
                            void(mouse)
                            tab.insp.loopAnimationType = comboCard.code
                        }
                    }
                }
            }
        }

        StudioSlider {
            visible: tab.insp.loopAnimationType > 0
            label: "Cycle / Pace"
            value: tab.insp.loopAnimationDuration
            minVal: 0.20; maxVal: 6.0; defaultValue: 1.50
            decimals: 2; suffix: " s"
            onDragStarted: tab.insp.beginAnimDrag()
            onDragEnded: tab.insp.endAnimDrag()
            onEdited: function(v) { tab.insp.loopAnimationDuration = v }
        }

        StudioSlider {
            visible: tab.insp.loopAnimationType > 0
            label: "Intensity"
            value: tab.insp.loopAnimationIntensity * 100.0
            minVal: 0.0; maxVal: 100.0; defaultValue: 100.0
            decimals: 0; suffix: "%"
            onDragStarted: tab.insp.beginAnimDrag()
            onDragEnded: tab.insp.endAnimDrag()
            onEdited: function(v) { tab.insp.loopAnimationIntensity = v / 100.0 }
        }
    }

    // =========================================================
    // SUB-TAB 3: 3D PERSPECTIVE & CUSTOM MOTION PATH
    // =========================================================
    ColumnLayout {
        visible: tab.animSubTab === 3
        Layout.fillWidth: true
        spacing: Theme.sp8

        StudioSectionCard {
            title: "3D Camera & Perspective"
            iconName: "aspect-ratio"
            collapsible: false

            RowLayout {
                Layout.fillWidth: true
                spacing: 5

                StudioButton {
                    Layout.fillWidth: true
                    controlHeight: 26
                    fontPixelSize: Theme.sizeMicro
                    activeState: tab.insp.loopAnimationType === 12
                    text: "3D Zoom In"
                    onClicked: tab.insp.applyQuick3DPreset("zoom_3d_in")
                }

                StudioButton {
                    Layout.fillWidth: true
                    controlHeight: 26
                    fontPixelSize: Theme.sizeMicro
                    activeState: tab.insp.loopAnimationType === 13
                    text: "3D Zoom Out"
                    onClicked: tab.insp.applyQuick3DPreset("zoom_3d_out")
                }

                StudioButton {
                    Layout.fillWidth: true
                    controlHeight: 26
                    fontPixelSize: Theme.sizeMicro
                    activeState: tab.insp.inAnimationType === 14
                    text: "3D Flip"
                    onClicked: tab.insp.applyQuick3DPreset("flip_3d")
                }
            }

            StudioSlider {
                label: "Rotate X (Pitch)"
                value: tab.insp.rotateXDegrees
                minVal: -75.0; maxVal: 75.0; defaultValue: 0.0
                decimals: 1; suffix: " deg"
                inspectorRef: tab.insp
                keyframeGraphRef: tab.workspace.keyframeGraph
                keyframeChannelId: 12
                onDragStarted: tab.insp.beginAnimDrag()
                onDragEnded: tab.insp.endAnimDrag()
                onEdited: function(v) { tab.insp.rotateXDegrees = v }
            }

            StudioSlider {
                label: "Rotate Y (Yaw)"
                value: tab.insp.rotateYDegrees
                minVal: -75.0; maxVal: 75.0; defaultValue: 0.0
                decimals: 1; suffix: " deg"
                inspectorRef: tab.insp
                keyframeGraphRef: tab.workspace.keyframeGraph
                keyframeChannelId: 13
                onDragStarted: tab.insp.beginAnimDrag()
                onDragEnded: tab.insp.endAnimDrag()
                onEdited: function(v) { tab.insp.rotateYDegrees = v }
            }

            StudioSlider {
                label: "Perspective FOV"
                value: tab.insp.perspectiveStrength * 100.0
                minVal: 0.0; maxVal: 200.0; defaultValue: 100.0
                decimals: 0; suffix: "%"
                onDragStarted: tab.insp.beginAnimDrag()
                onDragEnded: tab.insp.endAnimDrag()
                onEdited: function(v) { tab.insp.perspectiveStrength = v / 100.0 }
            }

            StudioSlider {
                label: "Z Depth"
                value: tab.insp.zDepthOffset
                minVal: -1.20; maxVal: 0.75; defaultValue: 0.0
                decimals: 2
                inspectorRef: tab.insp
                keyframeGraphRef: tab.workspace.keyframeGraph
                keyframeChannelId: 14
                onDragStarted: tab.insp.beginAnimDrag()
                onDragEnded: tab.insp.endAnimDrag()
                onEdited: function(v) { tab.insp.zDepthOffset = v }
            }

            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                StudioButton {
                    enabled: tab.insp.has3DPerspective
                    controlHeight: 24
                    fontPixelSize: Theme.sizeMicro
                    iconName: "reset"
                    iconSize: 11
                    text: "Reset 3D"
                    onClicked: tab.insp.reset3DTransform()
                }
            }
        }

        StudioSectionCard {
            title: "Custom Motion Path"
            iconName: "curve"
            collapsible: false

            StudioToggle {
                Layout.fillWidth: true
                label: "Show Motion Path on Viewport"
                checked: tab.insp.showMotionPath
                onToggled: function(on) { tab.insp.showMotionPath = on }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Text {
                    Layout.fillWidth: true
                    text: tab.insp.hasMotionPath
                          ? (tab.insp.motionPathWaypointCount + " path waypoints active")
                          : "Add 2+ position keyframes to draw path"
                    color: tab.insp.hasMotionPath ? Theme.teal : Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    elide: Text.ElideRight
                }

                StudioButton {
                    controlHeight: 24
                    fontPixelSize: Theme.sizeMicro
                    iconName: "keyframe"
                    iconSize: 11
                    text: "Add Point"
                    tooltipText: "Insert smooth Position X/Y keyframe at playhead"
                    onClicked: tab.insp.addMotionPathWaypointAtPlayhead()
                }
            }
        }
    }

    // =========================================================
    // STICKER PLAYBACK CONTROLS (`StickerClipSource`)
    // =========================================================
    StudioSectionCard {
        visible: tab.insp.isStickerClip
        title: "Sticker Playback"
        iconName: "sticker"
        collapsible: false

        StudioToggle {
            Layout.fillWidth: true
            label: "Loop Animated Sticker"
            checked: tab.insp.stickerLoop
            onToggled: function(on) { tab.insp.stickerLoop = on }
        }

        StudioSlider {
            label: "Playback Rate"
            value: tab.insp.stickerPlaybackRate
            minVal: 0.25; maxVal: 4.0; defaultValue: 1.0
            decimals: 2; suffix: "x"
            onEdited: function(v) { tab.insp.stickerPlaybackRate = v }
        }
    }
}
