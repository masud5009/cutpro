import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// Inspector "FX" Tab: 1-Click Filter, Chroma Key + Eyedropper, AI Cutout, Stabilization & Scene Split
ColumnLayout {
    id: tab
    required property var workspace
    readonly property var insp: tab.workspace.inspector
    readonly property var vfx: tab.workspace.vfx
    readonly property var bgRem: tab.workspace.bgRemoval

    Layout.fillWidth: true
    spacing: Theme.sp8

    FileDialog {
        id: onnxModelDialog
        title: "Select Permissive ONNX Matting Model (.onnx)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["ONNX Matting Models (*.onnx)", "All Files (*)"]
        onAccepted: tab.bgRem.setCustomModelFileUrl(selectedFile)
    }

    ColorDialog {
        id: chromaKeyColorDialog
        title: "Select Chroma Key Screen Color"
        options: ColorDialog.NoAlphaChannel
        onAccepted: tab.insp.chromaKeyColor = selectedColor.toString()
    }

    // 0. Stackable Procedural GPU Video FX (`cutpro.video_fx`)
    StudioSectionCard {
        visible: tab.vfx.hasSelectedVisualClip
        title: "Video FX Stack"
        iconName: "effects"
        collapsible: true

        headerRight: [
            StudioBadge {
                visible: tab.vfx.activeClipVideoFxCount > 0
                mono: true
                text: String(tab.vfx.activeClipVideoFxCount)
                pillColor: Theme.accentSubtle
                pillBorder: Theme.accentBorder
                labelColor: "#DBEAFE"
            }
        ]

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            StudioComboBox {
                id: quickAddFxCombo
                Layout.fillWidth: true
                implicitHeight: 26
                displayText: "Add GPU Video FX..."
                model: tab.vfx.queryVideoFx("All", "")
                textRole: "name"
                valueRole: "id"
                onActivated: function(idx) {
                    void(idx)
                    if (String(currentValue).length > 0) {
                        tab.vfx.addVideoFx(String(currentValue))
                    }
                }
            }
        }

        Text {
            visible: tab.vfx.activeClipVideoFxCount === 0
            Layout.fillWidth: true
            text: "No procedural Video FX applied. Pick an effect above or browse visual cards under Effects -> Video FX."
            color: Theme.textMuted
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            wrapMode: Text.WordWrap
        }

        Repeater {
            model: tab.vfx.activeClipVideoFxStack

            delegate: StudioSectionCard {
                id: fxRowCard
                required property var modelData
                readonly property string instId: String(modelData.instanceId)

                title: "#" + (Number(modelData.stackIndex) + 1) + "  " + String(modelData.name)
                iconName: "effects"
                collapsible: true
                expanded: true

                headerRight: [
                    StudioToggle {
                        checked: Boolean(fxRowCard.modelData.enabled)
                        onToggled: function(on) {
                            tab.vfx.setVideoFxEnabled(fxRowCard.instId, on)
                        }
                    },
                    StudioIconButton {
                        iconName: "chevron-up"
                        buttonSize: 20
                        iconSize: 11
                        enabled: Boolean(fxRowCard.modelData.canMoveUp)
                        tooltipText: "Move FX Up in Stack"
                        onClicked: tab.vfx.moveVideoFxUp(fxRowCard.instId)
                    },
                    StudioIconButton {
                        iconName: "chevron-down"
                        buttonSize: 20
                        iconSize: 11
                        enabled: Boolean(fxRowCard.modelData.canMoveDown)
                        tooltipText: "Move FX Down in Stack"
                        onClicked: tab.vfx.moveVideoFxDown(fxRowCard.instId)
                    },
                    StudioIconButton {
                        iconName: "reset"
                        buttonSize: 20
                        iconSize: 11
                        tooltipText: "Reset FX Defaults"
                        onClicked: tab.vfx.resetVideoFx(fxRowCard.instId)
                    },
                    StudioIconButton {
                        iconName: "close"
                        buttonSize: 20
                        iconSize: 11
                        tooltipText: "Remove FX from Stack"
                        onClicked: tab.vfx.removeVideoFx(fxRowCard.instId)
                    }
                ]

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 8
                    rowSpacing: 6
                    opacity: Boolean(fxRowCard.modelData.enabled) ? 1.0 : 0.48

                    StudioSlider {
                        label: "Intensity"
                        value: Number(fxRowCard.modelData.intensity) * 100.0
                        minVal: 0.0
                        maxVal: 100.0
                        defaultValue: Number(fxRowCard.modelData.defaultIntensity) * 100.0
                        decimals: 0
                        suffix: "%"
                        onDragStarted: tab.vfx.beginVideoFxDrag()
                        onDragEnded: tab.vfx.endVideoFxDrag()
                        onEdited: function(v) {
                            tab.vfx.setVideoFxIntensity(fxRowCard.instId, v / 100.0)
                        }
                    }

                    StudioSlider {
                        label: "Speed"
                        value: Number(fxRowCard.modelData.speed)
                        minVal: 0.0
                        maxVal: 3.0
                        defaultValue: Number(fxRowCard.modelData.defaultSpeed)
                        decimals: 2
                        suffix: "x"
                        onDragStarted: tab.vfx.beginVideoFxDrag()
                        onDragEnded: tab.vfx.endVideoFxDrag()
                        onEdited: function(v) {
                            tab.vfx.setVideoFxSpeed(fxRowCard.instId, v)
                        }
                    }

                    StudioSlider {
                        label: String(fxRowCard.modelData.paramALabel)
                        value: Number(fxRowCard.modelData.paramA) * 100.0
                        minVal: 0.0
                        maxVal: 100.0
                        defaultValue: Number(fxRowCard.modelData.defaultParamA) * 100.0
                        decimals: 0
                        suffix: "%"
                        onDragStarted: tab.vfx.beginVideoFxDrag()
                        onDragEnded: tab.vfx.endVideoFxDrag()
                        onEdited: function(v) {
                            tab.vfx.setVideoFxParamA(fxRowCard.instId, v / 100.0)
                        }
                    }

                    StudioSlider {
                        label: String(fxRowCard.modelData.paramBLabel)
                        value: Number(fxRowCard.modelData.paramB) * 100.0
                        minVal: 0.0
                        maxVal: 100.0
                        defaultValue: Number(fxRowCard.modelData.defaultParamB) * 100.0
                        decimals: 0
                        suffix: "%"
                        onDragStarted: tab.vfx.beginVideoFxDrag()
                        onDragEnded: tab.vfx.endVideoFxDrag()
                        onEdited: function(v) {
                            tab.vfx.setVideoFxParamB(fxRowCard.instId, v / 100.0)
                        }
                    }
                }
            }
        }
    }

    // 1. 1-Click Visual Filter
    StudioSectionCard {
        visible: tab.insp.hasVideoControls
        title: "Visual Filter"
        iconName: "effects"
        collapsible: false

        headerRight: [
            StudioToggle {
                visible: tab.insp.hasActiveFilter
                checked: tab.insp.filterEnabled
                onToggled: function(on) { tab.insp.filterEnabled = on }
            },
            StudioIconButton {
                visible: tab.insp.hasActiveFilter
                iconName: "close"
                buttonSize: 20
                iconSize: 11
                tooltipText: "Remove Filter"
                onClicked: tab.insp.clearFilter()
            }
        ]

        StudioComboBox {
            Layout.fillWidth: true
            implicitHeight: 26
            model: {
                var out = [{ "id": "", "name": "None (Original)" }]
                var src = tab.workspace.timeline.builtInFilterPresets
                for (var i = 0; i < src.length; ++i) out.push(src[i])
                return out
            }
            textRole: "name"
            valueRole: "id"
            currentIndex: Math.max(0, indexOfValue(tab.insp.activeFilterId))
            onActivated: function(idx) {
                void(idx)
                tab.insp.activeFilterId = currentValue
            }
        }

        StudioSlider {
            visible: tab.insp.hasActiveFilter
            label: "Intensity"
            value: tab.insp.filterIntensity * 100.0
            minVal: 0.0; maxVal: 100.0; defaultValue: 100.0
            decimals: 0; suffix: "%"
            onEdited: function(v) { tab.insp.filterIntensity = v / 100.0 }
        }
    }

    // 2. Chroma Key (Green / Blue Screen) + Viewport Pipette
    StudioSectionCard {
        visible: tab.insp.canApplyChromaKey
        title: "Chroma Key"
        iconName: "pipette"

        headerRight: [
            StudioToggle {
                checked: tab.insp.chromaKeyEnabled
                onToggled: function(on) { tab.insp.chromaKeyEnabled = on }
            },
            StudioIconButton {
                visible: tab.insp.chromaKeyEnabled
                iconName: "reset"
                buttonSize: 20
                iconSize: 11
                tooltipText: "Reset Chroma Key"
                onClicked: tab.insp.resetChromaKey()
            }
        ]

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Rectangle {
                width: 26
                height: 26
                radius: Theme.radiusControl
                color: tab.insp.chromaKeyColor
                border.color: Theme.borderStrong
                border.width: 1

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        void(mouse)
                        chromaKeyColorDialog.selectedColor = tab.insp.chromaKeyColor
                        chromaKeyColorDialog.open()
                    }
                }
            }

            Text {
                text: tab.insp.chromaKeyColor
                color: Theme.textSecondary
                font.family: Theme.fontMono
                font.pixelSize: Theme.sizeSection
            }

            StudioButton {
                Layout.fillWidth: true
                controlHeight: 26
                fontPixelSize: Theme.sizeSection
                iconName: "pipette"
                iconSize: 13
                activeState: tab.vfx.eyedropperActive
                text: tab.vfx.eyedropperActive ? "Sampling..." : "Pick Screen"
                tooltipText: "Click green or blue screen directly in the Video Viewport"
                onClicked: tab.vfx.eyedropperActive = !tab.vfx.eyedropperActive
            }

            Repeater {
                model: ["#00D91A", "#0047BB"]
                delegate: Rectangle {
                    required property string modelData
                    width: 18
                    height: 18
                    radius: 4
                    color: modelData
                    border.width: tab.insp.chromaKeyColor.toUpperCase() === modelData ? 2 : 1
                    border.color: tab.insp.chromaKeyColor.toUpperCase() === modelData ? "#FFFFFF" : Theme.borderSubtle
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: function(mouse) {
                            void(mouse)
                            tab.insp.chromaKeyColor = parent.modelData
                            tab.insp.chromaKeyEnabled = true
                        }
                    }
                }
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6

            StudioSlider {
                label: "Similarity"
                value: tab.insp.chromaKeySimilarity * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 28.0; decimals: 0; suffix: "%"
                onEdited: function(v) { tab.insp.chromaKeySimilarity = v / 100.0 }
            }
            StudioSlider {
                label: "Smoothness"
                value: tab.insp.chromaKeySmoothness * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 10.0; decimals: 0; suffix: "%"
                onEdited: function(v) { tab.insp.chromaKeySmoothness = v / 100.0 }
            }
            StudioSlider {
                label: "Despill"
                value: tab.insp.chromaKeySpill * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 65.0; decimals: 0; suffix: "%"
                onEdited: function(v) { tab.insp.chromaKeySpill = v / 100.0 }
            }
            StudioSlider {
                label: "Feather"
                value: tab.insp.chromaKeyFeather * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 8.0; decimals: 0; suffix: "%"
                onEdited: function(v) { tab.insp.chromaKeyFeather = v / 100.0 }
            }
        }
    }

    // 3. AI Background Removal (ONNX + DirectML, Ephemeral 0 MB Idle RAM)
    StudioSectionCard {
        visible: tab.bgRem.canRemoveBackground
        title: "AI Cutout"
        iconName: "wand"

        headerRight: [
            StudioBadge {
                mono: true
                text: tab.bgRem.modelCurrentlyLoaded
                      ? (tab.bgRem.loadedModelMegabytes.toFixed(0) + " MB")
                      : "0 MB Idle"
                pillColor: tab.bgRem.modelCurrentlyLoaded ? Theme.warningSubtle : Theme.successSubtle
                pillBorder: tab.bgRem.modelCurrentlyLoaded ? Theme.warning : "#166534"
                labelColor: tab.bgRem.modelCurrentlyLoaded ? "#FDE68A" : "#86EFAC"
            },
            StudioToggle {
                checked: tab.bgRem.clipBgEnabled
                onToggled: function(on) { tab.bgRem.clipBgEnabled = on }
            }
        ]

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            StudioComboBox {
                Layout.fillWidth: true
                implicitHeight: 26
                model: tab.bgRem.modelPresets
                textRole: "name"
                valueRole: "id"
                currentIndex: Math.max(0, indexOfValue(tab.bgRem.selectedModelId))
                onActivated: function(idx) {
                    void(idx)
                    tab.bgRem.selectedModelId = currentValue
                }
                ToolTip.visible: hovered
                ToolTip.text: tab.bgRem.licenseComplianceNotice
            }

            StudioIconButton {
                iconName: "folder"
                subtle: false
                buttonSize: 26
                tooltipText: tab.bgRem.licenseComplianceNotice
                onClicked: onnxModelDialog.open()
            }
        }

        Text {
            Layout.fillWidth: true
            text: tab.bgRem.modelStatusHint + " · Permissive Apache-2.0/MIT models only (MODNet, MediaPipe, U2-NetP)."
            color: tab.bgRem.selectedModelAvailable ? Theme.textMuted : Theme.warning
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Text {
                text: "Device"
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeSection
            }

            StudioComboBox {
                Layout.fillWidth: true
                implicitHeight: 24
                model: ["Auto (DirectML GPU / CPU)", "CPU Only"]
                currentIndex: tab.bgRem.providerMode
                onActivated: function(idx) { tab.bgRem.providerMode = idx }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            visible: tab.bgRem.clipMatteStale && !tab.bgRem.isGenerating
            implicitHeight: staleRow.implicitHeight + 12
            radius: Theme.radiusControl
            color: Theme.warningSubtle
            border.color: Theme.warning

            RowLayout {
                id: staleRow
                anchors.fill: parent
                anchors.margins: 6
                spacing: 6

                StudioIcon { name: "warning"; size: 13; iconColor: Theme.warning }
                Text {
                    Layout.fillWidth: true
                    text: "Matte out of date after trim"
                    color: "#FEF3C7"
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeMicro
                    elide: Text.ElideRight
                }
                StudioButton {
                    controlHeight: 22
                    fontPixelSize: Theme.sizeMicro
                    text: "Update"
                    enabled: tab.bgRem.selectedModelAvailable
                    onClicked: tab.bgRem.generateMatteForSelectedClip()
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            StudioButton {
                Layout.fillWidth: true
                primary: !tab.bgRem.isGenerating
                danger: tab.bgRem.isGenerating
                controlHeight: 26
                iconName: tab.bgRem.isGenerating ? "close" : "wand"
                enabled: tab.bgRem.isGenerating || tab.bgRem.selectedModelAvailable
                text: tab.bgRem.isGenerating
                      ? ("Cancel (" + Math.round(tab.bgRem.progress * 100) + "%)")
                      : (tab.bgRem.clipHasValidMatte ? "Regenerate Matte" : "Generate AI Matte")
                onClicked: {
                    if (tab.bgRem.isGenerating) tab.bgRem.cancelMatteGeneration()
                    else tab.bgRem.generateMatteForSelectedClip()
                }
            }

            StudioIconButton {
                visible: !tab.bgRem.isGenerating && tab.bgRem.clipHasMatteCache
                iconName: "trash"
                buttonSize: 26
                tooltipText: "Clear Cached Matte"
                onClicked: tab.bgRem.clearMatteForSelectedClip()
            }
        }

        ProgressBar {
            Layout.fillWidth: true
            visible: tab.bgRem.isGenerating
            from: 0.0; to: 1.0; value: tab.bgRem.progress
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6

            StudioSlider {
                label: "Feather"
                value: tab.bgRem.clipFeather * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 8.0; decimals: 0; suffix: "%"
                onEdited: function(v) { tab.bgRem.clipFeather = v / 100.0 }
            }
            StudioSlider {
                label: "Choke / Expand"
                value: tab.bgRem.clipEdgeExpand * 100.0
                minVal: -100.0; maxVal: 100.0; defaultValue: 0.0; decimals: 0; suffix: "%"
                onEdited: function(v) { tab.bgRem.clipEdgeExpand = v / 100.0 }
            }
        }

        StudioToggle {
            Layout.fillWidth: true
            label: "Invert Matte (Keep Background)"
            checked: tab.bgRem.clipInvert
            onToggled: function(on) { tab.bgRem.clipInvert = on }
        }
    }

    InspectorBeautyCard { workspace: tab.workspace }

    InspectorRelightCard { workspace: tab.workspace }

    InspectorObjectRemovalCard { workspace: tab.workspace }

    InspectorCleanupCard { workspace: tab.workspace }

    // 4. Video Stabilization & Scene Cut Detection
    StudioSectionCard {
        visible: tab.vfx.canStabilizeClip || tab.vfx.isStabilizing ||
                 tab.vfx.clipHasStabilizationData || tab.vfx.canDetectScenes || tab.vfx.isDetectingScenes
        title: "Stabilization & Scene Cuts"
        iconName: "stabilize"

        headerRight: [
            StudioToggle {
                visible: tab.vfx.clipHasStabilizationData
                checked: tab.vfx.clipStabilized
                onToggled: function(on) { tab.vfx.clipStabilized = on }
            }
        ]

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            StudioButton {
                Layout.fillWidth: true
                primary: !tab.vfx.isStabilizing && !tab.vfx.clipHasStabilizationData
                danger: tab.vfx.isStabilizing
                controlHeight: 26
                iconName: tab.vfx.isStabilizing ? "close" : "stabilize"
                enabled: tab.vfx.canStabilizeClip || tab.vfx.isStabilizing
                text: tab.vfx.isStabilizing
                      ? "Cancel Stabilize"
                      : (tab.vfx.clipHasStabilizationData ? "Re-Analyze Shake" : "Stabilize Clip")
                onClicked: {
                    if (tab.vfx.isStabilizing) tab.vfx.cancelStabilization()
                    else tab.vfx.analyzeAndStabilizeSelectedClip()
                }
            }

            StudioIconButton {
                visible: tab.vfx.clipHasStabilizationData && !tab.vfx.isStabilizing
                iconName: "trash"
                buttonSize: 26
                tooltipText: "Clear Stabilization Data"
                onClicked: tab.vfx.clearStabilizationOnSelectedClip()
            }
        }

        ProgressBar {
            Layout.fillWidth: true
            visible: tab.vfx.isStabilizing
            from: 0.0; to: 1.0; value: tab.vfx.stabilizeProgress
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6

            StudioSlider {
                label: "Smoothness"
                value: tab.vfx.stabilizationSmoothness * 100.0
                minVal: 0.0; maxVal: 100.0; defaultValue: 50.0; decimals: 0; suffix: "%"
                onDragStarted: tab.vfx.beginStabilizationDrag()
                onDragEnded: tab.vfx.endStabilizationDrag()
                onEdited: function(v) { tab.vfx.stabilizationSmoothness = v / 100.0 }
            }

            StudioSlider {
                label: "Max Auto-Crop"
                value: tab.vfx.stabilizationMaxCrop * 100.0
                minVal: 0.0; maxVal: 35.0; defaultValue: 20.0; decimals: 0; suffix: "%"
                onDragStarted: tab.vfx.beginStabilizationDrag()
                onDragEnded: tab.vfx.endStabilizationDrag()
                onEdited: function(v) { tab.vfx.stabilizationMaxCrop = v / 100.0 }
            }
        }

        StudioToggle {
            Layout.fillWidth: true
            label: "Mirror Borders (Zero Zoom)"
            checked: tab.vfx.stabilizationEdgeMirror
            onToggled: function(on) { tab.vfx.stabilizationEdgeMirror = on }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

        StudioButton {
            Layout.fillWidth: true
            danger: tab.vfx.isDetectingScenes
            controlHeight: 26
            iconName: tab.vfx.isDetectingScenes ? "close" : "scene-detect"
            enabled: tab.vfx.canDetectScenes || tab.vfx.isDetectingScenes
            text: tab.vfx.isDetectingScenes ? "Stop Scene Scan" : "Auto Detect & Split Scenes"
            onClicked: {
                if (tab.vfx.isDetectingScenes) tab.vfx.cancelSceneDetection()
                else tab.vfx.detectAndSplitScenesOnSelectedClip()
            }
        }

        StudioSlider {
            label: "Scene Cut Threshold"
            value: tab.vfx.sceneThreshold
            minVal: 0.10; maxVal: 0.75; defaultValue: 0.30; decimals: 2
            onEdited: function(v) { tab.vfx.sceneThreshold = v }
        }

        ProgressBar {
            Layout.fillWidth: true
            visible: tab.vfx.isDetectingScenes
            from: 0.0; to: 1.0; value: tab.vfx.sceneDetectProgress
        }

        Text {
            visible: tab.vfx.vfxStatusText.length > 0
            Layout.fillWidth: true
            text: tab.vfx.vfxStatusText
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            wrapMode: Text.WordWrap
        }
    }
}
