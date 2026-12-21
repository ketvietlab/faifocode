// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// Above the composer: a new worktree that is ready to use, or one setup that the user asked for.
Rectangle {
    id: bar
    property var run: null
    property var created: null
    readonly property bool ended: !!run && ["done", "skipped"].includes(run.status)
    signal opened()
    signal dismissed()
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    objectName: run ? "setupBar-" + run.branch : "worktreeReadyBar"
    visible: !!run || !!created
    // Beside a narrow conversation the buttons go under the text.
    readonly property bool stacked: width < px(440)
    implicitHeight: stacked ? label.implicitHeight + details.height + px(26) : px(42)
    radius: px(7)
    color: FaifoTheme.t.panelBg
    border.color: run && run.status === "failed" ? FaifoTheme.t.danger : run && run.status === "blocked" ? FaifoTheme.t.warning : FaifoTheme.t.panelBorder
    FlowText {
        id: label
        x: bar.px(14)
        y: bar.stacked ? bar.px(10) : (bar.height - height) / 2
        width: (bar.stacked ? bar.width - bar.px(6) : dismiss.visible ? dismiss.x : details.x) - x - bar.px(8)
        wrapMode: bar.stacked ? Text.Wrap : Text.NoWrap
        elide: bar.stacked ? Text.ElideNone : Text.ElideRight
        color: FaifoTheme.t.textMain
        text: {
            if (!bar.run) return bar.created ? bar.created.branch + " is ready to read, edit and review" : ""
            const done = bar.run.steps.filter(s => s.status === "done").length
            if (bar.run.status === "running") return "Setting up " + bar.run.branch + " · step " + Math.min(done + 1, bar.run.steps.length) + " of " + bar.run.steps.length
            if (bar.run.status === "waiting") return "Setup of " + bar.run.branch + " waits for another one on " + bar.run.machine
            if (bar.run.status === "blocked") return "Setup of " + bar.run.branch + " changed and needs your approval"
            if (bar.run.status === "failed") return "Setup of " + bar.run.branch + " failed"
            return bar.run.branch + (bar.run.status === "done" ? " is set up" : " is ready, without setup")
        }
    }
    FaifoButton {
        id: dismiss
        objectName: bar.run ? "setupDismiss-" + bar.run.branch : "worktreeReadyDismiss"
        visible: !bar.run || bar.ended
        anchors.right: details.left
        anchors.rightMargin: bar.px(4)
        y: details.y
        text: "Dismiss"
        variant: FaifoTheme.ButtonVariant.Ghost
        controlSize: FaifoTheme.ControlSize.Small
        onClicked: bar.dismissed()
    }
    FaifoButton {
        id: details
        objectName: bar.run ? "setupShow-" + bar.run.branch : "worktreeReadySetUp"
        anchors.right: parent.right
        anchors.rightMargin: bar.px(8)
        y: bar.stacked ? bar.height - height - bar.px(8) : (bar.height - height) / 2
        text: bar.run ? "Show" : "Set up or test…"
        controlSize: FaifoTheme.ControlSize.Small
        onClicked: bar.opened()
    }
}
