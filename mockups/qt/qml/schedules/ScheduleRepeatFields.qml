// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo
import "ScheduleRules.js" as Rules

Column {
    id: fields
    property bool allowOff: true
    // New team's cell: labels above, short fields.
    property bool compact: false
    property var copy: source => source
    property int selection: 0
    // Set by the form that owns these fields; reset() leaves it alone, so a binding stays.
    property bool tried: false
    property alias time: timeField.text
    property alias hours: hoursField.text
    property var days: [1,2,3,4,5]
    readonly property string zone: Rules.zones[zonePicker.currentIndex]
    readonly property var draft: ({ rule: selection, time: time, zone: zone, hours: hours, days: days })
    readonly property var found: Rules.repeatProblems(draft)
    readonly property var problems: tried && selection > 0 ? found : ({ time: "", days: "", hours: "" })
    spacing: FaifoTheme.px(8, FaifoTheme.zoom)
    // Puts the keyboard on the field that is wrong; false when none is.
    function focusProblem() {
        const wrong = problems.days !== "" ? dayButtons.children[0] : problems.hours !== "" ? hoursField : problems.time !== "" ? timeField : null
        if (wrong) wrong.forceActiveFocus()
        return wrong !== null
    }
    function setZone(zone) { zonePicker.currentIndex = Math.max(0, Rules.zones.indexOf(zone)) }
    function reset() { selection = 0; time = "08:00"; hours = "4"; days = [1,2,3,4,5]; zonePicker.currentIndex = 0 }
    FaifoFieldRow {
        width: parent.width; label: fields.copy("Repeat"); stacked: fields.compact
        Item {
            implicitHeight: repeatPicker.implicitHeight
            TeamFitSelect {
                id: repeatPicker
                objectName: fields.compact ? "newTeamRepeat" : ""
                width: fields.compact ? Math.min(fit, parent.width) : parent.width
                model: (fields.allowOff ? ["Off"] : []).concat(["Every day", "Weekdays", "Weekly", "Every N hours"]).map(text => fields.copy(text))
                currentIndex: fields.allowOff ? fields.selection : Math.max(0, fields.selection - 1)
                onActivated: index => fields.selection = index + (fields.allowOff ? 0 : 1)
                Accessible.name: fields.copy("Repeat")
            }
        }
    }
    Column {
        width: parent.width; visible: fields.selection > 0; spacing: FaifoTheme.px(8, FaifoTheme.zoom)
        Flow {
            id: dayButtons
            visible: fields.selection === 3; width: parent.width; spacing: FaifoTheme.px(4, FaifoTheme.zoom)
            Repeater {
                model: [1,2,3,4,5,6,0]
                FaifoButton {
                    required property int modelData
                    text: Rules.days[modelData]
                    variant: fields.days.includes(modelData) ? FaifoTheme.ButtonVariant.Primary : FaifoTheme.ButtonVariant.Secondary
                    Accessible.name: text + (fields.days.includes(modelData) ? ", selected" : ", not selected")
                    onClicked: fields.days = fields.days.includes(modelData) ? fields.days.filter(d => d !== modelData) : fields.days.concat([modelData])
                }
            }
        }
        ScheduleText {
            objectName: "repeatDaysError"
            visible: fields.problems.days !== ""; width: parent.width
            text: fields.problems.days; color: FaifoTheme.t.danger
            font.pixelSize: FaifoTheme.fieldRowRecipe(FaifoTheme.dark, FaifoTheme.zoom).helpPixels
            Accessible.role: Accessible.AlertMessage
        }
        FaifoFieldRow {
            objectName: "repeatHoursRow"
            width: parent.width; visible: fields.selection === 4; stacked: fields.compact; label: "Every N hours"; error: fields.problems.hours
            Item {
                implicitHeight: hoursField.implicitHeight
                FaifoTextField {
                    id: hoursField; objectName: "repeatHours"
                    width: fields.compact ? FaifoTheme.px(72, FaifoTheme.zoom) : parent.width; text: "4"
                    invalid: fields.problems.hours !== ""
                    Accessible.name: "Hours between runs"; Accessible.description: fields.problems.hours
                }
            }
        }
        FaifoFieldRow {
            objectName: "repeatTimeRow"
            width: parent.width; stacked: fields.compact; label: "Time"; error: fields.problems.time
            Item {
                implicitHeight: timeField.implicitHeight
                FaifoTextField {
                    id: timeField; objectName: "repeatTime"
                    width: fields.compact ? FaifoTheme.px(72, FaifoTheme.zoom) : parent.width; text: "08:00"
                    invalid: fields.problems.time !== ""
                    Accessible.name: "Repeat time"; Accessible.description: fields.problems.time
                }
            }
        }
        FaifoFieldRow {
            width: parent.width; stacked: fields.compact; label: "Time zone"
            FaifoSelect { id: zonePicker; width: parent.width; model: Rules.zones; Accessible.name: "Repeat time zone" }
        }
        // No next run is promised for a time or an interval that cannot be saved.
        ScheduleText {
            objectName: "repeatSummary"
            visible: fields.found.time === "" && fields.found.hours === "" && fields.problems.days === ""
            width: parent.width; text: Rules.liveSummary(fields.draft)
            color: FaifoTheme.t.accentText; font.pixelSize: FaifoTheme.px(12, FaifoTheme.zoom)
        }
    }
}
