import QtQuick
import QtQuick.Controls
import CutPro.App

Button {
    id: ibtn
    required property string iconName
    property int iconSize: 15
    property int buttonSize: 28
    property bool activeState: false
    property bool subtle: true
    property bool iconFilled: false
    property color activeAccent: Theme.accent
    property color activeBg: Theme.accentSubtle
    property string tooltipText: ""

    implicitWidth: ibtn.buttonSize
    implicitHeight: ibtn.buttonSize
    hoverEnabled: true
    Accessible.name: ibtn.tooltipText.length > 0 ? ibtn.tooltipText : ibtn.iconName

    ToolTip.visible: ibtn.hovered && ibtn.tooltipText.length > 0
    ToolTip.delay: 320
    ToolTip.text: ibtn.tooltipText

    readonly property bool isOn: ibtn.checked || ibtn.activeState

    background: Rectangle {
        radius: Theme.radiusControl
        border.width: ibtn.isOn ? 1 : (ibtn.subtle ? 0 : 1)
        border.color: ibtn.isOn ? Qt.lighter(ibtn.activeAccent, 1.1) : Theme.borderSubtle
        color: {
            if (!ibtn.enabled) return "transparent"
            if (ibtn.isOn) return ibtn.activeBg
            if (ibtn.down) return Theme.bgActive
            if (ibtn.hovered) return Theme.bgHover
            return ibtn.subtle ? "transparent" : Theme.bgElevated
        }
    }

    contentItem: Item {
        StudioIcon {
            anchors.centerIn: parent
            name: ibtn.iconName
            size: ibtn.iconSize
            filled: ibtn.iconFilled
            iconColor: {
                if (!ibtn.enabled) return Theme.textMuted
                if (ibtn.isOn) return Qt.lighter(ibtn.activeAccent, 1.35)
                return ibtn.hovered ? Theme.textPrimary : Theme.textSecondary
            }
        }
    }
}
