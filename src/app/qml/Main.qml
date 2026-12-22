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

    // Standard NLE Keyboard Shortcuts
    Shortcut {
        sequence: "Space"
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
        sequences: ["Ctrl+B", "S"]
        onActivated: root.workspace.timeline.splitAtPlayhead()
    }
    Shortcut {
        sequence: "Delete"
        onActivated: root.workspace.timeline.deleteSelectedClip(false)
    }
    Shortcut {
        sequence: "Shift+Delete"
        onActivated: root.workspace.timeline.deleteSelectedClip(true)
    }
    Shortcut {
        sequence: "Left"
        onActivated: root.workspace.playback.stepFrames(-1)
    }
    Shortcut {
        sequence: "Right"
        onActivated: root.workspace.playback.stepFrames(1)
    }
    Shortcut {
        sequence: "Home"
        onActivated: root.workspace.playback.seekToStart()
    }
    Shortcut {
        sequence: "End"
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
                    SplitView.preferredWidth: 320
                    SplitView.minimumWidth: 250
                    workspace: root.workspace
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

            // Lower Virtualized Multi-Track Timeline
            TimelinePanel {
                SplitView.fillWidth: true
                SplitView.fillHeight: true
                SplitView.minimumHeight: 210
                workspace: root.workspace
            }
        }
    }

    ExportDialog {
        id: exportDialog
        anchors.centerIn: Overlay.overlay
        workspace: root.workspace
    }
}
