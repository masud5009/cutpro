import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Recessed capsule segmented control (`items`: `[{ label: "Basic", value: 0, icon: "sliders" }, ...]`)
Rectangle {
    id: root
    required property var items
    property int currentValue: 0
    property int controlHeight: 28
    signal selected(int value)

    implicitHeight: root.controlHeight
    implicitWidth: segRow.implicitWidth + 6
    radius: Theme.radiusControl
    color: Theme.bgRecessed
    border.color: Theme.borderSubtle
    border.width: 1

    RowLayout {
        id: segRow
        anchors.fill: parent
        anchors.margins: 2
        spacing: 2

        Repeater {
            model: root.items
            delegate: Rectangle {
                id: segPill
                required property var modelData
                readonly property int itemVal: Number(modelData.value !== undefined ? modelData.value : 0)
                readonly property bool isCur: root.currentValue === itemVal
                readonly property string icName: String(modelData.icon || "")
                readonly property string lblText: String(modelData.label || "")
                readonly property string tipText: String(modelData.tip || "")

                Layout.fillWidth: true
                Layout.fillHeight: true
                implicitWidth: pillRow.implicitWidth + 14
                Accessible.role: Accessible.Button
                Accessible.name: segPill.lblText
                Accessible.onPressAction: if (root.enabled) root.selected(segPill.itemVal)
                radius: Theme.radiusBadge
                color: segPill.isCur
                       ? Theme.bgHover
                       : (segMouse.containsMouse ? "#171B24" : "transparent")
                border.width: segPill.isCur ? 1 : 0
                border.color: Theme.borderStrong

                RowLayout {
                    id: pillRow
                    anchors.centerIn: parent
                    spacing: 4

                    StudioIcon {
                        visible: segPill.icName.length > 0
                        name: segPill.icName
                        size: 13
                        iconColor: segPill.isCur ? Theme.accent : Theme.textSecondary
                    }

                    Text {
                        visible: segPill.lblText.length > 0
                        text: segPill.lblText
                        color: segPill.isCur ? Theme.textPrimary : Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeSection
                        font.weight: segPill.isCur ? Font.DemiBold : Font.Medium
                    }
                }

                MouseArea {
                    id: segMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        root.selected(segPill.itemVal)
                    }
                }

                ToolTip.visible: segMouse.containsMouse && segPill.tipText.length > 0
                ToolTip.delay: 350
                ToolTip.text: segPill.tipText
            }
        }
    }
}
