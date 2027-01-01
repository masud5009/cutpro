import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

Window {
    id: root
    required property var workspace

    width: 1400
    height: 860
    minimumWidth: 1024
    minimumHeight: 660
    visible: true
    title: root.showingHome
           ? "CutPro"
           : ("CutPro  —  " + root.workspace.project.projectName + (root.workspace.project.isDirty ? " *" : ""))
    color: Theme.bgCanvas

    property bool showingHome: true
    property bool pendingEnterEditorOnOpen: false
    property bool allowCloseDuringExport: false
    property bool allowCloseConfirmed: false
    property string pendingActionKind: ""
    property string pendingTemplateId: ""
    property string pendingTemplateName: ""
    property bool pendingTemplateWithMusic: true
    property bool waitingSaveForPendingAction: false

    function clearPendingAction() {
        pendingActionKind = ""
        pendingTemplateId = ""
        pendingTemplateName = ""
        pendingTemplateWithMusic = true
        waitingSaveForPendingAction = false
    }

    function executePendingAction() {
        var kind = pendingActionKind
        var tid = pendingTemplateId
        var tmusic = pendingTemplateWithMusic
        clearPendingAction()
        if (kind === "close") {
            allowCloseConfirmed = true
            root.close()
        } else if (kind === "new") {
            root.workspace.project.newProject("Untitled Project")
        } else if (kind === "open") {
            openProjectDialog.open()
        } else if (kind === "home") {
            if (root.workspace.playback.isPlaying) {
                root.workspace.playback.pause()
            }
            if (root.workspace.previewWindow.detached) {
                root.workspace.previewWindow.dock()
            }
            root.workspace.recentProjects.refresh()
            root.showingHome = true
        } else if (kind === "template") {
            if (root.workspace.templates.applyTemplate(tid) && tmusic &&
                root.workspace.templates.musicId.length > 0) {
                root.workspace.audioStudio.useAsBackground(root.workspace.templates.musicId)
            }
        }
    }

    function requestGuardedAction(kind, tmplId, tmplName, tmplMusic) {
        if (root.workspace.project.isFileIoBusy) {
            return
        }
        pendingActionKind = kind
        pendingTemplateId = tmplId || ""
        pendingTemplateName = tmplName || ""
        pendingTemplateWithMusic = Boolean(tmplMusic)
        waitingSaveForPendingAction = false
        if (!root.workspace.project.isDirty) {
            executePendingAction()
            return
        }
        unsavedChangesDialog.open()
    }

    function unsavedActionSummary() {
        if (pendingActionKind === "close") return "closing CutPro"
        if (pendingActionKind === "home") return "returning to Home"
        if (pendingActionKind === "new") return "creating a new project"
        if (pendingActionKind === "open") return "opening another project"
        if (pendingActionKind === "template") return "applying template '" + pendingTemplateName + "'"
        return "continuing"
    }

    Connections {
        target: root.workspace.project
        function onFileIoFinished(operation, success, errorMessage) {
            if (operation === "save") {
                if (success) {
                    if (root.waitingSaveForPendingAction) {
                        root.waitingSaveForPendingAction = false
                        root.executePendingAction()
                    }
                } else {
                    root.clearPendingAction()
                    fileIoErrorDialog.errorTitle = "Save Failed"
                    fileIoErrorDialog.errorBody = errorMessage.length > 0
                                                  ? errorMessage
                                                  : "Could not save the project file."
                    fileIoErrorDialog.open()
                }
            } else if (operation === "open") {
                if (success) {
                    if (root.pendingEnterEditorOnOpen) {
                        root.pendingEnterEditorOnOpen = false
                        root.showingHome = false
                    }
                } else {
                    root.pendingEnterEditorOnOpen = false
                    fileIoErrorDialog.errorTitle = "Open Failed"
                    fileIoErrorDialog.errorBody = errorMessage.length > 0
                                                  ? errorMessage
                                                  : "Could not open the selected project file."
                    fileIoErrorDialog.open()
                }
            }
        }
    }

    onClosing: function(close) {
        if (root.workspace.project.isFileIoBusy) {
            close.accepted = false
            return
        }
        if (!root.allowCloseDuringExport &&
            (root.workspace.exporter.isExporting || root.workspace.exportQueue.isWorking)) {
            close.accepted = false
            closeExportConfirmDialog.open()
            return
        }
        if (!root.allowCloseConfirmed && root.workspace.project.isDirty) {
            close.accepted = false
            root.requestGuardedAction("close", "", "", false)
            return
        }
        root.workspace.previewWindow.flushGeometry()
    }

    FileDialog {
        id: openProjectDialog
        title: "Open CutPro Project"
        fileMode: FileDialog.OpenFile
        nameFilters: ["CutPro Project (*.cutpro)", "All Files (*)"]
        onAccepted: {
            root.pendingEnterEditorOnOpen = root.showingHome
            if (!root.workspace.project.openProjectUrlAsync(selectedFile)) {
                root.pendingEnterEditorOnOpen = false
            }
        }
    }

    FileDialog {
        id: saveProjectAsDialog
        title: "Save CutPro Project As"
        fileMode: FileDialog.SaveFile
        nameFilters: ["CutPro Project (*.cutpro)"]
        onAccepted: root.workspace.project.saveProjectAsUrlAsync(selectedFile)
        onRejected: {
            if (root.waitingSaveForPendingAction) {
                root.clearPendingAction()
            }
        }
    }

    readonly property bool isTextInputFocused: (root.activeFocusItem instanceof TextEdit) ||
                                               (root.activeFocusItem instanceof TextInput)

    // What the shortcuts and some menu entries do
    function runAction(actionId) {
        var w = root.workspace
        switch (actionId) {
        case "project.save":
            if (w.project.currentFilePath.length === 0) saveProjectAsDialog.open()
            else w.project.saveProjectAsync()
            break
        case "project.saveAs":       saveProjectAsDialog.open(); break
        case "project.open":         root.requestGuardedAction("open", "", "", false); break
        case "project.export":       exportDialog.open(); break
        case "project.undo":         w.project.undo(); break
        case "project.redo":         w.project.redo(); break
        case "play.toggle":          w.playback.togglePlayPause(); break
        case "play.back":            w.playback.stepFrames(-1); break
        case "play.forward":         w.playback.stepFrames(1); break
        case "play.start":           w.playback.seekToStart(); break
        case "play.end":             w.playback.seekToEnd(); break
        case "play.shuttleBack":     w.playback.shuttle(-1); break
        case "play.stop":            w.playback.shuttle(0); break
        case "play.shuttle":         w.playback.shuttle(1); break
        case "source.open":          w.source.switchSide(); break
        case "source.markIn":        if (w.playback.sourceActive) w.source.markIn(); break
        case "source.markOut":       if (w.playback.sourceActive) w.source.markOut(); break
        case "source.goToIn":        w.source.goToIn(); break
        case "source.goToOut":       w.source.goToOut(); break
        case "source.clearMarks":    w.source.clearMarks(); break
        case "source.insert":        w.source.insert(); break
        case "source.overwrite":     w.source.overwrite(); break
        case "edit.split":           w.timeline.splitAtPlayhead(); break
        case "edit.copy":            w.timeline.copySelectedClips(); break
        case "edit.paste":           w.timeline.pasteClipsAtPlayhead(); break
        case "edit.duplicate":       w.timeline.duplicateSelectedClips(); break
        case "edit.copyAttributes":  w.clipTools.copyAttributes(); break
        case "edit.pasteAttributes": if (w.clipTools.canPasteAttributes) pasteAttributesDialog.open(); break
        case "edit.replace":         if (w.clipTools.canReplace) replaceClipDialog.open(); break
        case "edit.delete":          w.timeline.deleteSelectedClip(false); break
        case "edit.rippleDelete":    w.timeline.deleteSelectedClip(true); break
        case "edit.group":           w.timeline.groupSelectedClips(); break
        case "edit.ungroup":         w.timeline.ungroupSelectedClips(); break
        case "edit.nest":            w.timeline.nestSelectedClips(""); break
        case "edit.adjustment":      w.timeline.insertAdjustmentLayer(-1.0, 5.0); break
        case "edit.freeze":          if (w.timeline.canFreezeAtPlayhead) w.timeline.insertFreezeFrameAtPlayhead(3.0); break
        case "edit.snapping":        w.timeline.snappingEnabled = !w.timeline.snappingEnabled; break
        case "tool.select":          w.timeline.setActiveToolMode(0); break
        case "tool.ripple":          w.timeline.setActiveToolMode(1); break
        case "tool.roll":            w.timeline.setActiveToolMode(2); break
        case "tool.slip":            w.timeline.setActiveToolMode(3); break
        case "tool.slide":           w.timeline.setActiveToolMode(4); break
        case "marker.add":           w.markers.add(-1.0); break
        case "marker.next":          w.markers.goToNext(); break
        case "marker.previous":      w.markers.goToPrevious(); break
        case "view.zoomIn":          w.timeline.zoomIn(); break
        case "view.zoomOut":         w.timeline.zoomOut(); break
        case "view.curves":          w.keyframeGraph.togglePanel(); break
        case "view.scopes":          w.scopes.togglePanel(); break
        case "view.mixer":           w.audioMixer.togglePanel(); break
        case "view.cameras":         w.multicam.viewOpen = !w.multicam.viewOpen; break
        case "view.popOutPreview":   w.previewWindow.toggleDetached(); break
        case "render.slowParts":     w.renders.renderHeavyParts(); break
        case "render.selection":     w.renders.renderSelection(); break
        case "app.shortcuts":        shortcutsDialog.open(); break
        case "app.multicam":
            w.multicam.prepare()
            multicamDialog.open()
            break
        default:
            if (actionId.indexOf("camera.cut") === 0) w.multicam.cutTo(Number(actionId.slice(10)))
            else if (actionId.indexOf("camera.change") === 0) w.multicam.changeTo(Number(actionId.slice(13)))
        }
    }

    Instantiator {
        model: root.workspace.shortcuts.actions
        delegate: Shortcut {
            required property var modelData
            sequences: modelData.keys
            enabled: !root.showingHome &&
                     !shortcutsDialog.visible &&
                     (modelData.worksInText || !root.isTextInputFocused) &&
                     (!modelData.whileMulticam || root.workspace.multicam.viewOpen)
            onActivated: root.runAction(modelData.id)
        }
    }
    // Not for the user to change: these finish or leave a drawing tool
    Shortcut {
        sequences: ["Return", "Enter"]
        enabled: !root.showingHome && root.workspace.masks.isPenToolActive && !root.isTextInputFocused
        onActivated: root.workspace.masks.finishPenPath(true)
    }
    Shortcut {
        sequences: ["Return", "Enter"]
        enabled: !root.showingHome && root.workspace.videoTools.marking > 0 && !root.isTextInputFocused
        onActivated: root.workspace.videoTools.startMarked()
    }
    Shortcut {
        sequence: "Escape"
        enabled: !root.showingHome &&
                 (root.workspace.masks.isPenToolActive || root.workspace.vfx.eyedropperActive ||
                  root.workspace.videoTools.marking > 0)
        onActivated: {
            if (root.workspace.videoTools.marking > 0) {
                root.workspace.videoTools.cancelMarking()
            } else if (root.workspace.vfx.eyedropperActive) {
                root.workspace.vfx.eyedropperActive = false
            } else if (root.workspace.masks.isPenToolActive) {
                root.workspace.masks.finishPenPath(false)
            }
        }
    }

    HomeScreen {
        anchors.fill: parent
        visible: root.showingHome
        workspace: root.workspace
        onRequestCreateProject: function(canvasPresetId) {
            root.workspace.project.newProjectWithPreset("Untitled Project", canvasPresetId)
            root.showingHome = false
        }
        onRequestOpenProjectDialog: openProjectDialog.open()
        onRequestOpenRecentProject: function(filePath) {
            root.pendingEnterEditorOnOpen = true
            if (!root.workspace.project.openProjectAsync(filePath)) {
                root.pendingEnterEditorOnOpen = false
            }
        }
        onRequestRecoverSession: {
            if (root.workspace.project.recoverFromAutosave()) {
                root.showingHome = false
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        visible: !root.showingHome
        spacing: 0

        TopBar {
            Layout.fillWidth: true
            workspace: root.workspace
            onRequestHome: root.requestGuardedAction("home", "", "", false)
            onRequestNewProject: root.requestGuardedAction("new", "", "", false)
            onRequestOpenProject: root.requestGuardedAction("open", "", "", false)
            onRequestSaveProjectAs: saveProjectAsDialog.open()
            onRequestSaveAsTemplate: {
                saveTemplateDialog.prepareForOpen()
                saveTemplateDialog.open()
            }
            onRequestOpenSequenceSettings: {
                sequenceSettingsDialog.prepareForOpen()
                sequenceSettingsDialog.open()
            }
            onRequestOpenExportDialog: {
                exportDialog.open()
            }
            onRequestOpenExportQueue: {
                exportQueueDialog.open()
            }
            onRequestImportTimeline: {
                importTimelineDialog.open()
            }
            onRequestExportTimeline: {
                exportTimelineDialog.open()
            }
            onRequestOpenConvertDialog: convertDialog.open()
            onRequestOpenUpscaleDialog: upscaleDialog.open()
            onRequestMissingFiles: missingFilesDialog.open()
            onRequestCollect: collectProjectDialog.open()
            onRequestBackupDraft: backupDraftDialog.open()
            onActionRequested: function(actionId) { root.runAction(actionId) }
        }

        // Off-UI-Thread Project Open / Save Progress Banner
        Rectangle {
            objectName: "fileIoBanner"
            Layout.fillWidth: true
            Layout.preferredHeight: 30
            visible: root.workspace.project.isFileIoBusy
            color: Theme.accentSubtle
            border.color: Theme.accentBorder
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 10

                Rectangle {
                    id: ioPulseTrack
                    implicitWidth: 92
                    implicitHeight: 4
                    radius: 2
                    color: Theme.bgRecessed
                    clip: true

                    Rectangle {
                        id: ioPulseBar
                        width: 34
                        height: parent.height
                        radius: 2
                        color: Theme.accent

                        SequentialAnimation on x {
                            running: root.workspace.project.isFileIoBusy
                            loops: Animation.Infinite
                            NumberAnimation { from: -34; to: 92; duration: 900; easing.type: Easing.InOutQuad }
                        }
                    }
                }

                Text {
                    text: root.workspace.project.fileIoText
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }
            }
        }

        // Subtle Crash-Recovery Autosave Banner
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            visible: root.workspace.project.hasRecoveryAvailable
            color: Theme.warningSubtle
            border.color: Theme.warning
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 8

                StudioIcon {
                    name: "warning"
                    size: 14
                    iconColor: Theme.warning
                }

                Text {
                    text: "Unsaved session recovery found (" + root.workspace.project.recoveryFilePath + ")"
                    color: "#FDE68A"
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeBody
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                }

                StudioButton {
                    primary: true
                    controlHeight: 24
                    fontPixelSize: Theme.sizeSection
                    text: "Recover"
                    onClicked: root.workspace.project.recoverFromAutosave()
                }

                StudioButton {
                    controlHeight: 24
                    fontPixelSize: Theme.sizeSection
                    text: "Discard"
                    onClicked: root.workspace.project.discardRecovery()
                }
            }
        }

        // Restored Export Queue Banner (offered on startup, never starts without confirmation)
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            visible: root.workspace.exportQueue.hasSavedQueuePrompt ||
                     root.workspace.exportQueue.damagedQueueNotice.length > 0
            color: root.workspace.exportQueue.damagedQueueNotice.length > 0
                   ? Theme.warningSubtle : Theme.accentSubtle
            border.color: root.workspace.exportQueue.damagedQueueNotice.length > 0
                          ? Theme.warning : Theme.accentBorder
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 8

                StudioIcon {
                    name: root.workspace.exportQueue.damagedQueueNotice.length > 0 ? "warning" : "export"
                    size: 14
                    iconColor: root.workspace.exportQueue.damagedQueueNotice.length > 0
                               ? Theme.warning : Theme.accent
                }

                Text {
                    text: root.workspace.exportQueue.damagedQueueNotice.length > 0
                          ? root.workspace.exportQueue.damagedQueueNotice
                          : root.workspace.exportQueue.savedQueuePromptText
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeBody
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                }

                StudioButton {
                    visible: root.workspace.exportQueue.hasSavedQueuePrompt &&
                             root.workspace.exportQueue.waitingCount > 0
                    primary: true
                    controlHeight: 24
                    fontPixelSize: Theme.sizeSection
                    text: "Continue"
                    onClicked: root.workspace.exportQueue.continueQueue()
                }

                StudioButton {
                    visible: root.workspace.exportQueue.hasSavedQueuePrompt &&
                             root.workspace.exportQueue.interruptedCount > 0
                    primary: root.workspace.exportQueue.waitingCount === 0
                    controlHeight: 24
                    fontPixelSize: Theme.sizeSection
                    text: "Retry Interrupted"
                    onClicked: root.workspace.exportQueue.retryInterruptedAndContinue()
                }

                StudioButton {
                    visible: root.workspace.exportQueue.hasSavedQueuePrompt
                    controlHeight: 24
                    fontPixelSize: Theme.sizeSection
                    text: "Open Queue"
                    onClicked: exportQueueDialog.open()
                }

                StudioButton {
                    visible: root.workspace.exportQueue.hasSavedQueuePrompt
                    controlHeight: 24
                    fontPixelSize: Theme.sizeSection
                    text: "Clear"
                    onClicked: root.workspace.exportQueue.clearSavedQueue()
                }

                StudioButton {
                    visible: root.workspace.exportQueue.damagedQueueNotice.length > 0 &&
                             !root.workspace.exportQueue.hasSavedQueuePrompt
                    controlHeight: 24
                    fontPixelSize: Theme.sizeSection
                    text: "Dismiss"
                    onClicked: root.workspace.exportQueue.dismissDamagedNotice()
                }
            }
        }

        // Main Vertical Split: Upper 3-Column Studio + Custom Resizable Border + Lower Timeline
        ColumnLayout {
            id: mainWorkspaceColumn
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            readonly property bool previewDetached: root.workspace.previewWindow.detached
            readonly property int handleHeight: 7
            readonly property int minUpperHeight: Math.min(340, Math.round(height * 0.45))
            readonly property int minTimelineHeight: Math.min(180, Math.round(height * 0.25))
            readonly property double maxTimelineHeight:
                Math.max(minTimelineHeight, height - handleHeight - minUpperHeight)
            readonly property double defaultTimelineHeight:
                Math.round(Math.max(minTimelineHeight, Math.min(maxTimelineHeight, height * 0.36)))
            readonly property double detachedTimelineBoostHeight:
                Math.round(Math.max(minTimelineHeight, Math.min(maxTimelineHeight, height * 0.52)))
            // -1.0 means use dynamic defaultTimelineHeight; > 0 persists user's preferred height across resizes.
            property double preferredTimelineHeight:
                root.workspace.timeline.timelinePanelHeight > 0
                ? root.workspace.timeline.timelinePanelHeight
                : -1.0
            property double detachedPreferredTimelineHeight: -1.0
            onPreviewDetachedChanged: {
                if (previewDetached) {
                    detachedPreferredTimelineHeight = -1.0
                }
            }
            readonly property double baseTimelineHeight:
                preferredTimelineHeight > 0 ? preferredTimelineHeight : defaultTimelineHeight
            readonly property double activeTimelineHeight:
                previewDetached
                ? (detachedPreferredTimelineHeight > 0
                   ? detachedPreferredTimelineHeight
                   : Math.max(baseTimelineHeight, detachedTimelineBoostHeight))
                : baseTimelineHeight
            readonly property double clampedTimelineHeight:
                Math.max(minTimelineHeight, Math.min(maxTimelineHeight, activeTimelineHeight))

            Connections {
                target: root.workspace.timeline
                function onTimelinePanelHeightChanged() {
                    mainWorkspaceColumn.preferredTimelineHeight =
                        root.workspace.timeline.timelinePanelHeight > 0
                        ? root.workspace.timeline.timelinePanelHeight
                        : -1.0
                }
            }

            // Upper Studio Workspace (Left Icon Rail + Browser | Center Viewport | Scopes | Right Inspector)
            SplitView {
                id: upperWorkspaceSplit
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: mainWorkspaceColumn.minUpperHeight
                orientation: Qt.Horizontal

                handle: Item {
                    implicitWidth: 6
                    Rectangle {
                        anchors.fill: parent
                        color: Theme.bgCanvas
                    }
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: (SplitHandle.hovered || SplitHandle.pressed) ? 2 : 0
                        height: parent.height
                        color: Theme.accent
                    }
                }

                MediaBinPanel {
                    SplitView.fillWidth: root.workspace.previewWindow.detached
                    SplitView.preferredWidth: 356
                    SplitView.minimumWidth: 290
                    workspace: root.workspace
                    onRequestOpenSaveTemplateDialog: {
                        saveTemplateDialog.prepareForOpen()
                        saveTemplateDialog.open()
                    }
                    onRequestApplyTemplate: function(tid, tname, withMusic) {
                        root.requestGuardedAction("template", tid, tname, withMusic)
                    }
                    onRequestMissingFiles: missingFilesDialog.open()
                    onRequestCollect: collectProjectDialog.open()
                }

                Loader {
                    id: dockedViewportLoader
                    objectName: "dockedViewportLoader"
                    active: !root.showingHome && !root.workspace.previewWindow.detached
                    visible: active
                    SplitView.fillWidth: true
                    SplitView.minimumWidth: 380
                    sourceComponent: ViewportPanel {
                        workspace: root.workspace
                        onRequestOpenSequenceSettings: {
                            sequenceSettingsDialog.prepareForOpen()
                            sequenceSettingsDialog.open()
                        }
                        onRequestTogglePopout: root.workspace.previewWindow.detach()
                    }
                }

                ScopesPanel {
                    visible: root.workspace.scopes.panelVisible
                    SplitView.preferredWidth: root.workspace.previewWindow.detached ? 440 : 320
                    SplitView.minimumWidth: 250
                    workspace: root.workspace
                }

                InspectorPanel {
                    SplitView.preferredWidth: 312
                    SplitView.minimumWidth: 264
                    workspace: root.workspace
                }
            }

            // Resizable Top Border Handle for Timeline Panel (hover highlight, SplitVCursor, double-click reset)
            Item {
                id: timelineResizeHandle
                objectName: "timelineResizeHandle"
                Layout.fillWidth: true
                Layout.preferredHeight: mainWorkspaceColumn.handleHeight
                z: 20

                Rectangle {
                    anchors.fill: parent
                    anchors.topMargin: 1
                    anchors.bottomMargin: 1
                    color: (timelineResizeMouse.containsMouse || timelineResizeMouse.pressed)
                           ? Theme.accentSubtle
                           : "transparent"
                }

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width
                    height: (timelineResizeMouse.containsMouse || timelineResizeMouse.pressed) ? 2 : 1
                    color: (timelineResizeMouse.containsMouse || timelineResizeMouse.pressed)
                           ? Theme.accent
                           : Theme.borderSubtle
                }

                MouseArea {
                    id: timelineResizeMouse
                    objectName: "timelineResizeMouse"
                    anchors.fill: parent
                    hoverEnabled: true
                    preventStealing: true
                    cursorShape: Qt.SplitVCursor

                    property double pressSceneY: 0.0
                    property double pressHeight: 0.0
                    property bool moved: false
                    property bool justReset: false

                    onPressed: function(mouse) {
                        var pt = timelineResizeMouse.mapToItem(mainWorkspaceColumn, 0, mouse.y)
                        pressSceneY = pt.y
                        pressHeight = mainWorkspaceColumn.clampedTimelineHeight
                        moved = false
                        justReset = false
                    }
                    onPositionChanged: function(mouse) {
                        if (!pressed || justReset) return
                        var pt = timelineResizeMouse.mapToItem(mainWorkspaceColumn, 0, mouse.y)
                        var dy = pt.y - pressSceneY
                        if (Math.abs(dy) >= 1.0) moved = true
                        var nextH = Math.max(mainWorkspaceColumn.minTimelineHeight,
                                             Math.min(mainWorkspaceColumn.maxTimelineHeight, pressHeight - dy))
                        if (mainWorkspaceColumn.previewDetached) {
                            mainWorkspaceColumn.detachedPreferredTimelineHeight = nextH
                        } else {
                            mainWorkspaceColumn.preferredTimelineHeight = nextH
                        }
                    }
                    onDoubleClicked: function(mouse) {
                        void(mouse)
                        justReset = true
                        moved = false
                        if (mainWorkspaceColumn.previewDetached) {
                            mainWorkspaceColumn.detachedPreferredTimelineHeight = -1.0
                        } else {
                            mainWorkspaceColumn.preferredTimelineHeight = -1.0
                            root.workspace.timeline.resetTimelinePanelHeight()
                        }
                    }
                    onReleased: function(mouse) {
                        void(mouse)
                        if (!justReset && moved && !mainWorkspaceColumn.previewDetached) {
                            root.workspace.timeline.setTimelinePanelHeight(
                                mainWorkspaceColumn.clampedTimelineHeight)
                        }
                        moved = false
                        justReset = false
                    }
                    onCanceled: {
                        moved = false
                        justReset = false
                    }
                }
            }

            // Lower Virtualized Multi-Track Timeline + Optional Docked Curve Editor / Audio Mixer
            SplitView {
                id: lowerTimelineSplit
                objectName: "lowerTimelineSplit"
                Layout.fillWidth: true
                Layout.preferredHeight: Math.round(mainWorkspaceColumn.clampedTimelineHeight)
                Layout.minimumHeight: mainWorkspaceColumn.minTimelineHeight
                Layout.fillHeight: false
                orientation: Qt.Horizontal

                handle: Item {
                    implicitWidth: 6
                    Rectangle {
                        anchors.fill: parent
                        color: Theme.bgCanvas
                    }
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: (SplitHandle.hovered || SplitHandle.pressed) ? 2 : 0
                        height: parent.height
                        color: Theme.accent
                    }
                }

                TimelinePanel {
                    objectName: "timelinePanel"
                    SplitView.fillWidth: true
                    SplitView.minimumWidth: 420
                    workspace: root.workspace
                    onActionRequested: function(actionId) { root.runAction(actionId) }
                }

                KeyframeGraphPanel {
                    visible: root.workspace.keyframeGraph.panelVisible
                    SplitView.preferredWidth: Math.round(root.width * 0.40)
                    SplitView.minimumWidth: 340
                    workspace: root.workspace
                }

                AudioMixerPanel {
                    visible: root.workspace.audioMixer.panelVisible
                    SplitView.preferredWidth: Math.round(root.width * 0.46)
                    SplitView.minimumWidth: 420
                    workspace: root.workspace
                }
            }
        }
    }

    ExportDialog {
        id: exportDialog
        anchors.centerIn: Overlay.overlay
        workspace: root.workspace
        onMissingFilesRequested: {
            exportDialog.close()
            missingFilesDialog.open()
        }
        onOpenQueueRequested: {
            exportDialog.close()
            exportQueueDialog.open()
        }
    }

    ExportQueueDialog {
        id: exportQueueDialog
        anchors.centerIn: Overlay.overlay
        workspace: root.workspace
    }

    ImportTimelineDialog {
        id: importTimelineDialog
        anchors.centerIn: Overlay.overlay
        workspace: root.workspace
        onMissingFilesRequested: missingFilesDialog.open()
    }

    ExportTimelineDialog {
        id: exportTimelineDialog
        anchors.centerIn: Overlay.overlay
        workspace: root.workspace
    }

    StudioDialog {
        id: unsavedChangesDialog
        objectName: "unsavedChangesDialog"
        property bool handlingChoice: false
        title: "Save Changes?"
        iconName: "warning"
        subtitle: "Your project '" + root.workspace.project.projectName +
                  "' has unsaved edits. Save before " + root.unsavedActionSummary() + "?"
        width: 470

        onOpened: handlingChoice = false
        onClosed: {
            if (!handlingChoice) {
                root.clearPendingAction()
            }
            handlingChoice = false
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Item { Layout.fillWidth: true }

            StudioButton {
                objectName: "unsavedCancelBtn"
                text: "Cancel"
                controlHeight: 30
                onClicked: unsavedChangesDialog.close()
            }

            StudioButton {
                objectName: "unsavedDontSaveBtn"
                text: "Don't Save"
                danger: true
                controlHeight: 30
                onClicked: {
                    unsavedChangesDialog.handlingChoice = true
                    unsavedChangesDialog.close()
                    root.executePendingAction()
                }
            }

            StudioButton {
                objectName: "unsavedSaveBtn"
                text: "Save"
                primary: true
                controlHeight: 30
                onClicked: {
                    unsavedChangesDialog.handlingChoice = true
                    unsavedChangesDialog.close()
                    root.waitingSaveForPendingAction = true
                    if (root.workspace.project.currentFilePath.length === 0) {
                        saveProjectAsDialog.open()
                    } else if (!root.workspace.project.saveProjectAsync()) {
                        root.clearPendingAction()
                    }
                }
            }
        }
    }

    StudioDialog {
        id: fileIoErrorDialog
        objectName: "fileIoErrorDialog"
        property string errorTitle: "File Error"
        property string errorBody: ""
        title: fileIoErrorDialog.errorTitle
        iconName: "warning"
        subtitle: fileIoErrorDialog.errorBody
        width: 450

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            StudioButton {
                text: "OK"
                primary: true
                controlHeight: 30
                onClicked: fileIoErrorDialog.close()
            }
        }
    }

    StudioDialog {
        id: closeExportConfirmDialog
        title: "Export in Progress"
        iconName: "warning"
        subtitle: "An export is still running. Closing CutPro now will interrupt the current export, and waiting queue items will be saved for next time."
        width: 460

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Item { Layout.fillWidth: true }

            StudioButton {
                text: "Keep Exporting"
                primary: true
                controlHeight: 30
                onClicked: closeExportConfirmDialog.close()
            }

            StudioButton {
                text: "Stop Export and Close"
                danger: true
                controlHeight: 30
                onClicked: {
                    closeExportConfirmDialog.close()
                    root.allowCloseDuringExport = true
                    root.workspace.exportQueue.interruptForAppClose()
                    root.workspace.exporter.cancelExport()
                    root.close()
                }
            }
        }
    }

    MissingFilesDialog {
        id: missingFilesDialog
        workspace: root.workspace
    }
    CollectProjectDialog {
        id: collectProjectDialog
        workspace: root.workspace
    }

    BackupDraftDialog {
        id: backupDraftDialog
        workspace: root.workspace
    }

    ConvertDialog {
        id: convertDialog
        anchors.centerIn: Overlay.overlay
        workspace: root.workspace
    }
    UpscaleDialog {
        id: upscaleDialog
        anchors.centerIn: Overlay.overlay
        workspace: root.workspace
    }

    SequenceSettingsDialog {
        id: sequenceSettingsDialog
        anchors.centerIn: Overlay.overlay
        workspace: root.workspace
    }

    ReplaceClipDialog {
        id: replaceClipDialog
        workspace: root.workspace
    }
    PasteAttributesDialog {
        id: pasteAttributesDialog
        workspace: root.workspace
    }
    MulticamDialog {
        id: multicamDialog
        workspace: root.workspace
    }
    ShortcutsDialog {
        id: shortcutsDialog
        workspace: root.workspace
    }

    SaveTemplateDialog {
        id: saveTemplateDialog
        anchors.centerIn: Overlay.overlay
        workspace: root.workspace
    }

    // Pop-out dual-monitor preview window (unloaded while docked so only one GPU viewport exists)
    Loader {
        id: popoutPreviewLoader
        objectName: "popoutPreviewLoader"
        active: root.workspace.previewWindow.detached
        sourceComponent: PopoutPreviewWindow {
            workspace: root.workspace
            onActionRequested: function(actionId) { root.runAction(actionId) }
            onRequestOpenSequenceSettings: {
                sequenceSettingsDialog.prepareForOpen()
                sequenceSettingsDialog.open()
            }
        }
    }
}
