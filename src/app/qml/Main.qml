import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Window {
    id: root
    required property var workspace

    width: 1380
    height: 840
    minimumWidth: 1024
    minimumHeight: 660
    visible: true
    title: "CutPro  —  " + root.workspace.project.projectName + (root.workspace.project.isDirty ? " *" : "")
    color: "#0B0D12"

    FileDialog {
        id: openProjectDialog
        title: "Open CutPro Project"
        fileMode: FileDialog.OpenFile
        nameFilters: ["CutPro Project (*.cutpro)", "All Files (*)"]
        onAccepted: root.workspace.project.openProjectUrl(selectedFile)
    }

    FileDialog {
        id: saveProjectAsDialog
        title: "Save CutPro Project As"
        fileMode: FileDialog.SaveFile
        nameFilters: ["CutPro Project (*.cutpro)"]
        onAccepted: root.workspace.project.saveProjectAsUrl(selectedFile)
    }

    readonly property bool isTextInputFocused: (root.activeFocusItem instanceof TextEdit) ||
                                               (root.activeFocusItem instanceof TextInput)

    // Standard NLE Keyboard Shortcuts (single-key shortcuts yield cleanly when typing text)
    Shortcut {
        sequence: "Space"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.playback.togglePlayPause()
    }
    Shortcut {
        sequence: "Ctrl+Z"
        onActivated: root.workspace.project.undo()
    }
    Shortcut {
        sequences: ["Ctrl+Y", "Ctrl+Shift+Z"]
        onActivated: root.workspace.project.redo()
    }
    Shortcut {
        sequence: "Ctrl+S"
        onActivated: {
            if (root.workspace.project.currentFilePath.length === 0) {
                saveProjectAsDialog.open()
            } else {
                root.workspace.project.saveProject()
            }
        }
    }
    Shortcut {
        sequence: "Ctrl+B"
        onActivated: root.workspace.timeline.splitAtPlayhead()
    }
    Shortcut {
        sequence: "S"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.timeline.splitAtPlayhead()
    }
    // Premiere Pro Trim Tool Shortcuts (`V` Select | `B` Ripple | `N` Roll | `Y` Slip | `U` Slide)
    Shortcut {
        sequence: "V"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.timeline.setActiveToolMode(0)
    }
    Shortcut {
        sequence: "B"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.timeline.setActiveToolMode(1)
    }
    Shortcut {
        sequence: "N"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.timeline.setActiveToolMode(2)
    }
    Shortcut {
        sequence: "Y"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.timeline.setActiveToolMode(3)
    }
    Shortcut {
        sequence: "U"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.timeline.setActiveToolMode(4)
    }
    Shortcut {
        sequence: "K"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.keyframeGraph.togglePanel()
    }
    Shortcut {
        sequence: "Delete"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.timeline.deleteSelectedClip(false)
    }
    Shortcut {
        sequence: "Shift+Delete"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.timeline.deleteSelectedClip(true)
    }
    Shortcut {
        sequence: "Left"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.playback.stepFrames(-1)
    }
    Shortcut {
        sequence: "Right"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.playback.stepFrames(1)
    }
    Shortcut {
        sequence: "Home"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.playback.seekToStart()
    }
    Shortcut {
        sequence: "End"
        enabled: !root.isTextInputFocused
        onActivated: root.workspace.playback.seekToEnd()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        TopBar {
            Layout.fillWidth: true
            workspace: root.workspace
            onRequestOpenProject: openProjectDialog.open()
            onRequestSaveProjectAs: saveProjectAsDialog.open()
            onRequestSaveAsTemplate: {
                saveTemplateDialog.prepareForOpen()
                saveTemplateDialog.open()
            }
            onRequestOpenExportDialog: {
                root.workspace.exporter.refreshDefaultOutputPath()
                exportDialog.open()
            }
        }

        // Crash-Recovery Autosave Banner
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            visible: root.workspace.project.hasRecoveryAvailable
            color: "#3B2508"
            border.color: "#D97706"
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 10

                Text {
                    text: "Unsaved session recovery found (" + root.workspace.project.recoveryFilePath + ")"
                    color: "#FDE68A"
                    font.pixelSize: 12
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                }

                Button {
                    text: "Recover Session"
                    implicitHeight: 24
                    onClicked: root.workspace.project.recoverFromAutosave()
                }

                Button {
                    text: "Discard"
                    implicitHeight: 24
                    onClicked: root.workspace.project.discardRecovery()
                }
            }
        }

        // Main Vertical Split: Upper 3-Column Studio + Lower Multi-Track Timeline
        SplitView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            orientation: Qt.Vertical

            handle: Rectangle {
                implicitHeight: 5
                color: SplitHandle.hovered || SplitHandle.pressed ? "#3B82F6" : "#181C26"
            }

            // Upper Studio Workspace (Media Bin | Video Viewport | Inspector)
            SplitView {
                SplitView.fillWidth: true
                SplitView.preferredHeight: Math.round(root.height * 0.56)
                SplitView.minimumHeight: 260
                orientation: Qt.Horizontal

                handle: Rectangle {
                    implicitWidth: 5
                    color: SplitHandle.hovered || SplitHandle.pressed ? "#3B82F6" : "#181C26"
                }

                MediaBinPanel {
                    SplitView.preferredWidth: 332
                    SplitView.minimumWidth: 260
                    workspace: root.workspace
                    onRequestOpenSaveTemplateDialog: {
                        saveTemplateDialog.prepareForOpen()
                        saveTemplateDialog.open()
                    }
                }

                ViewportPanel {
                    SplitView.fillWidth: true
                    SplitView.minimumWidth: 400
                    workspace: root.workspace
                }

                InspectorPanel {
                    SplitView.preferredWidth: 290
                    SplitView.minimumWidth: 235
                    workspace: root.workspace
                }
            }

            // Lower Virtualized Multi-Track Timeline + Optional Docked Bezier Curve Editor
            SplitView {
                SplitView.fillWidth: true
                SplitView.fillHeight: true
                SplitView.minimumHeight: 210
                orientation: Qt.Horizontal

                handle: Rectangle {
                    implicitWidth: 5
                    color: SplitHandle.hovered || SplitHandle.pressed ? "#3B82F6" : "#181C26"
                }

                TimelinePanel {
                    SplitView.fillWidth: true
                    SplitView.minimumWidth: 420
                    workspace: root.workspace
                }

                KeyframeGraphPanel {
                    visible: root.workspace.keyframeGraph.panelVisible
                    SplitView.preferredWidth: Math.round(root.width * 0.42)
                    SplitView.minimumWidth: 360
                    workspace: root.workspace
                }
            }
        }
    }

    ExportDialog {
        id: exportDialog
        anchors.centerIn: Overlay.overlay
        workspace: root.workspace
    }

    SaveTemplateDialog {
        id: saveTemplateDialog
        anchors.centerIn: Overlay.overlay
        workspace: root.workspace
    }
}
