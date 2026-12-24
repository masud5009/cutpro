import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

Popup {
    id: dlg
    required property var workspace

    property var checkedMap: ({})
    property var candidateList: []

    function prepareForOpen() {
        nameField.text = dlg.workspace.project.projectName + " Template"
        descField.text = ""
        categoryBox.currentIndex = 0
        var cands = dlg.workspace.templates.candidateClipsForTemplateExport
        dlg.candidateList = cands
        var map = {}
        for (var i = 0; i < cands.length; ++i) {
            map[cands[i].clipId] = true
        }
        dlg.checkedMap = map
    }

    function collectSelectedClipIds() {
        var ids = []
        for (var i = 0; i < dlg.candidateList.length; ++i) {
            var cid = dlg.candidateList[i].clipId
            if (dlg.checkedMap[cid]) {
                ids.push(cid)
            }
        }
        return ids
    }

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    width: 528
    padding: 20

    Overlay.modal: Rectangle {
        color: "#A806080C"
    }

    background: Rectangle {
        radius: Theme.radiusModal
        color: Theme.bgPopup
        border.color: Theme.borderStrong
        border.width: 1
    }

    FileDialog {
        id: exportTemplateFileDialog
        title: "Export CutPro Template (.cptpl)"
        fileMode: FileDialog.SaveFile
        nameFilters: ["CutPro Template (*.cptpl)"]
        onAccepted: {
            if (dlg.workspace.templates.saveCurrentAsTemplateToUrl(
                    nameField.text,
                    categoryBox.currentText,
                    descField.text,
                    dlg.collectSelectedClipIds(),
                    selectedFile)) {
                dlg.close()
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: 14

        // Modal Header
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Rectangle {
                width: 32
                height: 32
                radius: Theme.radiusControl
                color: Theme.accentSubtle
                border.color: Theme.accentBorder
                border.width: 1

                StudioIcon {
                    anchors.centerIn: parent
                    name: "templates"
                    size: 16
                    iconColor: Theme.accent
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1

                Text {
                    text: "Save as Project Template"
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeHeading
                    font.weight: Font.DemiBold
                }

                Text {
                    text: "Local paths are stripped automatically while preserving transitions, grades, keyframes, and speed"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    elide: Text.ElideRight
                    Layout.fillWidth: true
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

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

        // Name & Category Row
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4

                Text {
                    text: "TEMPLATE NAME"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    font.weight: Font.Bold
                    font.letterSpacing: 0.7
                }

                StudioTextField {
                    id: nameField
                    Layout.fillWidth: true
                    placeholderText: "e.g. Fast Promo Opener"
                }
            }

            ColumnLayout {
                Layout.preferredWidth: 168
                spacing: 4

                Text {
                    text: "CATEGORY"
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    font.weight: Font.Bold
                    font.letterSpacing: 0.7
                }

                StudioComboBox {
                    id: categoryBox
                    Layout.fillWidth: true
                    model: dlg.workspace.templates.saveCategories
                }
            }
        }

        // Description
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Text {
                text: "DESCRIPTION"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                font.weight: Font.Bold
                font.letterSpacing: 0.7
            }

            StudioTextField {
                id: descField
                Layout.fillWidth: true
                placeholderText: "Optional usage notes or style summary..."
            }
        }

        // Placeholder Slot Candidate List
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 5

            Text {
                text: "REPLACEABLE PLACEHOLDER SLOTS"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                font.weight: Font.Bold
                font.letterSpacing: 0.7
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 156
                radius: Theme.radiusCard
                color: Theme.bgRecessed
                border.color: Theme.borderSubtle
                border.width: 1
                clip: true

                Text {
                    anchors.centerIn: parent
                    width: parent.width - 28
                    visible: dlg.candidateList.length === 0
                    text: "No media clips on the timeline yet (titles and stickers are preserved automatically)."
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }

                ListView {
                    id: clipSlotList
                    anchors.fill: parent
                    anchors.margins: 6
                    spacing: 4
                    clip: true
                    model: dlg.candidateList
                    ScrollBar.vertical: StudioScrollBar {}

                    delegate: Rectangle {
                        id: rowItem
                        required property var modelData
                        width: clipSlotList.width
                        height: 32
                        radius: Theme.radiusControl
                        color: Theme.bgElevated
                        border.color: Theme.borderSubtle
                        border.width: 1

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 8

                            StudioToggle {
                                checked: Boolean(dlg.checkedMap[rowItem.modelData.clipId])
                                onToggled: function(on) {
                                    var updated = Object.assign({}, dlg.checkedMap)
                                    updated[rowItem.modelData.clipId] = on
                                    dlg.checkedMap = updated
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                text: String(rowItem.modelData.name)
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeBody
                                elide: Text.ElideRight
                            }

                            StudioBadge {
                                text: String(rowItem.modelData.trackName) + "  ·  " + String(rowItem.modelData.durationText)
                                mono: true
                            }
                        }
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

        // Action Buttons
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            StudioButton {
                text: "Export .cptpl..."
                iconName: "folder"
                controlHeight: 30
                onClicked: exportTemplateFileDialog.open()
            }

            Item { Layout.fillWidth: true }

            StudioButton {
                text: "Cancel"
                controlHeight: 30
                onClicked: dlg.close()
            }

            StudioButton {
                text: "Save Template"
                iconName: "check"
                primary: true
                controlHeight: 30
                onClicked: {
                    if (dlg.workspace.templates.saveCurrentAsTemplate(
                            nameField.text,
                            categoryBox.currentText,
                            descField.text,
                            dlg.collectSelectedClipIds(),
                            "")) {
                        dlg.close()
                    }
                }
            }
        }
    }
}
