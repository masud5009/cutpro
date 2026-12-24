import QtQuick
import CutPro.App

// Heart on a library card. It shows while the card is hovered, and always on favorites.
Rectangle {
    id: heart
    required property var favorites
    required property string kind
    required property string itemId
    property bool cardHovered: false
    readonly property bool isOn: heart.favorites.revision >= 0 && heart.favorites.has(heart.kind, heart.itemId)

    visible: heart.isOn || heart.cardHovered
    width: 20
    height: 20
    radius: 4
    z: 5
    color: area.containsMouse ? "#E0293040" : "#AA0B0D11"

    StudioIcon {
        anchors.centerIn: parent
        name: "heart"
        size: 12
        filled: heart.isOn
        iconColor: heart.isOn ? Theme.playhead : "#FFFFFF"
    }
    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: function(mouse) {
            void(mouse)
            heart.favorites.toggle(heart.kind, heart.itemId)
        }
    }
}
