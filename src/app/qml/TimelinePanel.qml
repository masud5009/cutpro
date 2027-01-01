import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import CutPro.App

// Professional Multi-Track Timeline (CapCut Desktop Pro / DaVinci Resolve aesthetic)
Rectangle {
    id: panel
    required property var workspace
    // For what the main window does by the id of its shortcut
    signal actionRequested(string actionId)

    function withKeys(text, actionId) {
        var keys = panel.workspace.shortcuts.labels[actionId]
        return keys ? text + " (" + keys + ")" : text
    }

    readonly property double pps: panel.workspace.timeline.pixelsPerSecond
    readonly property double sequenceFps: Math.max(1.0, panel.workspace.timeline.sequenceFps)
    readonly property double frameSpacingPx: pps / sequenceFps
    // Hide frame grid lines once frames are closer than 6 px apart.
    readonly property bool showFrameGrid: frameSpacingPx >= 6.0
    readonly property int headerWidth: 136
    readonly property int rulerHeight: 24
    readonly property int laneHeight: 50
    // Left padding before 00:00 so the 11px playhead head (5.5px half-width) is never clipped at 00:00.
    readonly property double timeZeroInsetPx: 8.0
    readonly property double contentDurationSec: Math.max(30.0, panel.workspace.timeline.totalDurationSeconds + 15.0)
    readonly property double canvasWidthPx: Math.max(timelineScroll.width, timeZeroInsetPx + contentDurationSec * pps)

    function secondsToCanvasX(sec) {
        return panel.timeZeroInsetPx + Math.max(0.0, sec) * panel.pps
    }

    function canvasXToSeconds(canvasX) {
        if (panel.pps <= 0.0) return 0.0
        return Math.max(0.0, (canvasX - panel.timeZeroInsetPx) / panel.pps)
    }

    color: Theme.bgPanel
    border.color: Theme.borderSubtle
    border.width: 1
    clip: true

    function fitTimelineToWindow() {
        var dur = Math.max(4.0, panel.workspace.timeline.totalDurationSeconds + 2.0)
        var availW = Math.max(240.0, timelineScroll.width - panel.timeZeroInsetPx - 32.0)
        panel.workspace.timeline.pixelsPerSecond = Math.max(10.0, Math.min(260.0, availW / dur))
        timelineScroll.contentX = 0
    }

    function buildClipStatusSummary(md) {
        var tags = []
        if (Boolean(md.isNestedSequence)) tags.push("Nested Sequence (double-click to open)")
        if (Boolean(md.isAdjustmentLayer)) tags.push("Adjustment Layer")
        if (Boolean(md.isGrouped)) tags.push("Grouped")
        if (Boolean(md.isFreezeFrame)) tags.push("Freeze Frame")
        if (Boolean(md.isSpeedRamp)) tags.push("Speed Ramp")
        else if (Boolean(md.hasCustomSpeed)) tags.push("Speed " + String(md.speedLabel))
        if (Boolean(md.isReversed)) tags.push("Reversed")
        if (Boolean(md.hasOpticalFlow)) tags.push("Optical Flow")
        if (Boolean(md.hasColorGrade)) tags.push(Boolean(md.hasLut) ? "Color Grade + 3D LUT" : "Color Grade")
        if (Boolean(md.hasFilter)) tags.push("Filter: " + String(md.filterName))
        if (Number(md.videoFxCount || 0) > 0) tags.push("Video FX: " + String(md.videoFxSummary))
        if (Boolean(md.hasClipAnimation)) tags.push("Anim: " + String(md.clipAnimationSummary))
        if (Boolean(md.has3DPerspective)) tags.push("3D Tilt")
        if (Boolean(md.hasChromaKey)) tags.push("Chroma Key")
        if (Boolean(md.hasBgRemoval)) tags.push(Boolean(md.bgMatteStale) ? "AI Cutout (Stale)" : "AI Cutout")
        if (Boolean(md.isStabilized)) tags.push("Stabilized")
        if (Boolean(md.isReframed)) tags.push("Auto Reframe")
        if (Boolean(md.isCleanedUp)) tags.push("Flicker or Noise Removed")
        if (Boolean(md.isFollowing)) tags.push("Follows an Object")
        if (Boolean(md.hasMotionBlur)) tags.push("Motion Blur")
        if (Boolean(md.hasMasks)) tags.push("Masked")
        if (Boolean(md.isFlipped)) tags.push("Mirrored")
        if (Boolean(md.hasCustomBlendMode)) tags.push("Blend: " + String(md.blendModeBadge))
        if (Boolean(md.hasSplitOffset)) tags.push("Split Edit: " + String(md.splitEditBadgeText))
        var hdr = String(md.name) + "  (" + Number(md.durationSec).toFixed(2) + "s)"
        return tags.length > 0 ? (hdr + "\n" + tags.join(" · ")) : hdr
    }

    function countActiveFxOnClip(md) {
        var n = 0
        if (Boolean(md.hasColorGrade)) ++n
        if (Boolean(md.hasFilter)) ++n
        n += Number(md.videoFxCount || 0)
        if (Boolean(md.hasClipAnimation)) ++n
        if (Boolean(md.has3DPerspective)) ++n
        if (Boolean(md.hasChromaKey)) ++n
        if (Boolean(md.hasBgRemoval)) ++n
        if (Boolean(md.isStabilized)) ++n
        if (Boolean(md.isReframed)) ++n
        if (Boolean(md.isCleanedUp)) ++n
        if (Boolean(md.isFollowing)) ++n
        if (Boolean(md.hasMotionBlur)) ++n
        if (Boolean(md.hasMasks)) ++n
        if (Boolean(md.isFlipped)) ++n
        if (Boolean(md.hasCustomBlendMode)) ++n
        return n
    }

    component StudioPopupMenu: Menu {
        topPadding: 4
        bottomPadding: 4
        leftPadding: 4
        rightPadding: 4
        width: 235

        delegate: MenuItem {
            id: mi
            implicitWidth: 227
            implicitHeight: 27
            contentItem: Text {
                text: mi.text
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeBody
                color: !mi.enabled ? Theme.textMuted : (mi.highlighted ? Theme.textPrimary : Theme.textSecondary)
                leftPadding: 8
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
            background: Rectangle {
                radius: 4
                color: mi.highlighted && mi.enabled ? Theme.bgHover : "transparent"
            }
        }

        background: Rectangle {
            radius: Theme.radiusCard
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }
    }

    // "More" Actions Menu (keeps center toolbar calm & uncluttered while preserving 100% of actions!)
    StudioPopupMenu {
        id: moreActionsMenu

        StudioMenuItem {
            text: "Freeze Frame (3s)"
            enabled: panel.workspace.timeline.canFreezeAtPlayhead
            onTriggered: panel.workspace.timeline.insertFreezeFrameAtPlayhead(3.0)
        }
        StudioMenuItem {
            text: panel.workspace.inspector.clipReversed ? "Unreverse Clip" : "Reverse Clip"
            enabled: panel.workspace.inspector.hasSpeedControls
            onTriggered: panel.workspace.inspector.clipReversed = !panel.workspace.inspector.clipReversed
        }
        StudioMenuItem {
            text: "Add Cross Dissolve"
            enabled: panel.workspace.timeline.selectedClipId.length > 0 ||
                     panel.workspace.timeline.selectedTransitionId.length > 0
            onTriggered: panel.workspace.timeline.applyTransitionToSelection("cross_dissolve", -1.0)
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Group Selected Clips"
            keys: panel.workspace.shortcuts.labels["edit.group"]
            enabled: panel.workspace.timeline.canGroupSelection
            onTriggered: panel.workspace.timeline.groupSelectedClips()
        }
        StudioMenuItem {
            text: "Ungroup Clips"
            keys: panel.workspace.shortcuts.labels["edit.ungroup"]
            enabled: panel.workspace.timeline.canUngroupSelection
            onTriggered: panel.workspace.timeline.ungroupSelectedClips()
        }
        StudioMenuItem {
            text: "Nest into Sequence"
            keys: panel.workspace.shortcuts.labels["edit.nest"]
            enabled: panel.workspace.timeline.selectedClipCount > 0
            onTriggered: panel.workspace.timeline.nestSelectedClips("")
        }
        StudioMenuItem {
            text: "Insert Adjustment Layer"
            keys: panel.workspace.shortcuts.labels["edit.adjustment"]
            onTriggered: panel.workspace.timeline.insertAdjustmentLayer(-1.0, 5.0)
        }
        StudioMenuItem {
            text: "Multi-Camera Clip..."
            onTriggered: panel.actionRequested("app.multicam")
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: panel.workspace.vfx.isStabilizing ? "Stop Video Stabilization" : "Stabilize Selected Clip"
            enabled: panel.workspace.vfx.canStabilizeClip || panel.workspace.vfx.isStabilizing
            onTriggered: {
                if (panel.workspace.vfx.isStabilizing) panel.workspace.vfx.cancelStabilization()
                else panel.workspace.vfx.analyzeAndStabilizeSelectedClip()
            }
        }
        StudioMenuItem {
            text: panel.workspace.vfx.isDetectingScenes ? "Stop Scene Cut Scan" : "Auto Detect & Split Scenes"
            enabled: panel.workspace.vfx.canDetectScenes || panel.workspace.vfx.isDetectingScenes
            onTriggered: {
                if (panel.workspace.vfx.isDetectingScenes) panel.workspace.vfx.cancelSceneDetection()
                else panel.workspace.vfx.detectAndSplitScenesOnSelectedClip()
            }
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: panel.workspace.renders.rendering ? "Stop Rendering" : "Render Slow Parts"
            keys: panel.workspace.renders.rendering ? "" : panel.workspace.shortcuts.labels["render.slowParts"]
            enabled: panel.workspace.renders.rendering || panel.workspace.renders.hasHeavyParts
            onTriggered: {
                if (panel.workspace.renders.rendering) panel.workspace.renders.stop()
                else panel.workspace.renders.renderHeavyParts()
            }
        }
        StudioMenuItem {
            text: "Render Selected Clips"
            keys: panel.workspace.shortcuts.labels["render.selection"]
            enabled: !panel.workspace.renders.rendering && panel.workspace.timeline.selectedClipCount > 0
            onTriggered: panel.workspace.renders.renderSelection()
        }
        StudioMenuItem {
            text: "Delete All Renders"
            enabled: panel.workspace.renders.hasRenders
            onTriggered: panel.workspace.renders.deleteRenders()
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Ripple Delete"
            keys: panel.workspace.shortcuts.labels["edit.rippleDelete"]
            enabled: panel.workspace.timeline.selectedClipId.length > 0
            onTriggered: panel.workspace.timeline.deleteSelectedClip(true)
        }
    }

    // Clip Right-Click Context Menu
    StudioPopupMenu {
        id: clipContextMenu

        StudioMenuItem {
            text: "Split at Playhead"
            keys: panel.workspace.shortcuts.labels["edit.split"]
            onTriggered: panel.workspace.timeline.splitAtPlayhead()
        }
        StudioMenuItem {
            text: "Duplicate"
            keys: panel.workspace.shortcuts.labels["edit.duplicate"]
            enabled: panel.workspace.timeline.selectedClipCount > 0
            onTriggered: panel.workspace.timeline.duplicateSelectedClips()
        }
        StudioMenuItem {
            text: "Copy"
            keys: panel.workspace.shortcuts.labels["edit.copy"]
            enabled: panel.workspace.timeline.selectedClipCount > 0
            onTriggered: panel.workspace.timeline.copySelectedClips()
        }
        StudioMenuItem {
            text: "Copy Attributes"
            keys: panel.workspace.shortcuts.labels["edit.copyAttributes"]
            enabled: panel.workspace.clipTools.canCopyAttributes
            onTriggered: panel.actionRequested("edit.copyAttributes")
        }
        StudioMenuItem {
            text: "Paste Attributes..."
            keys: panel.workspace.shortcuts.labels["edit.pasteAttributes"]
            enabled: panel.workspace.clipTools.canPasteAttributes
            onTriggered: panel.actionRequested("edit.pasteAttributes")
        }
        StudioMenuItem {
            text: "Replace Clip..."
            keys: panel.workspace.shortcuts.labels["edit.replace"]
            enabled: panel.workspace.clipTools.canReplace
            onTriggered: panel.actionRequested("edit.replace")
        }
        StudioMenuItem {
            text: "Delete"
            keys: panel.workspace.shortcuts.labels["edit.delete"]
            onTriggered: panel.workspace.timeline.deleteSelectedClip(false)
        }
        StudioMenuItem {
            text: "Ripple Delete"
            keys: panel.workspace.shortcuts.labels["edit.rippleDelete"]
            onTriggered: panel.workspace.timeline.deleteSelectedClip(true)
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Detach Audio"
            enabled: panel.workspace.audioStudio.canDetach
            onTriggered: panel.workspace.audioStudio.detachSelectedAudio()
        }
        StudioMenuItem {
            text: "Merge Audio Clips"
            enabled: panel.workspace.audioStudio.mergeableCount > 1 && !panel.workspace.audioStudio.busy
            onTriggered: panel.workspace.audioStudio.mergeSelectedAudio()
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Stabilize Video Clip"
            enabled: panel.workspace.vfx.canStabilizeClip
            onTriggered: panel.workspace.vfx.analyzeAndStabilizeSelectedClip()
        }
        StudioMenuItem {
            text: "Detect & Split Scene Cuts"
            enabled: panel.workspace.vfx.canDetectScenes
            onTriggered: panel.workspace.vfx.detectAndSplitScenesOnSelectedClip()
        }
        StudioMenuItem {
            text: "Multi-Camera Clip..."
            enabled: panel.workspace.timeline.selectedClipCount > 1
            onTriggered: panel.actionRequested("app.multicam")
        }
        StudioMenuItem {
            text: "Nest into Sequence"
            keys: panel.workspace.shortcuts.labels["edit.nest"]
            enabled: panel.workspace.timeline.selectedClipCount > 0
            onTriggered: panel.workspace.timeline.nestSelectedClips("")
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // =========================================================
        // 1. SLIM 32px SEQUENCE TABS STRIP
        // =========================================================
        Rectangle {
            id: seqTabsBar
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            color: Theme.bgRecessed
            property string renamingSeqId: ""

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 4

                Repeater {
                    model: panel.workspace.project.sequenceTabs

                    delegate: Rectangle {
                        id: seqTabChip
                        required property var modelData
                        readonly property bool isCurrent: Boolean(modelData.isActive)
                        readonly property bool isRenaming: seqTabsBar.renamingSeqId === String(modelData.sequenceId)

                        implicitHeight: 24
                        implicitWidth: Math.min(210, tabRow.implicitWidth + 16)
                        radius: Theme.radiusControl
                        color: isCurrent
                               ? Theme.bgElevated
                               : (seqTabMouse.containsMouse ? "#151923" : "transparent")
                        border.width: isCurrent ? 1 : 0
                        border.color: Theme.borderStrong

                        MouseArea {
                            id: seqTabMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: function(mouse) {
                                void(mouse)
                                panel.workspace.project.switchActiveSequence(String(seqTabChip.modelData.sequenceId))
                            }
                            onDoubleClicked: function(mouse) {
                                void(mouse)
                                seqTabsBar.renamingSeqId = String(seqTabChip.modelData.sequenceId)
                            }
                        }

                        RowLayout {
                            id: tabRow
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 6
                            spacing: 5

                            StudioIcon {
                                visible: Boolean(seqTabChip.modelData.isReferenced)
                                name: "nest"
                                size: 11
                                iconColor: Theme.teal
                            }

                            Text {
                                visible: !seqTabChip.isRenaming
                                text: String(seqTabChip.modelData.name)
                                color: seqTabChip.isCurrent ? Theme.textPrimary : Theme.textSecondary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeSection
                                font.weight: seqTabChip.isCurrent ? Font.DemiBold : Font.Medium
                                elide: Text.ElideRight
                                Layout.maximumWidth: 132
                            }

                            StudioTextField {
                                id: renameInput
                                visible: seqTabChip.isRenaming
                                text: String(seqTabChip.modelData.name)
                                implicitWidth: 116
                                implicitHeight: 20
                                font.pixelSize: Theme.sizeSection
                                onVisibleChanged: {
                                    if (visible) {
                                        text = String(seqTabChip.modelData.name)
                                        forceActiveFocus()
                                        selectAll()
                                    }
                                }
                                onAccepted: {
                                    panel.workspace.project.renameSequence(
                                        String(seqTabChip.modelData.sequenceId), text)
                                    seqTabsBar.renamingSeqId = ""
                                }
                                onEditingFinished: {
                                    if (seqTabsBar.renamingSeqId === String(seqTabChip.modelData.sequenceId)) {
                                        if (text.trim().length > 0 && text !== String(seqTabChip.modelData.name)) {
                                            panel.workspace.project.renameSequence(
                                                String(seqTabChip.modelData.sequenceId), text)
                                        }
                                        seqTabsBar.renamingSeqId = ""
                                    }
                                }
                            }

                            StudioIconButton {
                                visible: Boolean(seqTabChip.modelData.canClose) && !seqTabChip.isRenaming
                                iconName: "close"
                                buttonSize: 16
                                iconSize: 10
                                tooltipText: "Close Sequence Tab"
                                onClicked: panel.workspace.project.closeSequenceTab(
                                    String(seqTabChip.modelData.sequenceId))
                            }
                        }
                    }
                }

                StudioIconButton {
                    iconName: "plus"
                    buttonSize: 24
                    iconSize: 13
                    tooltipText: "Create New Empty Sequence"
                    onClicked: panel.workspace.project.createNewSequence("")
                }

                StudioComboBox {
                    visible: panel.workspace.project.allSequences.length >
                             panel.workspace.project.sequenceTabs.length
                    implicitHeight: 24
                    implicitWidth: 124
                    font.pixelSize: Theme.sizeSection
                    displayText: "Open Sequence..."
                    model: panel.workspace.project.allSequences
                    textRole: "name"
                    valueRole: "sequenceId"
                    onActivated: function(idx) {
                        void(idx)
                        if (currentValue && String(currentValue).length > 0) {
                            panel.workspace.project.openSequenceTab(String(currentValue), true)
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                // Compact synced transport + dock-back button while preview is popped out
                RowLayout {
                    objectName: "detachedTransportCluster"
                    visible: panel.workspace.previewWindow.detached
                    spacing: 4

                    Text {
                        text: panel.workspace.playback.viewTimecodeText
                        color: Theme.accent
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.sizeMicro
                        font.weight: Font.DemiBold
                    }

                    StudioIconButton {
                        iconName: "step-back"
                        buttonSize: 22
                        iconSize: 11
                        tooltipText: "Previous Frame (Left Arrow)"
                        onClicked: panel.workspace.playback.stepFrames(-1)
                    }

                    StudioIconButton {
                        iconName: panel.workspace.playback.isPlaying ? "pause" : "play"
                        buttonSize: 22
                        iconSize: 11
                        activeState: panel.workspace.playback.isPlaying
                        tooltipText: panel.workspace.playback.isPlaying ? "Pause (Space)" : "Play (Space)"
                        onClicked: panel.workspace.playback.togglePlayPause()
                    }

                    StudioIconButton {
                        iconName: "step-forward"
                        buttonSize: 22
                        iconSize: 11
                        tooltipText: "Next Frame (Right Arrow)"
                        onClicked: panel.workspace.playback.stepFrames(1)
                    }

                    StudioIconButton {
                        iconName: panel.workspace.playback.masterMuted ? "volume-mute" : "volume"
                        buttonSize: 22
                        iconSize: 11
                        activeState: panel.workspace.playback.masterMuted
                        activeAccent: Theme.danger
                        activeBg: Theme.dangerSubtle
                        tooltipText: panel.workspace.playback.masterMuted ? "Unmute Audio" : "Mute Audio"
                        onClicked: panel.workspace.playback.masterMuted = !panel.workspace.playback.masterMuted
                    }

                    StudioButton {
                        objectName: "dockPreviewBtn"
                        controlHeight: 22
                        fontPixelSize: Theme.sizeMicro
                        iconName: "dock-in"
                        iconSize: 11
                        text: "Dock Preview"
                        tooltipText: "Dock Preview Back (Alt+P)"
                        onClicked: panel.workspace.previewWindow.dock()
                    }

                    Rectangle {
                        width: 1
                        Layout.preferredHeight: 14
                        color: Theme.divider
                        Layout.leftMargin: 4
                        Layout.rightMargin: 4
                    }
                }

                RowLayout {
                    visible: panel.workspace.renders.rendering
                    spacing: 6

                    Text {
                        text: panel.workspace.renders.statusText
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeMicro
                    }
                    Rectangle {
                        implicitWidth: 80
                        implicitHeight: 3
                        radius: 1.5
                        color: Theme.divider
                        Rectangle {
                            width: parent.width * panel.workspace.renders.progress
                            height: parent.height
                            radius: 1.5
                            color: Theme.success
                        }
                    }
                    StudioIconButton {
                        iconName: "stop"
                        buttonSize: 20
                        iconSize: 11
                        tooltipText: "Stop Rendering"
                        onClicked: panel.workspace.renders.stop()
                    }
                }

                StudioIconButton {
                    visible: panel.workspace.project.allSequences.length > 1
                    iconName: "trash"
                    buttonSize: 22
                    iconSize: 12
                    tooltipText: "Delete Active Sequence (blocked if nested elsewhere)"
                    onClicked: panel.workspace.project.deleteSequence(
                        panel.workspace.project.activeSequenceId)
                }
            }

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: Theme.borderSubtle
            }
        }

        // =========================================================
        // 2. SLIM 34px DECLUTTERED TIMELINE ACTION BAR (3 Clean Groups)
        // =========================================================
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            color: Theme.bgPanelHeader

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 6

                // GROUP 1 (LEFT): Precision Edit Tools (`V B N Y U`) + Split, Delete, Duplicate
                StudioSegmentedControl {
                    controlHeight: 26
                    currentValue: panel.workspace.timeline.activeToolMode
                    items: [
                        { value: 0, icon: "cursor-select", label: "", tip: panel.withKeys("Select & Move Tool", "tool.select") + " — Hold Alt for J/L-cut split trim" },
                        { value: 1, icon: "trim-ripple",   label: "", tip: panel.withKeys("Ripple Trim Tool", "tool.ripple") },
                        { value: 2, icon: "trim-roll",     label: "", tip: panel.withKeys("Rolling Edit Tool", "tool.roll") },
                        { value: 3, icon: "trim-slip",     label: "", tip: panel.withKeys("Slip Source Window Tool", "tool.slip") },
                        { value: 4, icon: "trim-slide",    label: "", tip: panel.withKeys("Slide Clip Tool", "tool.slide") }
                    ]
                    onSelected: function(mode) { panel.workspace.timeline.setActiveToolMode(mode) }
                }

                StudioIconButton {
                    iconName: "scissors"
                    buttonSize: 26
                    iconSize: 14
                    tooltipText: panel.withKeys("Split at Playhead", "edit.split")
                    onClicked: panel.workspace.timeline.splitAtPlayhead()
                }

                StudioIconButton {
                    iconName: "trash"
                    buttonSize: 26
                    iconSize: 14
                    enabled: panel.workspace.timeline.selectedClipId.length > 0 ||
                             panel.workspace.timeline.selectedTransitionId.length > 0
                    tooltipText: panel.withKeys("Delete Selected", "edit.delete") + "\n" + panel.withKeys("Delete and Close the Gap", "edit.rippleDelete")
                    onClicked: panel.workspace.timeline.deleteSelectedClip(false)
                }

                StudioIconButton {
                    iconName: "copy"
                    buttonSize: 26
                    iconSize: 14
                    enabled: panel.workspace.timeline.selectedClipCount > 0
                    tooltipText: panel.withKeys("Duplicate Clip", "edit.duplicate")
                    onClicked: panel.workspace.timeline.duplicateSelectedClips()
                }

                Rectangle { width: 1; Layout.preferredHeight: 16; color: Theme.divider }

                // GROUP 2 (CENTER): Clean Studio Action Icons + "More" Menu
                StudioIconButton {
                    iconName: "marker"
                    buttonSize: 26
                    iconSize: 14
                    tooltipText: panel.withKeys("Add Marker at Playhead", "marker.add")
                    onClicked: panel.actionRequested("marker.add")
                }

                StudioIconButton {
                    visible: panel.workspace.multicam.hasMulticam
                    iconName: "multicam"
                    buttonSize: 26
                    iconSize: 14
                    activeState: panel.workspace.multicam.viewOpen
                    tooltipText: panel.withKeys("Camera View", "view.cameras")
                    onClicked: panel.actionRequested("view.cameras")
                }

                StudioIconButton {
                    iconName: "snowflake"
                    buttonSize: 26
                    iconSize: 14
                    enabled: panel.workspace.timeline.canFreezeAtPlayhead
                    tooltipText: "Insert 3s Freeze Frame at Playhead"
                    onClicked: panel.workspace.timeline.insertFreezeFrameAtPlayhead(3.0)
                }

                StudioIconButton {
                    iconName: panel.workspace.timeline.canUngroupSelection ? "ungroup" : "group"
                    buttonSize: 26
                    iconSize: 14
                    enabled: panel.workspace.timeline.canGroupSelection ||
                             panel.workspace.timeline.canUngroupSelection
                    tooltipText: panel.workspace.timeline.canGroupSelection
                                 ? panel.withKeys("Group Selected Clips", "edit.group")
                                 : panel.withKeys("Ungroup Clips", "edit.ungroup")
                    onClicked: {
                        if (panel.workspace.timeline.canGroupSelection) {
                            panel.workspace.timeline.groupSelectedClips()
                        } else if (panel.workspace.timeline.canUngroupSelection) {
                            panel.workspace.timeline.ungroupSelectedClips()
                        }
                    }
                }

                StudioIconButton {
                    iconName: "nest"
                    buttonSize: 26
                    iconSize: 14
                    enabled: panel.workspace.timeline.selectedClipCount > 0
                    tooltipText: panel.withKeys("Nest Selected Clips into Compound Sequence", "edit.nest")
                    onClicked: panel.workspace.timeline.nestSelectedClips("")
                }

                StudioIconButton {
                    iconName: "adjustment"
                    buttonSize: 26
                    iconSize: 14
                    tooltipText: panel.withKeys("Insert Adjustment Layer above V1", "edit.adjustment")
                    onClicked: panel.workspace.timeline.insertAdjustmentLayer(-1.0, 5.0)
                }

                StudioIconButton {
                    iconName: "stabilize"
                    buttonSize: 26
                    iconSize: 14
                    activeState: panel.workspace.vfx.isStabilizing
                    enabled: panel.workspace.vfx.canStabilizeClip || panel.workspace.vfx.isStabilizing
                    tooltipText: panel.workspace.vfx.isStabilizing
                                 ? "Cancel Video Stabilization"
                                 : "Stabilize Selected Video Clip"
                    onClicked: {
                        if (panel.workspace.vfx.isStabilizing) panel.workspace.vfx.cancelStabilization()
                        else panel.workspace.vfx.analyzeAndStabilizeSelectedClip()
                    }
                }

                StudioIconButton {
                    iconName: "scene-detect"
                    buttonSize: 26
                    iconSize: 14
                    activeState: panel.workspace.vfx.isDetectingScenes
                    enabled: panel.workspace.vfx.canDetectScenes || panel.workspace.vfx.isDetectingScenes
                    tooltipText: panel.workspace.vfx.isDetectingScenes
                                 ? "Stop Scene Cut Scan"
                                 : "Auto Detect & Split Scene Cuts"
                    onClicked: {
                        if (panel.workspace.vfx.isDetectingScenes) panel.workspace.vfx.cancelSceneDetection()
                        else panel.workspace.vfx.detectAndSplitScenesOnSelectedClip()
                    }
                }

                StudioIconButton {
                    iconName: "curve"
                    buttonSize: 26
                    iconSize: 14
                    activeState: panel.workspace.keyframeGraph.panelVisible
                    tooltipText: panel.withKeys("Toggle Keyframe Cubic Bezier Curve Editor", "view.curves")
                    onClicked: panel.workspace.keyframeGraph.togglePanel()
                }

                StudioButton {
                    id: moreMenuBtn
                    ghost: true
                    controlHeight: 26
                    fontPixelSize: Theme.sizeSection
                    iconName: "more-horizontal"
                    iconSize: 14
                    text: "More"
                    activeState: moreActionsMenu.visible
                    onClicked: {
                        moreActionsMenu.x = moreMenuBtn.x
                        moreActionsMenu.y = moreMenuBtn.height + 4
                        moreActionsMenu.open()
                    }
                }

                Item { Layout.fillWidth: true }

                // GROUP 3 (RIGHT): Link, Snap & Compact Zoom Controls
                StudioIconButton {
                    iconName: panel.workspace.timeline.linkedSelectionEnabled ? "link" : "unlink"
                    buttonSize: 26
                    iconSize: 14
                    activeState: panel.workspace.timeline.linkedSelectionEnabled
                    activeAccent: Theme.teal
                    activeBg: Theme.tealSubtle
                    tooltipText: "Linked A/V Selection (Hold Alt while trimming for J/L-cut split edits)"
                    onClicked: panel.workspace.timeline.linkedSelectionEnabled =
                               !panel.workspace.timeline.linkedSelectionEnabled
                }

                StudioIconButton {
                    iconName: "magnet"
                    buttonSize: 26
                    iconSize: 14
                    activeState: panel.workspace.timeline.snappingEnabled
                    tooltipText: panel.workspace.timeline.snappingEnabled
                                 ? "Timeline Snapping: ON"
                                 : "Timeline Snapping: OFF"
                    onClicked: panel.workspace.timeline.snappingEnabled =
                               !panel.workspace.timeline.snappingEnabled
                }

                Rectangle { width: 1; Layout.preferredHeight: 16; color: Theme.divider }

                StudioIconButton {
                    iconName: "minus"
                    buttonSize: 24
                    iconSize: 12
                    tooltipText: "Zoom Out Timeline"
                    onClicked: panel.workspace.timeline.zoomOut()
                }

                Slider {
                    id: zoomSlider
                    implicitWidth: 84
                    implicitHeight: 16
                    from: 0.0
                    to: 1.0
                    // Log scale across 10..1200 px/s keeps normal editing zoom smooth while
                    // still reaching frame-level zoom on 60 fps timelines.
                    value: Math.max(0.0, Math.min(1.0,
                        Math.log(Math.max(10.0, panel.workspace.timeline.pixelsPerSecond) / 10.0) /
                        Math.log(120.0)))
                    onMoved: panel.workspace.timeline.pixelsPerSecond = 10.0 * Math.pow(120.0, value)

                    background: Rectangle {
                        x: zoomSlider.leftPadding
                        y: zoomSlider.topPadding + zoomSlider.availableHeight / 2 - 1.5
                        width: zoomSlider.availableWidth
                        height: 3
                        radius: 1.5
                        color: Theme.bgRecessed
                        Rectangle {
                            width: zoomSlider.visualPosition * parent.width
                            height: parent.height
                            radius: 1.5
                            color: Theme.textSecondary
                        }
                    }
                    handle: Rectangle {
                        x: zoomSlider.leftPadding + zoomSlider.visualPosition * (zoomSlider.availableWidth - width)
                        y: zoomSlider.topPadding + zoomSlider.availableHeight / 2 - height / 2
                        width: 10
                        height: 10
                        radius: 5
                        color: "#ECEFF4"
                    }
                }

                StudioIconButton {
                    iconName: "plus"
                    buttonSize: 24
                    iconSize: 12
                    tooltipText: "Zoom In Timeline"
                    onClicked: panel.workspace.timeline.zoomIn()
                }

                StudioIconButton {
                    iconName: "zoom-fit"
                    buttonSize: 24
                    iconSize: 13
                    tooltipText: "Fit Timeline to Window"
                    onClicked: panel.fitTimelineToWindow()
                }
            }

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: Theme.borderSubtle
            }
        }

        // =========================================================
        // 3. REFINED 136px TRACK HEADERS + VIRTUALIZED TIMELINE LANES
        // =========================================================
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Left Track Headers Column (136px wide)
            Rectangle {
                Layout.preferredWidth: panel.headerWidth
                Layout.fillHeight: true
                color: Theme.bgPanel

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    // Ruler Corner Cell
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: panel.rulerHeight
                        color: Theme.bgRecessed

                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            text: "TRACKS"
                            color: Theme.textMuted
                            font.family: Theme.fontUi
                            font.pixelSize: 9
                            font.weight: Font.Bold
                            font.letterSpacing: 0.8
                        }

                        Rectangle {
                            anchors.bottom: parent.bottom
                            width: parent.width
                            height: 1
                            color: Theme.borderSubtle
                        }
                    }

                    // Vertically synced Track Header Rows
                    Flickable {
                        id: trackHeadersFlick
                        objectName: "trackHeadersFlick"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        contentWidth: width
                        contentHeight: hdrCol.implicitHeight
                        contentY: tracksVerticalFlick.contentY
                        interactive: false
                        clip: true

                        WheelHandler {
                            target: null
                            orientation: Qt.Vertical
                            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                            onWheel: function(event) {
                                var maxY = Math.max(0.0, tracksVerticalFlick.contentHeight - tracksVerticalFlick.height)
                                if (maxY <= 0.0) {
                                    event.accepted = false
                                    return
                                }
                                var dy = event.pixelDelta.y !== 0
                                         ? -event.pixelDelta.y
                                         : -(event.angleDelta.y / 120.0) * 60.0
                                tracksVerticalFlick.contentY = Math.max(0.0, Math.min(maxY, tracksVerticalFlick.contentY + dy))
                                event.accepted = true
                            }
                        }

                        Column {
                            id: hdrCol
                            width: parent.width

                            Repeater {
                                model: panel.workspace.timeline.trackModel

                                delegate: Rectangle {
                                    id: hdrDelegate
                                    required property string trackId
                                    required property string trackName
                                    required property string trackType
                                    required property bool isVideoTrack
                                    required property bool muted
                                    required property bool solo
                                    required property bool locked
                                    required property bool syncLock
                                    required property bool magnetic

                                    width: panel.headerWidth
                                    height: panel.laneHeight
                                    color: Theme.bgPanel

                                    // Crisp 3px left track-type color strip
                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.top: parent.top
                                        anchors.bottom: parent.bottom
                                        anchors.topMargin: 4
                                        anchors.bottomMargin: 4
                                        width: 3
                                        radius: 1.5
                                        color: hdrDelegate.trackType === "caption"
                                               ? "#9362B5"
                                               : (hdrDelegate.isVideoTrack ? Theme.accent : Theme.teal)
                                    }

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: 9
                                        anchors.rightMargin: 6
                                        anchors.topMargin: 5
                                        anchors.bottomMargin: 5
                                        spacing: 3

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 2

                                            Text {
                                                Layout.fillWidth: true
                                                text: hdrDelegate.trackName
                                                color: hdrDelegate.locked ? Theme.textMuted : Theme.textPrimary
                                                font.family: Theme.fontUi
                                                font.pixelSize: Theme.sizeSection
                                                font.weight: Font.DemiBold
                                                elide: Text.ElideRight
                                            }

                                            StudioIconButton {
                                                visible: hdrDelegate.trackType !== "caption"
                                                iconName: "target"
                                                buttonSize: 18
                                                iconSize: 11
                                                activeState: hdrDelegate.trackId === (hdrDelegate.isVideoTrack
                                                                 ? panel.workspace.timeline.targetVideoTrackId
                                                                 : panel.workspace.timeline.targetAudioTrackId)
                                                tooltipText: (hdrDelegate.isVideoTrack ? "The picture" : "The sound") +
                                                             " of a source goes to " +
                                                             (activeState ? "this track. Click to leave it out."
                                                                          : "the marked track. Click for this one.")
                                                onClicked: panel.workspace.timeline.toggleTrackTarget(hdrDelegate.trackId)
                                            }
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 2

                                            StudioIconButton {
                                                iconName: hdrDelegate.muted
                                                          ? (hdrDelegate.isVideoTrack ? "eye-off" : "volume-mute")
                                                          : (hdrDelegate.isVideoTrack ? "eye" : "volume")
                                                buttonSize: 20
                                                iconSize: 12
                                                activeState: hdrDelegate.muted
                                                activeAccent: Theme.danger
                                                activeBg: Theme.dangerSubtle
                                                tooltipText: hdrDelegate.isVideoTrack ? "Mute / Hide Track" : "Mute Track"
                                                onClicked: panel.workspace.timeline.toggleTrackMute(hdrDelegate.trackId)
                                            }

                                            Rectangle {
                                                visible: !hdrDelegate.isVideoTrack
                                                width: 20
                                                height: 20
                                                radius: 4
                                                color: hdrDelegate.solo ? Theme.warningSubtle : "transparent"
                                                border.width: hdrDelegate.solo ? 1 : 0
                                                border.color: Theme.warning

                                                Text {
                                                    anchors.centerIn: parent
                                                    text: "S"
                                                    color: hdrDelegate.solo ? Theme.warning : Theme.textMuted
                                                    font.family: Theme.fontUi
                                                    font.pixelSize: 10
                                                    font.weight: Font.Bold
                                                }

                                                MouseArea {
                                                    anchors.fill: parent
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: function(mouse) {
                                                        void(mouse)
                                                        panel.workspace.timeline.toggleTrackSolo(hdrDelegate.trackId)
                                                    }
                                                }
                                            }

                                            StudioIconButton {
                                                iconName: hdrDelegate.locked ? "lock" : "unlock"
                                                buttonSize: 20
                                                iconSize: 11
                                                activeState: hdrDelegate.locked
                                                activeAccent: Theme.warning
                                                activeBg: Theme.warningSubtle
                                                tooltipText: "Lock Track"
                                                onClicked: panel.workspace.timeline.toggleTrackLock(hdrDelegate.trackId)
                                            }

                                            StudioIconButton {
                                                iconName: "sync"
                                                buttonSize: 20
                                                iconSize: 11
                                                activeState: hdrDelegate.syncLock
                                                activeAccent: Theme.accent
                                                activeBg: Theme.accentSubtle
                                                tooltipText: "Sync-Lock Track (propagates ripple shifts)"
                                                onClicked: panel.workspace.timeline.toggleTrackSyncLock(hdrDelegate.trackId)
                                            }

                                            StudioIconButton {
                                                iconName: "magnet"
                                                buttonSize: 20
                                                iconSize: 11
                                                activeState: hdrDelegate.magnetic
                                                activeAccent: Theme.teal
                                                activeBg: Theme.tealSubtle
                                                tooltipText: "Magnetic Track (closes gaps automatically)"
                                                onClicked: panel.workspace.timeline.toggleTrackMagnetic(hdrDelegate.trackId)
                                            }

                                            Item { Layout.fillWidth: true }
                                        }
                                    }

                                    Rectangle {
                                        anchors.bottom: parent.bottom
                                        width: parent.width
                                        height: 1
                                        color: Theme.divider
                                    }
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 1
                    color: Theme.borderSubtle
                }
            }

            // Right Horizontally + Vertically Virtualized Timeline Canvas
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

            Flickable {
                id: timelineScroll
                objectName: "timelineScroll"
                anchors.fill: parent
                contentWidth: panel.canvasWidthPx
                contentHeight: height
                clip: true
                // Keep Flickable from stealing playhead/ruler/clip drags; manual scrolling
                // uses the horizontal scrollbar and the WheelHandler below.
                interactive: false
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.horizontal: StudioScrollBar { orientation: Qt.Horizontal }

                property bool playheadDragging: false
                property double playheadDragViewportX: 0.0
                property double autoScrollSpeedPxPerSec: 0.0
                property double lastAutoScrollMs: 0.0
                readonly property double maxAutoScrollPxPerSec: 420.0
                readonly property double minAutoScrollPxPerSec: 30.0
                readonly property double edgeScrollZonePx: Math.min(48.0, Math.max(0.0, width * 0.15))

                function computeAutoScrollSpeed(viewportX) {
                    var maxScroll = Math.max(0.0, contentWidth - width)
                    var zone = edgeScrollZonePx
                    if (maxScroll <= 0.0 || zone <= 0.0) {
                        return 0.0
                    }
                    if (viewportX < zone && contentX > 0.0) {
                        var tLeft = Math.max(0.0, Math.min(1.0, (zone - viewportX) / zone))
                        return -(minAutoScrollPxPerSec +
                                 (maxAutoScrollPxPerSec - minAutoScrollPxPerSec) * tLeft * tLeft)
                    }
                    if (viewportX > width - zone && contentX < maxScroll) {
                        var tRight = Math.max(0.0, Math.min(1.0, (viewportX - (width - zone)) / zone))
                        return (minAutoScrollPxPerSec +
                                (maxAutoScrollPxPerSec - minAutoScrollPxPerSec) * tRight * tRight)
                    }
                    return 0.0
                }

                function seekFromViewportX(viewportX) {
                    if (panel.pps <= 0.0) return
                    var clampedX = Math.max(0.0, Math.min(width, viewportX))
                    panel.workspace.playback.seekToNearestFrameSeconds(panel.canvasXToSeconds(contentX + clampedX))
                }

                function beginPlayheadDrag(viewportX) {
                    playheadDragging = true
                    playheadDragViewportX = viewportX
                    autoScrollSpeedPxPerSec = 0.0
                    lastAutoScrollMs = Date.now()
                    seekFromViewportX(viewportX)
                }

                function updatePlayheadDrag(viewportX) {
                    playheadDragViewportX = viewportX
                    seekFromViewportX(viewportX)
                    var speed = computeAutoScrollSpeed(viewportX)
                    if (speed !== 0.0 && autoScrollSpeedPxPerSec === 0.0) {
                        lastAutoScrollMs = Date.now()
                    }
                    autoScrollSpeedPxPerSec = speed
                }

                function endPlayheadDrag() {
                    playheadDragging = false
                    autoScrollSpeedPxPerSec = 0.0
                }

                Timer {
                    id: playheadAutoScrollTimer
                    objectName: "playheadAutoScrollTimer"
                    interval: 16
                    repeat: true
                    running: timelineScroll.playheadDragging && timelineScroll.autoScrollSpeedPxPerSec !== 0.0
                    onTriggered: {
                        var now = Date.now()
                        var dtMs = Math.max(1.0, Math.min(50.0, now - timelineScroll.lastAutoScrollMs))
                        timelineScroll.lastAutoScrollMs = now
                        var maxScroll = Math.max(0.0, timelineScroll.contentWidth - timelineScroll.width)
                        var nextX = Math.max(0.0, Math.min(
                            maxScroll,
                            timelineScroll.contentX + timelineScroll.autoScrollSpeedPxPerSec * (dtMs / 1000.0)))
                        if (nextX === timelineScroll.contentX) {
                            timelineScroll.autoScrollSpeedPxPerSec = 0.0
                            return
                        }
                        timelineScroll.contentX = nextX
                        timelineScroll.seekFromViewportX(timelineScroll.playheadDragViewportX)
                        timelineScroll.autoScrollSpeedPxPerSec =
                            timelineScroll.computeAutoScrollSpeed(timelineScroll.playheadDragViewportX)
                    }
                }

                function applyWheelScroll(event) {
                    var maxScroll = Math.max(0.0, contentWidth - width)
                    if (maxScroll <= 0.0) {
                        event.accepted = false
                        return
                    }
                    var dx = 0.0
                    if (event.pixelDelta.x !== 0) {
                        dx = -event.pixelDelta.x
                    } else if (event.angleDelta.x !== 0) {
                        dx = -(event.angleDelta.x / 120.0) * 60.0
                    } else if (event.angleDelta.y !== 0 &&
                               ((event.modifiers & Qt.ShiftModifier) ||
                                tracksVerticalFlick.contentHeight <= tracksVerticalFlick.height ||
                                event.point.position.y < panel.rulerHeight)) {
                        dx = -(event.angleDelta.y / 120.0) * 60.0
                    } else {
                        event.accepted = false
                        return
                    }
                    contentX = Math.max(0.0, Math.min(maxScroll, contentX + dx))
                    event.accepted = true
                }

                // Separate Horizontal & Vertical WheelHandlers (Qt 6 WheelHandler.orientation is single-axis).
                WheelHandler {
                    target: null
                    orientation: Qt.Horizontal
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: function(event) { timelineScroll.applyWheelScroll(event) }
                }

                WheelHandler {
                    target: null
                    orientation: Qt.Vertical
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: function(event) { timelineScroll.applyWheelScroll(event) }
                }

                onContentXChanged: {
                    panel.workspace.timeline.updateViewportWindow(Math.max(0.0, contentX - panel.timeZeroInsetPx), width)
                    rulerCanvas.requestPaint()
                    if (panel.showFrameGrid) frameGridCanvas.requestPaint()
                }
                onWidthChanged: {
                    panel.workspace.timeline.updateViewportWindow(Math.max(0.0, contentX - panel.timeZeroInsetPx), width)
                    rulerCanvas.requestPaint()
                    if (panel.showFrameGrid) frameGridCanvas.requestPaint()
                }
                onHeightChanged: {
                    if (panel.showFrameGrid) frameGridCanvas.requestPaint()
                }

                Connections {
                    target: panel.workspace.timeline
                    function onZoomChanged() {
                        rulerCanvas.requestPaint()
                        if (panel.showFrameGrid) frameGridCanvas.requestPaint()
                    }
                    function onTimelineMetricsChanged() {
                        rulerCanvas.requestPaint()
                        if (panel.showFrameGrid) frameGridCanvas.requestPaint()
                    }
                }

                Item {
                    width: panel.canvasWidthPx
                    height: timelineScroll.height

                    // Clean Tabular Timecode Ruler
                    Rectangle {
                        id: rulerBox
                        x: 0
                        y: 0
                        width: parent.width
                        height: panel.rulerHeight
                        color: Theme.bgRecessed

                        Canvas {
                            id: rulerCanvas
                            x: timelineScroll.contentX
                            y: 0
                            width: timelineScroll.width
                            height: parent.height

                            onPaint: {
                                var ctx = getContext("2d")
                                ctx.clearRect(0, 0, width, height)
                                var pps = panel.pps
                                if (pps <= 0) return

                                var majorStepSec = pps >= 120 ? 1 : (pps >= 50 ? 2 : (pps >= 24 ? 5 : 10))
                                var minorDivs = 5
                                var minorStep = majorStepSec / minorDivs
                                var viewStartPx = timelineScroll.contentX - panel.timeZeroInsetPx
                                var startSec = Math.max(0, Math.floor(viewStartPx / pps / majorStepSec) * majorStepSec)
                                var endSec = Math.ceil((viewStartPx + width) / pps)

                                ctx.font = "10px Consolas"
                                ctx.lineWidth = 1

                                for (var s = startSec; s <= endSec; s += majorStepSec) {
                                    var localX = Math.round(panel.timeZeroInsetPx + s * pps - timelineScroll.contentX) + 0.5
                                    ctx.strokeStyle = "#32394B"
                                    ctx.beginPath()
                                    ctx.moveTo(localX, height - 9)
                                    ctx.lineTo(localX, height)
                                    ctx.stroke()

                                    var mins = Math.floor(s / 60)
                                    var secs = s % 60
                                    var lbl = (mins < 10 ? "0" : "") + mins + ":" + (secs < 10 ? "0" : "") + secs
                                    ctx.fillStyle = "#94A0B8"
                                    ctx.fillText(lbl, localX + 4, 13)

                                    if (!panel.showFrameGrid) {
                                        ctx.strokeStyle = "#1E232E"
                                        for (var m = 1; m < minorDivs; ++m) {
                                            var mx = Math.round(panel.timeZeroInsetPx + (s + m * minorStep) * pps - timelineScroll.contentX) + 0.5
                                            if (mx >= 0 && mx <= width) {
                                                ctx.beginPath()
                                                ctx.moveTo(mx, height - 4)
                                                ctx.lineTo(mx, height)
                                                ctx.stroke()
                                            }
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

                        MouseArea {
                            id: rulerScrubArea
                            objectName: "rulerScrubArea"
                            anchors.fill: parent
                            preventStealing: true
                            cursorShape: Qt.PointingHandCursor
                            onPressed: function(mouse) {
                                var vx = rulerScrubArea.mapToItem(timelineScroll, mouse.x, 0).x
                                timelineScroll.beginPlayheadDrag(vx)
                            }
                            onPositionChanged: function(mouse) {
                                if (pressed) {
                                    var vx = rulerScrubArea.mapToItem(timelineScroll, mouse.x, 0).x
                                    timelineScroll.updatePlayheadDrag(vx)
                                }
                            }
                            onReleased: function(mouse) {
                                void(mouse)
                                timelineScroll.endPlayheadDrag()
                            }
                            onCanceled: timelineScroll.endPlayheadDrag()
                        }
                    }

                    // Vertically Scrollable Track Lanes
                    Flickable {
                        id: tracksVerticalFlick
                        objectName: "tracksVerticalFlick"
                        x: 0
                        y: panel.rulerHeight
                        width: parent.width
                        height: parent.height - panel.rulerHeight
                        contentWidth: width
                        contentHeight: lanesColumn.implicitHeight
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        interactive: contentHeight > height

                        function clampContentY() {
                            var maxY = Math.max(0.0, contentHeight - height)
                            if (contentY > maxY) contentY = maxY
                            if (contentY < 0.0) contentY = 0.0
                        }

                        function syncScrollBar() {
                            if (!tracksVerticalScrollBar.pressed) {
                                tracksVerticalScrollBar.position =
                                    contentHeight > 0.0 ? Math.max(0.0, Math.min(1.0, contentY / contentHeight)) : 0.0
                            }
                        }

                        onContentYChanged: syncScrollBar()
                        onHeightChanged: { clampContentY(); syncScrollBar() }
                        onContentHeightChanged: { clampContentY(); syncScrollBar() }

                        Column {
                            id: lanesColumn
                            width: parent.width

                            Repeater {
                                id: laneRepeater
                                model: panel.workspace.timeline.trackModel

                                delegate: Rectangle {
                                    id: laneItem
                                    required property int index
                                    required property string trackId
                                    required property bool isVideoTrack
                                    required property bool locked
                                    required property var clipModel
                                    required property var visibleTransitions
                                    property bool holdsDraggedClip: false

                                    // A clip dragged to a track below stays in front of that track
                                    z: holdsDraggedClip ? 1 : 0
                                    width: lanesColumn.width
                                    height: panel.laneHeight
                                    color: (laneItem.index % 2 === 0) ? "#1B1B1B" : "#1F1F1F"

                                    Rectangle {
                                        anchors.bottom: parent.bottom
                                        width: parent.width
                                        height: 1
                                        color: "#2C2C2C"
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: function(mouse) {
                                            panel.workspace.timeline.clearSelection()
                                            panel.workspace.playback.seekToNearestFrameSeconds(panel.canvasXToSeconds(mouse.x))
                                        }
                                    }

                                    // =================================================
                                    // CLEAN DESATURATED TIMELINE CLIPS (Zero Badge Spam)
                                    // =================================================
                                    Repeater {
                                        model: laneItem.clipModel

                                        delegate: Rectangle {
                                            id: clipBox
                                            required property var modelData

                                            property bool draggingBody: false
                                            onDraggingBodyChanged: laneItem.holdsDraggedClip = draggingBody
                                            property double dragPreviewStartSec: 0.0
                                            property int dragTargetRowDelta: 0
                                            property bool trimmingLeft: false
                                            property bool trimmingRight: false
                                            property double trimDeltaPx: 0.0

                                            readonly property double baseX: panel.secondsToCanvasX(modelData.startSec)
                                            readonly property double baseW: Math.max(8.0, modelData.durationSec * panel.pps)
                                            readonly property bool isSel: Boolean(modelData.selected)
                                            readonly property string kind: String(modelData.clipKind || "media")
                                            readonly property int activeFxCount: panel.countActiveFxOnClip(modelData)

                                            // Secondary corner badge text (at most 1 speed/special tag!)
                                            readonly property string primaryCornerTag: {
                                                if (Boolean(modelData.isUnfilledPlaceholder)) return "SLOT"
                                                if (Boolean(modelData.isFileMissing)) return "MISSING"
                                                if (Boolean(modelData.isFreezeFrame)) return "HOLD"
                                                if (Boolean(modelData.isSpeedRamp)) return "RAMP"
                                                if (Boolean(modelData.hasCustomSpeed)) return String(modelData.speedLabel)
                                                if (Boolean(modelData.hasSplitOffset)) return String(modelData.splitEditBadgeText)
                                                if (Boolean(modelData.isMulticam) && Boolean(modelData.isVideo)) return "MULTICAM"
                                                return String(modelData.audioTag || "")
                                            }

                                            x: draggingBody
                                               ? panel.secondsToCanvasX(dragPreviewStartSec)
                                               : (trimmingLeft ? (baseX + trimDeltaPx) : baseX)
                                            y: draggingBody
                                               ? (3 + dragTargetRowDelta * panel.laneHeight)
                                               : 3
                                            z: (draggingBody || trimmingLeft || trimmingRight) ? 20 : (isSel ? 5 : 1)
                                            width: trimmingLeft
                                                   ? Math.max(8.0, baseW - trimDeltaPx)
                                                   : (trimmingRight ? Math.max(8.0, baseW + trimDeltaPx) : baseW)
                                            height: panel.laneHeight - 6
                                            radius: 5
                                            clip: true
                                            Accessible.role: Accessible.Button
                                            Accessible.name: "Clip: " + String(modelData.name)
                                            Accessible.onPressAction: panel.workspace.timeline.selectClip(modelData.clipId)

                                            color: {
                                                if (slotClipDropArea.containsDrag) return Theme.accentSubtle
                                                if (Boolean(modelData.isUnfilledPlaceholder)) {
                                                    return isSel ? "#252D4B" : "#1A2036"
                                                }
                                                if (kind === "adjustment") {
                                                    return isSel ? Theme.clipAdjustmentSelected : Theme.clipAdjustment
                                                }
                                                if (kind === "nested" || kind === "nested_audio") {
                                                    return isSel ? Theme.clipNestedSelected : Theme.clipNested
                                                }
                                                if (kind === "text" || kind === "caption") {
                                                    return isSel ? Theme.clipTextSelected : Theme.clipText
                                                }
                                                if (kind === "sticker") {
                                                    return isSel ? Theme.clipStickerSelected : Theme.clipSticker
                                                }
                                                if (!Boolean(modelData.isVideo)) {
                                                    return isSel ? Theme.clipAudioSelected : Theme.clipAudio
                                                }
                                                return isSel ? Theme.clipVideoSelected : Theme.clipVideo
                                            }

                                            border.width: 0

                                            // Crisp border overlay rendered ABOVE the filmstrip on all 4 sides & rounded corners
                                            Rectangle {
                                                anchors.fill: parent
                                                z: 10
                                                color: "transparent"
                                                radius: clipBox.radius
                                                antialiasing: true
                                                border.width: (isSel || slotClipDropArea.containsDrag) ? 1.5 : 1
                                                border.color: {
                                                    if (slotClipDropArea.containsDrag) return Theme.accent
                                                    if (isSel) return Theme.clipSelectedRing
                                                    if (kind === "adjustment") return Theme.clipAdjustmentBorder
                                                    if (kind === "nested" || kind === "nested_audio") return Theme.clipNestedBorder
                                                    if (kind === "text" || kind === "caption") return Theme.clipTextBorder
                                                    if (kind === "sticker") return Theme.clipStickerBorder
                                                    if (!Boolean(modelData.isVideo)) return Theme.clipAudioBorder
                                                    return Theme.clipVideoBorder
                                                }
                                            }

                                            // The picture of a multi-camera clip never carries its own sound
                                            opacity: Boolean(modelData.clipMuted) && !Boolean(modelData.isMulticam) ? 0.48 : 1.0

                                            DropArea {
                                                id: slotClipDropArea
                                                anchors.fill: parent
                                                enabled: Boolean(clipBox.modelData.isPlaceholderSlot) && !laneItem.locked
                                                keys: ["text/x-cutpro-asset-id"]
                                                onDropped: function(drop) {
                                                    var aid = (drop.source && drop.source.cutproAssetId)
                                                              ? drop.source.cutproAssetId
                                                              : ""
                                                    if (aid.length > 0) {
                                                        panel.workspace.templates.replacePlaceholderByClipId(
                                                            clipBox.modelData.clipId, aid, -1)
                                                        drop.acceptProposedAction()
                                                    }
                                                }
                                            }

                                            // Subtle top glass highlight strip (darker scrim over filmstrip clips for legible title text)
                                            Rectangle {
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                height: 16
                                                color: filmstripContainer.visible ? "#A6122E33" : "#14FFFFFF"
                                                z: 2
                                            }

                                            // CapCut-style full-width, viewport-virtualized filmstrip for video/image clips
                                            Item {
                                                id: filmstripContainer
                                                objectName: "timelineClipFilmstrip"
                                                readonly property string fsAssetId: String(clipBox.modelData.filmstripAssetId || "")
                                                readonly property string fallbackThumb: String(clipBox.modelData.thumbnailUrl || "")
                                                readonly property bool isStill: Boolean(clipBox.modelData.isStillImage)
                                                visible: Boolean(clipBox.modelData.isVideo) &&
                                                         !Boolean(clipBox.modelData.isUnfilledPlaceholder) &&
                                                         !Boolean(clipBox.modelData.isFileMissing) &&
                                                         (fsAssetId.length > 0 || fallbackThumb.length > 0) &&
                                                         clipBox.width > 20 &&
                                                         clipBox.height >= 28
                                                x: 1
                                                y: clipBox.height >= 36 ? 16 : 1
                                                width: Math.max(0, clipBox.width - 2)
                                                height: Math.max(0, clipBox.height - (clipBox.height >= 36 ? 17 : 2))
                                                clip: true
                                                z: 1

                                                readonly property int tileH: Math.max(18, Math.round(height))
                                                readonly property int tileW: Math.max(36, Math.round(tileH * 16 / 9))
                                                readonly property real visLeft: Math.max(0, timelineScroll.contentX - clipBox.x - 1)
                                                readonly property real visRight: Math.min(width, timelineScroll.contentX + timelineScroll.width - clipBox.x - 1)
                                                readonly property int totalTiles: tileW > 0 ? Math.max(0, Math.ceil(width / tileW)) : 0
                                                readonly property int firstIdx: totalTiles > 0 ? Math.max(0, Math.floor(visLeft / tileW) - 1) : 0
                                                readonly property int lastIdx: totalTiles > 0 ? Math.min(totalTiles - 1, Math.floor(visRight / tileW) + 1) : -1
                                                readonly property int visibleCount: (visRight > visLeft && lastIdx >= firstIdx)
                                                                                    ? Math.min(64, lastIdx - firstIdx + 1)
                                                                                    : 0

                                                Repeater {
                                                    model: filmstripContainer.visible ? filmstripContainer.visibleCount : 0

                                                    delegate: Item {
                                                        id: fsTile
                                                        required property int index
                                                        readonly property int tileIdx: filmstripContainer.firstIdx + index
                                                        x: tileIdx * filmstripContainer.tileW
                                                        width: Math.min(filmstripContainer.tileW,
                                                                        Math.max(0, filmstripContainer.width - x))
                                                        height: filmstripContainer.height
                                                        clip: true

                                                        readonly property double localSec:
                                                            Math.max(0.0, (x + width * 0.5) / Math.max(1.0, panel.pps))
                                                        readonly property double speedVal:
                                                            Math.max(0.0, Number(clipBox.modelData.speedRate || 1.0))
                                                        readonly property double durSec:
                                                            Math.max(0.0, Number(clipBox.modelData.durationSec || 0.0))
                                                        readonly property double srcIn:
                                                            Math.max(0.0, Number(clipBox.modelData.sourceInSec || 0.0))
                                                        readonly property double assetDur:
                                                            Math.max(0.0, Number(clipBox.modelData.assetDurationSec || 0.0))
                                                        readonly property double mappedLocal:
                                                            Boolean(clipBox.modelData.isFreezeFrame)
                                                            ? 0.0
                                                            : (Boolean(clipBox.modelData.isReversed)
                                                               ? Math.max(0.0, durSec - localSec)
                                                               : localSec) * speedVal
                                                        readonly property double rawSrcSec: srcIn + mappedLocal
                                                        readonly property double clampedSrcSec:
                                                            assetDur > 0.1
                                                            ? Math.max(0.0, Math.min(assetDur - 0.05, rawSrcSec))
                                                            : Math.max(0.0, rawSrcSec)
                                                        readonly property int bucketMs: Math.round(clampedSrcSec * 2.0) * 500
                                                        readonly property string frameUrl:
                                                            filmstripContainer.isStill || filmstripContainer.fsAssetId.length === 0
                                                            ? filmstripContainer.fallbackThumb
                                                            : ("image://filmstrip/" + filmstripContainer.fsAssetId + "/" + bucketMs)

                                                        // Instant fallback while each specific timestamp frame decodes
                                                        Image {
                                                            anchors.fill: parent
                                                            source: filmstripContainer.fallbackThumb
                                                            fillMode: Image.PreserveAspectCrop
                                                            asynchronous: true
                                                            visible: filmstripContainer.fallbackThumb.length > 0 &&
                                                                     tileImg.status !== Image.Ready
                                                        }

                                                        Image {
                                                            id: tileImg
                                                            anchors.fill: parent
                                                            source: fsTile.frameUrl
                                                            fillMode: Image.PreserveAspectCrop
                                                            asynchronous: true
                                                            cache: true
                                                            sourceSize.width: Math.min(160, Math.max(48, Math.round(filmstripContainer.tileW * 1.5)))
                                                            sourceSize.height: Math.min(96, Math.max(28, Math.round(filmstripContainer.tileH * 1.5)))
                                                        }
                                                    }
                                                }
                                            }

                                            // Subtle Desaturated Audio Waveform Bars along Bottom
                                            Row {
                                                visible: (clipBox.modelData.waveformPeaks || []).length > 0 && clipBox.width > 24
                                                anchors.left: parent.left
                                                anchors.leftMargin: 4
                                                anchors.right: parent.right
                                                anchors.rightMargin: 4
                                                anchors.bottom: parent.bottom
                                                anchors.bottomMargin: 2
                                                height: Boolean(clipBox.modelData.isVideo) ? 10 : (clipBox.height - 18)
                                                spacing: 1
                                                z: 3

                                                Repeater {
                                                    model: clipBox.modelData.waveformPeaks || []
                                                    delegate: Rectangle {
                                                        required property double modelData
                                                        readonly property int barCount: Math.max(1, (clipBox.modelData.waveformPeaks || []).length)
                                                        width: Math.max(1.2, (parent.width - barCount) / barCount)
                                                        height: Math.max(2, Math.round(modelData * parent.height))
                                                        anchors.bottom: parent.bottom
                                                        radius: 0.5
                                                        color: Boolean(clipBox.modelData.isVideo) ? "#4593C5FD" : "#665EEAD4"
                                                    }
                                                }
                                            }

                                            // Beat ticks; only every fourth one when zoomed far out
                                            Repeater {
                                                id: beatTicks
                                                readonly property var times: clipBox.modelData.beatTimesSec || []
                                                readonly property real gapPx:
                                                    beatTicks.times.length > 1
                                                    ? (beatTicks.times[1] - beatTicks.times[0]) * panel.pps : 100
                                                model: beatTicks.gapPx >= 1.5 ? beatTicks.times : []
                                                delegate: Rectangle {
                                                    required property double modelData
                                                    required property int index
                                                    visible: beatTicks.gapPx >= 6 || index % 4 === 0
                                                    x: Math.round(modelData * panel.pps)
                                                    anchors.bottom: parent ? parent.bottom : undefined
                                                    width: 1
                                                    height: 9
                                                    z: 3
                                                    color: "#FBBF24"
                                                }
                                            }

                                            // Crisp Clip Label + At Most 2 Subtle Corner Chips!
                                            RowLayout {
                                                anchors.left: parent.left
                                                anchors.leftMargin: 6
                                                anchors.right: parent.right
                                                anchors.rightMargin: 6
                                                anchors.top: parent.top
                                                anchors.topMargin: 1
                                                height: 15
                                                spacing: 4
                                                z: 4

                                                StudioIcon {
                                                    visible: Boolean(clipBox.modelData.linked) && clipBox.width > 64
                                                    name: Boolean(clipBox.modelData.isGrouped) ? "group" : "link"
                                                    size: 10
                                                    iconColor: "#B8DCE7F7"
                                                }

                                                Text {
                                                    Layout.fillWidth: true
                                                    visible: clipBox.width > 28
                                                    text: String(clipBox.modelData.name)
                                                    color: "#F1F5F9"
                                                    font.family: Theme.fontUi
                                                    font.pixelSize: 11
                                                    font.weight: Font.Medium
                                                    elide: Text.ElideRight
                                                }

                                                // Corner Chip 1 (at most): Speed / Ramp / Hold / Slot
                                                Rectangle {
                                                    visible: clipBox.primaryCornerTag.length > 0 && clipBox.width > 68
                                                    radius: 3
                                                    color: "#550B0D11"
                                                    implicitWidth: tag1Txt.implicitWidth + 6
                                                    implicitHeight: 13

                                                    Text {
                                                        id: tag1Txt
                                                        anchors.centerIn: parent
                                                        text: clipBox.primaryCornerTag
                                                        color: "#E2E8F0"
                                                        font.family: Theme.fontMono
                                                        font.pixelSize: 8
                                                        font.weight: Font.Bold
                                                    }
                                                }

                                                // Corner Chip 2 (at most): Compact FX Indicator Pill
                                                Rectangle {
                                                    visible: clipBox.activeFxCount > 0 && clipBox.width > 88
                                                    radius: 3
                                                    color: "#550B0D11"
                                                    implicitWidth: fxTinyRow.implicitWidth + 6
                                                    implicitHeight: 13

                                                    RowLayout {
                                                        id: fxTinyRow
                                                        anchors.centerIn: parent
                                                        spacing: 2

                                                        StudioIcon {
                                                            name: "effects"
                                                            size: 9
                                                            iconColor: "#67E8F9"
                                                        }

                                                        Text {
                                                            visible: clipBox.activeFxCount > 1
                                                            text: String(clipBox.activeFxCount)
                                                            color: "#CBD5E1"
                                                            font.family: Theme.fontMono
                                                            font.pixelSize: 8
                                                        }
                                                    }
                                                }
                                            }

                                            // Subtle 2px Red Media-Handle Limit Endcaps
                                            Rectangle {
                                                visible: Boolean(clipBox.modelData.atLeftMediaLimit)
                                                anchors.left: parent.left
                                                anchors.top: parent.top
                                                anchors.bottom: parent.bottom
                                                width: 2
                                                color: Theme.danger
                                                z: 8
                                            }
                                            Rectangle {
                                                visible: Boolean(clipBox.modelData.atRightMediaLimit)
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                anchors.bottom: parent.bottom
                                                width: 2
                                                color: Theme.danger
                                                z: 8
                                            }

                                            // Clickable Keyframe Diamonds along Clip Bottom Strip
                                            Item {
                                                visible: Boolean(clipBox.modelData.hasKeyframes) && clipBox.width > 18
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.bottom: parent.bottom
                                                height: 12
                                                z: 14

                                                Repeater {
                                                    model: clipBox.modelData.keyframeTimesSec || []
                                                    delegate: Item {
                                                        id: kfMarker
                                                        required property double modelData
                                                        readonly property double rawPx: kfMarker.modelData * panel.pps
                                                        readonly property bool atPlayhead:
                                                            Math.abs((clipBox.modelData.startSec + kfMarker.modelData) -
                                                                     panel.workspace.playback.playheadSeconds) < 0.02
                                                        x: Math.max(2.0, Math.min(clipBox.width - 10.0, rawPx - 4.0))
                                                        y: 1
                                                        width: 9
                                                        height: 9

                                                        Rectangle {
                                                            anchors.centerIn: parent
                                                            width: 5.5
                                                            height: 5.5
                                                            rotation: 45
                                                            color: kfMarker.atPlayhead ? "#FFFFFF" : Theme.warning
                                                            border.width: 1
                                                            border.color: "#121212"
                                                        }

                                                        MouseArea {
                                                            anchors.fill: parent
                                                            cursorShape: Qt.PointingHandCursor
                                                            onClicked: function(mouse) {
                                                                void(mouse)
                                                                panel.workspace.keyframeGraph.focusClipKeyframe(
                                                                    clipBox.modelData.clipId, kfMarker.modelData)
                                                            }
                                                        }
                                                    }
                                                }
                                            }

                                            // Center Body Area (Move vs Slip/Slide + Hover Status Tooltip + Right-Click Menu)
                                            MouseArea {
                                                id: bodyDragArea
                                                anchors.fill: parent
                                                anchors.leftMargin: panel.workspace.timeline.activeToolMode === 2 ? 10 : 7
                                                anchors.rightMargin: panel.workspace.timeline.activeToolMode === 2 ? 10 : 7
                                                hoverEnabled: true
                                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                                enabled: !laneItem.locked
                                                preventStealing: true
                                                readonly property int toolMode: panel.workspace.timeline.activeToolMode
                                                readonly property bool isBodyTrimTool: (toolMode === 3 || toolMode === 4)
                                                cursorShape: isBodyTrimTool
                                                             ? Qt.SizeHorCursor
                                                             : (pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor)

                                                property double pressSceneX: 0.0
                                                property double pressSceneY: 0.0
                                                property double initialStartSec: 0.0
                                                property bool altHeldAtPress: false
                                                property bool liveBodyTrimStarted: false

                                                ToolTip.visible: containsMouse && !pressed
                                                ToolTip.delay: 500
                                                ToolTip.text: panel.buildClipStatusSummary(clipBox.modelData)

                                                onPressed: function(mouse) {
                                                    if (mouse.button === Qt.RightButton) {
                                                        if (!Boolean(clipBox.modelData.selected)) {
                                                            panel.workspace.timeline.selectClip(clipBox.modelData.clipId)
                                                        }
                                                        clipContextMenu.popup()
                                                        return
                                                    }

                                                    if ((mouse.modifiers & (Qt.ShiftModifier | Qt.ControlModifier)) !== 0) {
                                                        panel.workspace.timeline.toggleClipSelection(clipBox.modelData.clipId)
                                                    } else if (!Boolean(clipBox.modelData.selected)) {
                                                        panel.workspace.timeline.selectClip(clipBox.modelData.clipId)
                                                    }
                                                    var pt = mapToItem(lanesColumn, mouse.x, mouse.y)
                                                    pressSceneX = pt.x
                                                    pressSceneY = pt.y
                                                    initialStartSec = clipBox.modelData.startSec
                                                    clipBox.dragPreviewStartSec = initialStartSec
                                                    clipBox.dragTargetRowDelta = 0
                                                    altHeldAtPress = (mouse.modifiers & Qt.AltModifier) !== 0
                                                    liveBodyTrimStarted = false
                                                    if (isBodyTrimTool) {
                                                        liveBodyTrimStarted = panel.workspace.timeline.beginTrimGesture(
                                                            clipBox.modelData.clipId, false, toolMode, altHeldAtPress)
                                                    }
                                                }

                                                onDoubleClicked: function(mouse) {
                                                    if (mouse.button === Qt.LeftButton &&
                                                        Boolean(clipBox.modelData.isNestedSequence)) {
                                                        panel.workspace.timeline.openNestedClipSequence(
                                                            clipBox.modelData.clipId)
                                                    }
                                                }

                                                onPositionChanged: function(mouse) {
                                                    if (!pressed || (mouse.buttons & Qt.LeftButton) === 0) return
                                                    var pt = mapToItem(lanesColumn, mouse.x, mouse.y)
                                                    var dx = pt.x - pressSceneX
                                                    var dy = pt.y - pressSceneY

                                                    if (liveBodyTrimStarted) {
                                                        var deltaSec = (toolMode === 3) ? (-dx / panel.pps) : (dx / panel.pps)
                                                        panel.workspace.timeline.updateTrimGesture(deltaSec)
                                                        return
                                                    }
                                                    if (isBodyTrimTool) return

                                                    if (!clipBox.draggingBody && (Math.abs(dx) > 3 || Math.abs(dy) > 6)) {
                                                        clipBox.draggingBody = true
                                                    }
                                                    if (clipBox.draggingBody) {
                                                        var rawSec = Math.max(0.0, initialStartSec + dx / panel.pps)
                                                        clipBox.dragPreviewStartSec = panel.workspace.timeline.previewSnapSeconds(
                                                            rawSec, clipBox.modelData.clipId, 10.0)
                                                        clipBox.dragTargetRowDelta = Math.round(dy / panel.laneHeight)
                                                    }
                                                }

                                                onReleased: function(mouse) {
                                                    void(mouse)
                                                    if (liveBodyTrimStarted) {
                                                        panel.workspace.timeline.endTrimGesture()
                                                        liveBodyTrimStarted = false
                                                        return
                                                    }
                                                    var dropped = clipBox.draggingBody
                                                    var targetSec = clipBox.dragPreviewStartSec
                                                    var rowDelta = clipBox.dragTargetRowDelta
                                                    clipBox.draggingBody = false
                                                    clipBox.dragTargetRowDelta = 0
                                                    panel.workspace.timeline.clearSnapGuide()
                                                    // Last step: a move to another track removes this item
                                                    if (dropped) {
                                                        var targetRow = Math.max(0, Math.min(
                                                            laneRepeater.count - 1,
                                                            laneItem.index + rowDelta))
                                                        var targetTid = panel.workspace.timeline.trackModel.trackIdAtRow(targetRow)
                                                        if (targetTid.length === 0) targetTid = laneItem.trackId
                                                        panel.workspace.timeline.moveClip(
                                                            clipBox.modelData.clipId,
                                                            targetTid,
                                                            targetSec,
                                                            altHeldAtPress)
                                                    }
                                                }

                                                onCanceled: {
                                                    if (liveBodyTrimStarted) {
                                                        panel.workspace.timeline.endTrimGesture()
                                                        liveBodyTrimStarted = false
                                                    }
                                                    clipBox.draggingBody = false
                                                    clipBox.dragTargetRowDelta = 0
                                                    panel.workspace.timeline.clearSnapGuide()
                                                }
                                            }

                                            // Left Trim / Roll / Ripple Handle
                                            Rectangle {
                                                readonly property int toolMode: panel.workspace.timeline.activeToolMode
                                                readonly property bool handleActive: (toolMode === 0 || toolMode === 1 ||
                                                                                     (toolMode === 2 && Boolean(clipBox.modelData.touchesLeftNeighbor)))
                                                visible: handleActive
                                                anchors.left: parent.left
                                                anchors.top: parent.top
                                                anchors.bottom: parent.bottom
                                                width: toolMode === 2 ? 10 : 7
                                                color: (leftTrimArea.containsMouse || clipBox.trimmingLeft)
                                                       ? (Boolean(clipBox.modelData.atLeftMediaLimit)
                                                          ? "#AAEF4444"
                                                          : "#88DCE7F7")
                                                       : "transparent"

                                                MouseArea {
                                                    id: leftTrimArea
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    enabled: !laneItem.locked && parent.handleActive
                                                    preventStealing: true
                                                    cursorShape: parent.toolMode === 2 ? Qt.SplitHCursor : Qt.SizeHorCursor
                                                    property double startLaneX: 0.0
                                                    property bool gestureActive: false

                                                    onPressed: function(mouse) {
                                                        startLaneX = mapToItem(laneItem, mouse.x, 0).x
                                                        clipBox.trimDeltaPx = 0.0
                                                        var altHeld = (mouse.modifiers & Qt.AltModifier) !== 0
                                                        gestureActive = panel.workspace.timeline.beginTrimGesture(
                                                            clipBox.modelData.clipId, true, parent.toolMode, altHeld)
                                                        clipBox.trimmingLeft = gestureActive
                                                    }
                                                    onPositionChanged: function(mouse) {
                                                        if (!pressed || !gestureActive) return
                                                        var curX = mapToItem(laneItem, mouse.x, 0).x
                                                        panel.workspace.timeline.updateTrimGesture((curX - startLaneX) / panel.pps)
                                                    }
                                                    onReleased: function(mouse) {
                                                        void(mouse)
                                                        if (gestureActive) panel.workspace.timeline.endTrimGesture()
                                                        gestureActive = false
                                                        clipBox.trimmingLeft = false
                                                        clipBox.trimDeltaPx = 0.0
                                                    }
                                                    onCanceled: {
                                                        if (gestureActive) panel.workspace.timeline.endTrimGesture()
                                                        gestureActive = false
                                                        clipBox.trimmingLeft = false
                                                        clipBox.trimDeltaPx = 0.0
                                                    }
                                                }
                                            }

                                            // Right Trim / Roll / Ripple Handle
                                            Rectangle {
                                                readonly property int toolMode: panel.workspace.timeline.activeToolMode
                                                readonly property bool handleActive: (toolMode === 0 || toolMode === 1 ||
                                                                                     (toolMode === 2 && Boolean(clipBox.modelData.touchesRightNeighbor)))
                                                visible: handleActive
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                anchors.bottom: parent.bottom
                                                width: toolMode === 2 ? 10 : 7
                                                color: (rightTrimArea.containsMouse || clipBox.trimmingRight)
                                                       ? (Boolean(clipBox.modelData.atRightMediaLimit)
                                                          ? "#AAEF4444"
                                                          : "#88DCE7F7")
                                                       : "transparent"

                                                MouseArea {
                                                    id: rightTrimArea
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    enabled: !laneItem.locked && parent.handleActive
                                                    preventStealing: true
                                                    cursorShape: parent.toolMode === 2 ? Qt.SplitHCursor : Qt.SizeHorCursor
                                                    property double startLaneX: 0.0
                                                    property bool gestureActive: false

                                                    onPressed: function(mouse) {
                                                        startLaneX = mapToItem(laneItem, mouse.x, 0).x
                                                        clipBox.trimDeltaPx = 0.0
                                                        var altHeld = (mouse.modifiers & Qt.AltModifier) !== 0
                                                        gestureActive = panel.workspace.timeline.beginTrimGesture(
                                                            clipBox.modelData.clipId, false, parent.toolMode, altHeld)
                                                        clipBox.trimmingRight = gestureActive
                                                    }
                                                    onPositionChanged: function(mouse) {
                                                        if (!pressed || !gestureActive) return
                                                        var curX = mapToItem(laneItem, mouse.x, 0).x
                                                        panel.workspace.timeline.updateTrimGesture((curX - startLaneX) / panel.pps)
                                                    }
                                                    onReleased: function(mouse) {
                                                        void(mouse)
                                                        if (gestureActive) panel.workspace.timeline.endTrimGesture()
                                                        gestureActive = false
                                                        clipBox.trimmingRight = false
                                                        clipBox.trimDeltaPx = 0.0
                                                    }
                                                    onCanceled: {
                                                        if (gestureActive) panel.workspace.timeline.endTrimGesture()
                                                        gestureActive = false
                                                        clipBox.trimmingRight = false
                                                        clipBox.trimDeltaPx = 0.0
                                                    }
                                                }
                                            }
                                        }
                                    }

                                    // Clean Transition Bowtie Pills on Cuts
                                    Repeater {
                                        model: laneItem.visibleTransitions

                                        delegate: Rectangle {
                                            id: trPill
                                            required property var modelData

                                            readonly property double spanW: Math.max(24.0, modelData.durationSec * panel.pps)
                                            x: panel.secondsToCanvasX(modelData.startSec)
                                            y: Math.round((panel.laneHeight - 18) * 0.5)
                                            z: 15
                                            width: spanW
                                            height: 18
                                            radius: 4
                                            color: modelData.selected ? Theme.accent : "#D91A2232"
                                            border.width: 1
                                            border.color: modelData.selected ? "#FFFFFF" : Theme.accentBorder

                                            RowLayout {
                                                anchors.centerIn: parent
                                                spacing: 3

                                                StudioIcon {
                                                    name: "transition"
                                                    size: 10
                                                    iconColor: "#FFFFFF"
                                                }

                                                Text {
                                                    visible: trPill.width > 42
                                                    text: trPill.modelData.label
                                                    color: "#FFFFFF"
                                                    font.family: Theme.fontUi
                                                    font.pixelSize: 9
                                                    font.weight: Font.DemiBold
                                                    elide: Text.ElideRight
                                                    Layout.maximumWidth: Math.max(12, trPill.width - 20)
                                                }
                                            }

                                            MouseArea {
                                                anchors.fill: parent
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: function(mouse) {
                                                    void(mouse)
                                                    panel.workspace.timeline.selectTransition(trPill.modelData.transitionId)
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Viewport-virtualized frame-level grid lines over ruler ticks + track area (including clips).
                    // Shown only when frame spacing >= 6 px; whole-second lines are slightly stronger.
                    Canvas {
                        id: frameGridCanvas
                        objectName: "frameGridCanvas"
                        x: timelineScroll.contentX
                        y: 0
                        width: timelineScroll.width
                        height: timelineScroll.height
                        z: 25
                        enabled: false
                        visible: panel.showFrameGrid

                        onVisibleChanged: if (visible) requestPaint()
                        onWidthChanged: if (visible) requestPaint()
                        onHeightChanged: if (visible) requestPaint()

                        onPaint: {
                            var ctx = getContext("2d")
                            ctx.clearRect(0, 0, width, height)
                            if (!panel.showFrameGrid) return

                            var pps = panel.pps
                            var fps = panel.sequenceFps
                            if (pps <= 0 || fps <= 0) return

                            var viewStartPx = timelineScroll.contentX - panel.timeZeroInsetPx
                            var firstFrame = Math.max(0, Math.floor((viewStartPx / pps) * fps))
                            var lastFrame = Math.ceil(((viewStartPx + width) / pps) * fps)
                            if (lastFrame - firstFrame > 2000) return

                            var firstSec = Math.max(0, Math.floor(viewStartPx / pps))
                            var lastSec = Math.ceil((viewStartPx + width) / pps)
                            var secPxSet = {}
                            var secXs = []
                            for (var s = firstSec; s <= lastSec; ++s) {
                                var sx = Math.round(panel.timeZeroInsetPx + s * pps - timelineScroll.contentX)
                                if (sx >= 0 && sx <= width) {
                                    secPxSet[sx] = true
                                    secXs.push(sx)
                                }
                            }

                            var rulerH = panel.rulerHeight
                            ctx.lineWidth = 1

                            // Subtle frame lines (skip exact pixel matches with whole-second lines to avoid double alpha).
                            ctx.strokeStyle = "rgba(255, 255, 255, 0.11)"
                            ctx.beginPath()
                            for (var f = firstFrame; f <= lastFrame; ++f) {
                                var fx = Math.round(panel.timeZeroInsetPx + (f / fps) * pps - timelineScroll.contentX)
                                if (fx >= 0 && fx <= width && !secPxSet[fx]) {
                                    var fPos = fx + 0.5
                                    ctx.moveTo(fPos, rulerH)
                                    ctx.lineTo(fPos, height)
                                }
                            }
                            ctx.stroke()

                            ctx.strokeStyle = "rgba(255, 255, 255, 0.28)"
                            ctx.beginPath()
                            for (var rf = firstFrame; rf <= lastFrame; ++rf) {
                                var rfx = Math.round(panel.timeZeroInsetPx + (rf / fps) * pps - timelineScroll.contentX)
                                if (rfx >= 0 && rfx <= width && !secPxSet[rfx]) {
                                    var rfPos = rfx + 0.5
                                    ctx.moveTo(rfPos, rulerH - 6)
                                    ctx.lineTo(rfPos, rulerH)
                                }
                            }
                            ctx.stroke()

                            // Slightly stronger lines at each whole second.
                            ctx.strokeStyle = "rgba(255, 255, 255, 0.26)"
                            ctx.beginPath()
                            for (var i = 0; i < secXs.length; ++i) {
                                var sPos = secXs[i] + 0.5
                                ctx.moveTo(sPos, rulerH)
                                ctx.lineTo(sPos, height)
                            }
                            ctx.stroke()

                            ctx.strokeStyle = "rgba(255, 255, 255, 0.50)"
                            ctx.beginPath()
                            for (var j = 0; j < secXs.length; ++j) {
                                var rsPos = secXs[j] + 0.5
                                ctx.moveTo(rsPos, rulerH - 10)
                                ctx.lineTo(rsPos, rulerH)
                            }
                            ctx.stroke()
                        }
                    }

                    TimelineRenderBar {
                        width: parent.width
                        z: 33
                        workspace: panel.workspace
                        pps: panel.pps
                        startInsetPx: panel.timeZeroInsetPx
                        viewX: timelineScroll.contentX
                        viewWidth: timelineScroll.width
                    }

                    TimelineMarkers {
                        anchors.fill: parent
                        z: 34
                        workspace: panel.workspace
                        pps: panel.pps
                        startInsetPx: panel.timeZeroInsetPx
                        rulerHeight: panel.rulerHeight
                        viewX: timelineScroll.contentX
                        viewWidth: timelineScroll.width
                    }

                    // Live Snap Guide Hairline
                    Rectangle {
                        objectName: "snapGuideLine"
                        visible: panel.workspace.timeline.activeSnapGuideSeconds >= 0.0
                        x: Math.round(panel.secondsToCanvasX(panel.workspace.timeline.activeSnapGuideSeconds))
                        y: 0
                        width: 1
                        height: parent.height
                        color: Theme.snapGuide
                        z: 30
                    }

                    // Video Cover Ruler Flag (Monochrome Camera SVG — zero emojis)
                    Item {
                        visible: panel.workspace.project.hasCoverFrame
                        x: Math.round(panel.secondsToCanvasX(panel.workspace.project.coverFrameSeconds))
                        y: 0
                        width: 1
                        height: parent.height
                        z: 35

                        Rectangle {
                            x: 0
                            y: 3
                            radius: 3
                            color: Theme.warningSubtle
                            border.color: Theme.warning
                            implicitWidth: coverRow.implicitWidth + 8
                            implicitHeight: 15

                            RowLayout {
                                id: coverRow
                                anchors.centerIn: parent
                                spacing: 3
                                StudioIcon { name: "camera"; size: 9; iconColor: "#FDE68A" }
                                Text {
                                    text: "COVER"
                                    color: "#FDE68A"
                                    font.family: Theme.fontUi
                                    font.pixelSize: 8
                                    font.weight: Font.Bold
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: function(mouse) {
                                    void(mouse)
                                    panel.workspace.playback.seekSeconds(
                                        panel.workspace.project.coverFrameSeconds)
                                }
                            }
                        }

                        Rectangle {
                            x: 0
                            y: 0
                            width: 1
                            height: parent.height
                            color: "#77F59E0B"
                        }
                    }

                    // Sleek 1.5px Playhead Needle with Downward Pentagon Head
                    Item {
                        id: playheadNeedle
                        objectName: "playheadNeedle"
                        x: Math.round(panel.secondsToCanvasX(panel.workspace.playback.playheadSeconds))
                        y: 0
                        width: 1
                        height: parent.height
                        z: 40

                        Shape {
                            x: -5.5
                            y: 1
                            width: 11
                            height: 13
                            preferredRendererType: Shape.CurveRenderer

                            ShapePath {
                                strokeWidth: 0
                                strokeColor: "transparent"
                                fillColor: Theme.playhead

                                PathSvg {
                                    path: "M 0 0 L 11 0 L 11 7.5 L 5.5 13 L 0 7.5 Z"
                                }
                            }
                        }

                        Rectangle {
                            x: -0.5
                            y: 12
                            width: 1.5
                            height: parent.height - 12
                            color: Theme.playhead
                        }

                        MouseArea {
                            id: playheadHandleArea
                            objectName: "playheadHandleArea"
                            x: -8
                            y: 0
                            width: 16
                            height: 18
                            preventStealing: true
                            cursorShape: Qt.SizeHorCursor
                            onPressed: function(mouse) {
                                var vx = playheadHandleArea.mapToItem(timelineScroll, mouse.x, 0).x
                                timelineScroll.beginPlayheadDrag(vx)
                            }
                            onPositionChanged: function(mouse) {
                                if (pressed) {
                                    var vx = playheadHandleArea.mapToItem(timelineScroll, mouse.x, 0).x
                                    timelineScroll.updatePlayheadDrag(vx)
                                }
                            }
                            onReleased: function(mouse) {
                                void(mouse)
                                timelineScroll.endPlayheadDrag()
                            }
                            onCanceled: timelineScroll.endPlayheadDrag()
                        }
                    }
                }
            }

            // Viewport-pinned vertical scrollbar (stays on the visible right edge even when scrolled horizontally).
            StudioScrollBar {
                id: tracksVerticalScrollBar
                objectName: "tracksVerticalScrollBar"
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.topMargin: panel.rulerHeight
                anchors.bottom: parent.bottom
                anchors.bottomMargin: timelineScroll.contentWidth > timelineScroll.width ? 6 : 0
                orientation: Qt.Vertical
                visible: tracksVerticalFlick.contentHeight > tracksVerticalFlick.height
                active: visible
                size: tracksVerticalFlick.contentHeight > 0.0
                      ? Math.min(1.0, tracksVerticalFlick.height / tracksVerticalFlick.contentHeight)
                      : 1.0
                onPositionChanged: {
                    if (pressed && tracksVerticalFlick.contentHeight > 0.0) {
                        var maxY = Math.max(0.0, tracksVerticalFlick.contentHeight - tracksVerticalFlick.height)
                        tracksVerticalFlick.contentY = Math.max(0.0, Math.min(maxY, position * tracksVerticalFlick.contentHeight))
                    }
                }
            }
            }
        }
    }
}
