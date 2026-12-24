import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

Button {
    id: btn
    property string iconName: ""
    property int iconSize: 14
    property bool primary: false
    property bool danger: false
    property bool ghost: false
    property bool activeState: false
    property string tooltipText: ""
    property int controlHeight: 28
    property int fontPixelSize: Theme.sizeBody

    implicitHeight: btn.controlHeight
    implicitWidth: Math.max(btn.controlHeight, contentRow.implicitWidth + (btn.text.length > 0 ? 18 : 10))
    hoverEnabled: true

    ToolTip.visible: btn.hovered && btn.tooltipText.length > 0
    ToolTip.delay: 350
    ToolTip.text: btn.tooltipText

    readonly property bool isHighlighted: btn.checked || btn.activeState

    background: Rectangle {
        radius: Theme.radiusControl
        border.width: btn.ghost && !btn.hovered && !btn.isHighlighted ? 0 : 1
        border.color: {
            if (!btn.enabled) return Theme.divider
            if (btn.primary) return btn.hovered ? Theme.accentHover : Theme.accent
            if (btn.danger) return Theme.danger
            if (btn.isHighlighted) return Theme.accentBorder
            return btn.hovered ? Theme.borderStrong : Theme.borderSubtle
        }
        color: {
            if (!btn.enabled) return Theme.bgPanel
            if (btn.primary) {
                return btn.down ? Theme.accentPressed : (btn.hovered ? Theme.accentHover : Theme.accent)
            }
            if (btn.danger) {
                return btn.down ? "#B91C1C" : (btn.hovered ? "#451A1F" : Theme.dangerSubtle)
            }
            if (btn.isHighlighted) {
                return btn.hovered ? "#1E3258" : Theme.accentSubtle
            }
            if (btn.ghost) {
                return btn.down ? Theme.bgActive : (btn.hovered ? Theme.bgHover : "transparent")
            }
            return btn.down ? Theme.bgActive : (btn.hovered ? Theme.bgHover : Theme.bgElevated)
        }
    }

    contentItem: RowLayout {
        id: contentRow
        spacing: 5

        Item { Layout.fillWidth: true }

        StudioIcon {
            visible: btn.iconName.length > 0
            name: btn.iconName
            size: btn.iconSize
            iconColor: {
                if (!btn.enabled) return Theme.textMuted
                if (btn.primary) return Theme.textOnAccent
                if (btn.danger) return "#FCA5A5"
                if (btn.isHighlighted) return "#93C5FD"
                return btn.hovered ? Theme.textPrimary : Theme.textSecondary
            }
        }

        Text {
            visible: btn.text.length > 0
            text: btn.text
            font.family: Theme.fontUi
            font.pixelSize: btn.fontPixelSize
            font.weight: (btn.primary || btn.isHighlighted) ? Font.DemiBold : Font.Medium
            color: {
                if (!btn.enabled) return Theme.textMuted
                if (btn.primary) return Theme.textOnAccent
                if (btn.danger) return "#FCA5A5"
                if (btn.isHighlighted) return "#DBEAFE"
                return Theme.textPrimary
            }
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
        }

        Item { Layout.fillWidth: true }
    }
}
