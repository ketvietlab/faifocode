// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo

// Watching one pull request: who is woken, how many turns that may cost, what happened, and the
// user's way to take it over.
Rectangle {
    id: card
    required property var watch
    required property int number
    property bool canOpenWorktrees: true
    property bool showAll: false
    readonly property var entry: watch.of(number)
    readonly property string status: watch.status(number)
    readonly property bool on: status !== "off"
    readonly property var log: entry ? entry.log.slice().reverse() : []
    readonly property var nextEvent: watch.nextEvent(number)
    readonly property var badge: ({
        watching: { text: "Watching", tone: FaifoTheme.BadgeTone.Info },
        paused: { text: "Paused", tone: FaifoTheme.BadgeTone.Neutral },
        limit: { text: "Turn limit reached", tone: FaifoTheme.BadgeTone.Warning },
        yours: { text: "You have it", tone: FaifoTheme.BadgeTone.Accent },
        merged: { text: "Ended", tone: FaifoTheme.BadgeTone.Success }
    })[status] || { text: "Off", tone: FaifoTheme.BadgeTone.Neutral }
    signal agentRequested(string number)
    signal worktreesRequested()
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }

    visible: !!entry
    implicitHeight: column.implicitHeight + px(24)
    radius: px(7)
    color: FaifoTheme.t.panelBgSubtle
    border.color: status === "limit" ? FaifoTheme.t.warning : FaifoTheme.t.panelBorder

    Column {
        id: column
        x: card.px(12)
        y: card.px(12)
        width: parent.width - 2 * x
        spacing: card.px(10)

        Flow {
            width: parent.width
            spacing: card.px(8)
            FlowText { height: state.height; verticalAlignment: Text.AlignVCenter; wrapMode: Text.NoWrap; font.weight: Font.DemiBold; color: FaifoTheme.t.textMain; text: "Watch" }
            FaifoBadge { id: state; objectName: "watchStatus" + card.number; text: card.badge.text; tone: card.badge.tone }
        }

        FlowText {
            objectName: "watchSummary" + card.number
            width: parent.width
            text: {
                if (!card.entry) return ""
                const agent = "@agent/" + card.entry.agent
                switch (card.status) {
                case "off": return "Wakes " + agent + " for failed checks, conflicts and comments. At most " + card.watch.fixLimit
                                   + " fix turns and " + card.watch.commentLimit + " comment turns. You can take over at any time."
                case "watching": return agent + " is woken when something needs work. It stops as soon as you push or take over."
                case "paused": return "Events are written down. " + agent + " is not woken."
                case "limit": return "Nobody is woken any more. Continue once to allow one more turn, or take over."
                case "yours": return agent + " is not woken while you have it. Events are still written down."
                case "merged": return "Merged into release/1.4 after " + card.watch.turns(card.number)
                                      + (card.watch.turns(card.number) === 1 ? " turn." : " turns.") + " Its worktree is free to clean up."
                }
                return ""
            }
        }

        Grid {
            visible: card.on
            width: parent.width
            columns: width > card.px(360) ? 2 : 1
            columnSpacing: card.px(16)
            rowSpacing: card.px(8)
            Repeater {
                model: card.entry ? [
                    { label: "Fix turns", used: card.entry.fixTurns, limit: card.watch.fixLimit },
                    { label: "Comment turns", used: card.entry.commentTurns, limit: card.watch.commentLimit }
                ] : []
                FaifoMeter {
                    required property var modelData
                    width: parent.columns === 2 ? (parent.width - parent.columnSpacing) / 2 : parent.width
                    label: modelData.label
                    valueText: modelData.used + " of " + modelData.limit
                    fraction: modelData.used / modelData.limit
                }
            }
        }
        FlowText {
            visible: card.on && !!card.entry && card.entry.extraTurns > 0
            width: parent.width
            size: 12
            text: card.entry ? card.entry.extraTurns + (card.entry.extraTurns === 1 ? " more turn" : " more turns") + " that you allowed by hand" : ""
        }

        Flow {
            width: parent.width
            spacing: card.px(8)
            component Action: FaifoButton { controlSize: FaifoTheme.ControlSize.Small }
            Action { objectName: "watchOn" + card.number; visible: card.status === "off"; text: "Watch this pull request"; iconName: "eye"; onClicked: card.watch.setOn(card.number, true) }
            Action { objectName: "watchTakeOver" + card.number; visible: ["watching", "paused", "limit"].includes(card.status); text: "Take over"; onClicked: card.watch.takeOver(card.number) }
            Action { objectName: "watchHandBack" + card.number; visible: card.status === "yours"; text: "Hand back to @agent/" + (card.entry ? card.entry.agent : ""); onClicked: card.watch.handBack(card.number) }
            Action { objectName: "watchPause" + card.number; visible: card.status === "watching"; text: "Pause"; iconName: "pause-circle"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: card.watch.pause(card.number) }
            Action { objectName: "watchResume" + card.number; visible: card.status === "paused"; text: "Resume"; iconName: "resume"; onClicked: card.watch.resume(card.number) }
            Action { objectName: "watchOnce" + card.number; visible: ["paused", "limit"].includes(card.status); text: "Continue once"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: card.watch.continueOnce(card.number) }
            Action { visible: card.on; text: "Open @agent/" + (card.entry ? card.entry.agent : ""); variant: FaifoTheme.ButtonVariant.Ghost; onClicked: card.agentRequested(card.entry.agent) }
            Action { visible: card.on && card.status !== "merged"; text: "Stop watching"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: card.watch.setOn(card.number, false) }
            Action { objectName: "watchWorktrees" + card.number; visible: card.status === "merged" && card.canOpenWorktrees; text: "Open worktrees"; iconName: "folder"; onClicked: card.worktreesRequested() }
            FixtureMenu {
                visible: card.on && card.status !== "merged"
                events: [{ text: card.nextEvent ? "Next: " + card.nextEvent.text : "No more sample events", enabled: !!card.nextEvent,
                           run: () => card.watch.next_(card.number) }]
            }
        }

        // What happened, newest first.
        Column {
            visible: card.log.length > 0
            width: parent.width
            spacing: card.px(8)
            Repeater {
                model: card.showAll ? card.log : card.log.slice(0, 4)
                Item {
                    id: line
                    required property var modelData
                    width: column.width
                    implicitHeight: words.implicitHeight
                    Rectangle {
                        y: card.px(6)
                        width: card.px(7)
                        height: width
                        radius: width / 2
                        color: ({ warning: FaifoTheme.t.warning, success: FaifoTheme.t.success, info: FaifoTheme.t.accentText,
                                  accent: FaifoTheme.t.accentText })[line.modelData.tone] || FaifoTheme.t.textMuted
                    }
                    Column {
                        id: words
                        x: card.px(18)
                        width: parent.width - x
                        FlowText { width: parent.width; color: FaifoTheme.t.textMain; text: (line.modelData.at ? line.modelData.at + " · " : "") + line.modelData.text }
                        FlowText { visible: text !== ""; width: parent.width; size: 12; text: line.modelData.result }
                    }
                }
            }
            FaifoButton {
                visible: card.log.length > 4
                text: card.showAll ? "Show the latest" : "Show all " + card.log.length
                variant: FaifoTheme.ButtonVariant.Ghost
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: card.showAll = !card.showAll
            }
        }
    }
}
