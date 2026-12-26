import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

StudioDialog {
    id: dlg
    objectName: "aboutDialog"
    required property var workspace

    title: "About CutPro"
    subtitle: "Version " + dlg.workspace.appVersion + "  •  Desktop Video Editor"
    iconName: "cutpro-logo"
    width: 600

    property bool copiedConfig: false

    Timer {
        id: copiedTimer
        interval: 1800
        onTriggered: dlg.copiedConfig = false
    }

    Text {
        Layout.fillWidth: true
        text: "Third-Party Components"
        color: Theme.textPrimary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        font.weight: Font.DemiBold
    }

    Text {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeBody
        text: "CutPro uses Qt 6.8 (LGPLv3), FFmpeg (" + dlg.workspace.ffmpegLicense +
              "), whisper.cpp and GGML (MIT), ONNX Runtime and DirectML (MIT), " +
              "Intel oneVPL (MIT), AMD AMF headers (MIT), nlohmann/json (MIT), " +
              "miniaudio (MIT-0 / Unlicense), and zlib (Zlib). " +
              "LGPL libraries are linked dynamically as shared DLLs."
    }

    Text {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeCaption
        text: "Full license texts and notices are included alongside CutPro.exe in " +
              "THIRD_PARTY_LICENSES.md and the licenses/ folder."
    }

    RowLayout {
        Layout.fillWidth: true
        Text {
            Layout.fillWidth: true
            text: "FFmpeg " + dlg.workspace.ffmpegVersion + " Build Configuration"
            color: Theme.textPrimary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            font.weight: Font.DemiBold
        }
        StudioButton {
            controlHeight: 24
            fontPixelSize: Theme.sizeCaption
            text: dlg.copiedConfig ? "Copied" : "Copy"
            onClicked: {
                configField.selectAll()
                configField.copy()
                configField.deselect()
                dlg.copiedConfig = true
                copiedTimer.restart()
            }
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: 120
        radius: Theme.radiusControl
        color: Theme.bgInput
        border.color: Theme.borderSubtle
        border.width: 1
        clip: true

        Flickable {
            id: configFlick
            anchors.fill: parent
            anchors.margins: 8
            contentWidth: width
            contentHeight: configField.implicitHeight
            clip: true

            ScrollBar.vertical: StudioScrollBar {}

            TextEdit {
                id: configField
                width: configFlick.width - 10
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.WrapAnywhere
                color: Theme.textSecondary
                selectionColor: Theme.accentSubtle
                selectedTextColor: Theme.textPrimary
                font.family: Theme.fontMono
                font.pixelSize: Theme.sizeCaption
                text: dlg.workspace.ffmpegConfiguration
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Item { Layout.fillWidth: true }
        StudioButton {
            controlHeight: 28
            text: "Close"
            onClicked: dlg.close()
        }
    }
}
