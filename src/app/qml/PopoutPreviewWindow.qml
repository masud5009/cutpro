import QtQuick
import QtQuick.Controls
import QtQuick.Window
import CutPro.App

// Detached dual-monitor preview window reusing `ViewportPanel` so GPU decoding,
// overlays, source monitor, playback, scrubbing, audio, and shortcuts stay in sync.
Window {
    id: popout
    objectName: "popoutPreviewWindow"
    required property var workspace
    signal actionRequested(string actionId)
    signal requestOpenSequenceSettings()

    minimumWidth: 480
    minimumHeight: 320
    width: 960
    height: 600
    color: Theme.bgCanvas
    title: "CutPro Preview  —  " + popout.workspace.project.projectName +
           (popout.workspace.project.isDirty ? " *" : "")

    property bool initialized: false
    property bool applyingPlacement: false
    property bool wasMaximizedBeforeFullScreen: false
    property bool allowClose: false

    readonly property bool isTextInputFocused: (popout.activeFocusItem instanceof TextEdit) ||
                                               (popout.activeFocusItem instanceof TextInput)

    function findScreenByName(name) {
        if (!name || name.length === 0) return null
        var list = Qt.application.screens
        for (var i = 0; i < list.length; ++i) {
            if (list[i].name === name) return list[i]
        }
        return null
    }

    function applyPlacement(restoreWindowState) {
        var pw = popout.workspace.previewWindow
        applyingPlacement = true
        var targetScreen = findScreenByName(pw.screenName)
        if (targetScreen) {
            popout.screen = targetScreen
        }
        popout.x = pw.windowX
        popout.y = pw.windowY
        popout.width = Math.max(popout.minimumWidth, pw.windowWidth)
        popout.height = Math.max(popout.minimumHeight, pw.windowHeight)
        if (restoreWindowState && !pw.windowFullScreen) {
            if (pw.windowMaximized) popout.showMaximized()
            else popout.showNormal()
        }
        applyingPlacement = false
    }

    function persistCurrentGeometry() {
        if (!initialized || applyingPlacement ||
            popout.visibility === Window.FullScreen ||
            popout.visibility === Window.Minimized ||
            popout.visibility === Window.Hidden) {
            return
        }
        var sName = popout.screen ? popout.screen.name : ""
        var isMax = (popout.visibility === Window.Maximized)
        popout.workspace.previewWindow.saveGeometry(
            sName, popout.x, popout.y, popout.width, popout.height, isMax)
    }

    Component.onCompleted: {
        applyPlacement(false)
        if (popout.workspace.previewWindow.windowMaximized) {
            popout.showMaximized()
        } else {
            popout.show()
        }
        initialized = true
        popout.workspace.playback.requestFrameRefresh()
    }

    onXChanged: persistCurrentGeometry()
    onYChanged: persistCurrentGeometry()
    onWidthChanged: persistCurrentGeometry()
    onHeightChanged: persistCurrentGeometry()
    onScreenChanged: persistCurrentGeometry()

    onVisibilityChanged: function(vis) {
        if (!initialized || applyingPlacement) return
        var isFs = (vis === Window.FullScreen)
        if (popout.workspace.previewWindow.windowFullScreen !== isFs) {
            popout.workspace.previewWindow.windowFullScreen = isFs
        }
        if (!isFs && vis !== Window.Minimized && vis !== Window.Hidden) {
            persistCurrentGeometry()
        }
    }

    onClosing: function(close) {
        if (allowClose) {
            return
        }
        persistCurrentGeometry()
        popout.workspace.previewWindow.flushGeometry()
        close.accepted = false
        popout.workspace.previewWindow.dock()
    }

    Connections {
        target: popout.workspace.previewWindow
        function onPlacementChanged() {
            if (!popout.initialized || popout.workspace.previewWindow.windowFullScreen) return
            popout.applyPlacement(true)
        }
        function onFullScreenChanged() {
            if (!popout.initialized) return
            var wantFs = popout.workspace.previewWindow.windowFullScreen
            if (wantFs && popout.visibility !== Window.FullScreen) {
                popout.wasMaximizedBeforeFullScreen = (popout.visibility === Window.Maximized)
                popout.showFullScreen()
            } else if (!wantFs && popout.visibility === Window.FullScreen) {
                if (popout.wasMaximizedBeforeFullScreen) popout.showMaximized()
                else popout.showNormal()
            }
        }
    }

    // Mirror main window shortcuts so keyboard playback, editing, and Alt+P work from either window.
    Instantiator {
        model: popout.workspace.shortcuts.actions
        delegate: Shortcut {
            required property var modelData
            sequences: modelData.keys
            enabled: (modelData.worksInText || !popout.isTextInputFocused) &&
                     (!modelData.whileMulticam || popout.workspace.multicam.viewOpen)
            onActivated: popout.actionRequested(modelData.id)
        }
    }

    Shortcut {
        sequence: "F11"
        enabled: !popout.isTextInputFocused
        onActivated: popout.workspace.previewWindow.toggleFullScreen()
    }

    Shortcut {
        sequence: "Escape"
        enabled: popout.workspace.previewWindow.windowFullScreen ||
                 popout.workspace.masks.isPenToolActive ||
                 popout.workspace.vfx.eyedropperActive ||
                 popout.workspace.videoTools.marking > 0
        onActivated: {
            if (popout.workspace.previewWindow.windowFullScreen) {
                popout.workspace.previewWindow.windowFullScreen = false
            } else if (popout.workspace.videoTools.marking > 0) {
                popout.workspace.videoTools.cancelMarking()
            } else if (popout.workspace.vfx.eyedropperActive) {
                popout.workspace.vfx.eyedropperActive = false
            } else if (popout.workspace.masks.isPenToolActive) {
                popout.workspace.masks.finishPenPath(false)
            }
        }
    }

    ViewportPanel {
        anchors.fill: parent
        workspace: popout.workspace
        isPopout: true
        isFullScreen: popout.workspace.previewWindow.windowFullScreen
        onRequestTogglePopout: popout.workspace.previewWindow.dock()
        onRequestToggleFullScreen: popout.workspace.previewWindow.toggleFullScreen()
        onRequestOpenSequenceSettings: popout.requestOpenSequenceSettings()
    }
}
