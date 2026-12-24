import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Shows and changes the keyboard shortcuts.
StudioDialog {
    id: dlg
    required property var workspace
    readonly property var shortcuts: dlg.workspace.shortcuts

    property string capturingId: ""
    property bool adding: false
    property string pendingKeys: ""
    property string pendingOwner: ""

    title: "Keyboard Shortcuts"
    subtitle: "Click a shortcut and press the new keys. Esc stops."
    iconName: "keyboard"
    width: 580
    height: Math.min(640, parent ? parent.height - 40 : 640)
    closePolicy: dlg.capturingId.length > 0 ? Popup.CloseOnPressOutside
                                            : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)

    function capture(id, add) {
        dlg.pendingKeys = ""
        dlg.pendingOwner = ""
        dlg.adding = add
        dlg.capturingId = id
        catcher.forceActiveFocus()
    }
    function stopCapture() {
        dlg.capturingId = ""
        dlg.pendingKeys = ""
        dlg.pendingOwner = ""
    }
    function finishCapture() {
        dlg.shortcuts.assign(dlg.capturingId, dlg.pendingKeys, dlg.adding)
        dlg.stopCapture()
    }
    function pressed(event) {
        if (dlg.capturingId.length === 0) return
        event.accepted = true
        if (event.key === Qt.Key_Escape) {
            dlg.stopCapture()
            return
        }
        var keys = dlg.shortcuts.keysFromPress(event.key, event.modifiers)
        if (keys.length === 0) return
        dlg.pendingKeys = keys
        dlg.pendingOwner = dlg.shortcuts.usedBy(keys, dlg.capturingId)
        if (dlg.pendingOwner.length === 0) dlg.finishCapture()
    }

    onAboutToShow: {
        dlg.stopCapture()
        search.text = ""
    }
    onClosed: dlg.stopCapture()

    Item {
        id: catcher
        Layout.preferredHeight: 0
        Keys.onPressed: function(event) { dlg.pressed(event) }
    }

    StudioTextField {
        id: search
        Layout.fillWidth: true
        placeholderText: "Search actions or keys..."
        onTextChanged: dlg.stopCapture()
    }

    ListView {
        id: list
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        model: {
            void(dlg.shortcuts.labels) // Updates with every change
            return dlg.shortcuts.rows(search.text)
        }
        property double keptY: 0
        onMovementEnded: keptY = contentY
        onModelChanged: contentY = Math.min(keptY, Math.max(0, contentHeight - height))
        ScrollBar.vertical: StudioScrollBar {}

        Text {
            anchors.centerIn: parent
            visible: list.count === 0
            text: "Nothing found"
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
        }

        delegate: Item {
            id: row
            required property var modelData
            readonly property bool isHeader: Boolean(row.modelData.header)
            readonly property string actionId: row.isHeader ? "" : String(row.modelData.id)
            readonly property bool isCapturing: !row.isHeader && dlg.capturingId === row.actionId

            width: list.width - 10
            height: row.isHeader ? 32 : 30

            Text {
                visible: row.isHeader
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 5
                text: String(row.modelData.title).toUpperCase()
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                font.weight: Font.Bold
                font.letterSpacing: 0.7
            }

            Rectangle {
                anchors.fill: parent
                visible: !row.isHeader
                radius: Theme.radiusControl
                color: row.isCapturing ? Theme.accentSubtle : (rowHover.hovered ? Theme.bgHover : "transparent")
                HoverHandler { id: rowHover }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 4
                    spacing: 5
                    Text {
                        Layout.fillWidth: true
                        text: String(row.modelData.title)
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeBody
                        elide: Text.ElideRight
                    }
                    Text {
                        visible: row.isCapturing
                        text: "Press the keys..."
                        color: Theme.accent
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeSection
                    }
                    StudioIconButton {
                        visible: rowHover.hovered && Boolean(row.modelData.isChanged)
                        iconName: "reset"
                        buttonSize: 22
                        iconSize: 11
                        tooltipText: "Back to the original keys"
                        onClicked: dlg.shortcuts.reset(row.actionId)
                    }
                    Repeater {
                        model: row.isHeader || row.isCapturing ? [] : row.modelData.keys
                        delegate: Rectangle {
                            id: chip
                            required property string modelData
                            implicitWidth: chipRow.implicitWidth + 12
                            implicitHeight: 22
                            radius: Theme.radiusBadge
                            color: Theme.bgElevated
                            border.width: 1
                            border.color: row.modelData.isChanged ? Theme.accentBorder : Theme.borderStrong
                            HoverHandler { id: chipHover }
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: function(mouse) {
                                    void(mouse)
                                    dlg.capture(row.actionId, false)
                                }
                            }
                            Row {
                                id: chipRow
                                anchors.centerIn: parent
                                spacing: 4
                                Text {
                                    text: chip.modelData
                                    color: Theme.textPrimary
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeSection
                                }
                                Item {
                                    width: 12
                                    height: 14
                                    visible: chipHover.hovered
                                    StudioIcon {
                                        anchors.centerIn: parent
                                        name: "close"
                                        size: 9
                                        iconColor: Theme.textSecondary
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: function(mouse) {
                                            void(mouse)
                                            dlg.shortcuts.removeKeys(row.actionId, chip.modelData)
                                        }
                                    }
                                }
                            }
                        }
                    }
                    StudioIconButton {
                        visible: !row.isCapturing
                        iconName: "plus"
                        buttonSize: 22
                        iconSize: 11
                        tooltipText: "Add a shortcut"
                        onClicked: dlg.capture(row.actionId, true)
                    }
                    StudioIconButton {
                        visible: row.isCapturing
                        iconName: "close"
                        buttonSize: 22
                        iconSize: 11
                        tooltipText: "Stop"
                        onClicked: dlg.stopCapture()
                    }
                }
            }
        }
    }

    Rectangle {
        Layout.fillWidth: true
        visible: dlg.pendingOwner.length > 0
        implicitHeight: 40
        radius: Theme.radiusControl
        color: Theme.warningSubtle
        border.color: Theme.warning
        border.width: 1
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 6
            spacing: 8
            Text {
                Layout.fillWidth: true
                text: dlg.pendingKeys + " is used by \"" + dlg.pendingOwner + "\". Use it here instead?"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                elide: Text.ElideRight
            }
            StudioButton {
                controlHeight: 26
                text: "Keep"
                onClicked: dlg.stopCapture()
            }
            StudioButton {
                controlHeight: 26
                primary: true
                text: "Use Here"
                onClicked: dlg.finishCapture()
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        StudioButton {
            text: "Reset All"
            iconName: "reset"
            controlHeight: 30
            enabled: dlg.shortcuts.changedCount > 0
            onClicked: dlg.shortcuts.resetAll()
        }
        Item { Layout.fillWidth: true }
        StudioButton {
            primary: true
            text: "Done"
            controlHeight: 30
            onClicked: dlg.close()
        }
    }
}
