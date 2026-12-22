import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Rectangle {
    id: panel
    required property var workspace

    color: "#11141B"
    border.color: "#222736"
    border.width: 1

    FileDialog {
        id: onnxModelDialog
        title: "Select Permissive ONNX Matting Model (.onnx)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["ONNX Matting Models (*.onnx)", "All Files (*)"]
        onAccepted: panel.workspace.bgRemoval.setCustomModelFileUrl(selectedFile)
    }

    component SpeedPresetChip: Button {
        id: spdChip
        property double targetRate: 1.0
        readonly property bool isCurrent: Math.abs(panel.workspace.inspector.clipSpeed - spdChip.targetRate) < 0.015
        Layout.fillWidth: true
        implicitHeight: 22
        onClicked: panel.workspace.inspector.applySpeedPreset(spdChip.targetRate)
        background: Rectangle {
            radius: 4
            color: spdChip.isCurrent ? "#065F46" : (spdChip.hovered ? "#222838" : "#181C27")
            border.color: spdChip.isCurrent ? "#34D399" : "#2D3548"
        }
        contentItem: Text {
            text: spdChip.text
            color: spdChip.isCurrent ? "#ECFDF5" : "#D1D5DB"
            font.pixelSize: 10
            font.weight: spdChip.isCurrent ? Font.Bold : Font.Medium
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    component PropSlider: ColumnLayout {
        id: rowRoot
        required property string label
        required property double value
        required property double minVal
        required property double maxVal
        property string suffix: ""
        property int decimals: 2
        property int keyframeChannelId: -1
        property bool uniformScaleChannel: false
        signal edited(double newValue)

        readonly property bool hasKfSupport: rowRoot.keyframeChannelId >= 0
        readonly property bool chanAnimated:
            hasKfSupport && (panel.workspace.inspector.stateRevision >= 0) &&
            panel.workspace.inspector.isChannelAnimated(rowRoot.keyframeChannelId)
        readonly property bool chanAtKf:
            hasKfSupport && (panel.workspace.inspector.stateRevision >= 0) &&
            panel.workspace.inspector.isChannelAtKeyframe(rowRoot.keyframeChannelId)
        readonly property bool chanHasPrev:
            hasKfSupport && (panel.workspace.inspector.stateRevision >= 0) &&
            panel.workspace.inspector.hasPrevChannelKeyframe(rowRoot.keyframeChannelId)
        readonly property bool chanHasNext:
            hasKfSupport && (panel.workspace.inspector.stateRevision >= 0) &&
            panel.workspace.inspector.hasNextChannelKeyframe(rowRoot.keyframeChannelId)

        Layout.fillWidth: true
        spacing: 2

        RowLayout {
            Layout.fillWidth: true
            spacing: 3

            Text {
                text: rowRoot.label
                color: rowRoot.chanAnimated ? "#93C5FD" : "#9CA3AF"
                font.pixelSize: 11
                Layout.fillWidth: true
            }

            // Compact Premiere-style `◀ ◆ ▶` Keyframe Navigator
            RowLayout {
                visible: rowRoot.hasKfSupport
                spacing: 1

                Rectangle {
                    width: 15
                    height: 16
                    radius: 3
                    color: prevMa.containsMouse && rowRoot.chanHasPrev ? "#232B3E" : "transparent"
                    Text {
                        anchors.centerIn: parent
                        text: "◀"
                        color: rowRoot.chanHasPrev ? "#D1D5DB" : "#374151"
                        font.pixelSize: 8
                    }
                    MouseArea {
                        id: prevMa
                        anchors.fill: parent
                        hoverEnabled: true
                        enabled: rowRoot.chanHasPrev
                        cursorShape: rowRoot.chanHasPrev ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: panel.workspace.inspector.seekPrevChannelKeyframe(rowRoot.keyframeChannelId)
                    }
                }

                Rectangle {
                    width: 18
                    height: 16
                    radius: 3
                    color: kfMa.containsMouse ? "#232B3E" : (rowRoot.chanAtKf ? "#3B2508" : "transparent")
                    border.width: rowRoot.chanAtKf ? 1 : 0
                    border.color: "#F59E0B"
                    Text {
                        anchors.centerIn: parent
                        text: (rowRoot.chanAtKf || rowRoot.chanAnimated) ? "◆" : "◇"
                        color: rowRoot.chanAtKf ? "#FBBF24" : (rowRoot.chanAnimated ? "#38BDF8" : "#6B7280")
                        font.pixelSize: 10
                    }
                    MouseArea {
                        id: kfMa
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        cursorShape: Qt.PointingHandCursor
                        onClicked: function(mouse) {
                            if (mouse.button === Qt.RightButton) {
                                panel.workspace.keyframeGraph.focusChannel(rowRoot.keyframeChannelId, true)
                            } else {
                                if (rowRoot.uniformScaleChannel) {
                                    panel.workspace.inspector.toggleUniformScaleKeyframe()
                                } else {
                                    panel.workspace.inspector.toggleChannelKeyframe(rowRoot.keyframeChannelId)
                                }
                                panel.workspace.keyframeGraph.activeChannelId = rowRoot.keyframeChannelId
                            }
                        }
                    }
                }

                Rectangle {
                    width: 15
                    height: 16
                    radius: 3
                    color: nextMa.containsMouse && rowRoot.chanHasNext ? "#232B3E" : "transparent"
                    Text {
                        anchors.centerIn: parent
                        text: "▶"
                        color: rowRoot.chanHasNext ? "#D1D5DB" : "#374151"
                        font.pixelSize: 8
                    }
                    MouseArea {
                        id: nextMa
                        anchors.fill: parent
                        hoverEnabled: true
                        enabled: rowRoot.chanHasNext
                        cursorShape: rowRoot.chanHasNext ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: panel.workspace.inspector.seekNextChannelKeyframe(rowRoot.keyframeChannelId)
                    }
                }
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

    component ColorSwatchRow: RowLayout {
        id: swatchRow
        required property string currentHex
        property var paletteColors: ["#FFFFFF", "#FACC15", "#38BDF8", "#FB7185", "#4ADE80", "#111827"]
        signal picked(string hex)

        spacing: 5
        Repeater {
            model: swatchRow.paletteColors
            delegate: Rectangle {
                required property string modelData
                width: 20
                height: 20
                radius: 4
                color: modelData
                border.width: swatchRow.currentHex.toUpperCase() === modelData.toUpperCase() ? 2 : 1
                border.color: swatchRow.currentHex.toUpperCase() === modelData.toUpperCase() ? "#3B82F6" : "#4B5563"

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: swatchRow.picked(modelData)
                }
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: panel.workspace.inspector.hasTransitionSelection ? "Transition Inspector" : "Inspector"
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

        // Empty State
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !panel.workspace.inspector.hasSelection && !panel.workspace.inspector.hasTransitionSelection

            Text {
                anchors.centerIn: parent
                text: "Select a Clip or Transition on the timeline\nto edit Style, Effects & Properties"
                color: "#6B7280"
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
            }
        }

        // =========================================================
        // DEDICATED TRANSITION INSPECTOR
        // =========================================================
        Flickable {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: panel.workspace.inspector.hasTransitionSelection
            contentWidth: width
            contentHeight: transInspectorCol.implicitHeight + 16
            clip: true

            ColumnLayout {
                id: transInspectorCol
                width: parent.width
                spacing: 10

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 44
                    radius: 6
                    color: "#351226"
                    border.color: "#EC4899"

                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 8
                        Text {
                            Layout.fillWidth: true
                            text: "⇄  " + panel.workspace.inspector.transitionName
                            color: "#FCE7F3"
                            font.pixelSize: 12
                            font.weight: Font.Bold
                            elide: Text.ElideRight
                        }

                        Button {
                            text: "Remove"
                            implicitHeight: 24
                            onClicked: panel.workspace.inspector.removeTransition()
                        }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4

                    Text { text: "Transition Preset"; color: "#9CA3AF"; font.pixelSize: 11 }
                    ComboBox {
                        id: trPresetCombo
                        Layout.fillWidth: true
                        model: panel.workspace.timeline.builtInTransitions
                        textRole: "name"
                        valueRole: "id"
                        currentIndex: Math.max(0, indexOfValue(panel.workspace.inspector.transitionTypeId))
                        onActivated: panel.workspace.inspector.transitionTypeId = currentValue
                    }
                }

                PropSlider {
                    label: "Duration"
                    value: panel.workspace.inspector.transitionDurationSeconds
                    minVal: 0.10
                    maxVal: Math.max(0.20, panel.workspace.inspector.transitionMaxDurationSeconds)
                    decimals: 2
                    suffix: " s"
                    onEdited: function(v) { panel.workspace.inspector.transitionDurationSeconds = v }
                }

                // Handle Limit Info / Warning Banner
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: handleStatusLbl.implicitHeight + 12
                    radius: 5
                    color: panel.workspace.inspector.transitionHasHandleWarning ? "#3B2508" : "#0F2F24"
                    border.color: panel.workspace.inspector.transitionHasHandleWarning ? "#D97706" : "#10B981"

                    Text {
                        id: handleStatusLbl
                        anchors.fill: parent
                        anchors.margins: 6
                        text: panel.workspace.inspector.transitionHandleStatusText
                        color: panel.workspace.inspector.transitionHasHandleWarning ? "#FDE68A" : "#A7F3D0"
                        font.pixelSize: 10
                        wrapMode: Text.WordWrap
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    visible: panel.workspace.inspector.transitionIsCrossClip

                    Text { text: "Cut Alignment"; color: "#9CA3AF"; font.pixelSize: 11 }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Button {
                            Layout.fillWidth: true
                            implicitHeight: 24
                            text: "End at Cut"
                            checkable: true
                            checked: panel.workspace.inspector.transitionAlignment === 0
                            onClicked: panel.workspace.inspector.transitionAlignment = 0
                        }
                        Button {
                            Layout.fillWidth: true
                            implicitHeight: 24
                            text: "Center"
                            checkable: true
                            checked: panel.workspace.inspector.transitionAlignment === 1
                            onClicked: panel.workspace.inspector.transitionAlignment = 1
                        }
                        Button {
                            Layout.fillWidth: true
                            implicitHeight: 24
                            text: "Start at Cut"
                            checkable: true
                            checked: panel.workspace.inspector.transitionAlignment === 2
                            onClicked: panel.workspace.inspector.transitionAlignment = 2
                        }
                    }
                }

                PropSlider {
                    label: "Edge Softness / Feather"
                    value: panel.workspace.inspector.transitionSoftness * 100.0
                    minVal: 0.0
                    maxVal: 40.0
                    decimals: 0
                    suffix: "%"
                    onEdited: function(v) { panel.workspace.inspector.transitionSoftness = v / 100.0 }
                }
            }
        }

        // =========================================================
        // SELECTED CLIP INSPECTOR
        // =========================================================
        Flickable {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: panel.workspace.inspector.hasSelection
            contentWidth: width
            contentHeight: inspectorCol.implicitHeight + 16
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

                // 1-CLICK VISUAL FILTER SECTION (Available on all visual clips!)
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    visible: panel.workspace.inspector.hasVideoControls

                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: "1-CLICK VISUAL FILTER"
                            color: "#38BDF8"
                            font.pixelSize: 10
                            font.weight: Font.Bold
                            Layout.fillWidth: true
                        }

                        CheckBox {
                            visible: panel.workspace.inspector.hasActiveFilter
                            checked: panel.workspace.inspector.filterEnabled
                            text: "On"
                            onToggled: panel.workspace.inspector.filterEnabled = checked
                        }

                        Button {
                            visible: panel.workspace.inspector.hasActiveFilter
                            text: "Clear"
                            implicitHeight: 20
                            implicitWidth: 44
                            onClicked: panel.workspace.inspector.clearFilter()
                        }
                    }

                    ComboBox {
                        id: clipFilterCombo
                        Layout.fillWidth: true
                        implicitHeight: 26
                        model: {
                            var out = [{ "id": "", "name": "None (Original)" }]
                            var src = panel.workspace.timeline.builtInFilterPresets
                            for (var i = 0; i < src.length; ++i) out.push(src[i])
                            return out
                        }
                        textRole: "name"
                        valueRole: "id"
                        currentIndex: Math.max(0, indexOfValue(panel.workspace.inspector.activeFilterId))
                        onActivated: panel.workspace.inspector.activeFilterId = currentValue
                    }

                    PropSlider {
                        visible: panel.workspace.inspector.hasActiveFilter
                        label: "Filter Intensity"
                        value: panel.workspace.inspector.filterIntensity * 100.0
                        minVal: 0.0
                        maxVal: 100.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.filterIntensity = v / 100.0 }
                    }

                    Rectangle { Layout.fillWidth: true; height: 1; color: "#242A3A" }
                }

                // AI BACKGROUND REMOVAL (`ONNX Runtime` + DirectML / CPU, Ephemeral 0 MB Idle RAM)
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    visible: panel.workspace.bgRemoval.canRemoveBackground

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Text {
                            text: "AI BACKGROUND REMOVAL"
                            color: "#10B981"
                            font.pixelSize: 10
                            font.weight: Font.Bold
                            Layout.fillWidth: true
                        }

                        // Live Ephemeral AI RAM Residency Badge (`0 MB (Idle)` when inactive!)
                        Rectangle {
                            radius: 4
                            color: panel.workspace.bgRemoval.modelCurrentlyLoaded ? "#3B2508" : "#0D281E"
                            border.color: panel.workspace.bgRemoval.modelCurrentlyLoaded ? "#F59E0B" : "#10B981"
                            implicitWidth: aiRamLbl.implicitWidth + 10
                            implicitHeight: 18

                            Text {
                                id: aiRamLbl
                                anchors.centerIn: parent
                                text: panel.workspace.bgRemoval.modelCurrentlyLoaded
                                      ? ("AI RAM: " + panel.workspace.bgRemoval.loadedModelMegabytes.toFixed(1) + " MB")
                                      : "AI RAM: 0 MB (Idle)"
                                color: panel.workspace.bgRemoval.modelCurrentlyLoaded ? "#FDE68A" : "#A7F3D0"
                                font.pixelSize: 9
                                font.family: "Consolas"
                                font.weight: Font.Bold
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        CheckBox {
                            checked: panel.workspace.bgRemoval.clipBgEnabled
                            text: "Enable Cutout"
                            onToggled: panel.workspace.bgRemoval.clipBgEnabled = checked
                        }

                        Item { Layout.fillWidth: true }

                        Text {
                            text: panel.workspace.bgRemoval.activeProviderText
                            color: "#6EE7B7"
                            font.pixelSize: 9
                            font.family: "Consolas"
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4

                        ComboBox {
                            id: bgModelCombo
                            Layout.fillWidth: true
                            implicitHeight: 26
                            model: panel.workspace.bgRemoval.modelPresets
                            textRole: "name"
                            valueRole: "id"
                            currentIndex: Math.max(0, indexOfValue(panel.workspace.bgRemoval.selectedModelId))
                            onActivated: panel.workspace.bgRemoval.selectedModelId = currentValue
                            ToolTip.visible: hovered
                            ToolTip.text: panel.workspace.bgRemoval.licenseComplianceNotice
                        }

                        Button {
                            text: "Browse .onnx"
                            implicitHeight: 26
                            onClicked: onnxModelDialog.open()
                            ToolTip.visible: hovered
                            ToolTip.text: panel.workspace.bgRemoval.licenseComplianceNotice
                        }
                    }

                    // Explicit Permissive-License Guard Notice
                    Text {
                        Layout.fillWidth: true
                        text: panel.workspace.bgRemoval.modelStatusHint +
                              "\nApache-2.0/MIT models only (MODNet, MediaPipe, U2-NetP). Avoid RVM (GPL-3.0) & RMBG-1.4."
                        color: panel.workspace.bgRemoval.selectedModelAvailable ? "#9CA3AF" : "#FCD34D"
                        font.pixelSize: 9
                        wrapMode: Text.WordWrap
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4

                        Text { text: "Execution:"; color: "#9CA3AF"; font.pixelSize: 10 }
                        ComboBox {
                            Layout.fillWidth: true
                            implicitHeight: 24
                            model: ["Auto (DirectML GPU → CPU)", "CPU Only"]
                            currentIndex: panel.workspace.bgRemoval.providerMode
                            onActivated: function(idx) { panel.workspace.bgRemoval.providerMode = idx }
                        }
                    }

                    // Stale Matte Trim / Source-Change Warning Banner
                    Rectangle {
                        Layout.fillWidth: true
                        visible: panel.workspace.bgRemoval.clipMatteStale && !panel.workspace.bgRemoval.isGenerating
                        implicitHeight: staleRow.implicitHeight + 12
                        radius: 5
                        color: "#3B2508"
                        border.color: "#F59E0B"

                        RowLayout {
                            id: staleRow
                            anchors.fill: parent
                            anchors.margins: 6
                            spacing: 6

                            Text {
                                Layout.fillWidth: true
                                text: "⚠ Matte out of date (clip trimmed or model changed)"
                                color: "#FEF3C7"
                                font.pixelSize: 10
                                wrapMode: Text.WordWrap
                            }

                            Button {
                                text: "Regenerate"
                                implicitHeight: 22
                                enabled: panel.workspace.bgRemoval.selectedModelAvailable
                                onClicked: panel.workspace.bgRemoval.generateMatteForSelectedClip()
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Button {
                            Layout.fillWidth: true
                            implicitHeight: 26
                            text: panel.workspace.bgRemoval.isGenerating
                                  ? (panel.workspace.bgRemoval.isPausedForPlayback
                                     ? "Paused (Playback)..."
                                     : ("Segmenting " + Math.round(panel.workspace.bgRemoval.progress * 100) + "%"))
                                  : (panel.workspace.bgRemoval.clipHasValidMatte
                                     ? "Regenerate AI Matte"
                                     : "Generate AI Matte")
                            enabled: !panel.workspace.bgRemoval.isGenerating &&
                                     panel.workspace.bgRemoval.selectedModelAvailable
                            onClicked: panel.workspace.bgRemoval.generateMatteForSelectedClip()
                        }

                        Button {
                            visible: panel.workspace.bgRemoval.isGenerating
                            text: "Cancel"
                            implicitHeight: 26
                            onClicked: panel.workspace.bgRemoval.cancelMatteGeneration()
                        }

                        Button {
                            visible: !panel.workspace.bgRemoval.isGenerating &&
                                     panel.workspace.bgRemoval.clipHasMatteCache
                            text: "Clear"
                            implicitHeight: 26
                            onClicked: panel.workspace.bgRemoval.clearMatteForSelectedClip()
                        }
                    }

                    ProgressBar {
                        Layout.fillWidth: true
                        visible: panel.workspace.bgRemoval.isGenerating
                        from: 0.0
                        to: 1.0
                        value: panel.workspace.bgRemoval.progress
                    }

                    PropSlider {
                        label: "Edge Feather"
                        value: panel.workspace.bgRemoval.clipFeather * 100.0
                        minVal: 0.0
                        maxVal: 100.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.bgRemoval.clipFeather = v / 100.0 }
                    }

                    PropSlider {
                        label: "Edge Expand / Choke"
                        value: panel.workspace.bgRemoval.clipEdgeExpand * 100.0
                        minVal: -100.0
                        maxVal: 100.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.bgRemoval.clipEdgeExpand = v / 100.0 }
                    }

                    CheckBox {
                        checked: panel.workspace.bgRemoval.clipInvert
                        text: "Invert Matte (Keep Background Only)"
                        onToggled: panel.workspace.bgRemoval.clipInvert = checked
                    }

                    Rectangle { Layout.fillWidth: true; height: 1; color: "#242A3A" }
                }

                // RICH TEXT & TITLE ANIMATIONS SECTION (`TextClipSource`)
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 7
                    visible: panel.workspace.inspector.isTextClip

                    Text {
                        text: "RICH TEXT & TYPOGRAPHY"
                        color: "#C084FC"
                        font.pixelSize: 10
                        font.weight: Font.Bold
                    }

                    TextArea {
                        id: titleTextArea
                        Layout.fillWidth: true
                        implicitHeight: 62
                        text: panel.workspace.inspector.textContent
                        color: "#F9FAFB"
                        font.pixelSize: 13
                        wrapMode: TextEdit.Wrap
                        onTextChanged: {
                            if (text !== panel.workspace.inspector.textContent) {
                                panel.workspace.inspector.textContent = text
                            }
                        }
                        background: Rectangle {
                            radius: 5
                            color: "#0D1017"
                            border.color: titleTextArea.activeFocus ? "#A855F7" : "#2D354A"
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        ComboBox {
                            id: fontBox
                            Layout.fillWidth: true
                            implicitHeight: 26
                            model: ["Segoe UI", "Nirmala UI", "Arial", "Georgia", "Impact", "Consolas"]
                            currentIndex: Math.max(0, model.indexOf(panel.workspace.inspector.fontFamily))
                            onActivated: function(idx) {
                                panel.workspace.inspector.fontFamily = model[idx]
                            }
                        }

                        Button {
                            checkable: true
                            checked: panel.workspace.inspector.bold
                            text: "B"
                            implicitWidth: 28
                            implicitHeight: 26
                            onToggled: panel.workspace.inspector.bold = checked
                        }

                        Button {
                            checkable: true
                            checked: panel.workspace.inspector.italic
                            text: "I"
                            implicitWidth: 28
                            implicitHeight: 26
                            onToggled: panel.workspace.inspector.italic = checked
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4

                        Text { text: "Align:"; color: "#9CA3AF"; font.pixelSize: 11 }
                        Button {
                            text: "Left"; implicitHeight: 22; checkable: true
                            checked: panel.workspace.inspector.textAlignment === 0
                            onClicked: panel.workspace.inspector.textAlignment = 0
                        }
                        Button {
                            text: "Center"; implicitHeight: 22; checkable: true
                            checked: panel.workspace.inspector.textAlignment === 1
                            onClicked: panel.workspace.inspector.textAlignment = 1
                        }
                        Button {
                            text: "Right"; implicitHeight: 22; checkable: true
                            checked: panel.workspace.inspector.textAlignment === 2
                            onClicked: panel.workspace.inspector.textAlignment = 2
                        }
                    }

                    PropSlider {
                        label: "Font Size"
                        value: panel.workspace.inspector.fontSize
                        minVal: 16.0
                        maxVal: 180.0
                        decimals: 0
                        suffix: " px"
                        onEdited: function(v) { panel.workspace.inspector.fontSize = v }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: "Fill Color"; color: "#9CA3AF"; font.pixelSize: 11; Layout.fillWidth: true }
                        ColorSwatchRow {
                            currentHex: panel.workspace.inspector.textFillColor
                            onPicked: function(hex) { panel.workspace.inspector.textFillColor = hex }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        CheckBox {
                            checked: panel.workspace.inspector.strokeEnabled
                            text: "Stroke"
                            onToggled: panel.workspace.inspector.strokeEnabled = checked
                        }
                        Item { Layout.fillWidth: true }
                        ColorSwatchRow {
                            visible: panel.workspace.inspector.strokeEnabled
                            currentHex: panel.workspace.inspector.strokeColor
                            paletteColors: ["#0B0D12", "#FFFFFF", "#EF4444", "#2563EB", "#F59E0B"]
                            onPicked: function(hex) { panel.workspace.inspector.strokeColor = hex }
                        }
                    }

                    PropSlider {
                        visible: panel.workspace.inspector.strokeEnabled
                        label: "Stroke Width"
                        value: panel.workspace.inspector.strokeWidth
                        minVal: 0.5
                        maxVal: 16.0
                        decimals: 1
                        suffix: " px"
                        onEdited: function(v) { panel.workspace.inspector.strokeWidth = v }
                    }

                    CheckBox {
                        checked: panel.workspace.inspector.shadowEnabled
                        text: "Drop Shadow"
                        onToggled: panel.workspace.inspector.shadowEnabled = checked
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        CheckBox {
                            checked: panel.workspace.inspector.boxEnabled
                            text: "Background Box"
                            onToggled: panel.workspace.inspector.boxEnabled = checked
                        }
                        Item { Layout.fillWidth: true }
                        ColorSwatchRow {
                            visible: panel.workspace.inspector.boxEnabled
                            currentHex: panel.workspace.inspector.boxColor
                            paletteColors: ["#000000", "#1E3A8A", "#7C2D12", "#064E3B", "#FFFFFF"]
                            onPicked: function(hex) { panel.workspace.inspector.boxColor = hex }
                        }
                    }

                    Text {
                        text: "TITLE ANIMATIONS"
                        color: "#C084FC"
                        font.pixelSize: 10
                        font.weight: Font.Bold
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: "In:"; color: "#9CA3AF"; font.pixelSize: 11; Layout.preferredWidth: 34 }
                        ComboBox {
                            Layout.fillWidth: true
                            implicitHeight: 24
                            model: ["None", "Fade", "Slide Left", "Slide Right", "Slide Up", "Slide Down", "Pop Zoom", "Typewriter"]
                            currentIndex: panel.workspace.inspector.inAnimationType
                            onActivated: function(idx) { panel.workspace.inspector.inAnimationType = idx }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: "Out:"; color: "#9CA3AF"; font.pixelSize: 11; Layout.preferredWidth: 34 }
                        ComboBox {
                            Layout.fillWidth: true
                            implicitHeight: 24
                            model: ["None", "Fade", "Slide Left", "Slide Right", "Slide Up", "Slide Down", "Pop Zoom", "Typewriter"]
                            currentIndex: panel.workspace.inspector.outAnimationType
                            onActivated: function(idx) { panel.workspace.inspector.outAnimationType = idx }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: "Loop:"; color: "#9CA3AF"; font.pixelSize: 11; Layout.preferredWidth: 34 }
                        ComboBox {
                            Layout.fillWidth: true
                            implicitHeight: 24
                            model: ["None", "Pulse", "Float", "Gentle Shake"]
                            currentIndex: panel.workspace.inspector.loopAnimationType
                            onActivated: function(idx) { panel.workspace.inspector.loopAnimationType = idx }
                        }
                    }

                    Rectangle { Layout.fillWidth: true; height: 1; color: "#242A3A" }
                }

                // STICKER SETTINGS SECTION (`StickerClipSource`)
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    visible: panel.workspace.inspector.isStickerClip

                    Text {
                        text: "STICKER PLAYBACK"
                        color: "#FB923C"
                        font.pixelSize: 10
                        font.weight: Font.Bold
                    }

                    CheckBox {
                        checked: panel.workspace.inspector.stickerLoop
                        text: "Loop Animated Sticker"
                        onToggled: panel.workspace.inspector.stickerLoop = checked
                    }

                    PropSlider {
                        label: "Sticker Speed"
                        value: panel.workspace.inspector.stickerPlaybackRate
                        minVal: 0.25
                        maxVal: 4.0
                        decimals: 2
                        suffix: "x"
                        onEdited: function(v) { panel.workspace.inspector.stickerPlaybackRate = v }
                    }

                    Rectangle { Layout.fillWidth: true; height: 1; color: "#242A3A" }
                }

                // Freeze-Frame Hold Status Banner (when a Freeze Frame clip is selected)
                Rectangle {
                    Layout.fillWidth: true
                    visible: panel.workspace.inspector.isFreezeClip
                    implicitHeight: freezeInfoCol.implicitHeight + 16
                    radius: 6
                    color: "#0C2D42"
                    border.color: "#38BDF8"

                    ColumnLayout {
                        id: freezeInfoCol
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 4

                        Text {
                            text: "❄  FREEZE FRAME HOLD"
                            color: "#7DD3FC"
                            font.pixelSize: 10
                            font.weight: Font.Bold
                        }

                        Text {
                            Layout.fillWidth: true
                            text: panel.workspace.inspector.speedDurationSummaryText
                            color: "#E0F2FE"
                            font.pixelSize: 10
                            wrapMode: Text.WordWrap
                        }
                    }
                }

                // Speed, Reverse, Pitch-Preserving Time & Interactive Speed Ramps (`0.1x .. 100.0x` / `SpeedRampCurve`)
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    visible: panel.workspace.inspector.hasSpeedControls

                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: "SPEED & TIME"
                            color: "#34D399"
                            font.pixelSize: 10
                            font.weight: Font.Bold
                            Layout.fillWidth: true
                        }

                        Text {
                            text: (panel.workspace.inspector.isSpeedRamp ? "⚡ " : "") +
                                  panel.workspace.inspector.instantaneousSpeed.toFixed(
                                      panel.workspace.inspector.instantaneousSpeed < 10.0 ? 2 : 1) + "x"
                            color: "#6EE7B7"
                            font.pixelSize: 11
                            font.family: "Consolas"
                            font.weight: Font.Bold
                        }
                    }

                    // Mode Switch: `Constant` | `Speed Ramp`
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4

                        Button {
                            id: constModeBtn
                            Layout.fillWidth: true
                            implicitHeight: 22
                            text: "Constant"
                            onClicked: panel.workspace.inspector.speedMode = 0
                            background: Rectangle {
                                radius: 4
                                color: !panel.workspace.inspector.isSpeedRamp
                                       ? "#065F46"
                                       : (constModeBtn.hovered ? "#222838" : "#161A25")
                                border.color: !panel.workspace.inspector.isSpeedRamp ? "#34D399" : "#2D3548"
                            }
                            contentItem: Text {
                                text: constModeBtn.text
                                color: !panel.workspace.inspector.isSpeedRamp ? "#ECFDF5" : "#9CA3AF"
                                font.pixelSize: 10
                                font.weight: !panel.workspace.inspector.isSpeedRamp ? Font.Bold : Font.Medium
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }

                        Button {
                            id: rampModeBtn
                            Layout.fillWidth: true
                            implicitHeight: 22
                            text: "Speed Ramp"
                            onClicked: panel.workspace.inspector.speedMode = 1
                            background: Rectangle {
                                radius: 4
                                color: panel.workspace.inspector.isSpeedRamp
                                       ? "#065F46"
                                       : (rampModeBtn.hovered ? "#222838" : "#161A25")
                                border.color: panel.workspace.inspector.isSpeedRamp ? "#34D399" : "#2D3548"
                            }
                            contentItem: Text {
                                text: rampModeBtn.text
                                color: panel.workspace.inspector.isSpeedRamp ? "#ECFDF5" : "#9CA3AF"
                                font.pixelSize: 10
                                font.weight: panel.workspace.inspector.isSpeedRamp ? Font.Bold : Font.Medium
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    // A. CONSTANT SPEED CONTROLS
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        visible: !panel.workspace.inspector.isSpeedRamp

                        // 3-Decade Logarithmic Slider (`0.1x .. 1x .. 10x .. 100x` -> log10 in `[-1.0 .. +2.0]`)
                        Slider {
                            id: logSpeedSlider
                            Layout.fillWidth: true
                            from: -1.0
                            to: 2.0
                            value: Math.log(Math.max(0.1, panel.workspace.inspector.clipSpeed)) / Math.LN10
                            onMoved: {
                                var rawRate = Math.pow(10.0, value)
                                var rounded = rawRate < 1.0
                                              ? (Math.round(rawRate * 100.0) / 100.0)
                                              : (rawRate < 10.0 ? (Math.round(rawRate * 20.0) / 20.0) : (Math.round(rawRate * 2.0) / 2.0))
                                panel.workspace.inspector.clipSpeed = Math.max(0.1, Math.min(100.0, rounded))
                            }
                        }

                        // Quick Speed Presets (`0.25x`, `0.5x`, `1x`, `2x`, `4x`, `10x`)
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4

                            SpeedPresetChip { text: "0.25x"; targetRate: 0.25 }
                            SpeedPresetChip { text: "0.5x";  targetRate: 0.50 }
                            SpeedPresetChip { text: "1x";    targetRate: 1.00 }
                            SpeedPresetChip { text: "2x";    targetRate: 2.00 }
                            SpeedPresetChip { text: "4x";    targetRate: 4.00 }
                            SpeedPresetChip { text: "10x";   targetRate: 10.0 }
                        }
                    }

                    // B. INTERACTIVE VARIABLE SPEED RAMP CURVE EDITOR (Pure LGPLv3 QML `Canvas`)
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        visible: panel.workspace.inspector.isSpeedRamp

                        Connections {
                            target: panel.workspace.inspector
                            function onClipChanged() {
                                if (speedRampCanvas.visible) {
                                    speedRampCanvas.requestPaint()
                                }
                            }
                        }

                        // Built-in Speed Ramp Presets (`Hero`, `Bullet`, `Montage`, `Jump Cut`, `Flash In/Out`, `Ease I/O`, `Reset 1x`)
                        GridLayout {
                            Layout.fillWidth: true
                            columns: 4
                            rowSpacing: 4
                            columnSpacing: 4

                            Repeater {
                                model: [
                                    { "id": "hero",        "label": "Hero" },
                                    { "id": "bullet",      "label": "Bullet" },
                                    { "id": "montage",     "label": "Montage" },
                                    { "id": "jump_cut",    "label": "Jump Cut" },
                                    { "id": "flash_in",    "label": "Flash In" },
                                    { "id": "flash_out",   "label": "Flash Out" },
                                    { "id": "ease_in_out", "label": "Ease I/O" },
                                    { "id": "__reset__",   "label": "Reset 1x" }
                                ]
                                delegate: Button {
                                    id: rpBtn
                                    required property var modelData
                                    Layout.fillWidth: true
                                    implicitHeight: 21
                                    onClicked: {
                                        if (rpBtn.modelData.id === "__reset__") {
                                            panel.workspace.inspector.resetSpeedRampToConstant(1.0)
                                        } else {
                                            panel.workspace.inspector.applySpeedRampPreset(rpBtn.modelData.id)
                                        }
                                    }
                                    background: Rectangle {
                                        radius: 4
                                        color: rpBtn.hovered ? "#1E293B" : "#151924"
                                        border.color: rpBtn.modelData.id === "__reset__" ? "#475569" : "#2D3B4E"
                                    }
                                    contentItem: Text {
                                        text: rpBtn.modelData.label
                                        color: rpBtn.modelData.id === "__reset__" ? "#CBD5E1" : "#A7F3D0"
                                        font.pixelSize: 9
                                        font.weight: Font.DemiBold
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                }
                            }
                        }

                        // Logarithmic (`0.1x .. 1.0x .. 10.0x`) Speed Ramp Canvas
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 148
                            radius: 5
                            color: "#090C12"
                            border.color: "#1E293B"

                            Canvas {
                                id: speedRampCanvas
                                anchors.fill: parent

                                readonly property int padL: 34
                                readonly property int padR: 10
                                readonly property int padT: 12
                                readonly property int padB: 14

                                function plotW() { return Math.max(16.0, width - padL - padR) }
                                function plotH() { return Math.max(16.0, height - padT - padB) }

                                function uToX(u) {
                                    return padL + Math.max(0.0, Math.min(1.0, u)) * plotW()
                                }
                                function xToU(px) {
                                    return Math.max(0.0, Math.min(1.0, (px - padL) / plotW()))
                                }
                                // Symmetric log10 Y mapping: `0.1x -> bottom (-1)`, `1.0x -> center (0)`, `10.0x -> top (+1)`
                                function speedToY(spd) {
                                    var clamped = Math.max(0.1, Math.min(10.0, spd))
                                    var logV = Math.log(clamped) / Math.LN10 // [-1 .. +1]
                                    var norm = (logV + 1.0) * 0.5            // [0 .. 1]
                                    return (height - padB) - norm * plotH()
                                }
                                function yToSpeed(py) {
                                    var norm = Math.max(0.0, Math.min(1.0, ((height - padB) - py) / plotH()))
                                    var logV = norm * 2.0 - 1.0
                                    return Math.max(0.1, Math.min(10.0, Math.pow(10.0, logV)))
                                }

                                onWidthChanged: requestPaint()
                                onHeightChanged: requestPaint()
                                onVisibleChanged: if (visible) requestPaint()

                                onPaint: {
                                    var ctx = getContext("2d")
                                    ctx.clearRect(0, 0, width, height)
                                    if (width < 40 || height < 40) return

                                    var pw = plotW()
                                    var ph = plotH()

                                    // Guide ticks (`0.1x`, `0.25x`, `1x`, `4x`, `10x`)
                                    var guides = [0.1, 0.25, 1.0, 4.0, 10.0]
                                    ctx.font = "9px Consolas"
                                    ctx.textAlign = "right"
                                    for (var gi = 0; gi < guides.length; ++gi) {
                                        var gs = guides[gi]
                                        var gy = Math.round(speedToY(gs)) + 0.5
                                        ctx.beginPath()
                                        if (Math.abs(gs - 1.0) < 1e-4) {
                                            ctx.strokeStyle = "#475569"
                                            ctx.setLineDash([4, 3])
                                        } else {
                                            ctx.strokeStyle = "#161E2E"
                                            ctx.setLineDash([])
                                        }
                                        ctx.moveTo(padL, gy)
                                        ctx.lineTo(padL + pw, gy)
                                        ctx.stroke()
                                        ctx.setLineDash([])

                                        ctx.fillStyle = Math.abs(gs - 1.0) < 1e-4 ? "#93C5FD" : "#64748B"
                                        ctx.fillText((gs < 1.0 ? gs.toFixed(gs < 0.2 ? 1 : 2) : gs.toFixed(0)) + "x",
                                                     padL - 4, gy + 3)
                                    }
                                    ctx.textAlign = "left"

                                    // Sampled speed curve + fill toward `1.0x` baseline
                                    var samples = panel.workspace.inspector.speedRampSamples
                                    if (samples && samples.length >= 2) {
                                        var yBase1x = speedToY(1.0)
                                        ctx.beginPath()
                                        ctx.moveTo(uToX(samples[0].u), yBase1x)
                                        for (var si = 0; si < samples.length; ++si) {
                                            ctx.lineTo(uToX(samples[si].u), speedToY(samples[si].speed))
                                        }
                                        ctx.lineTo(uToX(samples[samples.length - 1].u), yBase1x)
                                        ctx.closePath()
                                        ctx.fillStyle = "#2610B981"
                                        ctx.fill()

                                        ctx.beginPath()
                                        for (var k = 0; k < samples.length; ++k) {
                                            var sx = uToX(samples[k].u)
                                            var sy = speedToY(samples[k].speed)
                                            if (k === 0) ctx.moveTo(sx, sy)
                                            else ctx.lineTo(sx, sy)
                                        }
                                        ctx.strokeStyle = "#34D399"
                                        ctx.lineWidth = 2.0
                                        ctx.stroke()
                                    }

                                    // Draggable Speed Nodes
                                    var nodes = panel.workspace.inspector.speedRampNodes
                                    if (nodes) {
                                        for (var ni = 0; ni < nodes.length; ++ni) {
                                            var nd = nodes[ni]
                                            var nx = uToX(nd.u)
                                            var ny = speedToY(nd.speed)
                                            ctx.beginPath()
                                            ctx.arc(nx, ny, nd.selected ? 5.2 : 4.2, 0, Math.PI * 2.0)
                                            ctx.fillStyle = nd.selected ? "#FBBF24" : "#34D399"
                                            ctx.fill()
                                            ctx.strokeStyle = nd.selected ? "#FFFFFF" : "#090C12"
                                            ctx.lineWidth = 1.4
                                            ctx.stroke()
                                        }
                                    }

                                    // Live Playhead Needle
                                    var phX = Math.round(uToX(panel.workspace.inspector.playheadClipNormalizedU)) + 0.5
                                    ctx.strokeStyle = "#EF4444"
                                    ctx.lineWidth = 1.4
                                    ctx.beginPath()
                                    ctx.moveTo(phX, padT - 3)
                                    ctx.lineTo(phX, padT + ph)
                                    ctx.stroke()
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    property int draggingNode: -1
                                    property bool scrubbing: false

                                    onDoubleClicked: function(mouse) {
                                        if (mouse.x >= speedRampCanvas.padL &&
                                            mouse.x <= width - speedRampCanvas.padR) {
                                            panel.workspace.inspector.addSpeedRampNode(
                                                speedRampCanvas.xToU(mouse.x),
                                                speedRampCanvas.yToSpeed(mouse.y))
                                        }
                                    }

                                    onPressed: function(mouse) {
                                        var nodes = panel.workspace.inspector.speedRampNodes
                                        if (nodes) {
                                            for (var i = nodes.length - 1; i >= 0; --i) {
                                                var nx = speedRampCanvas.uToX(nodes[i].u)
                                                var ny = speedRampCanvas.speedToY(nodes[i].speed)
                                                if (Math.hypot(mouse.x - nx, mouse.y - ny) <= 9.5) {
                                                    draggingNode = i
                                                    scrubbing = false
                                                    panel.workspace.inspector.selectSpeedRampNode(i)
                                                    panel.workspace.inspector.beginSpeedRampDrag()
                                                    return
                                                }
                                            }
                                        }
                                        draggingNode = -1
                                        scrubbing = true
                                        panel.workspace.inspector.seekClipNormalizedU(
                                            speedRampCanvas.xToU(mouse.x))
                                    }

                                    onPositionChanged: function(mouse) {
                                        if (!pressed) return
                                        if (draggingNode >= 0) {
                                            var newU = speedRampCanvas.xToU(mouse.x)
                                            var newSpd = Math.round(speedRampCanvas.yToSpeed(mouse.y) * 100.0) / 100.0
                                            panel.workspace.inspector.updateSpeedRampNode(
                                                draggingNode, newU, newSpd, true)
                                        } else if (scrubbing) {
                                            panel.workspace.inspector.seekClipNormalizedU(
                                                speedRampCanvas.xToU(mouse.x))
                                        }
                                    }

                                    onReleased: {
                                        if (draggingNode >= 0) {
                                            panel.workspace.inspector.endSpeedRampDrag()
                                        }
                                        draggingNode = -1
                                        scrubbing = false
                                    }

                                    onCanceled: {
                                        if (draggingNode >= 0) {
                                            panel.workspace.inspector.endSpeedRampDrag()
                                        }
                                        draggingNode = -1
                                        scrubbing = false
                                    }
                                }
                            }
                        }

                        // Node Edit Row (`+ Node` at playhead, `Smooth` / `Linear` easing, `Del Node`)
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4

                            Button {
                                Layout.fillWidth: true
                                implicitHeight: 20
                                text: "+ Node"
                                onClicked: panel.workspace.inspector.addSpeedRampNode(
                                    panel.workspace.inspector.playheadClipNormalizedU,
                                    panel.workspace.inspector.instantaneousSpeed)
                                background: Rectangle {
                                    radius: 3
                                    color: parent.hovered ? "#1E293B" : "#151924"
                                    border.color: "#2D3B4E"
                                }
                                contentItem: Text {
                                    text: parent.text; color: "#D1D5DB"; font.pixelSize: 9
                                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                }
                            }

                            Button {
                                Layout.fillWidth: true
                                implicitHeight: 20
                                text: "Smooth"
                                onClicked: panel.workspace.inspector.setSpeedRampNodeSmooth(
                                    panel.workspace.inspector.selectedRampNodeIndex, true)
                                background: Rectangle {
                                    radius: 3
                                    color: parent.hovered ? "#1E293B" : "#151924"
                                    border.color: "#2D3B4E"
                                }
                                contentItem: Text {
                                    text: parent.text; color: "#A7F3D0"; font.pixelSize: 9
                                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                }
                            }

                            Button {
                                Layout.fillWidth: true
                                implicitHeight: 20
                                text: "Linear"
                                onClicked: panel.workspace.inspector.setSpeedRampNodeSmooth(
                                    panel.workspace.inspector.selectedRampNodeIndex, false)
                                background: Rectangle {
                                    radius: 3
                                    color: parent.hovered ? "#1E293B" : "#151924"
                                    border.color: "#2D3B4E"
                                }
                                contentItem: Text {
                                    text: parent.text; color: "#D1D5DB"; font.pixelSize: 9
                                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                }
                            }

                            Button {
                                Layout.fillWidth: true
                                implicitHeight: 20
                                text: "Del Node"
                                enabled: panel.workspace.inspector.selectedRampNodeIndex > 0 &&
                                         panel.workspace.inspector.selectedRampNodeIndex + 1 < panel.workspace.inspector.speedRampNodes.length
                                onClicked: panel.workspace.inspector.removeSpeedRampNode(
                                    panel.workspace.inspector.selectedRampNodeIndex)
                                background: Rectangle {
                                    radius: 3
                                    color: !parent.enabled ? "#12151E" : (parent.hovered ? "#7F1D1D" : "#3F1219")
                                    border.color: parent.enabled ? "#EF4444" : "#242A3A"
                                }
                                contentItem: Text {
                                    text: parent.text
                                    color: parent.enabled ? "#FECACA" : "#4B5563"
                                    font.pixelSize: 9
                                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: panel.workspace.inspector.speedDurationSummaryText
                        color: "#9CA3AF"
                        font.pixelSize: 10
                        wrapMode: Text.WordWrap
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        CheckBox {
                            id: preservePitchChk
                            text: "Preserve Pitch"
                            checked: panel.workspace.inspector.preservePitch
                            onToggled: panel.workspace.inspector.preservePitch = checked
                            contentItem: Text {
                                leftPadding: preservePitchChk.indicator.width + 6
                                text: preservePitchChk.text
                                color: "#D1D5DB"
                                font.pixelSize: 11
                                verticalAlignment: Text.AlignVCenter
                            }
                        }

                        Item { Layout.fillWidth: true }

                        Button {
                            id: revToggleBtn
                            text: panel.workspace.inspector.clipReversed ? "⇄ Reversed" : "⇄ Reverse"
                            checkable: true
                            checked: panel.workspace.inspector.clipReversed
                            implicitHeight: 24
                            onClicked: panel.workspace.inspector.clipReversed = !panel.workspace.inspector.clipReversed
                            background: Rectangle {
                                radius: 4
                                color: revToggleBtn.checked ? "#78350F" : (revToggleBtn.hovered ? "#222838" : "#181C27")
                                border.color: revToggleBtn.checked ? "#F59E0B" : "#2D3548"
                            }
                            contentItem: Text {
                                leftPadding: 10
                                rightPadding: 10
                                text: revToggleBtn.text
                                color: revToggleBtn.checked ? "#FEF3C7" : "#D1D5DB"
                                font.pixelSize: 10
                                font.weight: Font.DemiBold
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    Rectangle { Layout.fillWidth: true; height: 1; color: "#242A3A" }
                }

                // Video Transform & Crop section
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    visible: panel.workspace.inspector.hasVideoControls

                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: "TRANSFORM & COMPOSITING"
                            color: "#60A5FA"
                            font.pixelSize: 10
                            font.weight: Font.Bold
                            Layout.fillWidth: true
                        }

                        Button {
                            text: panel.workspace.keyframeGraph.panelVisible ? "◆ Curves" : "◇ Curves"
                            implicitHeight: 20
                            onClicked: panel.workspace.keyframeGraph.togglePanel()
                            background: Rectangle {
                                radius: 3
                                color: panel.workspace.keyframeGraph.panelVisible ? "#78350F" : "#181C27"
                                border.color: panel.workspace.keyframeGraph.panelVisible ? "#FBBF24" : "#2D3548"
                            }
                            contentItem: Text {
                                leftPadding: 6
                                rightPadding: 6
                                text: parent.text
                                color: panel.workspace.keyframeGraph.panelVisible ? "#FEF3C7" : "#D1D5DB"
                                font.pixelSize: 9
                                font.weight: Font.DemiBold
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    PropSlider {
                        label: "Opacity"
                        keyframeChannelId: 0
                        value: panel.workspace.inspector.opacity * 100.0
                        minVal: 0.0
                        maxVal: 100.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.opacity = v / 100.0 }
                    }

                    PropSlider {
                        label: "Scale"
                        keyframeChannelId: 3
                        uniformScaleChannel: true
                        value: panel.workspace.inspector.scale * 100.0
                        minVal: 10.0
                        maxVal: 300.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.scale = v / 100.0 }
                    }

                    PropSlider {
                        label: "Position X"
                        keyframeChannelId: 1
                        value: panel.workspace.inspector.posX
                        minVal: -1.5
                        maxVal: 1.5
                        onEdited: function(v) { panel.workspace.inspector.posX = v }
                    }

                    PropSlider {
                        label: "Position Y"
                        keyframeChannelId: 2
                        value: panel.workspace.inspector.posY
                        minVal: -1.5
                        maxVal: 1.5
                        onEdited: function(v) { panel.workspace.inspector.posY = v }
                    }

                    PropSlider {
                        label: "Rotation"
                        keyframeChannelId: 5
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
                        keyframeChannelId: 6
                        value: panel.workspace.inspector.cropLeft * 100.0
                        minVal: 0.0
                        maxVal: 80.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.cropLeft = v / 100.0 }
                    }

                    PropSlider {
                        label: "Crop Right"
                        keyframeChannelId: 8
                        value: panel.workspace.inspector.cropRight * 100.0
                        minVal: 0.0
                        maxVal: 80.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.cropRight = v / 100.0 }
                    }

                    PropSlider {
                        label: "Crop Top"
                        keyframeChannelId: 7
                        value: panel.workspace.inspector.cropTop * 100.0
                        minVal: 0.0
                        maxVal: 80.0
                        decimals: 0
                        suffix: "%"
                        onEdited: function(v) { panel.workspace.inspector.cropTop = v / 100.0 }
                    }

                    PropSlider {
                        label: "Crop Bottom"
                        keyframeChannelId: 9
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
                    visible: panel.workspace.inspector.hasAudioControls
                }

                // Audio Controls section
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    visible: panel.workspace.inspector.hasAudioControls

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
                        }
                    }

                    PropSlider {
                        label: "Volume (Gain)"
                        keyframeChannelId: 10
                        value: panel.workspace.inspector.gainDb
                        minVal: -48.0
                        maxVal: 12.0
                        decimals: 1
                        suffix: " dB"
                        onEdited: function(v) { panel.workspace.inspector.gainDb = v }
                    }

                    PropSlider {
                        label: "Pan (L/R)"
                        keyframeChannelId: 11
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
