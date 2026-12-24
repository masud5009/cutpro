import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Dedicated Transition Inspector View
ColumnLayout {
    id: view
    required property var workspace
    readonly property var insp: view.workspace.inspector
    readonly property var presets: view.workspace.transitionPresets
    readonly property var controls: view.insp.transitionControls

    Layout.fillWidth: true
    spacing: Theme.sp8

    FileDialog {
        id: matteDialog
        title: "Select Luma Matte Image"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Grayscale Images (*.png *.jpg *.jpeg *.bmp)"]
        onAccepted: view.insp.loadTransitionMatteUrl(selectedFile)
    }

    FileDialog {
        id: importPresetDialog
        title: "Import Transition Preset (.cptran)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["CutPro Transition Preset (*.cptran)"]
        onAccepted: view.presets.importPresetUrl(selectedFile, true)
    }

    FileDialog {
        id: exportPresetDialog
        title: "Export Transition Preset (.cptran)"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "cptran"
        nameFilters: ["CutPro Transition Preset (*.cptran)"]
        onAccepted: {
            if (view.presets.exportSelectedToUrl(presetNameField.text, selectedFile))
                savePresetPopup.close()
        }
    }

    ColorDialog {
        id: tintDialog
        title: "Select Transition Tint"
        options: ColorDialog.NoAlphaChannel
        onAccepted: view.insp.transitionTintColor = selectedColor.toString()
    }

    Popup {
        id: savePresetPopup
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        width: 360
        padding: 16
        onOpened: {
            presetNameField.text = view.insp.transitionName
            presetNameField.selectAll()
            presetNameField.forceActiveFocus()
        }

        function saveToLibrary() {
            if (view.presets.saveSelectedAsPreset(presetNameField.text))
                savePresetPopup.close()
        }

        background: Rectangle {
            radius: Theme.radiusModal
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 12

            Text {
                Layout.fillWidth: true
                text: "Save as Custom Preset"
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeHeading
                font.weight: Font.DemiBold
            }

            StudioTextField {
                id: presetNameField
                Layout.fillWidth: true
                placeholderText: "Preset name"
                maximumLength: 80
                onAccepted: if (text.trim().length > 0) savePresetPopup.saveToLibrary()
            }

            Text {
                Layout.fillWidth: true
                text: "Saved presets appear under Effects, Transitions, Custom. Export a file to share it."
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                StudioButton {
                    text: "Export File..."
                    iconName: "export"
                    enabled: presetNameField.text.trim().length > 0
                    onClicked: exportPresetDialog.open()
                }
                Item { Layout.fillWidth: true }
                StudioButton {
                    text: "Cancel"
                    onClicked: savePresetPopup.close()
                }
                StudioButton {
                    primary: true
                    text: "Save"
                    enabled: presetNameField.text.trim().length > 0
                    onClicked: savePresetPopup.saveToLibrary()
                }
            }
        }
    }

    StudioSectionCard {
        title: "Transition"
        iconName: "transition"
        collapsible: false

        headerRight: [
            StudioButton {
                danger: true
                controlHeight: 22
                fontPixelSize: Theme.sizeMicro
                iconName: "trash"
                iconSize: 11
                text: "Remove"
                onClicked: view.insp.removeTransition()
            }
        ]

        Text {
            Layout.fillWidth: true
            text: view.insp.transitionName
            color: Theme.textPrimary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeTitle
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }

        StudioComboBox {
            Layout.fillWidth: true
            implicitHeight: 28
            model: view.workspace.timeline.builtInTransitions
            textRole: "name"
            valueRole: "id"
            currentIndex: Math.max(0, indexOfValue(view.insp.transitionTypeId))
            onActivated: function(idx) {
                void(idx)
                view.insp.transitionTypeId = currentValue
            }
        }

        StudioSlider {
            label: "Duration"
            value: view.insp.transitionDurationSeconds
            minVal: 0.10
            maxVal: Math.max(0.20, view.insp.transitionMaxDurationSeconds)
            defaultValue: 0.60
            decimals: 2
            suffix: " s"
            onEdited: function(v) { view.insp.transitionDurationSeconds = v }
            onDragStarted: view.insp.beginTransitionDrag()
            onDragEnded: view.insp.endTransitionDrag()
        }

        // Media Handle Status Banner
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: handleRow.implicitHeight + 12
            radius: Theme.radiusControl
            color: view.insp.transitionHasHandleWarning ? Theme.warningSubtle : Theme.successSubtle
            border.color: view.insp.transitionHasHandleWarning ? Theme.warning : "#166534"

            RowLayout {
                id: handleRow
                anchors.fill: parent
                anchors.margins: 6
                spacing: 6

                StudioIcon {
                    name: view.insp.transitionHasHandleWarning ? "warning" : "check"
                    size: 13
                    iconColor: view.insp.transitionHasHandleWarning ? Theme.warning : Theme.success
                }

                Text {
                    Layout.fillWidth: true
                    text: view.insp.transitionHandleStatusText
                    color: view.insp.transitionHasHandleWarning ? "#FDE68A" : "#86EFAC"
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    wrapMode: Text.WordWrap
                }
            }
        }

        ColumnLayout {
            visible: view.insp.transitionIsCrossClip
            Layout.fillWidth: true
            spacing: 4

            Text {
                text: "Cut Alignment"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
            }

            StudioSegmentedControl {
                Layout.fillWidth: true
                controlHeight: 26
                currentValue: view.insp.transitionAlignment
                items: [
                    { label: "End at Cut", value: 0 },
                    { label: "Center", value: 1 },
                    { label: "Start at Cut", value: 2 }
                ]
                onSelected: function(v) { view.insp.transitionAlignment = v }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Text {
                text: "Easing"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
                Layout.fillWidth: true
            }

            StudioComboBox {
                Layout.preferredWidth: 140
                implicitHeight: 26
                model: [
                    { name: "Linear", id: "Linear" },
                    { name: "Ease In", id: "EaseIn" },
                    { name: "Ease Out", id: "EaseOut" },
                    { name: "Ease In & Out", id: "EaseInOut" },
                    { name: "Bounce", id: "Bounce" }
                ]
                textRole: "name"
                valueRole: "id"
                currentIndex: Math.max(0, view.insp.transitionEasingNames.indexOf(view.insp.transitionEasing))
                onActivated: function(idx) {
                    void(idx)
                    view.insp.transitionEasing = currentValue
                }
            }
        }
    }

    StudioSectionCard {
        title: "Look"
        iconName: "sliders"

        // Luma matte image (custom_luma_wipe)
        ColumnLayout {
            visible: view.controls.lumaMatte === true
            Layout.fillWidth: true
            spacing: 6

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Rectangle {
                    Layout.preferredWidth: 64
                    Layout.preferredHeight: 36
                    radius: Theme.radiusBadge
                    color: Theme.bgRecessed
                    border.color: Theme.borderSubtle
                    border.width: 1

                    Image {
                        id: matteThumb
                        anchors.fill: parent
                        anchors.margins: 1
                        source: view.insp.transitionMatteUrl
                        sourceSize.width: 128
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                    }
                    StudioIcon {
                        anchors.centerIn: parent
                        visible: matteThumb.status !== Image.Ready
                        name: "mask"
                        size: 14
                        iconColor: Theme.textMuted
                    }
                }

                Text {
                    Layout.fillWidth: true
                    text: view.insp.transitionMatteName.length > 0
                          ? view.insp.transitionMatteName : "Linear gradient (no image)"
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    elide: Text.ElideMiddle
                }

                StudioIconButton {
                    visible: view.insp.transitionMatteName.length > 0
                    iconName: "close"
                    buttonSize: 20
                    iconSize: 11
                    tooltipText: "Remove matte image"
                    onClicked: view.insp.clearTransitionMatte()
                }
            }

            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                iconName: "folder"
                text: "Choose Luma Matte..."
                onClicked: matteDialog.open()
            }

            Text {
                visible: text.length > 0
                Layout.fillWidth: true
                text: view.insp.transitionMatteError.length > 0
                      ? view.insp.transitionMatteError
                      : (matteThumb.status === Image.Error
                         ? "Matte image is missing. A linear gradient is used instead." : "")
                color: Theme.warning
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                wrapMode: Text.WordWrap
            }
        }

        StudioSlider {
            visible: view.controls.softness === true
            label: "Edge Softness"
            value: view.insp.transitionSoftness * 100.0
            minVal: 0.0; maxVal: 50.0
            defaultValue: (view.controls.defaultSoftness ?? 0.06) * 100.0
            decimals: 0; suffix: "%"
            onEdited: function(v) { view.insp.transitionSoftness = v / 100.0 }
            onDragStarted: view.insp.beginTransitionDrag()
            onDragEnded: view.insp.endTransitionDrag()
        }

        StudioSlider {
            visible: (view.controls.blurLabel ?? "").length > 0
            label: view.controls.blurLabel ?? ""
            value: view.insp.transitionBlurRadius * 400.0
            minVal: 0.0; maxVal: 100.0
            defaultValue: (view.controls.defaultBlurRadius ?? 0.0) * 400.0
            decimals: 0; suffix: "%"
            onEdited: function(v) { view.insp.transitionBlurRadius = v / 400.0 }
            onDragStarted: view.insp.beginTransitionDrag()
            onDragEnded: view.insp.endTransitionDrag()
        }

        StudioSlider {
            visible: (view.controls.zoomLabel ?? "").length > 0
            label: view.controls.zoomLabel ?? ""
            value: view.insp.transitionZoomFactor
            minVal: 1.1; maxVal: 4.0
            defaultValue: view.controls.defaultZoomFactor ?? 1.6
            decimals: 2; suffix: "x"
            onEdited: function(v) { view.insp.transitionZoomFactor = v }
            onDragStarted: view.insp.beginTransitionDrag()
            onDragEnded: view.insp.endTransitionDrag()
        }

        ColumnLayout {
            visible: view.controls.direction === true
            Layout.fillWidth: true
            spacing: 4

            StudioSlider {
                label: "Direction / Angle"
                value: ((view.insp.transitionDirectionAngle % 360.0) + 360.0) % 360.0
                minVal: 0.0; maxVal: 359.0
                defaultValue: view.controls.defaultDirectionAngle ?? 0.0
                decimals: 0; suffix: " deg"
                onEdited: function(v) { view.insp.transitionDirectionAngle = v }
                onDragStarted: view.insp.beginTransitionDrag()
                onDragEnded: view.insp.endTransitionDrag()
            }

            StudioSegmentedControl {
                Layout.fillWidth: true
                controlHeight: 24
                currentValue: Math.round(((view.insp.transitionDirectionAngle % 360.0) + 360.0) % 360.0)
                items: [
                    { label: "Right", value: 0 },
                    { label: "Down", value: 90 },
                    { label: "Left", value: 180 },
                    { label: "Up", value: 270 }
                ]
                onSelected: function(v) {
                    view.insp.beginTransitionDrag()
                    view.insp.transitionDirectionAngle = v
                    view.insp.endTransitionDrag()
                }
            }
        }

        StudioToggle {
            visible: (view.controls.invertLabel ?? "").length > 0
            label: view.controls.invertLabel ?? ""
            checked: view.insp.transitionInvert
            onToggled: function(on) { view.insp.transitionInvert = on }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Rectangle {
                Layout.preferredWidth: 24
                Layout.preferredHeight: 24
                Layout.alignment: Qt.AlignVCenter
                radius: Theme.radiusBadge
                color: view.insp.transitionTintColor
                border.color: Theme.borderStrong
                border.width: 1

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        tintDialog.selectedColor = view.insp.transitionTintColor
                        tintDialog.open()
                    }
                }
            }

            StudioSlider {
                Layout.fillWidth: true
                label: "Color Tint"
                value: view.insp.transitionTintStrength * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 0.0
                decimals: 0; suffix: "%"
                onEdited: function(v) { view.insp.transitionTintStrength = v / 100.0 }
                onDragStarted: view.insp.beginTransitionDrag()
                onDragEnded: view.insp.endTransitionDrag()
            }
        }
    }

    StudioSectionCard {
        title: "Presets"
        iconName: "wand"

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                text: "Save as Custom Preset..."
                onClicked: savePresetPopup.open()
            }
            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                text: "Import .cptran..."
                onClicked: importPresetDialog.open()
            }
        }

        Text {
            visible: view.presets.statusText.length > 0
            Layout.fillWidth: true
            text: view.presets.statusText
            color: view.presets.statusIsError ? Theme.warning : Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            wrapMode: Text.WordWrap
        }
    }
}
