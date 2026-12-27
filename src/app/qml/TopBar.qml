import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Slim 42px Studio Header Bar (CapCut Desktop Pro / DaVinci Resolve style)
Rectangle {
    id: bar
    required property var workspace
    signal requestHome()
    signal requestNewProject()
    signal requestOpenProject()
    signal requestSaveProjectAs()
    signal requestSaveAsTemplate()
    signal requestOpenSequenceSettings()
    signal requestOpenConvertDialog()
    signal requestOpenUpscaleDialog()
    signal requestMissingFiles()
    signal requestCollect()
    signal requestBackupDraft()
    signal requestOpenExportDialog()
    signal requestOpenExportQueue()
    signal requestImportTimeline()
    signal requestExportTimeline()
    // For what the main window does by the id of its shortcut
    signal actionRequested(string actionId)

    function withKeys(text, actionId) {
        var keys = bar.workspace.shortcuts.labels[actionId]
        return keys ? text + " (" + keys + ")" : text
    }

    height: 42
    color: Theme.bgPanel
    border.color: Theme.borderSubtle
    border.width: 1

    component HeaderMenuBtn: Button {
        id: mbtn
        implicitHeight: 26
        implicitWidth: mbtnTxt.implicitWidth + 16
        hoverEnabled: true
        background: Rectangle {
            radius: Theme.radiusControl
            color: mbtn.down || mbtn.checked ? Theme.bgActive : (mbtn.hovered ? Theme.bgHover : "transparent")
        }
        contentItem: Text {
            id: mbtnTxt
            text: mbtn.text
            color: mbtn.hovered || mbtn.checked ? Theme.textPrimary : Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
            font.weight: Font.Medium
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    component StudioMenu: Menu {
        id: menuRoot
        topPadding: 5
        bottomPadding: 5
        leftPadding: 4
        rightPadding: 4
        width: 230

        delegate: MenuItem {
            id: menuItem
            implicitWidth: 222
            implicitHeight: 28

            contentItem: RowLayout {
                spacing: 8
                Text {
                    text: menuItem.text
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeBody
                    color: !menuItem.enabled
                           ? Theme.textMuted
                           : (menuItem.highlighted ? Theme.textPrimary : Theme.textSecondary)
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }
            }

            background: Rectangle {
                radius: 4
                color: menuItem.highlighted && menuItem.enabled ? Theme.bgHover : "transparent"
            }
        }

        background: Rectangle {
            radius: Theme.radiusCard
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }
    }

    StudioMenu {
        id: fileMenu
        y: bar.height - 2

        StudioMenuItem {
            text: "Home"
            onTriggered: bar.requestHome()
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "New Project"
            onTriggered: bar.requestNewProject()
        }
        StudioMenuItem {
            text: "Open Project..."
            keys: bar.workspace.shortcuts.labels["project.open"]
            onTriggered: bar.requestOpenProject()
        }
        StudioMenuItem {
            text: "Save Project"
            keys: bar.workspace.shortcuts.labels["project.save"]
            onTriggered: {
                if (bar.workspace.project.currentFilePath.length === 0) {
                    bar.requestSaveProjectAs()
                } else {
                    bar.workspace.project.saveProjectAsync()
                }
            }
        }
        StudioMenuItem {
            text: "Save Project As..."
            keys: bar.workspace.shortcuts.labels["project.saveAs"]
            onTriggered: bar.requestSaveProjectAs()
        }
        StudioMenuItem {
            text: "Collect Project in One Folder..."
            onTriggered: bar.requestCollect()
        }
        StudioMenuItem {
            text: "Back Up Draft..."
            onTriggered: bar.requestBackupDraft()
        }
        StudioMenuItem {
            text: "Find Missing Files..."
            onTriggered: bar.requestMissingFiles()
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Save as Template (.cptpl)..."
            onTriggered: bar.requestSaveAsTemplate()
        }
        StudioMenuItem {
            text: "Import Timeline..."
            onTriggered: bar.requestImportTimeline()
        }
        StudioMenuItem {
            text: "Export Timeline..."
            onTriggered: bar.requestExportTimeline()
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Export Video / Audio..."
            keys: bar.workspace.shortcuts.labels["project.export"]
            onTriggered: bar.requestOpenExportDialog()
        }
        StudioMenuItem {
            text: bar.workspace.exportQueue.totalCount > 0
                  ? "Export Queue (" + bar.workspace.exportQueue.totalCount + ")..."
                  : "Export Queue..."
            onTriggered: bar.requestOpenExportQueue()
        }
        StudioMenuItem {
            text: "Convert or Compress Files..."
            onTriggered: bar.requestOpenConvertDialog()
        }
        StudioMenuItem {
            text: "Upscale Video..."
            onTriggered: bar.requestOpenUpscaleDialog()
        }
    }

    StudioMenu {
        id: editMenu
        y: bar.height - 2

        StudioMenuItem {
            text: "Undo"
            keys: bar.workspace.shortcuts.labels["project.undo"]
            enabled: bar.workspace.project.canUndo
            onTriggered: bar.workspace.project.undo()
        }
        StudioMenuItem {
            text: "Redo"
            keys: bar.workspace.shortcuts.labels["project.redo"]
            enabled: bar.workspace.project.canRedo
            onTriggered: bar.workspace.project.redo()
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Copy Clip"
            keys: bar.workspace.shortcuts.labels["edit.copy"]
            enabled: bar.workspace.timeline.selectedClipCount > 0
            onTriggered: bar.workspace.timeline.copySelectedClips()
        }
        StudioMenuItem {
            text: "Paste at Playhead"
            keys: bar.workspace.shortcuts.labels["edit.paste"]
            enabled: bar.workspace.timeline.hasClipboard
            onTriggered: bar.workspace.timeline.pasteClipsAtPlayhead()
        }
        StudioMenuItem {
            text: "Duplicate Clip"
            keys: bar.workspace.shortcuts.labels["edit.duplicate"]
            enabled: bar.workspace.timeline.selectedClipCount > 0
            onTriggered: bar.workspace.timeline.duplicateSelectedClips()
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Copy Attributes"
            keys: bar.workspace.shortcuts.labels["edit.copyAttributes"]
            enabled: bar.workspace.clipTools.canCopyAttributes
            onTriggered: bar.actionRequested("edit.copyAttributes")
        }
        StudioMenuItem {
            text: "Paste Attributes..."
            keys: bar.workspace.shortcuts.labels["edit.pasteAttributes"]
            enabled: bar.workspace.clipTools.canPasteAttributes
            onTriggered: bar.actionRequested("edit.pasteAttributes")
        }
        StudioMenuItem {
            text: "Replace Clip..."
            keys: bar.workspace.shortcuts.labels["edit.replace"]
            enabled: bar.workspace.clipTools.canReplace
            onTriggered: bar.actionRequested("edit.replace")
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Split at Playhead"
            keys: bar.workspace.shortcuts.labels["edit.split"]
            onTriggered: bar.workspace.timeline.splitAtPlayhead()
        }
        StudioMenuItem {
            text: "Delete"
            keys: bar.workspace.shortcuts.labels["edit.delete"]
            enabled: bar.workspace.timeline.selectedClipId.length > 0 ||
                     bar.workspace.timeline.selectedTransitionId.length > 0
            onTriggered: bar.workspace.timeline.deleteSelectedClip(false)
        }
        StudioMenuItem {
            text: "Ripple Delete"
            keys: bar.workspace.shortcuts.labels["edit.rippleDelete"]
            enabled: bar.workspace.timeline.selectedClipId.length > 0
            onTriggered: bar.workspace.timeline.deleteSelectedClip(true)
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Memory and Caches..."
            onTriggered: cacheDashboard.open()
        }
        StudioMenuItem {
            text: "Keyboard Shortcuts..."
            onTriggered: bar.actionRequested("app.shortcuts")
        }
    }

    CacheDashboard {
        id: cacheDashboard
        parent: Overlay.overlay
        anchors.centerIn: parent
        workspace: bar.workspace
    }

    AboutDialog {
        id: aboutDialog
        workspace: bar.workspace
    }

    StudioMenu {
        id: helpMenu
        y: bar.height - 2

        StudioMenuItem {
            text: "Keyboard Shortcuts..."
            onTriggered: bar.actionRequested("app.shortcuts")
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "About & Open Source Licenses..."
            onTriggered: aboutDialog.open()
        }
    }

    StudioMenu {
        id: sequenceMenu
        y: bar.height - 2

        StudioMenuItem {
            text: "Canvas & Aspect Ratio..."
            onTriggered: bar.requestOpenSequenceSettings()
        }
        StudioMenuItem {
            text: "New Empty Sequence"
            onTriggered: bar.workspace.project.createNewSequence("")
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Insert Adjustment Layer"
            keys: bar.workspace.shortcuts.labels["edit.adjustment"]
            onTriggered: bar.workspace.timeline.insertAdjustmentLayer(-1.0, 5.0)
        }
        StudioMenuItem {
            text: "Nest Selected Clips"
            keys: bar.workspace.shortcuts.labels["edit.nest"]
            enabled: bar.workspace.timeline.selectedClipCount > 0
            onTriggered: bar.workspace.timeline.nestSelectedClips("")
        }
        StudioMenuItem {
            text: "Set Cover at Playhead"
            onTriggered: bar.workspace.exporter.setCoverFrameAtPlayhead()
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Add Marker"
            keys: bar.workspace.shortcuts.labels["marker.add"]
            onTriggered: bar.actionRequested("marker.add")
        }
        StudioMenuItem {
            text: "Next Marker"
            keys: bar.workspace.shortcuts.labels["marker.next"]
            enabled: bar.workspace.markers.count > 0
            onTriggered: bar.actionRequested("marker.next")
        }
        StudioMenuItem {
            text: "Previous Marker"
            keys: bar.workspace.shortcuts.labels["marker.previous"]
            enabled: bar.workspace.markers.count > 0
            onTriggered: bar.actionRequested("marker.previous")
        }
        StudioMenuItem {
            text: "Delete All Markers"
            enabled: bar.workspace.markers.count > 0
            onTriggered: bar.workspace.markers.removeAll()
        }
        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }
        StudioMenuItem {
            text: "Multi-Camera Clip..."
            onTriggered: bar.actionRequested("app.multicam")
        }
        StudioMenuItem {
            text: bar.workspace.multicam.viewOpen ? "Close Camera View" : "Camera View"
            keys: bar.workspace.shortcuts.labels["view.cameras"]
            enabled: bar.workspace.multicam.hasMulticam
            onTriggered: bar.actionRequested("view.cameras")
        }
    }

    Item {
        anchors.fill: parent
        anchors.leftMargin: Theme.sp12
        anchors.rightMargin: Theme.sp12

        // =========================================================
        // LEFT: Brand Mark + Compact Menus + Subtle Undo/Redo Icons
        // =========================================================
        RowLayout {
            id: leftCluster
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4

            Rectangle {
                width: 26
                height: 26
                radius: 6
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "#3B82F6" }
                    GradientStop { position: 1.0; color: "#1D4ED8" }
                }

                StudioIcon {
                    anchors.centerIn: parent
                    name: "cutpro-logo"
                    size: 15
                    iconColor: "#FFFFFF"
                    strokeWidth: 1.8
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    hoverEnabled: true
                    onClicked: bar.requestHome()
                }
                ToolTip.visible: logoHover.hovered
                ToolTip.delay: 500
                ToolTip.text: "Home"
                HoverHandler { id: logoHover }
            }

            Text {
                text: "CutPro"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeTitle
                font.weight: Font.Bold
                leftPadding: 3
                rightPadding: 6
            }

            HeaderMenuBtn {
                text: "File"
                checked: fileMenu.visible
                onClicked: {
                    fileMenu.x = x
                    fileMenu.open()
                }
            }

            HeaderMenuBtn {
                text: "Edit"
                checked: editMenu.visible
                onClicked: {
                    editMenu.x = x
                    editMenu.open()
                }
            }

            HeaderMenuBtn {
                text: "Sequence"
                checked: sequenceMenu.visible
                onClicked: {
                    sequenceMenu.x = x
                    sequenceMenu.open()
                }
            }

            HeaderMenuBtn {
                text: "Help"
                checked: helpMenu.visible
                onClicked: {
                    helpMenu.x = x
                    helpMenu.open()
                }
            }

            Rectangle {
                width: 1
                Layout.preferredHeight: 16
                color: Theme.divider
                Layout.leftMargin: 4
                Layout.rightMargin: 4
            }

            StudioIconButton {
                iconName: "undo"
                buttonSize: 26
                iconSize: 14
                enabled: bar.workspace.project.canUndo
                tooltipText: bar.workspace.project.undoDescription.length > 0
                             ? bar.withKeys("Undo " + bar.workspace.project.undoDescription, "project.undo")
                             : bar.withKeys("Undo", "project.undo")
                onClicked: bar.workspace.project.undo()
            }

            StudioIconButton {
                iconName: "redo"
                buttonSize: 26
                iconSize: 14
                enabled: bar.workspace.project.canRedo
                tooltipText: bar.workspace.project.redoDescription.length > 0
                             ? bar.withKeys("Redo " + bar.workspace.project.redoDescription, "project.redo")
                             : bar.withKeys("Redo", "project.redo")
                onClicked: bar.workspace.project.redo()
            }
        }

        // =========================================================
        // CENTER: Calm Project Title + Autosave Status Dot
        // =========================================================
        RowLayout {
            anchors.centerIn: parent
            spacing: 7
            visible: bar.width > 760

            Rectangle {
                width: 6
                height: 6
                radius: 3
                color: bar.workspace.project.isDirty ? Theme.warning : Theme.success
                opacity: bar.workspace.project.isDirty ? 0.95 : 0.70

                ToolTip.visible: statusDotHover.hovered
                ToolTip.text: bar.workspace.project.isDirty
                              ? "Unsaved edits (periodic background autosave active)"
                              : ("Saved  •  " + (bar.workspace.performance.memoryText.length > 0
                                                 ? bar.workspace.performance.memoryText
                                                 : bar.workspace.project.memoryProfileText))
                HoverHandler { id: statusDotHover }
            }

            Text {
                text: bar.workspace.project.projectName
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeBody
                font.weight: Font.Medium
                elide: Text.ElideMiddle
                Layout.maximumWidth: 260
            }
        }

        // =========================================================
        // RIGHT: Canvas Pill + Proxy/Scopes/Mixer Dock Icons + Export
        // =========================================================
        RowLayout {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6

            // Compact `16:9 · 1080p` Canvas Pill
            StudioButton {
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "aspect-ratio"
                iconSize: 13
                text: bar.workspace.project.sequenceAspectLabel + " · " +
                      bar.workspace.project.sequenceHeight + "p"
                tooltipText: "Canvas & Sequence Settings (" + bar.workspace.project.canvasSummaryText + ")"
                onClicked: bar.requestOpenSequenceSettings()
            }

            Rectangle {
                width: 1
                Layout.preferredHeight: 16
                color: Theme.divider
            }

            StudioIconButton {
                iconName: "proxy"
                buttonSize: 28
                iconSize: 14
                checkable: true
                checked: bar.workspace.playback.proxiesEnabled
                activeAccent: Theme.teal
                activeBg: Theme.tealSubtle
                tooltipText: checked
                             ? "Proxy Playback Enabled (exports always use original media)"
                             : "Enable Proxy Playback"
                onToggled: bar.workspace.playback.proxiesEnabled = checked
            }

            StudioIconButton {
                iconName: "scopes"
                buttonSize: 28
                iconSize: 15
                activeState: bar.workspace.scopes.panelVisible
                tooltipText: bar.withKeys("Toggle Video Scopes — Waveform, Parade, Vectorscope, Histogram", "view.scopes")
                onClicked: bar.workspace.scopes.togglePanel()
            }

            StudioIconButton {
                iconName: "mixer"
                buttonSize: 28
                iconSize: 15
                activeState: bar.workspace.audioMixer.panelVisible
                tooltipText: bar.withKeys("Toggle Audio Mixer & DSP Rack", "view.mixer")
                onClicked: bar.workspace.audioMixer.togglePanel()
            }

            StudioButton {
                visible: bar.workspace.exportQueue.totalCount > 0
                activeState: bar.workspace.exportQueue.isWorking
                controlHeight: 28
                fontPixelSize: Theme.sizeSection
                text: bar.workspace.exportQueue.isWorking
                      ? "Queue " + Math.round(bar.workspace.exportQueue.currentProgress * 100) + "%"
                      : "Queue (" + bar.workspace.exportQueue.totalCount + ")"
                tooltipText: bar.workspace.exportQueue.headerStatusText
                onClicked: bar.requestOpenExportQueue()
            }

            StudioButton {
                objectName: "topBarBackupBtn"
                controlHeight: 28
                fontPixelSize: Theme.sizeSection
                iconName: "cloud-up"
                iconSize: 14
                text: "Backup"
                tooltipText: "Back up draft to Google Drive, MEGA, OneDrive, Dropbox, TeraBox, or any folder"
                onClicked: bar.requestBackupDraft()
            }

            StudioButton {
                primary: true
                controlHeight: 28
                iconName: "export"
                iconSize: 14
                text: "Export"
                tooltipText: "Export full-resolution Video or Audio"
                onClicked: bar.requestOpenExportDialog()
            }
        }
    }
}
