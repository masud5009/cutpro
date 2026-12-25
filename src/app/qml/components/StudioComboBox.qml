import QtQuick
import QtQuick.Controls
import CutPro.App

ComboBox {
    id: box
    implicitHeight: 28
    implicitWidth: 124
    hoverEnabled: true
    Accessible.onPressAction: {
        if (box.popup.visible) box.popup.close()
        else box.popup.open()
    }

    font.family: Theme.fontUi
    font.pixelSize: Theme.sizeBody

    delegate: ItemDelegate {
        id: itemDel
        required property var model
        required property int index

        width: box.width
        height: 28
        highlighted: box.highlightedIndex === itemDel.index
        text: box.textRole.length > 0
              ? String(itemDel.model[box.textRole] !== undefined
                       ? itemDel.model[box.textRole]
                       : (itemDel.model.modelData ? itemDel.model.modelData[box.textRole] : ""))
              : String(itemDel.model.modelData !== undefined ? itemDel.model.modelData : itemDel.model)
        Accessible.onPressAction: {
            box.currentIndex = itemDel.index
            box.activated(itemDel.index)
            box.popup.close()
        }

        contentItem: Text {
            text: itemDel.text
            color: itemDel.highlighted ? Theme.textPrimary : Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
            leftPadding: 8
            rightPadding: 8
        }

        background: Rectangle {
            radius: 4
            color: itemDel.highlighted ? Theme.bgHover : "transparent"
        }
    }

    indicator: StudioIcon {
        x: box.width - width - 8
        y: box.topPadding + (box.availableHeight - height) / 2
        name: "chevron-down"
        size: 13
        iconColor: box.enabled ? Theme.textSecondary : Theme.textMuted
    }

    contentItem: Text {
        leftPadding: 9
        rightPadding: 24
        text: box.displayText
        font: box.font
        color: box.enabled ? Theme.textPrimary : Theme.textMuted
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    background: Rectangle {
        radius: Theme.radiusControl
        color: !box.enabled ? Theme.bgPanel : (box.hovered ? Theme.bgHover : Theme.bgElevated)
        border.width: 1
        border.color: box.popup.visible ? Theme.borderFocus : (box.hovered ? Theme.borderStrong : Theme.borderSubtle)
    }

    popup: Popup {
        y: box.height + 3
        width: Math.max(box.width, 150)
        implicitHeight: Math.min(260, contentItem.implicitHeight + 8)
        padding: 4

        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: box.popup.visible ? box.delegateModel : null
            currentIndex: box.highlightedIndex
            ScrollBar.vertical: StudioScrollBar {}
        }

        background: Rectangle {
            radius: Theme.radiusControl
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }
    }
}
