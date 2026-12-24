import QtQuick
import QtQuick.Layouts
import CutPro.App

// Collapsible elevated Inspector card with 11px tracked uppercase header and optional header tools.
Rectangle {
    id: card
    required property string title
    property string iconName: ""
    property bool collapsible: true
    property bool expanded: true
    default property alias content: bodyCol.data
    property alias headerRight: rightSlot.data

    Layout.fillWidth: true
    implicitHeight: mainCol.implicitHeight + 18
    radius: Theme.radiusCard
    color: "#161A23"
    border.color: Theme.borderSubtle
    border.width: 1

    ColumnLayout {
        id: mainCol
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 9
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Item {
                Layout.fillWidth: true
                implicitHeight: 18

                RowLayout {
                    anchors.fill: parent
                    spacing: 5

                    StudioIcon {
                        visible: card.collapsible
                        name: card.expanded ? "chevron-down" : "chevron-right"
                        size: 12
                        iconColor: Theme.textMuted
                    }

                    StudioIcon {
                        visible: card.iconName.length > 0
                        name: card.iconName
                        size: 13
                        iconColor: Theme.accent
                    }

                    Text {
                        text: card.title.toUpperCase()
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeMicro
                        font.weight: Font.Bold
                        font.letterSpacing: 0.7
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    enabled: card.collapsible
                    cursorShape: card.collapsible ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        card.expanded = !card.expanded
                    }
                }
            }

            RowLayout {
                id: rightSlot
                Layout.fillWidth: false
                spacing: 4
            }
        }

        Rectangle {
            visible: card.expanded
            Layout.fillWidth: true
            height: 1
            color: Theme.divider
        }

        ColumnLayout {
            id: bodyCol
            visible: card.expanded
            Layout.fillWidth: true
            spacing: 7
        }
    }
}
