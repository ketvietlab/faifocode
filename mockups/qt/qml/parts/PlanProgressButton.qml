// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// Conversation-specific composition: kit button + progress geometry and semantic tokens.
// Usage-ring colours indicate capacity pressure, so they must not colour plan completion.
FaifoIconButton {
    id: button
    property var run: null
    readonly property real progress: run && run.planCreated ? run.completed / run.tasks.length : 0
    readonly property var ringRecipe: FaifoTheme.usageRingRecipe(FaifoTheme.dark, FaifoTheme.zoom, 0, false)
    readonly property var progressRecipe: FaifoTheme.progressRecipe(FaifoTheme.dark, FaifoTheme.zoom)
    readonly property color arcColor: run && run.status === "complete" ? FaifoTheme.t.success
        : run && ["blocked", "limit"].includes(run.status) ? FaifoTheme.t.warning
        : run && run.status === "paused" ? FaifoTheme.t.textMuted : progressRecipe.fill

    objectName: "conversationPlanButton"
    iconName: "check-all"
    glyphSize: FaifoTheme.px(12, FaifoTheme.zoom)
    text: "Plan · " + (run && run.planCreated ? run.completed + "/" + run.tasks.length + " verified · " : "")
        + (run ? run.statusLabel(run.status) : "Not created")

    Canvas {
        id: ring
        anchors.centerIn: parent
        width: FaifoTheme.px(24, FaifoTheme.zoom)
        height: width
        readonly property real value: button.progress
        readonly property real stroke: button.ringRecipe.stroke
        readonly property color track: button.progressRecipe.track
        readonly property color arc: button.arcColor
        onValueChanged: requestPaint()
        onStrokeChanged: requestPaint()
        onTrackChanged: requestPaint()
        onArcChanged: requestPaint()
        onWidthChanged: requestPaint()
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            const radius = (width - stroke) / 2
            ctx.lineWidth = stroke
            ctx.strokeStyle = track
            ctx.beginPath()
            ctx.arc(width / 2, height / 2, radius, 0, 2 * Math.PI)
            ctx.stroke()
            if (value > 0) {
                ctx.strokeStyle = arc
                ctx.lineCap = "round"
                ctx.beginPath()
                ctx.arc(width / 2, height / 2, radius, -Math.PI / 2,
                        -Math.PI / 2 + 2 * Math.PI * Math.min(1, value))
                ctx.stroke()
            }
        }
    }
}
