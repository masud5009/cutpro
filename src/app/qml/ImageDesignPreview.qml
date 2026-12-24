import QtQuick
import CutPro.App

// Draws the layout of a design in miniature.
Rectangle {
    id: root
    required property var design
    color: root.design.background
    border.width: 1
    border.color: Theme.borderStrong
    clip: true

    onDesignChanged: canvas.requestPaint()

    Canvas {
        id: canvas
        anchors.fill: parent
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()

        function outline(ctx, shape, w, h) {
            ctx.beginPath()
            if (shape === 0 || shape === 1) {
                var r = shape === 1 ? Math.min(w, h) * 0.16 : 0
                ctx.roundedRect(-w / 2, -h / 2, w, h, r, r)
            } else if (shape === 3) {
                ctx.moveTo(0, -h / 2)
                ctx.lineTo(w / 2, h / 2)
                ctx.lineTo(-w / 2, h / 2)
                ctx.closePath()
            } else if (shape === 4 || shape === 5) {
                var n = shape === 4 ? 6 : 10
                for (var i = 0; i < n; ++i) {
                    var a = -Math.PI / 2 + i * 2 * Math.PI / n
                    var f = shape === 5 && i % 2 === 1 ? 0.45 : 1
                    ctx.lineTo(Math.cos(a) * f * w / 2, Math.sin(a) * f * h / 2)
                }
                ctx.closePath()
            } else {
                ctx.ellipse(-w / 2, -h / 2, w, h)
            }
        }

        onPaint: {
            var ctx = getContext("2d")
            ctx.reset()
            var list = root.design.elements
            for (var i = 0; i < list.length; ++i) {
                var e = list[i]
                var w = e.w * width
                var h = e.h * height
                ctx.save()
                ctx.translate((e.x + e.w / 2) * width, (e.y + e.h / 2) * height)
                ctx.rotate(e.rotation * Math.PI / 180)
                ctx.globalAlpha = e.opacity
                if (e.type === 1) {
                    outline(ctx, e.shape, Math.max(1, w - 1.5), Math.max(1, h - 1.5))
                    ctx.fillStyle = i % 2 === 0 ? "#8FA6C8" : "#A9BBD6"
                    ctx.fill()
                } else if (e.type === 2) {
                    ctx.fillStyle = e.color
                    ctx.fillRect(-w * 0.4, -h * 0.2, w * 0.8, Math.max(1.5, h * 0.4))
                } else {
                    outline(ctx, e.shape, w, h)
                    ctx.fillStyle = e.color
                    ctx.fill()
                }
                ctx.restore()
            }
        }
    }
}
