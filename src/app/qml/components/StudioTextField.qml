import QtQuick
import QtQuick.Controls
import CutPro.App

TextField {
    id: field
    property bool mono: false

    implicitHeight: 28
    color: field.enabled ? Theme.textPrimary : Theme.textMuted
    placeholderTextColor: Theme.textMuted
    selectionColor: Theme.accent
    selectedTextColor: "#FFFFFF"
    selectByMouse: true
    font.family: field.mono ? Theme.fontMono : Theme.fontUi
    font.pixelSize: Theme.sizeBody
    leftPadding: 8
    rightPadding: 8
    topPadding: 3
    bottomPadding: 3

    background: Rectangle {
        radius: Theme.radiusControl
        color: field.enabled ? Theme.bgRecessed : Theme.bgPanel
        border.width: 1
        border.color: field.activeFocus ? Theme.borderFocus : Theme.borderSubtle
    }
}
