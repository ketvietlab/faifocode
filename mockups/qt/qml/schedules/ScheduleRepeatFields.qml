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
    property alias time: timeField.text
    property alias hours: hoursField.text
    property var days: [1,2,3,4,5]
    readonly property string zone: Rules.zones[zonePicker.currentIndex]
    readonly property var draft: ({ rule: selection, time: time, zone: zone, hours: hours, days: days })
    spacing: FaifoTheme.px(8, FaifoTheme.zoom)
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
        FaifoFieldRow {
            width: parent.width; visible: fields.selection === 4; stacked: fields.compact; label: "Every N hours"
            Item {
                implicitHeight: hoursField.implicitHeight
                FaifoTextField { id: hoursField; width: fields.compact ? FaifoTheme.px(72, FaifoTheme.zoom) : parent.width; text: "4"; Accessible.name: "Hours between runs" }
            }
        }
        FaifoFieldRow {
            width: parent.width; stacked: fields.compact; label: "Time"
            Item {
                implicitHeight: timeField.implicitHeight
                FaifoTextField { id: timeField; width: fields.compact ? FaifoTheme.px(72, FaifoTheme.zoom) : parent.width; text: "08:00"; Accessible.name: "Repeat time" }
            }
        }
        FaifoFieldRow {
            width: parent.width; stacked: fields.compact; label: "Time zone"
            FaifoSelect { id: zonePicker; width: parent.width; model: Rules.zones; Accessible.name: "Repeat time zone" }
        }
        ScheduleText { width: parent.width; text: Rules.liveSummary(fields.draft); color: FaifoTheme.t.accentText; font.pixelSize: FaifoTheme.px(12, FaifoTheme.zoom) }
    }
}
