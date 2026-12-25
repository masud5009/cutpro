import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// Marks and removes an unwanted object from a video clip without modifying the source file.
StudioSectionCard {
    id: card
    required property var workspace
    readonly property var tools: card.workspace.videoTools
    readonly property bool working: card.tools.job === "remove" ||
                                    card.tools.job === "remove-preview" ||
                                    card.tools.job === "remove-track"

    visible: card.tools.isVideo
    title: "Remove Object"
    iconName: "brush"

    headerRight: [
        StudioBadge {
            visible: card.tools.hasObjectCache || card.tools.hasPartialObjectCache || card.tools.hasPreviewObjectCache
            mono: true
            text: card.tools.hasObjectCache
                  ? "Ready"
                  : (card.tools.hasPartialObjectCache ? "Paused" : "Preview")
            pillColor: card.tools.hasObjectCache
                       ? Theme.successSubtle
                       : (card.tools.hasPartialObjectCache ? Theme.warningSubtle : Theme.tealSubtle)
            pillBorder: card.tools.hasObjectCache
                        ? "#166534"
                        : (card.tools.hasPartialObjectCache ? Theme.warning : Theme.teal)
            labelColor: card.tools.hasObjectCache
                        ? "#86EFAC"
                        : (card.tools.hasPartialObjectCache ? "#FDE68A" : Theme.teal)
        },
        StudioToggle {
            visible: card.tools.hasObjectMarks
            enabled: card.tools.canEditVideo && !card.working
            checked: card.tools.objectRemovalOn
            onToggled: function(on) { card.tools.objectRemovalOn = on }
        }
    ]

    StudioSegmentedControl {
        Layout.fillWidth: true
        controlHeight: 26
        enabled: card.tools.canEditVideo && !card.working
        currentValue: card.tools.objectMarkTool
        items: [
            { label: "Box",   value: 0, tip: "Draw or adjust a box over the object" },
            { label: "Brush", value: 1, tip: "Paint directly over the object" }
        ]
        onSelected: function(v) { card.tools.objectMarkTool = v }
    }

    StudioSlider {
        visible: card.tools.objectMarkTool === 1
        enabled: card.tools.canEditVideo && !card.working
        label: "Brush Size"
        value: card.tools.objectBrushSize * 100.0
        minVal: 0.5
        maxVal: 15.0
        defaultValue: 3.5
        decimals: 1
        suffix: "%"
        onEdited: function(v) { card.tools.objectBrushSize = v / 100.0 }
    }

    Text {
        Layout.fillWidth: true
        visible: card.tools.marking === 3
        text: card.tools.objectMarkTool === 1
              ? "Paint over the unwanted object in the preview. Scrub to any frame to paint a correction."
              : "Place the box around the unwanted object in the preview. Scrub to any frame to adjust."
        color: Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeMicro
        wrapMode: Text.WordWrap
    }

    RowLayout {
        Layout.fillWidth: true
        visible: !card.working
        spacing: 6

        StudioButton {
            Layout.fillWidth: true
            controlHeight: 26
            activeState: card.tools.marking === 3
            iconName: card.tools.objectMarkTool === 1 ? "brush" : "rect-shape"
            enabled: card.tools.canEditVideo && !card.tools.busy
            text: card.tools.marking === 3
                  ? "Done Marking"
                  : (card.tools.hasObjectMarks ? "Edit Mark" : "Mark Object")
            onClicked: {
                if (card.tools.marking === 3) card.tools.cancelMarking()
                else card.tools.startMarkingObject(card.tools.objectMarkTool)
            }
        }

        StudioButton {
            visible: card.tools.hasObjectMarks || card.tools.marking === 3
            controlHeight: 26
            iconName: "target"
            enabled: card.tools.canEditVideo && !card.tools.busy
            text: "Follow"
            tooltipText: "Follow the mark across the clip so you can check and correct any frame"
            onClicked: card.tools.followObjectMarks()
        }
    }

    // Mark keyframe navigation & per-frame correction reset
    RowLayout {
        Layout.fillWidth: true
        visible: card.tools.hasObjectMarks && !card.working
        spacing: 4

        StudioIconButton {
            iconName: "chevron-left"
            buttonSize: 22
            iconSize: 11
            enabled: card.tools.hasPrevObjectMark
            tooltipText: "Previous Marked Frame"
            onClicked: card.tools.seekPrevObjectMark()
        }

        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: card.tools.objectMarkCount +
                  (card.tools.objectMarkCount === 1 ? " mark frame" : " mark frames") +
                  (card.tools.atObjectMarkKeyframe
                   ? "  ·  On keyframe"
                   : (card.tools.objectTracked ? "  ·  Followed" : ""))
            color: card.tools.atObjectMarkKeyframe ? Theme.accent : Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeMicro
            elide: Text.ElideRight
        }

        StudioIconButton {
            iconName: "chevron-right"
            buttonSize: 22
            iconSize: 11
            enabled: card.tools.hasNextObjectMark
            tooltipText: "Next Marked Frame"
            onClicked: card.tools.seekNextObjectMark()
        }

        StudioIconButton {
            visible: card.tools.atObjectMarkKeyframe
            iconName: "reset"
            buttonSize: 22
            iconSize: 11
            enabled: card.tools.canEditVideo && !card.tools.busy
            tooltipText: "Remove Correction on This Frame"
            onClicked: card.tools.removeObjectMarkAtPlayhead()
        }
    }

    Rectangle {
        Layout.fillWidth: true
        visible: card.tools.objectCacheMissing && !card.working
        implicitHeight: missingRow.implicitHeight + 12
        radius: Theme.radiusControl
        color: Theme.warningSubtle
        border.color: Theme.warning

        RowLayout {
            id: missingRow
            anchors.fill: parent
            anchors.margins: 6
            spacing: 6

            StudioIcon { name: "warning"; size: 13; iconColor: Theme.warning }
            Text {
                Layout.fillWidth: true
                text: "Cached frames were cleared. Rebuild to show the clean clip."
                color: "#FEF3C7"
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                wrapMode: Text.WordWrap
            }
        }
    }

    StudioSlider {
        enabled: card.tools.canEditVideo && !card.working
        label: "Edge Blend"
        value: card.tools.objectEdgeBlend * 100.0
        minVal: 0.0
        maxVal: 100.0
        defaultValue: 35.0
        decimals: 0
        suffix: "%"
        onDragStarted: card.tools.beginAdjust()
        onDragEnded: card.tools.beginAdjust()
        onEdited: function(v) { card.tools.objectEdgeBlend = v / 100.0 }
    }

    StudioToggle {
        Layout.fillWidth: true
        visible: card.tools.lamaAvailable
        enabled: card.tools.canEditVideo && !card.working
        label: "Use LaMa Model for Unseen Areas"
        checked: card.tools.useLamaModel
        onToggled: function(on) { card.tools.useLamaModel = on }
    }

    RowLayout {
        Layout.fillWidth: true
        visible: !card.working
        spacing: 6

        StudioButton {
            visible: card.tools.hasObjectMarks || card.tools.marking === 3
            controlHeight: 26
            iconName: "play"
            enabled: card.tools.canEditVideo && !card.tools.busy
            text: "Quick Preview"
            tooltipText: "Preview a short 1.5 s range around the playhead first"
            onClicked: card.tools.previewObjectRemoval(1.5)
        }

        StudioButton {
            Layout.fillWidth: true
            controlHeight: 26
            primary: !card.tools.hasObjectCache && (card.tools.hasObjectMarks || card.tools.marking === 3)
            iconName: "wand"
            enabled: card.tools.canEditVideo && !card.tools.busy &&
                     (card.tools.hasObjectMarks || card.tools.marking === 3)
            text: card.tools.hasPartialObjectCache
                  ? "Continue"
                  : (card.tools.objectCacheMissing
                     ? "Rebuild"
                     : (card.tools.hasObjectCache ? "Rebuild Clip" : "Remove Object"))
            onClicked: card.tools.startObjectRemoval()
        }

        StudioIconButton {
            visible: card.tools.hasObjectMarks
            enabled: card.tools.canEditVideo && !card.tools.busy
            iconName: "trash"
            buttonSize: 26
            tooltipText: "Clear Object Removal"
            onClicked: card.tools.clearObjectRemoval()
        }
    }

    StudioButton {
        Layout.fillWidth: true
        visible: card.working
        controlHeight: 26
        danger: true
        iconName: "close"
        text: "Stop"
        onClicked: card.tools.cancel()
    }

    ProgressBar {
        Layout.fillWidth: true
        visible: card.working
        from: 0.0
        to: 1.0
        value: card.tools.progress
    }

    RowLayout {
        Layout.fillWidth: true
        visible: card.working && card.tools.remainingTimeText.length > 0
        spacing: 6

        Text {
            Layout.fillWidth: true
            text: card.tools.remainingTimeText
            color: Theme.textSecondary
            font.family: Theme.fontMono
            font.pixelSize: Theme.sizeMicro
            horizontalAlignment: Text.AlignRight
        }
    }

    Text {
        Layout.fillWidth: true
        visible: card.working || (card.tools.statusFor === "remove" && card.tools.statusText.length > 0)
        text: card.tools.statusText
        color: card.tools.statusIsError ? Theme.warning : Theme.textMuted
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeSection
        wrapMode: Text.WordWrap
    }
}
