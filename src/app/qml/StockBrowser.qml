import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Built-in stock videos and pictures. CutPro draws them on this computer in the shape of the project.
ColumnLayout {
    id: browser
    required property var workspace
    readonly property var library: browser.workspace.library

    spacing: Theme.sp8

    Text {
        text: "STOCK LIBRARY"
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        font.weight: Font.Bold
        font.letterSpacing: 0.8
    }

    StudioSegmentedControl {
        Layout.fillWidth: true
        currentValue: browser.library.showPictures ? 1 : 0
        items: [
            { label: "Videos",   value: 0, icon: "media" },
            { label: "Pictures", value: 1, icon: "image" }
        ]
        onSelected: function(value) { browser.library.showPictures = value === 1 }
    }

    StudioTextField {
        Layout.fillWidth: true
        placeholderText: browser.library.showPictures ? "Search pictures..." : "Search videos..."
        text: browser.library.stockSearch
        onTextEdited: browser.library.stockSearch = text
    }

    StudioChips {
        Layout.fillWidth: true
        model: browser.library.stockCategories
        current: browser.library.stockCategory
        onSelected: function(name) { browser.library.stockCategory = name }
    }

    LibraryStatus {
        Layout.fillWidth: true
        library: browser.library
    }

    GridView {
        id: grid
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        cellWidth: Math.floor(width / 2)
        cellHeight: Math.round((cellWidth - 20) * 9 / 16) + 42
        model: browser.library.stockItems
        ScrollBar.vertical: StudioScrollBar {}

        Text {
            anchors.centerIn: parent
            visible: grid.count === 0
            text: "Nothing matches"
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
        }

        delegate: Item {
            id: cell
            required property var modelData
            width: grid.cellWidth
            height: grid.cellHeight
            Accessible.role: Accessible.Button
            Accessible.name: "Stock: " + String(cell.modelData.name)
            Accessible.onPressAction: browser.library.addStock(cell.modelData.id, true)

            Rectangle {
                anchors.fill: parent
                anchors.rightMargin: 8
                anchors.bottomMargin: 8
                radius: Theme.radiusCard
                color: hover.hovered ? Theme.bgHover : Theme.bgElevated
                border.color: hover.hovered ? Theme.borderStrong : Theme.borderSubtle
                border.width: 1

                HoverHandler { id: hover }
                ToolTip.visible: hover.hovered && !mediaButton.hovered
                ToolTip.delay: 700
                ToolTip.text: cell.modelData.overlay ? "Lay over the video at the playhead" : "Add to the end of the timeline"

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        browser.library.addStock(cell.modelData.id, true)
                    }
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 6
                    spacing: 5

                    LibraryPreview {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        kind: "stock"
                        itemId: cell.modelData.id
                        playing: hover.hovered && !browser.library.showPictures
                        frameMs: 160

                        StudioBadge {
                            visible: cell.modelData.overlay
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.margins: 4
                            text: "OVERLAY"
                            pillColor: Theme.tealSubtle
                            pillBorder: "#115E59"
                            labelColor: "#5EEAD4"
                        }
                        StudioIconButton {
                            id: mediaButton
                            visible: hover.hovered
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: 3
                            iconName: "folder"
                            subtle: false
                            buttonSize: 22
                            iconSize: 12
                            tooltipText: "Only add to the project's media"
                            onClicked: browser.library.addStock(cell.modelData.id, false)
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Text {
                            Layout.fillWidth: true
                            text: cell.modelData.name
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeSection
                            elide: Text.ElideRight
                        }
                        Text {
                            text: cell.modelData.details
                            color: Theme.textMuted
                            font.family: Theme.fontMono
                            font.pixelSize: Theme.sizeMicro
                        }
                    }
                }
            }
        }
    }

    Text {
        Layout.fillWidth: true
        text: "Drawn by CutPro on this computer. Free to use in any video, no credit needed."
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeMicro
        wrapMode: Text.WordWrap
    }
}
