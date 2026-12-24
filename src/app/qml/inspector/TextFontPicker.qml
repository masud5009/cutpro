import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Font button with a searchable list of installed and imported fonts.
StudioButton {
    id: picker
    required property var fonts // FontController
    required property string family
    signal picked(string family)

    text: picker.family
    controlHeight: 26
    tooltipText: "Choose a font or import a .ttf / .otf file"
    onClicked: fontPopup.opened ? fontPopup.close() : fontPopup.open()

    FileDialog {
        id: fontDialog
        title: "Import Fonts"
        fileMode: FileDialog.OpenFiles
        nameFilters: ["Fonts (*.ttf *.otf *.ttc)"]
        onAccepted: picker.fonts.importFontUrls(selectedFiles)
    }

    Popup {
        id: fontPopup
        property string query: ""
        readonly property var custom: picker.fonts.customFamilies
        readonly property var matches: {
            var q = fontPopup.query.trim().toLowerCase()
            var all = picker.fonts.families
            return q.length === 0 ? all : all.filter(function(f) { return f.toLowerCase().indexOf(q) >= 0 })
        }

        y: picker.height + 3
        width: Math.max(picker.width, 250)
        height: 330
        padding: 6
        onOpened: {
            fontSearch.text = ""
            fontPopup.query = ""
            fontSearch.forceActiveFocus()
            fontList.positionViewAtIndex(Math.max(0, fontPopup.matches.indexOf(picker.family)), ListView.Center)
        }
        background: Rectangle {
            radius: Theme.radiusControl
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 6

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                StudioTextField {
                    id: fontSearch
                    Layout.fillWidth: true
                    implicitHeight: 26
                    placeholderText: "Search fonts..."
                    onTextEdited: fontPopup.query = text
                }
                StudioButton {
                    controlHeight: 26
                    iconName: "folder"
                    text: "Import"
                    onClicked: fontDialog.open()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                visible: picker.fonts.statusText.length > 0
                Text {
                    Layout.fillWidth: true
                    text: picker.fonts.statusText
                    textFormat: Text.PlainText
                    color: picker.fonts.statusIsError ? Theme.warning : Theme.success
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    wrapMode: Text.Wrap
                }
                StudioIconButton {
                    iconName: "close"
                    buttonSize: 18
                    iconSize: 10
                    tooltipText: "Dismiss"
                    onClicked: picker.fonts.clearStatus()
                }
            }

            ListView {
                id: fontList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: fontPopup.matches
                ScrollBar.vertical: StudioScrollBar {}

                Text {
                    anchors.centerIn: parent
                    visible: fontList.count === 0
                    text: "No matching fonts"
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                }

                delegate: Rectangle {
                    id: fontRow
                    required property string modelData
                    readonly property bool isCustom: fontPopup.custom.indexOf(fontRow.modelData) >= 0
                    readonly property bool isCur: fontRow.modelData === picker.family
                    width: fontList.width
                    height: 28
                    radius: 4
                    color: fontRow.isCur ? Theme.accentSubtle : (rowHover.hovered ? Theme.bgHover : "transparent")

                    HoverHandler { id: rowHover }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: function(mouse) {
                            void(mouse)
                            picker.picked(fontRow.modelData)
                            fontPopup.close()
                        }
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 12
                        spacing: 6
                        Text {
                            Layout.fillWidth: true
                            text: fontRow.modelData
                            textFormat: Text.PlainText
                            color: Theme.textPrimary
                            font.family: fontRow.modelData
                            font.pixelSize: Theme.sizeTitle
                            elide: Text.ElideRight
                        }
                        Text {
                            visible: fontRow.isCustom
                            text: "Imported"
                            color: Theme.textMuted
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeMicro
                        }
                        StudioIconButton {
                            visible: fontRow.isCustom && rowHover.hovered
                            iconName: "trash"
                            buttonSize: 20
                            iconSize: 11
                            tooltipText: "Remove from CutPro (your original file stays)"
                            onClicked: picker.fonts.removeFont(fontRow.modelData)
                        }
                    }
                }
            }
        }
    }
}
