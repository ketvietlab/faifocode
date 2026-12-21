// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// Above the composer while a new worktree is being set up, or when its setup needs the user.
Rectangle {
    id: bar
    required property var setup
    readonly property var run: setup.run
    signal opened()
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    objectName: "worktreeSetupBar"
    visible: !!run
    implicitHeight: px(42)
    radius: px(7)
    color: FaifoTheme.t.panelBg
    border.color: run && run.status === "failed" ? FaifoTheme.t.danger : FaifoTheme.t.panelBorder
    FlowText {
        x: bar.px(14)
        anchors.verticalCenter: parent.verticalCenter
        width: details.x - x - bar.px(8)
        wrapMode: Text.NoWrap
        elide: Text.ElideRight
        color: FaifoTheme.t.textMain
        text: {
            if (!bar.run) return ""
            const done = bar.run.steps.filter(s => s.status === "done").length
            if (bar.run.status === "running") return "Setting up " + bar.run.branch + " · step " + Math.min(done + 1, bar.run.steps.length) + " of " + bar.run.steps.length
            if (bar.run.status === "failed") return "Setup of " + bar.run.branch + " failed"
            return bar.run.branch + " is ready"
        }
    }
    FaifoButton {
        id: details
        objectName: "worktreeSetupDetails"
        anchors.right: parent.right
        anchors.rightMargin: bar.px(8)
        anchors.verticalCenter: parent.verticalCenter
        text: "Show"
        controlSize: FaifoTheme.ControlSize.Small
        onClicked: bar.opened()
    }
}
