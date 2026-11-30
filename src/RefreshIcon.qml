import QtQuick

// A circular arrow drawn to match the stroke of the other header buttons, in
// place of the ↻ glyph, which monospace fonts draw small and lopsided. It
// turns while the deck is checking for mail.
Canvas {
    id: icon

    property color color: theme.foreground
    property bool spinning: false

    implicitWidth: 22
    implicitHeight: 22
    onColorChanged: requestPaint()

    onPaint: {
        const ctx = getContext("2d")
        ctx.reset()
        const c = width / 2, r = width * 0.36, line = Math.max(2, width * 0.09)
        ctx.strokeStyle = icon.color
        ctx.fillStyle = icon.color
        ctx.lineWidth = line
        ctx.lineCap = "round"
        // Most of a circle, open at the top right where the arrow points in.
        const start = -Math.PI * 0.35, end = start + Math.PI * 1.6
        ctx.beginPath()
        ctx.arc(c, c, r, start, end)
        ctx.stroke()
        // The arrowhead at the arc's end, pointing along it.
        const x = c + r * Math.cos(end), y = c + r * Math.sin(end)
        const along = end + Math.PI / 2, size = line * 2.2
        ctx.beginPath()
        ctx.moveTo(x + size * Math.cos(along), y + size * Math.sin(along))
        ctx.lineTo(x + size * Math.cos(along + 2.3), y + size * Math.sin(along + 2.3))
        ctx.lineTo(x + size * Math.cos(along - 2.3), y + size * Math.sin(along - 2.3))
        ctx.closePath()
        ctx.fill()
    }

    RotationAnimation on rotation {
        running: icon.spinning
        loops: Animation.Infinite
        from: 0
        to: 360
        duration: 900
        onRunningChanged: if (!running) icon.rotation = 0
    }
}
