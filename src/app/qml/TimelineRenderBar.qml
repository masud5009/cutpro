import QtQuick
import QtQuick.Controls
import CutPro.App

// A thin line on top of the ruler: amber where the timeline may be too slow to play, green where a
// finished rendering is played instead.
Item {
    id: bar
    required property var workspace
    required property double pps
    property double startInsetPx: 0.0
    // Visible part, to leave out what is far away
    required property double viewX
    required property double viewWidth

    height: 3

    Repeater {
        model: bar.workspace.renders.parts
        delegate: Rectangle {
            id: part
            required property var modelData

            x: Math.round(bar.startInsetPx + Number(part.modelData.start) * bar.pps)
            width: Math.max(2, Math.round(bar.startInsetPx + Number(part.modelData.end) * bar.pps) - part.x)
            height: bar.height
            visible: part.x < bar.viewX + bar.viewWidth && part.x + part.width > bar.viewX
            color: part.modelData.done ? Theme.success : Theme.warning
            opacity: 0.85

            HoverHandler { id: over }
            ToolTip.visible: over.hovered
            ToolTip.delay: 400
            ToolTip.text: part.modelData.done ? "Rendered: plays smoothly"
                                              : "May be too slow to play. Render it from the More menu"
        }
    }
}
