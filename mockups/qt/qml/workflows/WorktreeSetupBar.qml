// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// Above the composer: a new worktree that is ready to use, or a setup that the user asked for.
Rectangle {
    id: bar
    required property var setup
    readonly property var run: setup.run
    readonly property var latest: setup.latest
    signal opened()
    signal setupRequested()
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    objectName: "worktreeSetupBar"
    visible: !!run || !!latest
    implicitHeight: px(42)
    radius: px(7)
    color: FaifoTheme.t.panelBg
    border.color: run && run.status === "failed" ? FaifoTheme.t.danger : FaifoTheme.t.panelBorder
    FlowText {
        x: bar.px(14)
        anchors.verticalCenter: parent.verticalCenter
        width: (dismiss.visible ? dismiss.x : details.x) - x - bar.px(8)
        wrapMode: Text.NoWrap
        elide: Text.ElideRight
        color: FaifoTheme.t.textMain
        text: {
            if (!bar.run) return bar.latest ? bar.latest.branch + " is ready to read, edit and review" : ""
            const done = bar.run.steps.filter(s => s.status === "done").length
            if (bar.run.status === "running") return "Setting up " + bar.run.branch + " · step " + Math.min(done + 1, bar.run.steps.length) + " of " + bar.run.steps.length
            if (bar.run.status === "waiting") return "Setup of " + bar.run.branch + " waits for another one on " + bar.run.machine
            if (bar.run.status === "failed") return "Setup of " + bar.run.branch + " failed"
            return bar.run.branch + (bar.run.status === "done" ? " is set up" : " is ready, without setup")
        }
    }
    FaifoButton {
        id: dismiss
        objectName: "worktreeReadyDismiss"
        visible: !bar.run
        anchors.right: details.left
        anchors.rightMargin: bar.px(4)
        anchors.verticalCenter: parent.verticalCenter
        text: "Dismiss"
        variant: FaifoTheme.ButtonVariant.Ghost
        controlSize: FaifoTheme.ControlSize.Small
        onClicked: bar.setup.latest = null
    }
    FaifoButton {
        id: details
        objectName: "worktreeSetupDetails"
        anchors.right: parent.right
        anchors.rightMargin: bar.px(8)
        anchors.verticalCenter: parent.verticalCenter
        text: bar.run ? "Show" : "Set up or test…"
        controlSize: FaifoTheme.ControlSize.Small
        onClicked: bar.run ? bar.opened() : bar.setupRequested()
    }
}
