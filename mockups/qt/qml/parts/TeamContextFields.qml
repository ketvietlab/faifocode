// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import FaifoCodeMock
import FaifoCodeMock.Native
import "TeamContext.js" as Context

// New team: one context limit for each role, below the members it applies to. A developer's
// turn and rest limits start from their defaults and are in the team's Context… settings.
Column {
    id: fields

    property string language: "en"
    property int reviewers: 1
    readonly property bool valid: roles.every(role => !row(role).enabled || row(role).valid)
    readonly property var roles: ["leader", "developer", "reviewer"]
    // Rows exist once the repeater has filled; the count makes `valid` follow it.
    function row(role) {
        const item = rows.count === 3 ? rows.itemAt(roles.indexOf(role)) : null
        return item ? item.control : { enabled: false, valid: true, value: Context.kinds[role].standard }
    }
    readonly property var limits: Object.assign(Context.defaults(), {
        leader: row("leader").value, developer: row("developer").value,
        reviewer: reviewers > 0 ? row("reviewer").value : Context.kinds.reviewer.standard })

    function copy(source) { return Mock.teamText(language, source) }
    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function reset() { roles.forEach(role => row(role).load(Context.kinds[role].standard)) }
    // Shows what is wrong and goes to it; false when a limit cannot be used.
    function check() {
        const wrong = roles.find(role => row(role).enabled && !row(role).valid)
        roles.forEach(role => row(role).checked = true)
        return wrong === undefined
    }

    spacing: px(8)

    Text {
        width: parent.width
        text: fields.copy("Context limits")
        color: FaifoTheme.t.textMain
        font.family: FaifoTheme.fontFamily
        font.pixelSize: fields.px(13)
        font.weight: Font.Medium
        Accessible.role: Accessible.Heading
    }
    Text {
        width: parent.width
        text: fields.copy("What happens once a member's context passes its limit. Compacting goes on from a summary of the conversation; a new context starts from a summary of the task.")
        color: FaifoTheme.t.textSecondary
        font.family: FaifoTheme.fontFamily
        font.pixelSize: fields.px(12)
        wrapMode: Text.Wrap
    }
    Repeater {
        id: rows
        model: fields.roles
        Column {
            id: line
            required property string modelData
            readonly property alias control: control
            readonly property bool present: modelData !== "reviewer" || fields.reviewers > 0
            readonly property string label: fields.copy(modelData === "leader" ? "Leader" : modelData === "developer" ? "Developers" : "Reviewers")
            width: fields.width
            spacing: fields.px(4)

            Item {
                width: parent.width
                height: control.implicitHeight
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: fields.px(96)
                    text: line.label
                    color: line.present ? FaifoTheme.t.textMain : FaifoTheme.t.textDisabled
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: fields.px(13)
                    elide: Text.ElideRight
                }
                TeamContextLimit {
                    id: control
                    objectName: "newTeamContext-" + line.modelData
                    x: fields.px(104)
                    width: parent.width - x
                    height: implicitHeight
                    enabled: line.present
                    kind: line.modelData
                    name: fields.copy("Context limit: %1").arg(line.label)
                    language: fields.language
                    note: !line.present ? fields.copy("No reviewer: the leader reviews")
                        : line.modelData === "developer"
                          ? (value === 0 ? fields.copy("Turns and rest still count") : fields.copy("New context on the next wake"))
                          : value === 0 ? fields.copy("Only auto-compact applies") : fields.copy("Compacts after the turn")
                }
            }
            Text {
                visible: text !== ""
                x: fields.px(104)
                width: parent.width - x
                text: control.error !== "" ? control.error : line.present ? control.range : ""
                color: control.error !== "" ? FaifoTheme.t.danger : FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: fields.px(12)
                wrapMode: Text.Wrap
            }
        }
    }
}
