// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import FaifoCodeMock
import FaifoCodeMock.Native
import "TeamContext.js" as Context

// New team's members, one row for each role: how many, the model and effort they use, and the
// context limit beside them, each as wide as its content. A developer's turn and rest limits start
// from their defaults and are in the team's Context… settings. In a narrow dialog the limit goes
// under the model.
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
    readonly property real agentX: px(184)
    readonly property real agentWidth: px(280)
    // A choice with its typed number, from the first row, as every row's is the same.
    readonly property real contextWidth: rows.count > 0 && rows.itemAt(0) ? rows.itemAt(0).control.implicitWidth : px(300)
    readonly property bool wide: width >= agentX + agentWidth + px(16) + contextWidth
    readonly property real contextX: wide ? agentX + agentWidth + px(16) : width - px(104) >= contextWidth ? px(104) : 0
    // Rows exist once the repeater has filled; the count makes the limits follow it.
    function row(role) {
        const item = rows.count === 3 ? rows.itemAt(roles.indexOf(role)) : null
        return item ? item.control : { enabled: false, valid: true, value: Context.kinds[role].standard }
    }
    readonly property var limits: Object.assign(Context.defaults(), {
        leader: row("leader").value, developer: row("developer").value,
        reviewer: plan.reviewer.count > 0 ? row("reviewer").value : Context.kinds.reviewer.standard })

    readonly property string limitsHelp: copy("With a limit, the leader and reviewers compact after a turn that ends above it: the conversation goes on from a summary. A developer at or above it starts a new context from a summary of its task the next time the team wakes it.")

    // Roles in the plan whose context the team leaves to each conversation.
    readonly property bool anyNative: roles.some(role => plan[role].count > 0 && row(role).value === 0)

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

    spacing: px(6)

    component Info: TeamInfoButton {
        anchors.verticalCenter: parent.verticalCenter
    }

    // The table's headings; a narrow dialog names the limit in each row instead.
    Item {
        width: parent.width
        height: heading.implicitHeight
        Row {
            spacing: fields.px(6)
            height: parent.height
            Text {
                id: heading
                text: fields.copy("Members")
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: fields.px(13)
                font.weight: Font.Medium
                Accessible.role: Accessible.Heading
            }
            Info {
                objectName: "newTeamMembersInfo"
                text: fields.copy("About members")
                // The limit has no heading of its own in a narrow dialog, so its help is here.
                info: fields.copy("A team has one leader and up to two reviewers. Create starts every member as a new conversation; the leader gives each developer its lane.")
                      + (fields.wide ? "" : "\n\n" + fields.limitsHelp)
            }
        }
        Caption { visible: fields.wide; x: fields.agentX; anchors.bottom: parent.bottom; text: fields.copy("Model and effort") }
        Row {
            visible: fields.wide
            x: fields.contextX
            height: parent.height
            spacing: fields.px(6)
            Caption { anchors.bottom: parent.bottom; text: fields.copy("Context limit") }
            Info {
                objectName: "newTeamContextInfo"
                text: fields.copy("About context limits")
                info: fields.limitsHelp
            }
        }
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
                    width: Math.min(fields.agentWidth, parent.width - x)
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
                    width: Math.min(implicitWidth, parent.width - x)
                    height: implicitHeight
                    enabled: line.count > 0
                    kind: line.modelData
                    name: fields.copy("Context limit: %1").arg(line.label)
                    language: fields.language
                }
            }
            // Only what this row needs to say: a wrong number, its range, or who reviews instead.
            Caption {
                visible: text !== ""
                x: fields.contextX
                width: parent.width - x
                text: line.count === 0 ? fields.copy("No reviewer: the leader reviews")
                    : control.error !== "" ? control.error : control.range
                color: control.error !== "" ? FaifoTheme.t.danger : FaifoTheme.t.textSecondary
            }
        }
    }
    Caption {
        objectName: "newTeamContextNote"
        width: parent.width
        text: (fields.anyNative ? fields.copy("Native: no team limit, only each conversation's Auto-compact.") + " " : "")
              + fields.copy("Developers also start a new context after %1 turns, or after %2 minutes of rest when the context holds at least 50,000 tokens.")
                    .arg(Context.kinds.turns.standard).arg(Context.kinds.idle.standard)
    }
    Caption {
        visible: text !== ""
        width: parent.width
        text: fields.advice
    }
}
