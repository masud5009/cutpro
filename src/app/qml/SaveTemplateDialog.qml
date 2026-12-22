import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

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
    width: 520
    padding: 18

    background: Rectangle {
        radius: 10
        color: "#151923"
        border.color: "#2E364B"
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
        spacing: 12

        Text {
            text: "Save Project as Reusable Template (.cptpl)"
            color: "#F9FAFB"
            font.pixelSize: 15
            font.weight: Font.Bold
        }

        Text {
            Layout.fillWidth: true
            text: "Local file paths are stripped from placeholder slots automatically while preserving transitions, filters, keyframes, titles, and speed settings."
            color: "#9CA3AF"
            font.pixelSize: 11
            wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4

                Text {
                    text: "Template Name"
                    color: "#D1D5DB"
                    font.pixelSize: 11
                    font.weight: Font.Medium
                }

                TextField {
                    id: nameField
                    Layout.fillWidth: true
                    placeholderText: "e.g. Fast Promo Opener"
                    color: "#F3F4F6"
                    font.pixelSize: 12
                    background: Rectangle {
                        radius: 5
                        color: "#0E1118"
                        border.color: "#2D354A"
                    }
                }
            }

            ColumnLayout {
                Layout.preferredWidth: 165
                spacing: 4

                Text {
                    text: "Category"
                    color: "#D1D5DB"
                    font.pixelSize: 11
                    font.weight: Font.Medium
                }

                ComboBox {
                    id: categoryBox
                    Layout.fillWidth: true
                    model: ["Social / Reels", "YouTube", "Promo", "Custom"]
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Text {
                text: "Description"
                color: "#D1D5DB"
                font.pixelSize: 11
                font.weight: Font.Medium
            }

            TextField {
                id: descField
                Layout.fillWidth: true
                placeholderText: "Optional usage notes or style summary..."
                color: "#F3F4F6"
                font.pixelSize: 12
                background: Rectangle {
                    radius: 5
                    color: "#0E1118"
                    border.color: "#2D354A"
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Text {
                text: "Select Clips to Convert into Replaceable Placeholder Slots"
                color: "#D1D5DB"
                font.pixelSize: 11
                font.weight: Font.Medium
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 156
                radius: 6
                color: "#0E1118"
                border.color: "#262D40"
                clip: true

                Text {
                    anchors.centerIn: parent
                    width: parent.width - 24
                    visible: dlg.candidateList.length === 0
                    text: "No media clips on the timeline yet (titles and stickers are preserved automatically)."
                    color: "#6B7280"
                    font.pixelSize: 11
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

                    delegate: Rectangle {
                        id: rowItem
                        required property var modelData
                        width: clipSlotList.width
                        height: 32
                        radius: 4
                        color: "#161B26"
                        border.color: "#262F45"

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 8

                            CheckBox {
                                id: slotChk
                                checked: Boolean(dlg.checkedMap[rowItem.modelData.clipId])
                                onToggled: {
                                    var updated = Object.assign({}, dlg.checkedMap)
                                    updated[rowItem.modelData.clipId] = checked
                                    dlg.checkedMap = updated
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                text: rowItem.modelData.name
                                color: "#F3F4F6"
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }

                            Text {
                                text: rowItem.modelData.trackName + "  •  " + rowItem.modelData.durationText
                                color: "#9CA3AF"
                                font.pixelSize: 10
                            }
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Button {
                text: "Export .cptpl File..."
                onClicked: exportTemplateFileDialog.open()
            }

            Item { Layout.fillWidth: true }

            Button {
                text: "Cancel"
                onClicked: dlg.close()
            }

            Button {
                text: "Save to Templates"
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
                background: Rectangle {
                    radius: 6
                    color: parent.hovered ? "#3B82F6" : "#2563EB"
                }
                contentItem: Text {
                    leftPadding: 14
                    rightPadding: 14
                    text: parent.text
                    color: "#FFFFFF"
                    font.pixelSize: 12
                    font.weight: Font.Bold
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }
}
