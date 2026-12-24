import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Compact DaVinci/CapCut Studio Parameter Slider:
// - Thin 4px recessed rail + active accent fill + crisp 12px circular thumb
// - Double-click rail/thumb or value readout resets to `defaultValue`
// - Optional right-aligned SVG Keyframe Navigator (`chevron-left`, `keyframe`, `chevron-right`)
ColumnLayout {
    id: root
    required property string label
    required property double value
    required property double minVal
    required property double maxVal
    property double defaultValue: NaN
    property string suffix: ""
    property int decimals: 1
    property var inspectorRef: null
    property var keyframeGraphRef: null
    property int keyframeChannelId: -1
    property bool uniformScaleChannel: false

    // Optional mask-keyframe binding (`masksRef` + `maskChannelCode >= 0`)
    property var masksRef: null
    property int maskChannelCode: -1

    signal edited(double newValue)
    signal dragStarted()
    signal dragEnded()

    readonly property bool hasClipKf: root.inspectorRef !== null && root.keyframeChannelId >= 0
    readonly property bool hasMaskKf: root.masksRef !== null && root.maskChannelCode >= 0
    readonly property bool hasAnyKf: root.hasClipKf || root.hasMaskKf

    readonly property bool chanAnimated: {
        if (root.hasClipKf) {
            void(root.inspectorRef.stateRevision)
            return root.inspectorRef.isChannelAnimated(root.keyframeChannelId)
        }
        if (root.hasMaskKf) {
            void(root.masksRef.stateRevision)
            return root.masksRef.isMaskChannelAnimated(root.maskChannelCode)
        }
        return false
    }
    readonly property bool chanAtKf: {
        if (root.hasClipKf) {
            void(root.inspectorRef.stateRevision)
            return root.inspectorRef.isChannelAtKeyframe(root.keyframeChannelId)
        }
        if (root.hasMaskKf) {
            void(root.masksRef.stateRevision)
            return root.masksRef.isMaskChannelAtKeyframe(root.maskChannelCode)
        }
        return false
    }
    readonly property bool chanHasPrev: {
        if (root.hasClipKf) {
            void(root.inspectorRef.stateRevision)
            return root.inspectorRef.hasPrevChannelKeyframe(root.keyframeChannelId)
        }
        if (root.hasMaskKf) {
            void(root.masksRef.stateRevision)
            return root.masksRef.hasPrevMaskKeyframe(root.maskChannelCode)
        }
        return false
    }
    readonly property bool chanHasNext: {
        if (root.hasClipKf) {
            void(root.inspectorRef.stateRevision)
            return root.inspectorRef.hasNextChannelKeyframe(root.keyframeChannelId)
        }
        if (root.hasMaskKf) {
            void(root.masksRef.stateRevision)
            return root.masksRef.hasNextMaskKeyframe(root.maskChannelCode)
        }
        return false
    }

    function resetIfPossible() {
        if (!isNaN(root.defaultValue)) {
            var clamped = Math.max(root.minVal, Math.min(root.maxVal, root.defaultValue))
            root.edited(clamped)
        }
    }

    Layout.fillWidth: true
    spacing: 3

    RowLayout {
        Layout.fillWidth: true
        spacing: 4

        Text {
            text: root.label
            color: root.chanAnimated ? "#93C5FD" : Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeSection
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        // Right-aligned tabular monospace readout (double-click resets to default)
        Rectangle {
            radius: 3
            color: valMouse.containsMouse && !isNaN(root.defaultValue) ? Theme.bgHover : "transparent"
            implicitWidth: Math.max(44, valText.implicitWidth + 8)
            implicitHeight: 16

            Text {
                id: valText
                anchors.right: parent.right
                anchors.rightMargin: 3
                anchors.verticalCenter: parent.verticalCenter
                text: root.value.toFixed(root.decimals) + root.suffix
                color: Theme.textPrimary
                font.family: Theme.fontMono
                font.pixelSize: Theme.sizeSection
            }

            MouseArea {
                id: valMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: !isNaN(root.defaultValue) ? Qt.PointingHandCursor : Qt.ArrowCursor
                onDoubleClicked: function(mouse) {
                    void(mouse)
                    root.resetIfPossible()
                }
            }
        }

        // Crisp SVG Keyframe Navigator (`<` `diamond` `>`)
        RowLayout {
            visible: root.hasAnyKf
            spacing: 1

            StudioIconButton {
                iconName: "chevron-left"
                iconSize: 11
                buttonSize: 16
                enabled: root.chanHasPrev
                tooltipText: "Previous Keyframe"
                onClicked: {
                    if (root.hasClipKf) root.inspectorRef.seekPrevChannelKeyframe(root.keyframeChannelId)
                    else if (root.hasMaskKf) root.masksRef.seekPrevMaskKeyframe(root.maskChannelCode)
                }
            }

            Rectangle {
                width: 18
                height: 16
                radius: 3
                color: kfMouse.containsMouse ? Theme.bgHover : (root.chanAtKf ? Theme.warningSubtle : "transparent")
                border.width: root.chanAtKf ? 1 : 0
                border.color: Theme.warning

                StudioIcon {
                    anchors.centerIn: parent
                    name: "keyframe"
                    size: 11
                    filled: root.chanAtKf || root.chanAnimated
                    iconColor: root.chanAtKf ? Theme.warning : (root.chanAnimated ? Theme.accent : Theme.textMuted)
                }

                MouseArea {
                    id: kfMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        if (root.hasClipKf) {
                            if (mouse.button === Qt.RightButton && root.keyframeGraphRef !== null) {
                                root.keyframeGraphRef.focusChannel(root.keyframeChannelId, true)
                            } else {
                                if (root.uniformScaleChannel) {
                                    root.inspectorRef.toggleUniformScaleKeyframe()
                                } else {
                                    root.inspectorRef.toggleChannelKeyframe(root.keyframeChannelId)
                                }
                                if (root.keyframeGraphRef !== null) {
                                    root.keyframeGraphRef.activeChannelId = root.keyframeChannelId
                                }
                            }
                        } else if (root.hasMaskKf) {
                            root.masksRef.toggleMaskChannelKeyframe(root.maskChannelCode)
                        }
                    }
                }
            }

            StudioIconButton {
                iconName: "chevron-right"
                iconSize: 11
                buttonSize: 16
                enabled: root.chanHasNext
                tooltipText: "Next Keyframe"
                onClicked: {
                    if (root.hasClipKf) root.inspectorRef.seekNextChannelKeyframe(root.keyframeChannelId)
                    else if (root.hasMaskKf) root.masksRef.seekNextMaskKeyframe(root.maskChannelCode)
                }
            }
        }
    }

    Slider {
        id: control
        Layout.fillWidth: true
        implicitHeight: 16
        from: root.minVal
        to: root.maxVal
        value: root.value

        onPressedChanged: {
            if (pressed) root.dragStarted()
            else root.dragEnded()
        }
        onMoved: root.edited(value)

        background: Rectangle {
            x: control.leftPadding
            y: control.topPadding + control.availableHeight / 2 - height / 2
            implicitWidth: 120
            implicitHeight: 4
            width: control.availableWidth
            height: 4
            radius: 2
            color: Theme.bgRecessed
            border.color: Theme.borderSubtle
            border.width: 1

            Rectangle {
                width: control.visualPosition * parent.width
                height: parent.height
                radius: 2
                color: root.enabled ? Theme.accent : Theme.textMuted
            }
        }

        handle: Rectangle {
            x: control.leftPadding + control.visualPosition * (control.availableWidth - width)
            y: control.topPadding + control.availableHeight / 2 - height / 2
            implicitWidth: 12
            implicitHeight: 12
            radius: 6
            color: control.pressed ? "#FFFFFF" : (control.hovered ? "#F8FAFC" : "#DCE4F0")
            border.width: 1.5
            border.color: Theme.accent

            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.NoButton
            }
        }

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            propagateComposedEvents: true
            onPressed: function(mouse) { mouse.accepted = false }
            onDoubleClicked: function(mouse) {
                if (!isNaN(root.defaultValue)) {
                    mouse.accepted = true
                    root.resetIfPossible()
                } else {
                    mouse.accepted = false
                }
            }
        }
    }
}
