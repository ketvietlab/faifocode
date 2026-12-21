// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// The steps of a setup or a build, with the output of a step that ended.
Column {
    id: progress
    required property var run
    property string stepName: "setupStep"
    // Setup commands are left out by the user; the steps of a build stop with the one before.
    property string skippedText: "left out"
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    spacing: px(10)
    Repeater {
        model: progress.run ? progress.run.steps : []
        Item {
            id: step
            required property var modelData
            required property int index
            readonly property bool failed: modelData.status === "failed"
            objectName: progress.stepName + index
            width: progress.width
            implicitHeight: body.implicitHeight
            FaifoActivityIndicator { visible: step.modelData.status === "running"; y: progress.px(3) }
            FaifoIcon {
                visible: step.modelData.status !== "running"
                y: progress.px(1)
                box: progress.px(15)
                name: ({ done: "check", reused: "check", failed: "error", skipped: "slash" })[step.modelData.status] || "circle"
                color: ({ done: FaifoTheme.t.success, failed: FaifoTheme.t.danger })[step.modelData.status] || FaifoTheme.t.textMuted
            }
            Column {
                id: body
                x: progress.px(28)
                width: parent.width - x
                spacing: progress.px(6)
                FlowText {
                    width: parent.width
                    wrapMode: Text.WrapAnywhere
                    font.family: step.modelData.command ? FaifoTheme.monoFontFamily : FaifoTheme.fontFamily
                    color: ["waiting", "skipped", "reused"].includes(step.modelData.status) ? FaifoTheme.t.textMuted : FaifoTheme.t.textMain
                    text: step.modelData.title + (step.modelData.status === "skipped" ? " · " + progress.skippedText : step.modelData.status === "reused" ? " · not needed" : "")
                }
                FaifoCodeBlock { visible: step.failed; width: parent.width; code: step.modelData.output }
                FlowText { visible: !step.failed && text !== ""; width: parent.width; size: 12; text: step.modelData.output }
            }
        }
    }
}
