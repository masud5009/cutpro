pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

Popup {
    id: dlg
    required property var workspace
    readonly property var exporter: dlg.workspace.exporter
    readonly property var queue: dlg.workspace.exportQueue
    signal missingFilesRequested()
    signal openQueueRequested()
    readonly property bool finished: !dlg.exporter.isExporting && dlg.exporter.finishedFile.length > 0

    property bool batchMode: false
    property var selectedBatchPresets: ["mp4_1080p", "social_vertical_9x16", "audio_m4a"]
    property string batchFolder: ""
    property string batchBaseName: ""
    property bool batchAdaptUpright: true
    property bool confirmDirectOverwrite: false

    readonly property var batchPreview: dlg.batchMode
        ? dlg.queue.previewPresetBatch(dlg.selectedBatchPresets, dlg.batchFolder, dlg.batchBaseName, dlg.batchAdaptUpright, false)
        : []

    function isBatchPresetChecked(presetId) {
        return dlg.selectedBatchPresets.indexOf(presetId) >= 0
    }

    function toggleBatchPreset(presetId) {
        var next = []
        var found = false
        for (var i = 0; i < dlg.selectedBatchPresets.length; ++i) {
            if (dlg.selectedBatchPresets[i] === presetId) {
                found = true
            } else {
                next.push(dlg.selectedBatchPresets[i])
            }
        }
        if (!found) {
            next.push(presetId)
        }
        dlg.selectedBatchPresets = next
        dlg.queue.clearOverwriteConflict()
    }

    modal: true
    focus: true
    closePolicy: dlg.exporter.isExporting ? Popup.NoAutoClose : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)
    width: 780
    height: Math.min(700, (parent ? parent.height : 700) - 24)
    padding: 18

    onAboutToShow: {
        dlg.workspace.sharing.clearMessage()
        dlg.confirmDirectOverwrite = false
        dlg.queue.clearMessage()
        dlg.exporter.openWindow()
        dlg.batchFolder = dlg.queue.defaultBatchFolder()
        dlg.batchBaseName = dlg.queue.defaultBatchBaseName()
    }
    onClosed: dlg.exporter.closeWindow()

    Overlay.modal: Rectangle { color: "#A806080C" }

    background: Rectangle {
        radius: Theme.radiusModal
        color: Theme.bgPopup
        border.color: Theme.borderStrong
        border.width: 1
    }

    FileDialog {
        id: saveExportFileDialog
        title: "Save the export as"
        fileMode: FileDialog.SaveFile
        nameFilters: ["Media (*" + dlg.exporter.recommendedExtension + ")", "All files (*)"]
        onAccepted: {
            dlg.confirmDirectOverwrite = false
            dlg.queue.clearMessage()
            dlg.exporter.setOutputFileUrl(selectedFile)
        }
    }

    FolderDialog {
        id: batchFolderDialog
        title: "Choose a folder for the queued exports"
        onAccepted: {
            dlg.batchFolder = dlg.queue.urlToLocalPath(selectedFolder)
            dlg.queue.clearOverwriteConflict()
        }
    }

    component SmallText: Text {
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }

    contentItem: ColumnLayout {
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            StudioIcon { name: "export"; size: 18; iconColor: Theme.accent }
            Text {
                Layout.fillWidth: true
                text: "Export"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeHeading
                font.weight: Font.DemiBold
            }
            StudioSegmentedControl {
                enabled: !dlg.exporter.isExporting
                implicitWidth: 220
                items: [
                    { value: 0, label: "One file" },
                    { value: 1, label: "Several presets" }
                ]
                currentValue: dlg.batchMode ? 1 : 0
                onSelected: function(v) {
                    dlg.batchMode = (v === 1)
                    dlg.confirmDirectOverwrite = false
                    dlg.queue.clearMessage()
                }
            }
            StudioIconButton {
                iconName: "close"
                buttonSize: 26
                iconSize: 14
                enabled: !dlg.exporter.isExporting
                tooltipText: "Close"
                onClicked: dlg.close()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 16

            // Left: Single Preset Picker OR Multi-Preset Checklist
            ListView {
                id: presetList
                Layout.preferredWidth: 215
                Layout.fillHeight: true
                enabled: !dlg.exporter.isExporting
                opacity: enabled ? 1.0 : 0.5
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: dlg.batchMode ? dlg.queue.batchPresets : dlg.exporter.presets
                spacing: 2
                ScrollBar.vertical: StudioScrollBar {}

                delegate: Column {
                    id: presetItem
                    required property var modelData
                    required property int index
                    readonly property bool picked: dlg.batchMode
                        ? dlg.isBatchPresetChecked(presetItem.modelData.id)
                        : (dlg.exporter.selectedPresetId === presetItem.modelData.id)
                    readonly property bool first: presetItem.index === 0
                        || presetList.model[presetItem.index - 1].group !== presetItem.modelData.group
                    width: presetList.width - 8

                    SmallText {
                        visible: presetItem.first
                        topPadding: presetItem.index === 0 ? 0 : 10
                        bottomPadding: 4
                        text: presetItem.modelData.group
                    }

                    Rectangle {
                        width: parent.width
                        height: 32
                        radius: Theme.radiusControl
                        color: presetItem.picked ? Theme.accentSubtle : (hover.hovered ? Theme.bgHover : "transparent")
                        border.width: presetItem.picked ? 1 : 0
                        border.color: Theme.accentBorder

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 8
                            spacing: 6

                            Rectangle {
                                visible: dlg.batchMode
                                width: 14
                                height: 14
                                radius: 3
                                color: presetItem.picked ? Theme.accent : Theme.bgElevated
                                border.width: 1
                                border.color: presetItem.picked ? Theme.accent : Theme.borderStrong

                                StudioIcon {
                                    anchors.centerIn: parent
                                    visible: presetItem.picked
                                    name: "check"
                                    size: 10
                                    iconColor: "#FFFFFF"
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                verticalAlignment: Text.AlignVCenter
                                text: presetItem.modelData.name
                                elide: Text.ElideRight
                                color: presetItem.picked ? Theme.textPrimary : Theme.textSecondary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeBody
                            }
                        }

                        HoverHandler { id: hover }
                        TapHandler {
                            onTapped: {
                                if (dlg.batchMode) {
                                    dlg.toggleBatchPreset(presetItem.modelData.id)
                                } else {
                                    dlg.confirmDirectOverwrite = false
                                    dlg.queue.clearMessage()
                                    dlg.exporter.selectedPresetId = presetItem.modelData.id
                                }
                            }
                        }
                    }
                }
            }

            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.divider }

            // Right: Single Options OR Multi-Preset Batch Setup
            Flickable {
                id: choices
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentHeight: dlg.batchMode ? batchColumn.implicitHeight : choiceColumn.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: StudioScrollBar {}

                // Single-file Export / Queue panel
                ColumnLayout {
                    id: choiceColumn
                    visible: !dlg.batchMode
                    width: choices.width - 12
                    spacing: 12

                    ExportShareCard {
                        visible: dlg.finished
                        Layout.fillWidth: true
                        sharing: dlg.workspace.sharing
                        filePath: dlg.exporter.finishedFile
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        SmallText {
                            Layout.fillWidth: true
                            text: dlg.exporter.presetChangedByUser ? "You changed this preset." : dlg.exporter.selectedPresetDescription
                        }
                        StudioButton {
                            visible: dlg.exporter.presetChangedByUser
                            enabled: !dlg.exporter.isExporting
                            text: "Reset"
                            iconName: "reset"
                            controlHeight: 24
                            onClicked: dlg.exporter.resetPreset()
                        }
                    }

                    Rectangle {
                        visible: dlg.exporter.presetWarnings.length > 0
                        Layout.fillWidth: true
                        implicitHeight: warningRow.implicitHeight + 16
                        radius: Theme.radiusCard
                        color: Theme.warningSubtle

                        RowLayout {
                            id: warningRow
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 8
                            SmallText {
                                Layout.fillWidth: true
                                text: dlg.exporter.presetWarnings.join("\n")
                                color: Theme.textPrimary
                            }
                            StudioButton {
                                visible: dlg.exporter.canMakeUpright
                                enabled: !dlg.exporter.isExporting
                                text: "Make it upright"
                                controlHeight: 26
                                onClicked: dlg.exporter.makeUpright()
                            }
                        }
                    }

                    ExportOptionsPanel {
                        Layout.fillWidth: true
                        enabled: !dlg.exporter.isExporting
                        opacity: enabled ? 1.0 : 0.5
                        options: dlg.exporter.options
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        enabled: !dlg.exporter.isExporting
                        spacing: 8

                        StudioToggle {
                            Layout.fillWidth: true
                            label: "Only a part (seconds)"
                            checked: dlg.exporter.useCustomRange
                            onToggled: function(on) { dlg.exporter.useCustomRange = on }
                        }
                        StudioTextField {
                            visible: dlg.exporter.useCustomRange
                            implicitWidth: 70
                            mono: true
                            text: dlg.exporter.rangeInSeconds.toFixed(2)
                            onEditingFinished: dlg.exporter.rangeInSeconds = parseFloat(text) || 0.0
                        }
                        SmallText { visible: dlg.exporter.useCustomRange; text: "to" }
                        StudioTextField {
                            visible: dlg.exporter.useCustomRange
                            implicitWidth: 70
                            mono: true
                            text: dlg.exporter.rangeOutSeconds.toFixed(2)
                            onEditingFinished: dlg.exporter.rangeOutSeconds = parseFloat(text) || 1.0
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        SmallText { text: "Save as" }
                        RowLayout {
                            Layout.fillWidth: true
                            enabled: !dlg.exporter.isExporting
                            spacing: 8
                            StudioTextField {
                                Layout.fillWidth: true
                                implicitHeight: 28
                                Accessible.name: "Export file path"
                                text: dlg.exporter.outputFilePath
                                onTextChanged: {
                                    if (dlg.exporter.outputFilePath !== text) {
                                        dlg.confirmDirectOverwrite = false
                                        dlg.queue.clearMessage()
                                        dlg.exporter.outputFilePath = text
                                    }
                                }
                            }
                            StudioButton {
                                text: "Browse"
                                iconName: "folder"
                                onClicked: saveExportFileDialog.open()
                            }
                        }
                        RowLayout {
                            visible: !dlg.exporter.isExporting && !dlg.finished &&
                                     (dlg.exporter.replacesFile || dlg.queue.isPathInQueue(dlg.exporter.outputFilePath))
                            Layout.fillWidth: true
                            spacing: 8
                            SmallText {
                                Layout.fillWidth: true
                                text: dlg.queue.isPathInQueue(dlg.exporter.outputFilePath)
                                      ? "Another entry in the export queue already uses this file name."
                                      : "A file with this name already exists."
                                color: Theme.warning
                            }
                            StudioButton {
                                text: "Next free name"
                                controlHeight: 24
                                onClicked: {
                                    dlg.confirmDirectOverwrite = false
                                    dlg.queue.clearMessage()
                                    dlg.exporter.outputFilePath = dlg.queue.nextFreePath(dlg.exporter.outputFilePath)
                                }
                            }
                        }
                    }
                }

                // Multi-preset Batch Queue panel
                ColumnLayout {
                    id: batchColumn
                    visible: dlg.batchMode
                    width: choices.width - 12
                    spacing: 12

                    SmallText {
                        Layout.fillWidth: true
                        text: "Select two or more presets on the left to queue them together from a frozen snapshot of this project."
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        StudioButton {
                            text: "1080p + 9:16 + Sound"
                            controlHeight: 26
                            onClicked: {
                                dlg.selectedBatchPresets = ["mp4_1080p", "social_vertical_9x16", "audio_m4a"]
                                dlg.queue.clearOverwriteConflict()
                            }
                        }
                        StudioButton {
                            text: "Clear Selection"
                            controlHeight: 26
                            enabled: dlg.selectedBatchPresets.length > 0
                            onClicked: {
                                dlg.selectedBatchPresets = []
                                dlg.queue.clearOverwriteConflict()
                            }
                        }
                        Item { Layout.fillWidth: true }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        SmallText { text: "Base file name" }
                        StudioTextField {
                            Layout.fillWidth: true
                            implicitHeight: 28
                            text: dlg.batchBaseName
                            onTextEdited: {
                                dlg.batchBaseName = text
                                dlg.queue.clearOverwriteConflict()
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        SmallText { text: "Save in folder" }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            StudioTextField {
                                Layout.fillWidth: true
                                implicitHeight: 28
                                Accessible.name: "Batch output folder"
                                text: dlg.batchFolder
                                onTextChanged: {
                                    if (dlg.batchFolder !== text) {
                                        dlg.batchFolder = text
                                        dlg.queue.clearOverwriteConflict()
                                    }
                                }
                            }
                            StudioButton {
                                text: "Browse"
                                iconName: "folder"
                                onClicked: batchFolderDialog.open()
                            }
                        }
                    }

                    StudioToggle {
                        Layout.fillWidth: true
                        label: "Adapt upright social presets to 9:16"
                        checked: dlg.batchAdaptUpright
                        onToggled: function(on) { dlg.batchAdaptUpright = on }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        StudioToggle {
                            Layout.fillWidth: true
                            label: "Only a part (seconds)"
                            checked: dlg.exporter.useCustomRange
                            onToggled: function(on) { dlg.exporter.useCustomRange = on }
                        }
                        StudioTextField {
                            visible: dlg.exporter.useCustomRange
                            implicitWidth: 70
                            mono: true
                            text: dlg.exporter.rangeInSeconds.toFixed(2)
                            onEditingFinished: dlg.exporter.rangeInSeconds = parseFloat(text) || 0.0
                        }
                        SmallText { visible: dlg.exporter.useCustomRange; text: "to" }
                        StudioTextField {
                            visible: dlg.exporter.useCustomRange
                            implicitWidth: 70
                            mono: true
                            text: dlg.exporter.rangeOutSeconds.toFixed(2)
                            onEditingFinished: dlg.exporter.rangeOutSeconds = parseFloat(text) || 1.0
                        }
                    }

                    SmallText {
                        visible: dlg.batchPreview.length > 0
                        text: "Files to queue (" + dlg.batchPreview.length + ")"
                    }

                    Repeater {
                        model: dlg.batchPreview
                        delegate: Rectangle {
                            id: previewCard
                            required property var modelData
                            Layout.fillWidth: true
                            implicitHeight: previewCol.implicitHeight + 14
                            radius: Theme.radiusControl
                            color: Theme.bgElevated
                            border.width: 1
                            border.color: previewCard.modelData.existsOnDisk ? Theme.warning : Theme.borderSubtle

                            ColumnLayout {
                                id: previewCol
                                anchors.fill: parent
                                anchors.margins: 7
                                spacing: 2

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Text {
                                        text: previewCard.modelData.fileName
                                        color: Theme.textPrimary
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.sizeBody
                                        font.weight: Font.Medium
                                        elide: Text.ElideMiddle
                                        Layout.fillWidth: true
                                    }
                                    StudioBadge { text: previewCard.modelData.presetName }
                                }
                                SmallText {
                                    Layout.fillWidth: true
                                    text: previewCard.modelData.problem.length > 0
                                          ? previewCard.modelData.problem
                                          : previewCard.modelData.summary
                                    color: previewCard.modelData.problem.length > 0 ? Theme.warning : Theme.textSecondary
                                }
                                SmallText {
                                    visible: previewCard.modelData.existsOnDisk
                                    text: "A file with this name already exists in the folder."
                                    color: Theme.warning
                                }
                            }
                        }
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        RowLayout {
            visible: dlg.workspace.files.missingCount > 0 && !dlg.exporter.isExporting
            Layout.fillWidth: true
            spacing: 8
            StudioIcon { name: "warning"; size: 14; iconColor: Theme.warning }
            SmallText {
                Layout.fillWidth: true
                color: Theme.warning
                text: (dlg.workspace.files.missingCount === 1 ? "1 file is" : dlg.workspace.files.missingCount + " files are")
                      + " missing. Queued exports that need a missing file will stop with an error."
            }
            StudioButton { controlHeight: 26; text: "Find"; onClicked: dlg.missingFilesRequested() }
        }

        // Explicit overwrite confirmation bar (never overwrite without user's choice)
        Rectangle {
            visible: (dlg.confirmDirectOverwrite || dlg.queue.hasOverwriteConflict) && !dlg.exporter.isExporting
            Layout.fillWidth: true
            implicitHeight: confirmRow.implicitHeight + 16
            radius: Theme.radiusCard
            color: Theme.warningSubtle
            border.width: 1
            border.color: Theme.warning

            RowLayout {
                id: confirmRow
                anchors.fill: parent
                anchors.margins: 8
                spacing: 8

                StudioIcon { name: "warning"; size: 14; iconColor: Theme.warning }
                SmallText {
                    Layout.fillWidth: true
                    text: dlg.confirmDirectOverwrite
                          ? "A file with this name already exists. Replace it?"
                          : dlg.queue.message
                    color: Theme.textPrimary
                }
                StudioButton {
                    visible: dlg.batchMode && dlg.queue.hasOverwriteConflict
                    text: "Keep Both"
                    primary: true
                    controlHeight: 26
                    onClicked: {
                        dlg.queue.addPresetBatch(
                            dlg.selectedBatchPresets, dlg.batchFolder, dlg.batchBaseName, false, dlg.batchAdaptUpright, true)
                    }
                }
                StudioButton {
                    visible: !dlg.batchMode
                    text: "Keep Both"
                    controlHeight: 26
                    onClicked: {
                        dlg.exporter.outputFilePath = dlg.queue.nextFreePath(dlg.exporter.outputFilePath)
                        if (dlg.confirmDirectOverwrite) {
                            dlg.confirmDirectOverwrite = false
                            dlg.exporter.startExport()
                        } else {
                            dlg.queue.clearOverwriteConflict()
                            dlg.queue.addCurrentFromExporter(false)
                        }
                    }
                }
                StudioButton {
                    text: "Replace"
                    danger: true
                    controlHeight: 26
                    onClicked: {
                        if (dlg.confirmDirectOverwrite) {
                            dlg.confirmDirectOverwrite = false
                            dlg.exporter.startExport()
                        } else if (dlg.batchMode) {
                            dlg.queue.addPresetBatch(
                                dlg.selectedBatchPresets, dlg.batchFolder, dlg.batchBaseName, true, dlg.batchAdaptUpright, false)
                        } else {
                            dlg.queue.addCurrentFromExporter(true)
                        }
                    }
                }
                StudioButton {
                    text: "Cancel"
                    controlHeight: 26
                    onClicked: {
                        dlg.confirmDirectOverwrite = false
                        dlg.queue.clearOverwriteConflict()
                    }
                }
            }
        }

        // Direct Export Progress
        ColumnLayout {
            visible: dlg.exporter.isExporting
            Layout.fillWidth: true
            spacing: 6

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 6
                radius: 3
                color: Theme.bgRecessed
                Rectangle {
                    width: Math.max(0, Math.min(1, dlg.exporter.progress)) * parent.width
                    height: parent.height
                    radius: 3
                    color: Theme.accent
                }
            }
            RowLayout {
                Layout.fillWidth: true
                SmallText { text: dlg.exporter.phaseText; Layout.fillWidth: true }
                SmallText { text: dlg.exporter.remainingText }
                SmallText { text: Math.round(dlg.exporter.progress * 100) + "%"; color: Theme.textPrimary }
            }
        }

        // Footer
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            ColumnLayout {
                visible: !dlg.exporter.isExporting
                Layout.fillWidth: true
                spacing: 2

                Text {
                    Layout.fillWidth: true
                    text: dlg.queue.message.length > 0 && !dlg.queue.messageIsError
                          ? dlg.queue.message
                          : (dlg.finished && !dlg.batchMode
                             ? dlg.exporter.statusText
                             : (dlg.exporter.options.sizeText.length > 0 ? dlg.exporter.options.sizeText : "The timeline is empty"))
                    color: (dlg.queue.message.length > 0 && !dlg.queue.messageIsError) || (dlg.finished && !dlg.batchMode)
                           ? Theme.success : Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeBody
                    elide: Text.ElideRight
                }
                SmallText {
                    Layout.fillWidth: true
                    readonly property string trouble: dlg.queue.messageIsError
                        ? dlg.queue.message
                        : (!dlg.batchMode && dlg.exporter.options.problem.length > 0
                           ? dlg.exporter.options.problem
                           : (dlg.finished ? "" : dlg.exporter.statusText))
                    text: trouble.length > 0
                          ? trouble
                          : (dlg.batchMode
                             ? (dlg.selectedBatchPresets.length + " preset(s) selected")
                             : (dlg.exporter.options.summary + "  /  no watermark"))
                    color: trouble.length > 0 ? Theme.warning : Theme.textSecondary
                }
            }
            Item { visible: dlg.exporter.isExporting; Layout.fillWidth: true }

            StudioButton {
                visible: !dlg.exporter.isExporting && dlg.queue.totalCount > 0
                text: "Export Queue (" + dlg.queue.totalCount + ")"
                controlHeight: 32
                onClicked: dlg.openQueueRequested()
            }

            StudioButton {
                visible: dlg.exporter.isExporting
                text: "Cancel"
                iconName: "close"
                danger: true
                controlHeight: 32
                onClicked: dlg.exporter.cancelExport()
            }

            StudioButton {
                visible: !dlg.exporter.isExporting && !dlg.batchMode
                text: "Add to Queue"
                iconName: "plus"
                controlHeight: 32
                enabled: dlg.exporter.options.problem.length === 0
                onClicked: {
                    dlg.confirmDirectOverwrite = false
                    dlg.queue.addCurrentFromExporter(false)
                }
            }

            StudioButton {
                visible: !dlg.exporter.isExporting && !dlg.batchMode
                text: dlg.finished ? "Export again" : "Export"
                iconName: "export"
                primary: !dlg.finished
                controlHeight: 32
                enabled: dlg.exporter.options.problem.length === 0
                onClicked: {
                    dlg.queue.clearMessage()
                    if (dlg.exporter.replacesFile && !dlg.queue.isPathInQueue(dlg.exporter.outputFilePath)) {
                        dlg.confirmDirectOverwrite = true
                    } else {
                        dlg.confirmDirectOverwrite = false
                        dlg.exporter.startExport()
                    }
                }
            }

            StudioButton {
                visible: !dlg.exporter.isExporting && dlg.batchMode
                text: dlg.selectedBatchPresets.length > 1
                      ? "Add " + dlg.selectedBatchPresets.length + " to Queue"
                      : "Add to Queue"
                iconName: "plus"
                primary: true
                controlHeight: 32
                enabled: dlg.selectedBatchPresets.length > 0
                onClicked: {
                    dlg.queue.addPresetBatch(
                        dlg.selectedBatchPresets, dlg.batchFolder, dlg.batchBaseName, false, dlg.batchAdaptUpright, false)
                }
            }
        }
    }
}
