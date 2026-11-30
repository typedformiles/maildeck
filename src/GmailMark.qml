import QtQuick

// Gmail's M, the sides and fold of an envelope, drawn in one colour so it
// follows the theme like everything else in the deck.
Canvas {
    id: mark

    property color color: theme.accent

    implicitWidth: 30
    implicitHeight: 23
    onColorChanged: requestPaint()

    onPaint: {
        const ctx = getContext("2d")
        ctx.reset()
        const line = Math.max(2.5, width * 0.15)
        const left = line / 2, right = width - line / 2
        const top = line / 2, bottom = height - line / 2
        ctx.strokeStyle = mark.color
        ctx.lineWidth = line
        ctx.lineCap = "round"
        ctx.lineJoin = "round"
        ctx.beginPath()
        ctx.moveTo(left, bottom)
        ctx.lineTo(left, top)
        ctx.lineTo(width / 2, top + (bottom - top) * 0.55)
        ctx.lineTo(right, top)
        ctx.lineTo(right, bottom)
        ctx.stroke()
    }
}
