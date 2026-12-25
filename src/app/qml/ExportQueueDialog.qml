pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Background Export Queue window. Closing this window leaves the queue running in the background.
Popup {
    id: dlg
    required property var workspace
    readonly property var queue: dlg.workspace.exportQueue
    property string pendingRetryId: ""

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    width: 820
    height: Math.min(640, (parent ? parent.height : 640) - 24)
    padding: 18

    onAboutToShow: dlg.queue.clearMessage()

    Overlay.modal: Rectangle { color: "#A806080C" }

    background: Rectangle {
        radius: Theme.radiusModal
        color: Theme.bgPopup
        border.color: Theme.borderStrong
        border.width: 1
    }

    component SmallText: Text {
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }

    contentItem: ColumnLayout {
        Accessible.role: Accessible.Dialog
        Accessible.name: "Export Queue Window"
        spacing: 12

        // Header
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            StudioIcon { name: "export"; size: 18; iconColor: Theme.accent }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1

                Text {
                    text: "Export Queue"
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeHeading
                    font.weight: Font.DemiBold
                }
                SmallText {
                    Layout.fillWidth: true
                    text: dlg.queue.headerStatusText
                }
            }

            StudioIconButton {
                iconName: "close"
                buttonSize: 26
                iconSize: 14
                tooltipText: "Close"
                onClicked: dlg.close()
            }
        }

        // Damaged queue file notice
        Rectangle {
            visible: dlg.queue.damagedQueueNotice.length > 0
            Layout.fillWidth: true
            implicitHeight: damagedRow.implicitHeight + 16
            radius: Theme.radiusCard
            color: Theme.warningSubtle
            border.width: 1
            border.color: Theme.warning

            RowLayout {
                id: damagedRow
                anchors.fill: parent
                anchors.margins: 8
                spacing: 8

                StudioIcon { name: "warning"; size: 14; iconColor: Theme.warning }
                SmallText {
                    Layout.fillWidth: true
                    text: dlg.queue.damagedQueueNotice
                    color: Theme.textPrimary
                }
                StudioButton {
                    text: "Dismiss"
                    controlHeight: 24
                    onClicked: dlg.queue.dismissDamagedNotice()
                }
            }
        }

        // Restored waiting list prompt from previous session
        Rectangle {
            visible: dlg.queue.hasSavedQueuePrompt
            Layout.fillWidth: true
            implicitHeight: savedRow.implicitHeight + 16
            radius: Theme.radiusCard
            color: Theme.accentSubtle
            border.width: 1
            border.color: Theme.accentBorder

            RowLayout {
                id: savedRow
                anchors.fill: parent
                anchors.margins: 8
                spacing: 8

                SmallText {
                    Layout.fillWidth: true
                    text: dlg.queue.savedQueuePromptText + " Confirm to start."
                    color: Theme.textPrimary
                }
                StudioButton {
                    visible: dlg.queue.waitingCount > 0
                    text: "Continue"
                    iconName: "play"
                    primary: true
                    controlHeight: 26
                    onClicked: dlg.queue.continueQueue()
                }
                StudioButton {
                    visible: dlg.queue.interruptedCount > 0
                    text: "Retry Interrupted"
                    iconName: "reset"
                    primary: dlg.queue.waitingCount === 0
                    controlHeight: 26
                    onClicked: dlg.queue.retryInterruptedAndContinue()
                }
                StudioButton {
                    text: "Clear"
                    controlHeight: 26
                    onClicked: dlg.queue.clearSavedQueue()
                }
            }
        }

        // Clear explanation when Pause takes effect between entries
        Rectangle {
            visible: dlg.queue.pausingAfterCurrent
            Layout.fillWidth: true
            implicitHeight: pauseInfoRow.implicitHeight + 16
            radius: Theme.radiusCard
            color: Theme.warningSubtle
            border.width: 1
            border.color: Theme.warning

            RowLayout {
                id: pauseInfoRow
                anchors.fill: parent
                anchors.margins: 8
                spacing: 8

                StudioIcon { name: "pause"; size: 14; iconColor: Theme.warning }
                SmallText {
                    Layout.fillWidth: true
                    text: "Pause takes effect after the current export finishes so the file is not damaged. Use Cancel on the active item to stop it immediately."
                    color: Theme.textPrimary
                }
            }
        }

        // Overwrite confirmation when retrying onto an existing file
        Rectangle {
            visible: dlg.queue.hasOverwriteConflict && dlg.pendingRetryId.length > 0
            Layout.fillWidth: true
            implicitHeight: retryConflictRow.implicitHeight + 16
            radius: Theme.radiusCard
            color: Theme.warningSubtle
            border.width: 1
            border.color: Theme.warning

            RowLayout {
                id: retryConflictRow
                anchors.fill: parent
                anchors.margins: 8
                spacing: 8

                StudioIcon { name: "warning"; size: 14; iconColor: Theme.warning }
                SmallText {
                    Layout.fillWidth: true
                    text: dlg.queue.message
                    color: Theme.textPrimary
                }
                StudioButton {
                    text: "Replace"
                    primary: true
                    controlHeight: 26
                    onClicked: {
                        var targetId = dlg.pendingRetryId
                        dlg.pendingRetryId = ""
                        dlg.queue.retryItem(targetId, true)
                    }
                }
                StudioButton {
                    text: "Cancel"
                    controlHeight: 26
                    onClicked: {
                        dlg.pendingRetryId = ""
                        dlg.queue.clearOverwriteConflict()
                    }
                }
            }
        }

        // Queue list
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Theme.radiusCard
            color: Theme.bgRecessed
            border.width: 1
            border.color: Theme.borderSubtle

            SmallText {
                anchors.centerIn: parent
                visible: dlg.queue.items.length === 0
                text: "No exports in the queue. Choose Add to Queue in the Export window."
            }

            ListView {
                id: queueList
                anchors.fill: parent
                anchors.margins: 6
                clip: true
                spacing: 6
                boundsBehavior: Flickable.StopAtBounds
                model: dlg.queue.items.length
                ScrollBar.vertical: StudioScrollBar {}

                delegate: Rectangle {
                    id: rowCard
                    required property int index
                    readonly property var entry: dlg.queue.items[rowCard.index] || ({
                        id: "",
                        title: "",
                        presetName: "",
                        summary: "",
                        outputPath: "",
                        fileName: "",
                        folderPath: "",
                        state: "waiting",
                        stateLabel: "Waiting",
                        progress: 0.0,
                        remainingText: "",
                        statusText: "",
                        errorText: "",
                        canMoveUp: false,
                        canMoveDown: false,
                        canRemove: false,
                        canCancel: false,
                        canRetry: false,
                        canShowInFolder: false
                    })

                    width: queueList.width - 8
                    implicitHeight: cardBody.implicitHeight + 18
                    radius: Theme.radiusControl
                    color: Theme.bgElevated
                    border.width: 1
                    border.color: rowCard.entry.state === "working"
                                  ? Theme.accentBorder
                                  : (rowCard.entry.state === "failed" || rowCard.entry.state === "interrupted"
                                     ? Theme.warning : Theme.borderSubtle)

                    ColumnLayout {
                        id: cardBody
                        anchors.fill: parent
                        anchors.margins: 9
                        spacing: 6

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6

                                    Text {
                                        text: rowCard.entry.fileName
                                        color: Theme.textPrimary
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.sizeBody
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideMiddle
                                        Layout.maximumWidth: 340
                                    }

                                    StudioBadge {
                                        visible: rowCard.entry.presetName.length > 0
                                        text: rowCard.entry.presetName
                                    }

                                    StudioBadge {
                                        text: rowCard.entry.stateLabel
                                        pillColor: rowCard.entry.state === "working" ? Theme.accentSubtle
                                                   : (rowCard.entry.state === "completed" ? Theme.tealSubtle
                                                      : (rowCard.entry.state === "failed" || rowCard.entry.state === "interrupted"
                                                         ? Theme.warningSubtle : Theme.bgPanel))
                                        pillBorder: rowCard.entry.state === "working" ? Theme.accentBorder
                                                    : (rowCard.entry.state === "completed" ? Theme.teal
                                                       : (rowCard.entry.state === "failed" || rowCard.entry.state === "interrupted"
                                                          ? Theme.warning : Theme.borderSubtle))
                                        labelColor: rowCard.entry.state === "working" ? "#93C5FD"
                                                    : (rowCard.entry.state === "completed" ? Theme.success
                                                       : (rowCard.entry.state === "failed" || rowCard.entry.state === "interrupted"
                                                          ? Theme.warning : Theme.textSecondary))
                                    }

                                    Item { Layout.fillWidth: true }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: rowCard.entry.title + "  •  " + rowCard.entry.summary + "  •  " + rowCard.entry.folderPath
                                    color: Theme.textSecondary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeSection
                                    elide: Text.ElideMiddle
                                }
                            }

                            StudioButton {
                                visible: rowCard.entry.canShowInFolder
                                text: "Show in folder"
                                iconName: "folder"
                                controlHeight: 26
                                onClicked: dlg.workspace.sharing.showInFolder(rowCard.entry.outputPath)
                            }

                            StudioButton {
                                visible: rowCard.entry.canRetry
                                text: "Retry"
                                iconName: "reset"
                                controlHeight: 26
                                onClicked: {
                                    dlg.pendingRetryId = rowCard.entry.id
                                    if (dlg.queue.retryItem(rowCard.entry.id, false)) {
                                        dlg.pendingRetryId = ""
                                    }
                                }
                            }

                            StudioButton {
                                visible: rowCard.entry.state === "working"
                                text: "Cancel"
                                iconName: "close"
                                danger: true
                                controlHeight: 26
                                onClicked: dlg.queue.cancelItem(rowCard.entry.id)
                            }

                            StudioIconButton {
                                visible: rowCard.entry.state !== "working"
                                enabled: rowCard.entry.canMoveUp
                                iconName: "chevron-up"
                                buttonSize: 26
                                iconSize: 13
                                tooltipText: "Move up"
                                onClicked: dlg.queue.moveUp(rowCard.entry.id)
                            }

                            StudioIconButton {
                                visible: rowCard.entry.state !== "working"
                                enabled: rowCard.entry.canMoveDown
                                iconName: "chevron-down"
                                buttonSize: 26
                                iconSize: 13
                                tooltipText: "Move down"
                                onClicked: dlg.queue.moveDown(rowCard.entry.id)
                            }

                            StudioIconButton {
                                visible: rowCard.entry.state === "waiting"
                                iconName: "stop"
                                buttonSize: 26
                                iconSize: 12
                                tooltipText: "Cancel waiting item"
                                onClicked: dlg.queue.cancelItem(rowCard.entry.id)
                            }

                            StudioIconButton {
                                visible: rowCard.entry.canRemove
                                iconName: "trash"
                                buttonSize: 26
                                iconSize: 13
                                tooltipText: "Remove from queue"
                                onClicked: dlg.queue.removeItem(rowCard.entry.id)
                            }
                        }

                        // Progress bar while working
                        Rectangle {
                            visible: rowCard.entry.state === "working"
                            Layout.fillWidth: true
                            Layout.preferredHeight: 5
                            radius: 3
                            color: Theme.bgRecessed

                            Rectangle {
                                width: Math.max(0.0, Math.min(1.0, rowCard.entry.progress)) * parent.width
                                height: parent.height
                                radius: 3
                                color: Theme.accent
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            visible: rowCard.entry.errorText.length > 0 || rowCard.entry.statusText.length > 0
                            spacing: 8

                            SmallText {
                                Layout.fillWidth: true
                                text: rowCard.entry.errorText.length > 0 ? rowCard.entry.errorText : rowCard.entry.statusText
                                color: rowCard.entry.errorText.length > 0
                                       ? Theme.warning
                                       : (rowCard.entry.state === "completed" ? Theme.success : Theme.textSecondary)
                            }

                            SmallText {
                                visible: rowCard.entry.remainingText.length > 0
                                text: rowCard.entry.remainingText
                            }

                            SmallText {
                                visible: rowCard.entry.state === "working"
                                text: Math.round(rowCard.entry.progress * 100) + "%"
                                color: Theme.textPrimary
                            }
                        }
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        // Footer: After-finish setting + queue controls
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            StudioIcon { name: "volume"; size: 14; iconColor: Theme.textSecondary }
            SmallText { text: "When finished:" }

            StudioComboBox {
                id: finishCombo
                implicitWidth: 165
                implicitHeight: 28
                model: [
                    { value: 0, label: "Do nothing" },
                    { value: 1, label: "Play a short sound" }
                ]
                textRole: "label"
                valueRole: "value"
                currentIndex: dlg.queue.afterFinishAction
                onActivated: function(index) {
                    dlg.queue.afterFinishAction = index
                }
            }

            SmallText {
                Layout.fillWidth: true
                text: "Editing stays active while exports run."
                elide: Text.ElideRight
            }

            StudioButton {
                visible: dlg.queue.completedCount > 0 || (dlg.queue.totalCount > 0 && !dlg.queue.isWorking && dlg.queue.waitingCount === 0)
                text: "Clear Finished"
                controlHeight: 30
                onClicked: dlg.queue.clearFinished()
            }

            StudioButton {
                visible: (dlg.queue.failedCount + dlg.queue.interruptedCount) > 1
                text: "Retry Failed"
                iconName: "reset"
                controlHeight: 30
                onClicked: dlg.queue.retryAllFailed(false)
            }

            StudioButton {
                visible: !dlg.queue.isPaused && (dlg.queue.isWorking || dlg.queue.waitingCount > 0)
                text: "Pause"
                iconName: "pause"
                controlHeight: 30
                tooltipText: dlg.queue.isWorking
                             ? "Pauses after the current export finishes"
                             : "Pause the export queue"
                onClicked: dlg.queue.pauseQueue()
            }

            StudioButton {
                visible: dlg.queue.isPaused && (dlg.queue.waitingCount > 0 || dlg.queue.pausingAfterCurrent)
                text: "Continue"
                iconName: "play"
                primary: true
                controlHeight: 30
                onClicked: dlg.queue.continueQueue()
            }
        }
    }
}
