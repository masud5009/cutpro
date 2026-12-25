import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Upscale Video dialog (2x / 4x up to 4K) with Standard GPU edge-aware mode,
// optional user-installed Real-ESRGAN mode, quick measured preview, pause/cancel,
// and one-click undoable clip source replacement.
Popup {
    id: dlg
    required property var workspace
    readonly property var up: dlg.workspace.upscaler

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    width: 560
    padding: 18

    onAboutToShow: dlg.up.openForSelectedClip()

    Overlay.modal: Rectangle { color: "#A806080C" }

    background: Rectangle {
        radius: Theme.radiusModal
        color: Theme.bgPopup
        border.color: Theme.borderStrong
        border.width: 1
    }

    FileDialog {
        id: pickVideoDialog
        title: "Choose a Video to Upscale"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Video files (*.mp4 *.mov *.mkv *.webm *.avi *.m4v *.mts *.m2ts *.ts)", "All files (*)"]
        onAccepted: dlg.up.chooseFileUrl(selectedFile)
    }

    FolderDialog {
        id: pickFolderDialog
        title: "Choose Output Folder"
        onAccepted: dlg.up.setOutputFolderUrl(selectedFolder)
    }

    contentItem: ColumnLayout {
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            StudioIcon { name: "zoom-fit"; size: 18; iconColor: Theme.accent }
            Text {
                Layout.fillWidth: true
                text: "Upscale Video"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeHeading
                font.weight: Font.DemiBold
            }
            StudioIconButton {
                iconName: "close"
                buttonSize: 26
                iconSize: 14
                tooltipText: "Close"
                onClicked: dlg.close()
            }
        }

        // Source picker
        StudioSectionCard {
            title: "Source"
            iconName: "media"
            collapsible: false

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        Layout.fillWidth: true
                        text: dlg.up.hasSource ? dlg.up.sourceName : "Select a video file or timeline clip"
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeSection
                        font.weight: Font.DemiBold
                        elide: Text.ElideMiddle
                    }
                    Text {
                        Layout.fillWidth: true
                        text: dlg.up.sourceSummary
                        color: Theme.textMuted
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.sizeMicro
                    }
                }
                StudioButton {
                    controlHeight: 26
                    enabled: !dlg.up.busy
                    text: "Choose File..."
                    onClicked: pickVideoDialog.open()
                }
            }
        }

        // Scale & Quality
        StudioSectionCard {
            title: "Settings"
            iconName: "sliders"
            collapsible: false

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Text {
                    text: "Scale"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                }
                StudioSegmentedControl {
                    controlHeight: 26
                    enabled: !dlg.up.busy
                    currentValue: dlg.up.scaleFactor
                    items: [
                        { label: "2x", value: 2 },
                        { label: "4x", value: 4 }
                    ]
                    onSelected: function(v) { dlg.up.scaleFactor = v }
                }
                Item { Layout.fillWidth: true }
                Text {
                    visible: dlg.up.hasSource
                    text: dlg.up.outputSummary
                    color: dlg.up.cappedAt4K ? Theme.warning : Theme.textPrimary
                    font.family: Theme.fontMono
                    font.pixelSize: Theme.sizeSection
                }
            }

            StudioSegmentedControl {
                Layout.fillWidth: true
                controlHeight: 26
                enabled: !dlg.up.busy
                currentValue: dlg.up.quality
                items: [
                    { label: "Standard (Fast GPU)", value: 0 },
                    { label: "High (Real-ESRGAN)", value: 1 }
                ]
                onSelected: function(v) { dlg.up.quality = v }
            }

            // Missing Real-ESRGAN explanation
            Rectangle {
                Layout.fillWidth: true
                visible: dlg.up.quality === 1 && !dlg.up.modelAvailable
                implicitHeight: missCol.implicitHeight + 12
                radius: Theme.radiusControl
                color: Theme.warningSubtle
                border.color: Theme.warning

                ColumnLayout {
                    id: missCol
                    anchors.fill: parent
                    anchors.margins: 6
                    spacing: 4
                    RowLayout {
                        spacing: 6
                        StudioIcon { name: "warning"; size: 13; iconColor: Theme.warning }
                        Text {
                            Layout.fillWidth: true
                            text: "Real-ESRGAN model is not installed. CutPro never downloads models automatically."
                            color: "#FEF3C7"
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeMicro
                            wrapMode: Text.WordWrap
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "Put a BSD-3-Clause Real-ESRGAN .onnx file (name containing 'esrgan') into:\n" + dlg.up.modelFolder
                        color: Theme.textSecondary
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.sizeMicro
                        wrapMode: Text.WrapAnywhere
                    }
                }
            }

            GridLayout {
                Layout.fillWidth: true
                visible: dlg.up.quality === 0
                columns: 2
                columnSpacing: 10
                rowSpacing: 6
                enabled: !dlg.up.busy

                StudioSlider {
                    label: "Sharpness"
                    value: dlg.up.sharpness * 100.0
                    minVal: 0.0; maxVal: 100.0; defaultValue: 45.0; decimals: 0; suffix: "%"
                    onEdited: function(v) { dlg.up.sharpness = v / 100.0 }
                }
                StudioSlider {
                    label: "Noise Control"
                    value: dlg.up.noiseControl * 100.0
                    minVal: 0.0; maxVal: 100.0; defaultValue: 35.0; decimals: 0; suffix: "%"
                    onEdited: function(v) { dlg.up.noiseControl = v / 100.0 }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Text {
                    Layout.fillWidth: true
                    text: dlg.up.outputFolder.length > 0
                          ? ("Output: " + dlg.up.outputFolder)
                          : "Output: Next to the project (or original file)"
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    elide: Text.ElideMiddle
                }
                StudioButton {
                    controlHeight: 24
                    enabled: !dlg.up.busy
                    text: "Folder..."
                    onClicked: pickFolderDialog.open()
                }
                StudioIconButton {
                    visible: dlg.up.outputFolder.length > 0
                    enabled: !dlg.up.busy
                    iconName: "reset"
                    buttonSize: 24
                    tooltipText: "Reset Output Folder"
                    onClicked: dlg.up.clearOutputFolder()
                }
            }
        }

        // Progress & honest estimate
        ProgressBar {
            Layout.fillWidth: true
            visible: dlg.up.busy || dlg.up.progress > 0.0
            from: 0.0; to: 1.0; value: dlg.up.progress
        }

        Text {
            Layout.fillWidth: true
            visible: dlg.up.estimateText.length > 0
            text: dlg.up.estimateText
            color: Theme.textPrimary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            visible: dlg.up.statusText.length > 0 || dlg.up.remainingTimeText.length > 0
            spacing: 8
            Text {
                Layout.fillWidth: true
                text: dlg.up.statusText
                color: dlg.up.statusIsError ? Theme.warning : Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                wrapMode: Text.WordWrap
            }
            Text {
                visible: dlg.up.remainingTimeText.length > 0
                text: dlg.up.remainingTimeText
                color: Theme.textMuted
                font.family: Theme.fontMono
                font.pixelSize: Theme.sizeMicro
            }
        }

        // Action row
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            StudioButton {
                visible: !dlg.up.busy
                controlHeight: 28
                iconName: "play"
                enabled: dlg.up.hasSource && (dlg.up.quality === 0 || dlg.up.modelAvailable)
                text: "Preview (2 s)"
                onClicked: dlg.up.startPreview()
            }
            StudioButton {
                visible: !dlg.up.busy && dlg.up.lastPreviewPath.length > 0
                controlHeight: 28
                iconName: "folder"
                text: "Show Preview"
                onClicked: dlg.up.showInFolder(dlg.up.lastPreviewPath)
            }

            Item { Layout.fillWidth: true }

            StudioButton {
                visible: dlg.up.busy
                controlHeight: 28
                iconName: dlg.up.paused ? "play" : "pause"
                text: dlg.up.paused ? "Resume" : "Pause"
                onClicked: dlg.up.togglePause()
            }
            StudioButton {
                visible: dlg.up.busy
                controlHeight: 28
                danger: true
                iconName: "close"
                text: "Cancel"
                onClicked: dlg.up.cancel()
            }

            StudioButton {
                visible: !dlg.up.busy && dlg.up.hasFinishedOutput
                controlHeight: 28
                iconName: "folder"
                text: "Show in Folder"
                onClicked: dlg.up.showInFolder(dlg.up.lastOutputPath)
            }
            StudioButton {
                visible: !dlg.up.busy && dlg.up.canReplaceClip
                controlHeight: 28
                iconName: "replace"
                text: "Replace Clip"
                tooltipText: "Replace the selected clip with the upscaled video (one undo step)"
                onClicked: {
                    dlg.up.replaceClipWithOutput()
                    dlg.close()
                }
            }

            StudioButton {
                visible: !dlg.up.busy
                primary: true
                controlHeight: 28
                iconName: "zoom-fit"
                enabled: dlg.up.hasSource && (dlg.up.quality === 0 || dlg.up.modelAvailable)
                text: "Upscale Video"
                onClicked: dlg.up.startUpscale()
            }
        }
    }
}
