import QtQuick
import QtQuick.Layouts
import CutPro.App

// Picks which of the copied settings go to the selected clips.
StudioDialog {
    id: dlg
    required property var workspace
    readonly property var tools: dlg.workspace.clipTools
    readonly property int clipCount: dlg.workspace.timeline.selectedClipCount
    property int bits: 0

    title: "Paste Attributes"
    subtitle: "From \"" + dlg.tools.attributesFrom + "\" to " +
              (dlg.clipCount === 1 ? "the selected clip" : dlg.clipCount + " selected clips") +
              ". What is switched on overwrites the settings there."
    iconName: "copy"
    width: 420

    onAboutToShow: {
        var sum = 0
        var choices = dlg.tools.attributeChoices
        for (var i = 0; i < choices.length; ++i) {
            if (choices[i].isChanged) sum += Number(choices[i].bit)
        }
        dlg.bits = sum
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: 2
        Repeater {
            model: dlg.tools.attributeChoices
            delegate: Rectangle {
                id: row
                required property var modelData
                readonly property bool isOn: (dlg.bits & Number(row.modelData.bit)) !== 0

                Layout.fillWidth: true
                implicitHeight: 32
                radius: Theme.radiusControl
                color: rowHover.hovered ? Theme.bgHover : "transparent"
                HoverHandler { id: rowHover }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    spacing: 8
                    Text {
                        Layout.fillWidth: true
                        text: String(row.modelData.label)
                        color: row.isOn ? Theme.textPrimary : Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeBody
                    }
                    Text {
                        visible: !row.modelData.isChanged
                        text: "Not changed"
                        color: Theme.textMuted
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeMicro
                    }
                    StudioToggle {
                        checked: row.isOn
                        onToggled: dlg.bits ^= Number(row.modelData.bit)
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        Item { Layout.fillWidth: true }
        StudioButton {
            text: "Cancel"
            controlHeight: 30
            onClicked: dlg.close()
        }
        StudioButton {
            primary: true
            text: "Paste"
            iconName: "check"
            controlHeight: 30
            enabled: dlg.bits !== 0 && dlg.tools.canPasteAttributes
            onClicked: {
                if (dlg.tools.pasteAttributes(dlg.bits)) dlg.close()
            }
        }
    }
}
