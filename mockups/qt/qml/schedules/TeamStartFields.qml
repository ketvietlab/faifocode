// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo
import "ScheduleRules.js" as Rules

Column {
    id: fields
    property string startHint: "The leader starts planning at "
    // New team's cell, with the choice above and short fields under their labels; without the
    // choice, the popover's rows.
    property bool showStartChoice: true
    property var copy: source => source
    property bool scheduled: false
    // Set by the form that owns these fields; reset() leaves it alone, so a binding stays.
    property bool tried: false
    property alias date: dateField.text
    property alias time: timeField.text
    readonly property string zone: Rules.zones[zoneField.currentIndex]
    readonly property string problem: scheduled ? Rules.startError(date, time, zone) : ""
    readonly property var problems: tried && scheduled ? Rules.startProblems(date, time, zone) : ({ date: "", time: "" })
    spacing: FaifoTheme.px(8, FaifoTheme.zoom)
    function reset() { scheduled = false; date = "2026-11-13"; time = "22:00"; zoneField.currentIndex = 0 }
    // Puts the keyboard on the field that is wrong; false when none is.
    function focusProblem() {
        const wrong = problems.date !== "" ? dateField : problems.time !== "" ? timeField : null
        if (wrong) wrong.forceActiveFocus()
        return wrong !== null
    }
    function setZone(zone) { zoneField.currentIndex = Math.max(0, Rules.zones.indexOf(zone)) }
    function preset(tomorrow) { scheduled = true; date = tomorrow ? "2026-11-14" : "2026-11-13"; time = tomorrow ? "08:00" : "22:00" }
    TeamField {
        visible: fields.showStartChoice
        width: parent.width
        label: fields.copy("Start")
        TeamSegments {
            objectName: "newTeamStart"
            Accessible.name: fields.copy("Start")
            options: [fields.copy("Right now"), fields.copy("Scheduled")]
            chosen: fields.scheduled ? 1 : 0
            onActivated: index => fields.scheduled = index === 1
        }
    }
    Column {
        visible: fields.scheduled
        width: parent.width
        spacing: FaifoTheme.px(10, FaifoTheme.zoom)
        Flow {
            width: parent.width
            spacing: FaifoTheme.px(6, FaifoTheme.zoom)
            FaifoButton { controlSize: fields.showStartChoice ? FaifoTheme.ControlSize.Small : FaifoTheme.ControlSize.Medium; text: "Tonight at 22:00"; onClicked: fields.preset(false) }
            FaifoButton { controlSize: fields.showStartChoice ? FaifoTheme.ControlSize.Small : FaifoTheme.ControlSize.Medium; text: "Tomorrow at 08:00"; onClicked: fields.preset(true) }
            FaifoButton { controlSize: fields.showStartChoice ? FaifoTheme.ControlSize.Small : FaifoTheme.ControlSize.Medium; text: "Custom"; onClicked: dateField.forceActiveFocus() }
        }
        FaifoFieldRow {
            objectName: "startDateRow"
            width: parent.width; stacked: fields.showStartChoice; label: "Date"; error: fields.problems.date; help: "YYYY-MM-DD · 1 minute to 30 days from now"
            Item {
                implicitHeight: dateField.implicitHeight
                FaifoTextField {
                    id: dateField; objectName: "startDate"
                    width: fields.showStartChoice ? FaifoTheme.px(112, FaifoTheme.zoom) : parent.width; text: "2026-11-13"
                    invalid: fields.problems.date !== ""
                    Accessible.name: "Start date"; Accessible.description: fields.problems.date
                }
            }
        }
        FaifoFieldRow {
            objectName: "startTimeRow"
            width: parent.width; stacked: fields.showStartChoice; label: "Time"; error: fields.problems.time
            Item {
                implicitHeight: timeField.implicitHeight
                FaifoTextField {
                    id: timeField; objectName: "startTime"
                    width: fields.showStartChoice ? FaifoTheme.px(72, FaifoTheme.zoom) : parent.width; text: "22:00"
                    invalid: fields.problems.time !== ""
                    Accessible.name: "Start time"; Accessible.description: fields.problems.time
                }
            }
        }
        FaifoFieldRow {
            width: parent.width; stacked: fields.showStartChoice; label: "Time zone"
            FaifoSelect { id: zoneField; width: parent.width; model: Rules.zones; Accessible.name: "Start time zone" }
        }
        // Only a start that can happen is promised.
        ScheduleText {
            objectName: "startSummary"
            visible: fields.problem === ""
            width: parent.width
            text: "→ " + fields.startHint + fields.time
            color: FaifoTheme.t.textSecondary
        }
    }
}
