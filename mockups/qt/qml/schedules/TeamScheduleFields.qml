// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import FaifoCodeMock.Native
import "ScheduleRules.js" as Rules

Column {
    id: fields
    property string goal: ""
    property bool tried: false
    property alias scheduled: start.scheduled
    property alias date: start.date
    property alias time: start.time
    readonly property string zone: start.zone
    readonly property var recurringDraft: repeat.draft
    readonly property bool recurring: repeat.selection > 0
    readonly property string workOrder: order.text
    readonly property string problem: start.problem || (recurring ? Rules.error(Object.assign({}, recurringDraft, { name: "Team work order", prompt: workOrder })) : "")
    function reset() { tried = false; start.reset(); repeat.reset(); order.text = Qt.binding(() => fields.goal) }
    function preset(tomorrow) { start.preset(tomorrow) }
    function previewRepeat() { repeat.selection = 1 }
    property string language: "en"
    function copy(source) { return Mock.teamText(language, source) }
    spacing: FaifoTheme.px(12, FaifoTheme.zoom)
    TeamFieldGrid {
        id: grid
        width: parent.width
        most: 2
        TeamStartFields {
            id: start
            Layout.preferredWidth: grid.span(1)
            Layout.alignment: Qt.AlignTop
            tried: fields.tried
            copy: fields.copy
        }
        ScheduleRepeatFields {
            id: repeat
            Layout.preferredWidth: grid.span(1)
            Layout.alignment: Qt.AlignTop
            compact: true
            copy: fields.copy
        }
    }
    FaifoFieldRow {
        width: parent.width; visible: fields.recurring; label: "Work order each run"; stacked: true
        help: "The leader receives this work order on every run."
        error: fields.tried && !order.text.trim() ? "Work order is required" : ""
        FaifoTextArea { id: order; width: parent.width; text: fields.goal; minimumLines: 2; maximumLines: 4; Accessible.name: "Work order each run" }
    }
    // Start shows its own problem under its fields, and so does an empty work order.
    ScheduleText {
        visible: fields.tried && start.problem === "" && order.text.trim() !== "" && fields.problem !== ""
        width: parent.width; text: fields.problem; color: FaifoTheme.t.danger
    }
}
