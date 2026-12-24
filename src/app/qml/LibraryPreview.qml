import QtQuick
import CutPro.App

// Picture of a library item, drawn by the same code as the program monitor. It moves while `playing`.
Item {
    id: root
    required property string kind // template, stock, filter, color, effect or transition
    required property string itemId
    property real aspect: 16 / 9
    property bool playing: false
    property int frameMs: 100
    property int revision: 0 // Draws the picture again when a file with the same id changed
    readonly property string path: root.kind + "/" + encodeURIComponent(root.itemId) + "?" + root.revision

    // Waits a moment, so that moving across a page of cards does not draw every one of them
    Timer {
        id: settle
        interval: 140
        running: root.playing
        onTriggered: strip.source = "image://library/motion/" + root.path
    }
    onPlayingChanged: {
        if (!root.playing) {
            strip.source = ""
            box.frame = 0
        }
    }

    Rectangle {
        id: box
        property int frame: 0
        readonly property int frames: still.implicitHeight > 0 ? Math.max(1, Math.round(strip.implicitHeight / still.implicitHeight)) : 1

        anchors.centerIn: parent
        width: Math.round(Math.min(root.width, root.height * root.aspect))
        height: Math.round(Math.min(root.height, root.width / root.aspect))
        color: Theme.bgRecessed
        clip: true

        Image {
            id: still
            anchors.fill: parent
            asynchronous: true
            source: "image://library/still/" + root.path
        }
        Image {
            id: strip
            visible: status === Image.Ready
            width: parent.width
            height: parent.height * box.frames
            y: -box.frame * parent.height
            asynchronous: true
            cache: false
        }
        Timer {
            interval: root.frameMs
            repeat: true
            running: root.playing && strip.status === Image.Ready
            onTriggered: box.frame = (box.frame + 1) % box.frames
        }
        StudioIcon {
            anchors.centerIn: parent
            visible: still.status === Image.Error
            name: "image"
            size: 18
            iconColor: Theme.textMuted
        }
    }
}
