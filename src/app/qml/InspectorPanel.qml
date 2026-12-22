import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: panel
    required property var workspace

    color: "#11141B"
    border.color: "#222736"
    border.width: 1

    component PropSlider: ColumnLayout {
        id: rowRoot
        required property string label
        required property double value
        required property double minVal
        required property double maxVal
        property string suffix: ""
        property int decimals: 2
        signal edited(double newValue)

        Layout.fillWidth: true
        spacing: 2

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: rowRoot.label
                color: "#9CA3AF"
                font.pixelSize: 11
                Layout.fillWidth: true
            }
            Text {
                text: rowRoot.value.toFixed(rowRoot.decimals) + rowRoot.suffix
                color: "#E5E7EB"
                font.family: "Consolas"
                font.pixelSize: 11
            }
        }

        Slider {
            Layout.fillWidth: true
            implicitHeight: 18
            from: rowRoot.minVal
            to: rowRoot.maxVal
            value: rowRoot.value
            onMoved: rowRoot.edited(value)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: "Inspector"
                color: "#E5E7EB"
                font.pixelSize: 13
                font.weight: Font.DemiBold
                Layout.fillWidth: true
            }

            Button {
                visible: panel.workspace.inspector.hasSelection && panel.workspace.inspector.hasVideoControls
                text: "Reset"
                implicitHeight: 22
                implicitWidth: 50
                onClicked: panel.workspace.inspector.resetTransform()
                background: Rectangle {
                    radius: 4
                    color: parent.hovered ? "#272F42" : "#1C2130"
                    border.color: "#323B52"
                }
                contentItem: Text {
                    text: parent.text
                    color: "#D1D5DB"
                    font.pixelSize: 10
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !panel.workspace.inspector.hasSelection

            Text {
                anchors.centerIn: parent
                text: "Select a clip on the timeline\nto edit Transform, Crop & Audio"
                color: "#6B7280"
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
            }
        }

        Flickable {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: panel.workspace.inspector.hasSelection
            contentWidth: width
            contentHeight: inspectorCol.implicitHeight + 12
            clip: true

            ColumnLayout {
                id: inspectorCol
                width: parent.width
                spacing: 10

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 46
                    radius: 6
                    color: "#171B26"
                    border.color: "#272E40"

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 7
                        spacing: 2

                        Text {
                            Layout.fillWidth: true
                            text: panel.workspace.inspector.clipName
                            color: "#F3F4F6"
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                            elide: Text.ElideMiddle
                        }

                        Text {
                            Layout.fillWidth: true
                            text: panel.workspace.inspector.clipTimingText
                            color: "#9CA3AF"
                            font.pixelSize: 10
                            elide: Text.ElideRight
                        }
                    }
                }

                // Video Transform & Crop section
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    visible: panel.workspace.inspector.hasVideoControls

                    Text {
                        text: "TRANSFORM & COMPOSITING"
                        color: "#60A5FA"
                        font.pixelSize: 10
                        font.weight: Font.Bold
                    }

                    PropSlider {
                        label: "Opacity"
                        value: panel.workspace.inspector.opacity * 100.0
                        minVal: 0.0
                        maxVal: 100.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.opacity = v / 100.0 }
                    }

                    PropSlider {
                        label: "Scale"
                        value: panel.workspace.inspector.scale * 100.0
                        minVal: 10.0
                        maxVal: 300.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.scale = v / 100.0 }
                    }

                    PropSlider {
                        label: "Position X"
                        value: panel.workspace.inspector.posX
                        minVal: -1.5
                        maxVal: 1.5
                        onEdited: function(v) { panel.workspace.inspector.posX = v }
                    }

                    PropSlider {
                        label: "Position Y"
                        value: panel.workspace.inspector.posY
                        minVal: -1.5
                        maxVal: 1.5
                        onEdited: function(v) { panel.workspace.inspector.posY = v }
                    }

                    PropSlider {
                        label: "Rotation"
                        value: panel.workspace.inspector.rotationDegrees
                        minVal: -180.0
                        maxVal: 180.0
                        decimals: 1
                        suffix: "°"
                        onEdited: function(v) { panel.workspace.inspector.rotationDegrees = v }
                    }

                    Text {
                        text: "CROP"
                        color: "#60A5FA"
                        font.pixelSize: 10
                        font.weight: Font.Bold
                    }

                    PropSlider {
                        label: "Crop Left"
                        value: panel.workspace.inspector.cropLeft * 100.0
                        minVal: 0.0
                        maxVal: 80.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.cropLeft = v / 100.0 }
                    }

                    PropSlider {
                        label: "Crop Right"
                        value: panel.workspace.inspector.cropRight * 100.0
                        minVal: 0.0
                        maxVal: 80.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.cropRight = v / 100.0 }
                    }

                    PropSlider {
                        label: "Crop Top"
                        value: panel.workspace.inspector.cropTop * 100.0
                        minVal: 0.0
                        maxVal: 80.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.cropTop = v / 100.0 }
                    }

                    PropSlider {
                        label: "Crop Bottom"
                        value: panel.workspace.inspector.cropBottom * 100.0
                        minVal: 0.0
                        maxVal: 80.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.cropBottom = v / 100.0 }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    height: 1
                    color: "#242A3A"
                }

                // Audio Controls section
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: "AUDIO"
                            color: "#34D399"
                            font.pixelSize: 10
                            font.weight: Font.Bold
                            Layout.fillWidth: true
                        }

                        CheckBox {
                            id: clipMuteChk
                            checked: panel.workspace.inspector.clipMuted
                            onToggled: panel.workspace.inspector.clipMuted = checked
                            indicator: Rectangle {
                                implicitWidth: 14
                                implicitHeight: 14
                                y: parent.height / 2 - height / 2
                                radius: 3
                                color: clipMuteChk.checked ? "#EF4444" : "#1A1E29"
                                border.color: clipMuteChk.checked ? "#FCA5A5" : "#3B4256"
                            }
                            contentItem: Text {
                                leftPadding: clipMuteChk.indicator.width + 5
                                text: "Mute Clip"
                                color: "#D1D5DB"
                                font.pixelSize: 11
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    PropSlider {
                        label: "Volume (Gain)"
                        value: panel.workspace.inspector.gainDb
                        minVal: -48.0
                        maxVal: 12.0
                        decimals: 1
                        suffix: " dB"
                        onEdited: function(v) { panel.workspace.inspector.gainDb = v }
                    }

                    PropSlider {
                        label: "Pan (L/R)"
                        value: panel.workspace.inspector.pan
                        minVal: -1.0
                        maxVal: 1.0
                        decimals: 2
                        onEdited: function(v) { panel.workspace.inspector.pan = v }
                    }

                    PropSlider {
                        label: "Fade In"
                        value: panel.workspace.inspector.fadeInSeconds
                        minVal: 0.0
                        maxVal: 5.0
                        decimals: 2
                        suffix: " s"
                        onEdited: function(v) { panel.workspace.inspector.fadeInSeconds = v }
                    }

                    PropSlider {
                        label: "Fade Out"
                        value: panel.workspace.inspector.fadeOutSeconds
                        minVal: 0.0
                        maxVal: 5.0
                        decimals: 2
                        suffix: " s"
                        onEdited: function(v) { panel.workspace.inspector.fadeOutSeconds = v }
                    }
                }
            }
        }
    }
}
