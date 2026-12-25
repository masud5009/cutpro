import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Modular CapCut Pro / DaVinci Resolve Tabbed Right Inspector
Rectangle {
    id: panel
    required property var workspace
    readonly property var insp: panel.workspace.inspector

    property string activeTabKey: "basic"

    color: Theme.bgPanel
    border.color: Theme.borderSubtle
    border.width: 1

    // Dynamically adapts sub-tabs to the selected clip type!
    readonly property var availableTabs: {
        void(panel.insp.stateRevision)
        if (!panel.insp.hasSelection) return []

        if (panel.insp.isTextClip) {
            return [
                { key: "text",  label: "Text",  icon: "text" },
                { key: "anim",  label: "Anim",  icon: "wand" },
                { key: "basic", label: "Basic", icon: "sliders" },
                { key: "fx",    label: "FX",    icon: "effects" },
                { key: "mask",  label: "Mask",  icon: "mask" }
            ]
        }
        if (panel.insp.isStickerClip) {
            return [
                { key: "basic", label: "Basic", icon: "sliders" },
                { key: "anim",  label: "Anim",  icon: "wand" },
                { key: "fx",    label: "FX",    icon: "effects" },
                { key: "mask",  label: "Mask",  icon: "mask" }
            ]
        }
        if (panel.insp.isAdjustmentClip) {
            return [
                { key: "color", label: "Color", icon: "color-wheels" },
                { key: "fx",    label: "FX",    icon: "effects" },
                { key: "mask",  label: "Mask",  icon: "mask" },
                { key: "basic", label: "Basic", icon: "sliders" }
            ]
        }
        if (!panel.insp.hasVideoControls && panel.insp.hasAudioControls) {
            var aTabs = [{ key: "audio", label: "Audio", icon: "volume" }]
            if (panel.insp.hasSpeedControls) {
                aTabs.push({ key: "speed", label: "Speed", icon: "speed" })
            }
            return aTabs
        }

        // Video / Image / Nested Sequence
        var vTabs = [
            { key: "basic", label: "Basic", icon: "sliders" },
            { key: "anim",  label: "Anim",  icon: "wand" },
            { key: "color", label: "Color", icon: "color-wheels" },
            { key: "fx",    label: "FX",    icon: "effects" },
            { key: "mask",  label: "Mask",  icon: "mask" }
        ]
        if (panel.insp.hasSpeedControls || panel.insp.isFreezeClip) {
            vTabs.push({ key: "speed", label: "Speed", icon: "speed" })
        }
        if (panel.insp.hasAudioControls) {
            vTabs.push({ key: "audio", label: "Audio", icon: "volume" })
        }
        return vTabs
    }

    onAvailableTabsChanged: {
        var tabs = panel.availableTabs
        if (!tabs || tabs.length === 0) return
        for (var i = 0; i < tabs.length; ++i) {
            if (tabs[i].key === panel.activeTabKey) return
        }
        panel.activeTabKey = String(tabs[0].key)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // =========================================================
        // 1. CALM EMPTY STATE (Canvas Ratio Quick Cards + Shortcuts)
        // =========================================================
        Flickable {
            visible: !panel.insp.hasSelection && !panel.insp.hasTransitionSelection
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: width
            contentHeight: emptyCol.implicitHeight + 24
            clip: true
            ScrollBar.vertical: StudioScrollBar {}

            ColumnLayout {
                id: emptyCol
                width: parent.width - 24
                x: 12
                y: 12
                spacing: Theme.sp12

                Text {
                    text: "SEQUENCE DETAILS"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    font.weight: Font.Bold
                    font.letterSpacing: 0.8
                }

                StudioSectionCard {
                    title: "Canvas Format"
                    iconName: "aspect-ratio"
                    collapsible: false

                    Text {
                        Layout.fillWidth: true
                        text: panel.workspace.project.activeSequenceName + "  ·  " +
                              panel.workspace.project.canvasSummaryText
                        color: Theme.textPrimary
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.sizeSection
                        elide: Text.ElideRight
                    }

                    GridLayout {
                        Layout.fillWidth: true
                        columns: 2
                        rowSpacing: 6
                        columnSpacing: 6

                        Repeater {
                            model: [
                                { id: "16x9_1080p", label: "16:9 HD",   w: 1920, h: 1080 },
                                { id: "9x16_1080p", label: "9:16 Reels",w: 1080, h: 1920 },
                                { id: "1x1_1080p",  label: "1:1 Square",w: 1080, h: 1080 },
                                { id: "4x5_1080p",  label: "4:5 Social",w: 1080, h: 1350 }
                            ]
                            delegate: StudioButton {
                                required property var modelData
                                Layout.fillWidth: true
                                controlHeight: 28
                                fontPixelSize: Theme.sizeSection
                                activeState: panel.workspace.project.sequenceWidth === modelData.w &&
                                             panel.workspace.project.sequenceHeight === modelData.h
                                text: String(modelData.label)
                                onClicked: panel.workspace.project.applyCanvasPreset(String(modelData.id))
                            }
                        }
                    }

                    StudioToggle {
                        Layout.fillWidth: true
                        label: "Blurred Canvas Backdrop"
                        checked: panel.workspace.project.canvasBackgroundMode === 1
                        onToggled: function(on) {
                            panel.workspace.project.canvasBackgroundMode = on ? 1 : 0
                        }
                    }
                }

                StudioSectionCard {
                    title: "Quick Shortcuts"
                    iconName: "sliders"
                    collapsible: false

                    Repeater {
                        model: [
                            { id: "play.toggle",    d: "Play / Pause" },
                            { id: "edit.split",     d: "Split at Playhead" },
                            { id: "tool.select",    d: "Select Tool" },
                            { id: "tool.ripple",    d: "Ripple Trim Tool" },
                            { id: "marker.add",     d: "Add Marker" },
                            { id: "edit.replace",   d: "Replace Clip" },
                            { id: "edit.duplicate", d: "Duplicate Clips" },
                            { id: "view.curves",    d: "Keyframe Curve Editor" }
                        ]
                        delegate: RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            Text {
                                text: String(modelData.d)
                                color: Theme.textSecondary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeSection
                                Layout.fillWidth: true
                            }
                            StudioBadge {
                                mono: true
                                visible: text.length > 0
                                text: String(panel.workspace.shortcuts.labels[modelData.id] || "")
                            }
                        }
                    }
                }
            }
        }

        // =========================================================
        // 2. DEDICATED TRANSITION INSPECTOR
        // =========================================================
        Flickable {
            visible: panel.insp.hasTransitionSelection
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: width
            contentHeight: transWrap.implicitHeight + 24
            clip: true
            ScrollBar.vertical: StudioScrollBar {}

            InspectorTransitionView {
                id: transWrap
                width: parent.width - 20
                x: 10
                y: 10
                workspace: panel.workspace
            }
        }

        // =========================================================
        // 3. MODULAR TABBED CLIP INSPECTOR
        // =========================================================
        ColumnLayout {
            visible: panel.insp.hasSelection && !panel.insp.hasTransitionSelection
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Compact Clip Title Strip
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 40
                color: Theme.bgPanelHeader

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 6

                    StudioIcon {
                        name: panel.insp.isTextClip
                              ? "text"
                              : (panel.insp.isStickerClip
                                 ? "sticker"
                                 : (panel.insp.isAdjustmentClip
                                    ? "adjustment"
                                    : (panel.insp.isNestedClip
                                       ? "nest"
                                       : (panel.insp.hasVideoControls ? "media" : "volume"))))
                        size: 14
                        iconColor: Theme.accent
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1

                        Text {
                            Layout.fillWidth: true
                            text: panel.insp.clipName
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                            font.weight: Font.DemiBold
                            elide: Text.ElideMiddle
                        }

                        Text {
                            Layout.fillWidth: true
                            text: panel.insp.clipTimingText
                            color: Theme.textMuted
                            font.family: Theme.fontMono
                            font.pixelSize: 9
                            elide: Text.ElideRight
                        }
                    }

                    StudioButton {
                        visible: panel.insp.isNestedClip
                        controlHeight: 22
                        fontPixelSize: Theme.sizeMicro
                        iconName: "nest"
                        iconSize: 11
                        text: "Open"
                        onClicked: panel.insp.openSelectedNestedSequence()
                    }
                }
            }

            // Horizontal Sub-Tab Bar
            Rectangle {
                Layout.fillWidth: true
                height: 34
                color: Theme.bgRecessed

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    spacing: 2

                    Repeater {
                        model: panel.availableTabs
                        delegate: Item {
                            id: subTabBtn
                            required property var modelData
                            readonly property bool isCur: panel.activeTabKey === String(modelData.key)

                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Accessible.role: Accessible.Button
                            Accessible.name: "Tab: " + String(subTabBtn.modelData.label)
                            Accessible.onPressAction: panel.activeTabKey = String(subTabBtn.modelData.key)

                            Rectangle {
                                anchors.fill: parent
                                anchors.topMargin: 4
                                anchors.bottomMargin: 4
                                radius: Theme.radiusBadge
                                color: subTabBtn.isCur
                                       ? Theme.bgHover
                                       : (subMouse.containsMouse ? "#151923" : "transparent")
                            }

                            Rectangle {
                                visible: subTabBtn.isCur
                                anchors.bottom: parent.bottom
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: Math.min(28, parent.width - 8)
                                height: 2
                                radius: 1
                                color: Theme.accent
                            }

                            RowLayout {
                                anchors.centerIn: parent
                                spacing: 4

                                StudioIcon {
                                    visible: subTabBtn.width > 54
                                    name: String(subTabBtn.modelData.icon)
                                    size: 12
                                    iconColor: subTabBtn.isCur ? Theme.accent : Theme.textMuted
                                }

                                Text {
                                    text: String(subTabBtn.modelData.label)
                                    color: subTabBtn.isCur ? Theme.textPrimary : Theme.textSecondary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeSection
                                    font.weight: subTabBtn.isCur ? Font.DemiBold : Font.Medium
                                }
                            }

                            MouseArea {
                                id: subMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: function(mouse) {
                                    void(mouse)
                                    panel.activeTabKey = String(subTabBtn.modelData.key)
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    anchors.bottom: parent.bottom
                    width: parent.width
                    height: 1
                    color: Theme.borderSubtle
                }
            }

            // Active Sub-Tab Body
            Flickable {
                id: tabScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: width
                contentHeight: tabStack.implicitHeight + 22
                clip: true
                ScrollBar.vertical: StudioScrollBar {}

                ColumnLayout {
                    id: tabStack
                    width: parent.width - 18
                    x: 9
                    y: 9
                    spacing: 0

                    InspectorBasicTab {
                        visible: panel.activeTabKey === "basic"
                        workspace: panel.workspace
                    }
                    InspectorColorTab {
                        visible: panel.activeTabKey === "color"
                        workspace: panel.workspace
                    }
                    InspectorFxTab {
                        visible: panel.activeTabKey === "fx"
                        workspace: panel.workspace
                    }
                    InspectorMaskTab {
                        visible: panel.activeTabKey === "mask"
                        workspace: panel.workspace
                    }
                    InspectorSpeedTab {
                        visible: panel.activeTabKey === "speed"
                        workspace: panel.workspace
                    }
                    InspectorAudioTab {
                        visible: panel.activeTabKey === "audio"
                        workspace: panel.workspace
                    }
                    InspectorTextTab {
                        visible: panel.activeTabKey === "text"
                        workspace: panel.workspace
                    }
                    InspectorAnimTab {
                        visible: panel.activeTabKey === "anim"
                        workspace: panel.workspace
                    }
                }
            }
        }
    }
}
