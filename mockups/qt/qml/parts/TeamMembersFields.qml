// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import FaifoCodeMock
import FaifoCodeMock.Native
import "TeamContext.js" as Context

// New team's members, one row for each role: how many, the model and effort they use, and the
// context limit beside them. A developer's turn and rest limits start from their defaults and are
// in the team's Context… settings. In a narrow dialog the limit goes under the model.
Column {
    id: fields

    property string language: "en"
    // The planned count and agent of each role, and the words for an agent.
    property var plan
    property var agentText: role => ""
    property int mostDevelopers: 5
    property int mostReviewers: 2
    property string advice
    signal countChosen(string role, int count)
    signal agentRequested(string role)

    readonly property var roles: ["leader", "developer", "reviewer"]
    readonly property bool wide: width >= px(600)
    readonly property real agentX: px(184)
    readonly property real contextWidth: px(236)
    readonly property real contextX: wide ? width - contextWidth : width - px(104) >= contextWidth ? px(104) : 0
    // Rows exist once the repeater has filled; the count makes the limits follow it.
    function row(role) {
        const item = rows.count === 3 ? rows.itemAt(roles.indexOf(role)) : null
        return item ? item.control : { enabled: false, valid: true, value: Context.kinds[role].standard }
    }
    readonly property var limits: Object.assign(Context.defaults(), {
        leader: row("leader").value, developer: row("developer").value,
        reviewer: plan.reviewer.count > 0 ? row("reviewer").value : Context.kinds.reviewer.standard })

    function copy(source) { return Mock.teamText(language, source) }
    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function reset() { roles.forEach(role => row(role).load(Context.kinds[role].standard)) }
    // Shows what is wrong with the limits; false when one cannot be used.
    function check() {
        roles.forEach(role => row(role).checked = true)
        return roles.every(role => !row(role).enabled || row(role).valid)
    }

    component Caption: Text {
        color: FaifoTheme.t.textSecondary
        font.family: FaifoTheme.fontFamily
        font.pixelSize: fields.px(12)
        wrapMode: Text.Wrap
    }

    spacing: px(8)

    Text {
        width: parent.width
        text: fields.copy("Members")
        color: FaifoTheme.t.textMain
        font.family: FaifoTheme.fontFamily
        font.pixelSize: fields.px(13)
        font.weight: Font.Medium
        Accessible.role: Accessible.Heading
    }
    Caption {
        width: parent.width
        text: fields.copy("A team has one leader and up to two reviewers. Create starts every member as a new conversation; the leader gives each developer its lane.")
    }
    Item {
        visible: fields.wide
        width: parent.width
        height: modelHeading.implicitHeight
        Caption { id: modelHeading; x: fields.agentX; text: fields.copy("Model and effort") }
        Caption { x: fields.contextX; text: fields.copy("Context limit") }
    }
    Repeater {
        id: rows
        model: fields.roles
        Column {
            id: line
            required property string modelData
            readonly property alias control: control
            readonly property int count: fields.plan[modelData].count
            readonly property string label: fields.copy(modelData === "leader" ? "Leader" : modelData === "developer" ? "Developers" : "Reviewers")
            width: fields.width
            spacing: fields.px(4)

            Item {
                width: parent.width
                height: control.y + control.height
                Text {
                    width: fields.px(96)
                    height: agent.height
                    verticalAlignment: Text.AlignVCenter
                    text: line.label
                    color: FaifoTheme.t.textMain
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: fields.px(13)
                    elide: Text.ElideRight
                }
                FaifoSelect {
                    objectName: line.modelData === "reviewer" ? "newTeamReviewers" : "newTeamDevelopers"
                    readonly property int least: line.modelData === "reviewer" ? 0 : 1
                    visible: line.modelData !== "leader"
                    x: fields.px(104)
                    width: fields.px(72)
                    height: agent.height
                    Accessible.name: line.modelData === "reviewer" ? fields.copy("Number of reviewers") : fields.copy("Number of developers")
                    model: Array.from({ length: (line.modelData === "reviewer" ? fields.mostReviewers : fields.mostDevelopers) - least + 1 },
                                      (v, i) => String(i + least))
                    currentIndex: line.count - least
                    onActivated: index => fields.countChosen(line.modelData, index + least)
                }
                Text {
                    visible: line.modelData === "leader"
                    x: fields.px(115)
                    height: agent.height
                    verticalAlignment: Text.AlignVCenter
                    text: "1"
                    color: FaifoTheme.t.textSecondary
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: fields.px(13)
                }
                FaifoButton {
                    id: agent
                    x: fields.agentX
                    width: (fields.wide ? fields.contextX - fields.px(8) : parent.width) - x
                    height: control.height
                    enabled: line.count > 0
                    text: fields.agentText(line.modelData) + "  ▾"
                    Accessible.name: fields.copy("Choose model and reasoning effort for ") + line.label.toLowerCase()
                    onClicked: fields.agentRequested(line.modelData)
                }
                // Under the model there is no column heading, so the row names the limit.
                Caption {
                    visible: !fields.wide && fields.contextX > 0
                    y: control.y
                    width: fields.px(96)
                    height: control.height
                    verticalAlignment: Text.AlignVCenter
                    text: fields.copy("Context limit")
                }
                TeamContextLimit {
                    id: control
                    objectName: "newTeamContext-" + line.modelData
                    x: fields.contextX
                    y: fields.wide ? 0 : agent.height + fields.px(6)
                    width: fields.wide ? fields.contextWidth : parent.width - x
                    height: implicitHeight
                    enabled: line.count > 0
                    kind: line.modelData
                    name: fields.copy("Context limit: %1").arg(line.label)
                    language: fields.language
                }
            }
            // Only what this row needs to say: a wrong number, its range, or what Off leaves.
            Caption {
                visible: text !== ""
                x: fields.contextX
                width: parent.width - x
                text: line.count === 0 ? fields.copy("No reviewer: the leader reviews")
                    : control.error !== "" ? control.error
                    : control.value !== 0 || control.custom ? control.range
                    : line.modelData === "developer" ? fields.copy("Off: its turns and rest still count.")
                    : fields.copy("Off: no compaction after a turn. Auto-compact still applies.")
                color: control.error !== "" ? FaifoTheme.t.danger : FaifoTheme.t.textSecondary
            }
        }
    }
    Caption {
        width: parent.width
        text: fields.copy("The leader and reviewers compact after a turn that ends above the context limit: the conversation goes on from a summary. A developer at or above it starts a new context from a summary of its task the next time the team wakes it.")
    }
    Caption {
        visible: text !== ""
        width: parent.width
        text: fields.advice
    }
}
