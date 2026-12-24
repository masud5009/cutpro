import QtQuick
import QtQuick.Layouts
import CutPro.App

// A few colors to pick from and a field for any other one.
RowLayout {
    id: row
    required property string label
    required property string current
    signal picked(string hex)

    Layout.fillWidth: true
    spacing: 4

    Text {
        text: row.label
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        Layout.preferredWidth: 42
    }
    Repeater {
        model: ["#FFFFFF", "#000000", "#3B82F6", "#22C55E", "#F59E0B", "#EF4444"]
        delegate: Rectangle {
            id: swatch
            required property string modelData
            readonly property bool isCur: row.current === swatch.modelData
            implicitWidth: 16
            implicitHeight: 16
            radius: 8
            color: swatch.modelData
            border.width: swatch.isCur ? 2 : 1
            border.color: swatch.isCur ? Theme.accent : Theme.borderStrong
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: function(mouse) {
                    void(mouse)
                    row.picked(swatch.modelData)
                }
            }
        }
    }
    StudioTextField {
        Layout.fillWidth: true
        Layout.minimumWidth: 60
        mono: true
        text: row.current
        onEditingFinished: row.picked(text)
    }
}
