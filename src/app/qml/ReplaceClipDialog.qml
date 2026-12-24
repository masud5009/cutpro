import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Picks the media that takes the place of the selected clip.
StudioDialog {
    id: dlg
    required property var workspace
    readonly property var tools: dlg.workspace.clipTools

    property string chosenId: ""
    property double chosenSeconds: 0.0
    property bool slowDown: false
    readonly property bool isShort: dlg.chosenSeconds > 0 &&
                                    dlg.chosenSeconds - startSlider.value < dlg.tools.clipSeconds - 0.05

    title: "Replace Clip"
    subtitle: "\"" + dlg.tools.clipName + "\" keeps its place, effects, color, animation and speed."
    iconName: "replace"

    function clock(seconds) {
        var tenths = Math.round(seconds * 10)
        var rest = (tenths % 600) / 10
        return Math.floor(tenths / 600) + ":" + (rest < 10 ? "0" : "") + rest.toFixed(1)
    }

    onAboutToShow: {
        dlg.chosenId = ""
        dlg.chosenSeconds = 0.0
        dlg.slowDown = false
        startSlider.value = 0.0
    }

    FileDialog {
        id: fileDialog
        title: "Replace with a File"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Media Files (*.mp4 *.mov *.mkv *.avi *.webm *.m4v *.png *.jpg *.jpeg *.webp *.bmp *.wav *.mp3 *.m4a *.aac *.flac *.ogg)", "All Files (*)"]
        onAccepted: {
            if (dlg.tools.replaceWithFile(selectedFile, dlg.slowDown)) dlg.close()
        }
    }

    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 244
        radius: Theme.radiusCard
        color: Theme.bgRecessed
        border.color: Theme.borderSubtle
        border.width: 1

        Text {
            anchors.centerIn: parent
            visible: mediaList.count === 0
            text: "No fitting media in this project yet. Use From File."
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
        }

        ListView {
            id: mediaList
            anchors.fill: parent
            anchors.margins: 6
            clip: true
            spacing: 4
            model: dlg.tools.replacements
            ScrollBar.vertical: StudioScrollBar {}

            delegate: Rectangle {
                id: row
                required property var modelData
                readonly property bool isChosen: dlg.chosenId === String(row.modelData.id)

                width: mediaList.width - 10
                height: 44
                radius: Theme.radiusControl
                color: row.isChosen ? Theme.accentSubtle : (rowHover.hovered ? Theme.bgHover : Theme.bgElevated)
                border.width: 1
                border.color: row.isChosen ? Theme.accent : Theme.borderSubtle

                HoverHandler { id: rowHover }

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 4
                    anchors.rightMargin: 10
                    spacing: 10

                    Rectangle {
                        Layout.preferredWidth: 62
                        Layout.fillHeight: true
                        radius: 4
                        color: Theme.bgCanvas
                        clip: true
                        Image {
                            anchors.fill: parent
                            source: String(row.modelData.thumbnailUrl)
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                        }
                        StudioIcon {
                            anchors.centerIn: parent
                            visible: String(row.modelData.thumbnailUrl).length === 0
                            name: "media"
                            size: 14
                            iconColor: Theme.textMuted
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: String(row.modelData.name)
                        textFormat: Text.PlainText
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeBody
                        elide: Text.ElideMiddle
                    }
                    StudioBadge {
                        visible: Boolean(row.modelData.isCurrent)
                        text: "In use"
                    }
                    Text {
                        text: String(row.modelData.durationText)
                        color: Theme.textMuted
                        font.family: Theme.fontMono
                        font.pixelSize: Theme.sizeMicro
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        dlg.chosenId = String(row.modelData.id)
                        dlg.chosenSeconds = Number(row.modelData.seconds)
                        startSlider.value = 0.0
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        visible: dlg.chosenSeconds > 0
        spacing: 10
        Text {
            text: "Start at"
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
        }
        Slider {
            id: startSlider
            Layout.fillWidth: true
            implicitHeight: 18
            from: 0.0
            to: Math.max(0.1, dlg.chosenSeconds - 0.1)

            background: Rectangle {
                x: startSlider.leftPadding
                y: startSlider.topPadding + startSlider.availableHeight / 2 - 2
                width: startSlider.availableWidth
                height: 4
                radius: 2
                color: Theme.bgRecessed
                // The part that the clip will show
                Rectangle {
                    x: startSlider.visualPosition * parent.width
                    width: Math.min(parent.width - x,
                                    parent.width * dlg.tools.clipSeconds / Math.max(0.1, dlg.chosenSeconds))
                    height: parent.height
                    radius: 2
                    color: Theme.accent
                }
            }
            handle: Rectangle {
                x: startSlider.leftPadding + startSlider.visualPosition * (startSlider.availableWidth - width)
                y: startSlider.topPadding + startSlider.availableHeight / 2 - height / 2
                width: 12
                height: 12
                radius: 6
                color: "#FFFFFF"
                border.width: 1.5
                border.color: Theme.accent
            }
        }
        Text {
            Layout.preferredWidth: 48
            text: dlg.clock(startSlider.value)
            horizontalAlignment: Text.AlignRight
            color: Theme.textPrimary
            font.family: Theme.fontMono
            font.pixelSize: Theme.sizeSection
        }
    }

    RowLayout {
        Layout.fillWidth: true
        visible: dlg.isShort
        spacing: 10
        Text {
            Layout.fillWidth: true
            text: "This media is shorter than the clip, so the clip gets shorter too."
            color: Theme.warning
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            wrapMode: Text.WordWrap
        }
        StudioToggle {
            label: "Play slower instead"
            checked: dlg.slowDown
            onToggled: function(on) { dlg.slowDown = on }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        StudioButton {
            text: "From File..."
            iconName: "folder"
            controlHeight: 30
            onClicked: fileDialog.open()
        }
        Item { Layout.fillWidth: true }
        StudioButton {
            text: "Cancel"
            controlHeight: 30
            onClicked: dlg.close()
        }
        StudioButton {
            primary: true
            text: "Replace"
            iconName: "check"
            controlHeight: 30
            enabled: dlg.chosenId.length > 0
            onClicked: {
                if (dlg.tools.replaceWith(dlg.chosenId, startSlider.value, dlg.slowDown && dlg.isShort)) dlg.close()
            }
        }
    }
}
