import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Window in the middle of the app: icon, title, one line of explanation and the content below.
Popup {
    id: dlg
    property string title: ""
    property string subtitle: ""
    property string iconName: "sliders"
    default property alias content: body.data

    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    width: 520
    padding: 20

    Overlay.modal: Rectangle { color: "#A806080C" }

    background: Rectangle {
        radius: Theme.radiusModal
        color: Theme.bgPopup
        border.color: Theme.borderStrong
        border.width: 1
    }

    contentItem: ColumnLayout {
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Rectangle {
                implicitWidth: 32
                implicitHeight: 32
                radius: Theme.radiusControl
                color: Theme.accentSubtle
                border.color: Theme.accentBorder
                border.width: 1

                StudioIcon {
                    anchors.centerIn: parent
                    name: dlg.iconName
                    size: 16
                    iconColor: Theme.accent
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                Text {
                    Layout.fillWidth: true
                    text: dlg.title
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeHeading
                    font.weight: Font.DemiBold
                }
                Text {
                    Layout.fillWidth: true
                    visible: dlg.subtitle.length > 0
                    text: dlg.subtitle
                    textFormat: Text.PlainText
                    color: Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    wrapMode: Text.WordWrap
                }
            }
            StudioIconButton {
                Layout.alignment: Qt.AlignTop
                iconName: "close"
                buttonSize: 26
                iconSize: 14
                tooltipText: "Close"
                onClicked: dlg.close()
            }
        }

        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.divider }

        ColumnLayout {
            id: body
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 12
        }
    }
}
