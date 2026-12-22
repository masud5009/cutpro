import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: bar
    required property var workspace
    signal requestOpenProject()
    signal requestSaveProjectAs()
    signal requestSaveAsTemplate()
    signal requestOpenExportDialog()

    height: 46
    color: "#12151C"
    border.color: "#232836"
    border.width: 1

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        spacing: 8

        Rectangle {
            Layout.preferredWidth: 28
            Layout.preferredHeight: 28
            radius: 6
            color: "#2563EB"

            Text {
                anchors.centerIn: parent
                text: "CP"
                color: "#FFFFFF"
                font.pixelSize: 12
                font.weight: Font.Bold
            }
        }

        Text {
            text: bar.workspace.project.projectName + (bar.workspace.project.isDirty ? " *" : "")
            color: "#F3F4F6"
            font.pixelSize: 14
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            Layout.maximumWidth: 220
        }

        Rectangle {
            width: 1
            Layout.preferredHeight: 20
            color: "#2A3040"
        }

        Button {
            text: "New"
            implicitHeight: 28
            onClicked: bar.workspace.project.newProject("Untitled Project")
            background: Rectangle {
                radius: 5
                color: parent.down ? "#2B3245" : (parent.hovered ? "#232938" : "#1A1E29")
                border.color: "#2E3548"
            }
            contentItem: Text {
                text: parent.text
                color: "#E5E7EB"
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
        }

        Button {
            text: "Open..."
            implicitHeight: 28
            onClicked: bar.requestOpenProject()
            background: Rectangle {
                radius: 5
                color: parent.down ? "#2B3245" : (parent.hovered ? "#232938" : "#1A1E29")
                border.color: "#2E3548"
            }
            contentItem: Text {
                text: parent.text
                color: "#E5E7EB"
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
        }

        Button {
            text: "Save"
            implicitHeight: 28
            onClicked: {
                if (bar.workspace.project.currentFilePath.length === 0) {
                    bar.requestSaveProjectAs()
                } else {
                    bar.workspace.project.saveProject()
                }
            }
            background: Rectangle {
                radius: 5
                color: parent.down ? "#2B3245" : (parent.hovered ? "#232938" : "#1A1E29")
                border.color: "#2E3548"
            }
            contentItem: Text {
                text: parent.text
                color: "#E5E7EB"
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
        }

        Button {
            text: "Save As..."
            implicitHeight: 28
            onClicked: bar.requestSaveProjectAs()
            background: Rectangle {
                radius: 5
                color: parent.down ? "#2B3245" : (parent.hovered ? "#232938" : "#1A1E29")
                border.color: "#2E3548"
            }
            contentItem: Text {
                text: parent.text
                color: "#E5E7EB"
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
        }

        Button {
            text: "Save Template..."
            implicitHeight: 28
            onClicked: bar.requestSaveAsTemplate()
            background: Rectangle {
                radius: 5
                color: parent.down ? "#2A244D" : (parent.hovered ? "#231F3D" : "#19182C")
                border.color: "#4338CA"
            }
            contentItem: Text {
                leftPadding: 8
                rightPadding: 8
                text: parent.text
                color: "#C7D2FE"
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
        }

        Rectangle {
            width: 1
            Layout.preferredHeight: 20
            color: "#2A3040"
        }

        Button {
            text: "Undo"
            enabled: bar.workspace.project.canUndo
            implicitHeight: 28
            ToolTip.visible: hovered && bar.workspace.project.undoDescription.length > 0
            ToolTip.text: "Undo " + bar.workspace.project.undoDescription + " (Ctrl+Z)"
            onClicked: bar.workspace.project.undo()
            background: Rectangle {
                radius: 5
                color: !parent.enabled ? "#151821" : (parent.down ? "#2B3245" : (parent.hovered ? "#232938" : "#1A1E29"))
                border.color: "#2E3548"
            }
            contentItem: Text {
                text: parent.text
                color: parent.enabled ? "#E5E7EB" : "#5B6275"
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
        }

        Button {
            text: "Redo"
            enabled: bar.workspace.project.canRedo
            implicitHeight: 28
            ToolTip.visible: hovered && bar.workspace.project.redoDescription.length > 0
            ToolTip.text: "Redo " + bar.workspace.project.redoDescription + " (Ctrl+Y)"
            onClicked: bar.workspace.project.redo()
            background: Rectangle {
                radius: 5
                color: !parent.enabled ? "#151821" : (parent.down ? "#2B3245" : (parent.hovered ? "#232938" : "#1A1E29"))
                border.color: "#2E3548"
            }
            contentItem: Text {
                text: parent.text
                color: parent.enabled ? "#E5E7EB" : "#5B6275"
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
        }

        Item { Layout.fillWidth: true }

        Text {
            text: bar.workspace.project.memoryProfileText
            color: "#7C8599"
            font.pixelSize: 11
            visible: bar.width > 1080
        }

        Button {
            id: proxyToggleBtn
            checkable: true
            checked: bar.workspace.playback.proxiesEnabled
            text: checked ? "Proxies: ON" : "Proxies: OFF"
            implicitHeight: 28
            onToggled: bar.workspace.playback.proxiesEnabled = checked
            background: Rectangle {
                radius: 5
                color: proxyToggleBtn.checked ? "#123829" : "#1A1E29"
                border.color: proxyToggleBtn.checked ? "#10B981" : "#2E3548"
            }
            contentItem: Text {
                text: proxyToggleBtn.text
                color: proxyToggleBtn.checked ? "#6EE7B7" : "#9CA3AF"
                font.pixelSize: 12
                font.weight: Font.Medium
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
        }

        Button {
            text: "Export"
            implicitHeight: 30
            implicitWidth: 84
            onClicked: bar.requestOpenExportDialog()
            background: Rectangle {
                radius: 6
                color: parent.down ? "#1D4ED8" : (parent.hovered ? "#3B82F6" : "#2563EB")
            }
            contentItem: Text {
                text: parent.text
                color: "#FFFFFF"
                font.pixelSize: 12
                font.weight: Font.DemiBold
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
        }
    }
}
