import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Match Color card in the Inspector Color tab:
// - Picks a reference clip on the timeline at a chosen time, or a still picture
// - Shows Reference and Current Clip side by side before applying
// - Strength (0-100%), Protect skin tones, Keep/Replace LUT, HSL and sharpen, multi-clip undo
StudioSectionCard {
    id: card
    required property var workspace
    readonly property var match: card.workspace.colorMatch

    title: "Match Color"
    iconName: "side-by-side"

    headerRight: [
        StudioIconButton {
            visible: card.match.comparing
            iconName: "close"
            buttonSize: 22
            iconSize: 13
            tooltipText: "Close Match Color"
            onClicked: card.match.cancel()
        }
    ]

    FileDialog {
        id: refPictureDialog
        title: "Choose Reference Picture"
        fileMode: FileDialog.OpenFile
        nameFilters: [
            "Image Files (*.png *.jpg *.jpeg *.webp *.bmp)",
            "All Files (*)"
        ]
        onAccepted: card.match.chooseReferencePictureUrl(selectedFile)
    }

    // Compact entry button when not comparing
    StudioButton {
        Layout.fillWidth: true
        visible: !card.match.comparing
        iconName: "side-by-side"
        text: "Match Color..."
        enabled: card.match.canMatch
        tooltipText: "Match the selected clip(s) to another clip or still picture"
        onClicked: card.match.startMatching()
    }

    // Active comparison & configuration panel
    ColumnLayout {
        Layout.fillWidth: true
        visible: card.match.comparing
        spacing: 7

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Text {
                text: "Target"
                color: Theme.textMuted
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                font.weight: Font.Bold
            }

            Text {
                Layout.fillWidth: true
                text: card.match.targetSummaryText
                textFormat: Text.PlainText
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                elide: Text.ElideMiddle
                horizontalAlignment: Text.AlignRight
            }
        }

        // Notice when one or more selected clips already have a color grade that will change
        Rectangle {
            Layout.fillWidth: true
            visible: card.match.gradeOverwriteNotice.length > 0
            implicitHeight: noticeRow.implicitHeight + 12
            radius: Theme.radiusControl
            color: card.match.gradedTargetClipCount > 0 ? Theme.warningSubtle : Theme.bgRecessed
            border.width: 1
            border.color: card.match.gradedTargetClipCount > 0 ? Theme.warning : Theme.borderSubtle

            RowLayout {
                id: noticeRow
                anchors.fill: parent
                anchors.margins: 6
                spacing: 6

                StudioIcon {
                    Layout.alignment: Qt.AlignTop
                    name: card.match.gradedTargetClipCount > 0 ? "warning" : "eye"
                    size: 13
                    iconColor: card.match.gradedTargetClipCount > 0 ? Theme.warning : Theme.textSecondary
                }

                Text {
                    Layout.fillWidth: true
                    text: card.match.gradeOverwriteNotice
                    textFormat: Text.PlainText
                    color: card.match.gradedTargetClipCount > 0 ? "#FDE68A" : Theme.textSecondary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    wrapMode: Text.WordWrap
                }
            }
        }

        StudioSegmentedControl {
            Layout.fillWidth: true
            controlHeight: 24
            currentValue: card.match.referenceMode
            items: [
                { label: "Timeline Clip", value: 0 },
                { label: "Still Picture", value: 1 }
            ]
            onSelected: function(v) { card.match.referenceMode = v }
        }

        // Reference Mode 0: Another clip on the timeline at a chosen time
        ColumnLayout {
            Layout.fillWidth: true
            visible: card.match.referenceMode === 0
            spacing: 6

            Text {
                Layout.fillWidth: true
                visible: card.match.referenceClips.length === 0
                text: "No other visual clip on this timeline. Add another clip or pick a still picture."
                color: Theme.textMuted
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                wrapMode: Text.WordWrap
            }

            StudioComboBox {
                id: refClipCombo
                Layout.fillWidth: true
                visible: card.match.referenceClips.length > 0
                textRole: "label"
                model: card.match.referenceClips

                function syncIndex() {
                    var list = card.match.referenceClips
                    var target = card.match.referenceClipId
                    for (var i = 0; i < list.length; ++i) {
                        if (String(list[i].id) === target) {
                            currentIndex = i
                            return
                        }
                    }
                    currentIndex = list.length > 0 ? 0 : -1
                }

                Component.onCompleted: syncIndex()
                Connections {
                    target: card.match
                    function onStateChanged() { refClipCombo.syncIndex() }
                }

                onActivated: function(idx) {
                    var list = card.match.referenceClips
                    if (idx >= 0 && idx < list.length) {
                        card.match.selectReferenceClip(String(list[idx].id))
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                visible: card.match.referenceClips.length > 0 && card.match.referenceDurationSeconds > 0.0
                spacing: 6

                StudioSlider {
                    Layout.fillWidth: true
                    label: "Reference Time"
                    value: card.match.referenceTimeSeconds
                    minVal: 0.0
                    maxVal: Math.max(0.05, card.match.referenceDurationSeconds)
                    decimals: 1
                    suffix: " s"
                    onEdited: function(v) { card.match.referenceTimeSeconds = v }
                }

                StudioIconButton {
                    visible: card.match.canUsePlayheadTime
                    Layout.alignment: Qt.AlignBottom
                    iconName: "target"
                    buttonSize: 22
                    iconSize: 12
                    tooltipText: "Use Playhead Time"
                    onClicked: card.match.usePlayheadForReferenceTime()
                }
            }
        }

        // Reference Mode 1: Still Picture (from project or file)
        ColumnLayout {
            Layout.fillWidth: true
            visible: card.match.referenceMode === 1
            spacing: 6

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                StudioComboBox {
                    id: projPicCombo
                    Layout.fillWidth: true
                    visible: card.match.projectPictures.length > 0
                    textRole: "name"
                    model: card.match.projectPictures

                    function syncPicIndex() {
                        var list = card.match.projectPictures
                        var target = card.match.referencePictureAssetId
                        for (var i = 0; i < list.length; ++i) {
                            if (String(list[i].id) === target) {
                                currentIndex = i
                                return
                            }
                        }
                        currentIndex = -1
                    }

                    Component.onCompleted: syncPicIndex()
                    Connections {
                        target: card.match
                        function onStateChanged() { projPicCombo.syncPicIndex() }
                    }

                    onActivated: function(idx) {
                        var list = card.match.projectPictures
                        if (idx >= 0 && idx < list.length) {
                            card.match.selectProjectPicture(String(list[idx].id))
                        }
                    }
                }

                StudioButton {
                    Layout.fillWidth: card.match.projectPictures.length === 0
                    iconName: "folder"
                    controlHeight: 28
                    text: card.match.projectPictures.length > 0 ? "Browse..." : "Choose Picture..."
                    onClicked: refPictureDialog.open()
                }
            }

            Text {
                Layout.fillWidth: true
                visible: card.match.referencePictureAssetId.length === 0 &&
                         card.match.referenceName.length > 0
                text: "File: " + card.match.referenceName
                textFormat: Text.PlainText
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                elide: Text.ElideMiddle
            }
        }

        // Side-by-Side Preview (Reference | Current Clip) before applying
        ColumnLayout {
            Layout.fillWidth: true
            visible: card.match.referencePreviewUrl.length > 0 || card.match.busy
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Text {
                    Layout.fillWidth: true
                    text: "SIDE-BY-SIDE PREVIEW"
                    color: Theme.textMuted
                    font.family: Theme.fontUi
                    font.pixelSize: 9
                    font.weight: Font.Bold
                    font.letterSpacing: 0.7
                }

                StudioButton {
                    visible: card.match.readyToApply
                    controlHeight: 20
                    fontPixelSize: Theme.sizeMicro
                    ghost: true
                    activeState: card.match.showOriginalInPreview
                    iconName: card.match.showOriginalInPreview ? "eye-off" : "eye"
                    iconSize: 11
                    text: card.match.showOriginalInPreview ? "Showing Before" : "Show Before"
                    tooltipText: "Toggle between original clip and matched result"
                    onClicked: card.match.showOriginalInPreview = !card.match.showOriginalInPreview
                }
            }

            RowLayout {
                id: sideBySideRow
                Layout.fillWidth: true
                spacing: 6
                readonly property int paneWidth: Math.max(48, Math.floor((width - spacing) * 0.5))
                readonly property int paneHeight: Math.max(32, Math.round(paneWidth * 9 / 16))

                // Left: Reference
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: sideBySideRow.paneHeight
                    radius: Theme.radiusControl
                    color: Theme.bgCanvas
                    border.width: 1
                    border.color: Theme.borderSubtle
                    clip: true

                    Image {
                        anchors.fill: parent
                        source: card.match.referencePreviewUrl
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        cache: false
                    }

                    Rectangle {
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.margins: 4
                        radius: Theme.radiusBadge
                        color: "#D80E1117"
                        implicitWidth: refBadgeTxt.implicitWidth + 8
                        implicitHeight: 16

                        Text {
                            id: refBadgeTxt
                            anchors.centerIn: parent
                            text: "REF"
                            color: Theme.accent
                            font.family: Theme.fontUi
                            font.pixelSize: 9
                            font.weight: Font.Bold
                        }
                    }
                }

                // Right: Current Clip (Matched or Before)
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: sideBySideRow.paneHeight
                    radius: Theme.radiusControl
                    color: Theme.bgCanvas
                    border.width: 1
                    border.color: card.match.showOriginalInPreview ? Theme.borderStrong : Theme.teal
                    clip: true

                    Image {
                        anchors.fill: parent
                        source: card.match.currentPreviewUrl
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        cache: false
                    }

                    Rectangle {
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.margins: 4
                        radius: Theme.radiusBadge
                        color: "#D80E1117"
                        implicitWidth: curBadgeTxt.implicitWidth + 8
                        implicitHeight: 16

                        Text {
                            id: curBadgeTxt
                            anchors.centerIn: parent
                            text: card.match.showOriginalInPreview ? "BEFORE" : "MATCHED"
                            color: card.match.showOriginalInPreview ? Theme.textSecondary : Theme.teal
                            font.family: Theme.fontUi
                            font.pixelSize: 9
                            font.weight: Font.Bold
                        }
                    }
                }
            }
        }

        // Background progress & cancel while decoding/sampling frames
        RowLayout {
            Layout.fillWidth: true
            visible: card.match.busy
            spacing: 6

            ProgressBar {
                Layout.fillWidth: true
                from: 0.0
                to: 1.0
                value: card.match.progress
            }

            StudioButton {
                controlHeight: 22
                fontPixelSize: Theme.sizeMicro
                danger: true
                iconName: "close"
                iconSize: 11
                text: "Stop"
                onClicked: card.match.cancel()
            }
        }

        StudioSlider {
            label: "Strength"
            value: card.match.strength * 100.0
            minVal: 0.0
            maxVal: 100.0
            defaultValue: 100.0
            decimals: 0
            suffix: "%"
            enabled: !card.match.busy
            onEdited: function(v) { card.match.strength = v / 100.0 }
        }

        StudioToggle {
            Layout.fillWidth: true
            label: "Protect skin tones"
            checked: card.match.protectSkinTones
            enabled: !card.match.busy
            onToggled: function(on) { card.match.protectSkinTones = on }
        }

        StudioToggle {
            Layout.fillWidth: true
            label: "Keep LUT, HSL and sharpen"
            checked: card.match.keepExistingExtras
            enabled: !card.match.busy
            onToggled: function(on) { card.match.keepExistingExtras = on }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            StudioButton {
                Layout.fillWidth: true
                controlHeight: 28
                text: "Cancel"
                onClicked: card.match.cancel()
            }

            StudioButton {
                Layout.fillWidth: true
                controlHeight: 28
                primary: true
                iconName: "check"
                text: card.match.targetClipCount > 1
                      ? ("Apply (" + card.match.targetClipCount + ")")
                      : "Apply"
                enabled: card.match.readyToApply
                onClicked: card.match.apply()
            }
        }
    }

    Text {
        Layout.fillWidth: true
        visible: card.match.statusText.length > 0
        text: card.match.statusText
        textFormat: Text.PlainText
        color: card.match.statusIsError ? Theme.warning : Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeMicro
        wrapMode: Text.WordWrap
    }
}
