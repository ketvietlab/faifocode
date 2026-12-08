// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import FaifoCodeMock

// One block of a conversation, in the order the journal replays it. `host.type`:
//   day, user, steer, queued, commentary, answer, activity, changes, question, approval,
//   agent, event, reconnect, error, working, turn, trimmed, team (TeamTranscriptBlock, #468)
// See TranscriptFixtures for the fields each type reads and the journal events behind it.
Loader {
    id: host

    required property var block
    required property var window
    required property string provider

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    width: parent ? parent.width : 0
    sourceComponent: ({
        day: day, user: host.block.from ? incoming : user, steer: host.block.from ? incoming : user, queued: queued, commentary: commentary,
        answer: answer, activity: activity, changes: changes, question: question,
        approval: approval, agent: agent, event: event, reconnect: reconnect, error: error,
        working: working, turn: turn, wait: wait, trimmed: note, team: team
    })[host.block.type] || null

    // Both message directions use the same four-line, selectable preview.
    component AgentCard: Rectangle {
        id: card
        property string label
        property string message
        property string details: ""
        property color iconColor: FaifoTheme.t.accentText
        property bool incoming: false
        property bool expanded: false
        property var taskIds: []
        property bool extraContent: false
        property bool expandBody: true
        property bool warns: false
        width: parent ? parent.width : 0
        implicitHeight: cardColumn.implicitHeight + host.px(20)
        radius: host.px(6)
        color: FaifoTheme.t.panelBgSubtle
        border.color: warns ? FaifoTheme.t.warningBorder : FaifoTheme.t.panelBorder
        Column {
            id: cardColumn
            x: host.px(14)
            y: host.px(10)
            width: parent.width - 2 * x
            spacing: host.px(6)
            Row {
                width: parent.width
                spacing: host.px(8)
                FaifoIcon {
                    name: card.incoming ? "arrow-down" : "send"
                    box: host.px(14)
                    color: card.iconColor
                }
                Text {
                    width: parent.width - host.px(22)
                    function escaped(value) { return value.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;"); }
                    text: "<b>" + escaped(card.label) + "</b>" + (card.details ? "&nbsp;&nbsp;" + escaped(card.details) : "")
                    wrapMode: Text.Wrap
                    textFormat: Text.StyledText
                    color: FaifoTheme.t.textSecondary
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: host.px(13)
                }
            }
            TextEdit {
                id: cardBody
                width: parent.width
                height: card.expanded && card.expandBody ? contentHeight : Math.min(contentHeight, metrics.height * 4)
                clip: true
                text: card.message
                textFormat: TextEdit.PlainText
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                color: FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: host.px(13)
            }
            Flickable {
                width: parent.width
                height: visible ? taskActions.implicitHeight : 0
                visible: card.taskIds.length > 0 && !card.expanded
                contentWidth: taskActions.implicitWidth
                contentHeight: height
                clip: true
                flickableDirection: Flickable.HorizontalFlick
                Row {
                    id: taskActions
                    spacing: host.px(6)
                    Repeater {
                        model: card.taskIds
                        FaifoButton {
                            required property string modelData
                            text: "Open " + modelData
                            variant: FaifoTheme.ButtonVariant.Ghost
                            controlSize: FaifoTheme.ControlSize.Small
                            onClicked: host.window.openTeamTask(modelData)
                        }
                    }
                }
            }
            FaifoButton {
                visible: cardBody.contentHeight > metrics.height * 4 + 1 || card.extraContent
                text: card.expanded ? "Collapse" : "Expand"
                variant: FaifoTheme.ButtonVariant.Ghost
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: {
                    let scroll = card.parent;
                    while (scroll && scroll.contentY === undefined)
                        scroll = scroll.parent;
                    const top = scroll ? card.mapToItem(scroll, 0, 0).y : 0;
                    card.expanded = !card.expanded;
                    if (scroll)
                        Qt.callLater(() => {
                            scroll.contentY += card.mapToItem(scroll, 0, 0).y - top;
                        });
                }
            }
        }
        FontMetrics {
            id: metrics
            font.family: FaifoTheme.fontFamily
            font.pixelSize: host.px(13)
        }
    }
    Component {
        id: incoming
        AgentCard {
            incoming: true
            label: "From " + (host.block.from.number ? "@agent/" + host.block.from.number + " · " : "") + host.block.from.title + (host.block.from.provider ? " · " + host.block.from.provider : "")
            message: host.block.text
        }
    }

    // A quiet line of the transcript: an icon, a bold label and the rest.
    component Line: Row {
        property string iconName
        property color iconColor: FaifoTheme.t.textMuted
        property string label
        property string message
        width: parent ? parent.width : 0
        spacing: host.px(8)
        FaifoIcon { name: iconName; box: host.px(14); color: iconColor; anchors.verticalCenter: parent.verticalCenter }
        Text {
            width: parent.width - host.px(22)
            wrapMode: Text.Wrap
            text: (label ? "<b>" + label + "</b>&nbsp;&nbsp;" : "") + message
            textFormat: Text.StyledText
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: host.px(13)
        }
    }

    // A bordered note in the flow: agent messages, resolved questions, trimmed detail.
    component Note: Rectangle {
        property alias iconName: noteLine.iconName
        property alias iconColor: noteLine.iconColor
        property alias label: noteLine.label
        property alias message: noteLine.message
        default property alias extra: noteExtra.data
        width: parent ? parent.width : 0
        implicitHeight: noteColumn.implicitHeight + host.px(20)
        radius: host.px(6)
        color: FaifoTheme.t.panelBgSubtle
        border.color: FaifoTheme.t.panelBorder
        Column {
            id: noteColumn
            x: host.px(14)
            y: host.px(10)
            width: parent.width - 2 * x
            spacing: host.px(8)
            Line { id: noteLine; iconColor: FaifoTheme.t.accentText }
            Row { id: noteExtra; x: host.px(22); visible: children.length > 0; spacing: host.px(8) }
        }
    }

    Component { id: day; FaifoDayDivider { text: host.block.text } }

    Component {
        id: team
        Column {
            AgentCard {
                id: teamCard
                incoming: true
                label: "From " + host.block.team
                // The stall watchdog's cards say what they are while collapsed; a stopped team warns.
                readonly property bool watchdog: host.block.kind === "nudge" || host.block.kind === "stall"
                details: watchdog ? (host.block.kind === "stall" ? "Team stopped: " : "Nudge: ")
                                    + [host.block.task, host.block.title].filter(part => !!part).join(" ") : ""
                warns: host.block.kind === "stall"
                iconColor: warns ? FaifoTheme.t.warning : FaifoTheme.t.accentText
                message: host.block.text || host.block.title || host.block.kind
                taskIds: [host.block.task].concat((host.block.groups || []).map(group => group.task)).filter((id, index, all) => id && all.indexOf(id) === index)
                extraContent: true
                expandBody: false
            }
            TeamTranscriptBlock {
                width: parent.width
                visible: teamCard.expanded
                block: host.block
                window: host.window
            }
        }
    }

    // Owner-authored user.message and turn.steered; incoming messages use the card above.
    Component {
        id: user
        Column {
            spacing: host.px(6)
            Row {
                visible: !!(host.block.images && host.block.images.length)
                anchors.right: parent.right
                spacing: host.px(8)
                Repeater {
                    model: host.block.images || []
                    Rectangle {
                        required property var modelData
                        required property int index
                        width: host.px(120)
                        height: host.px(78)
                        radius: host.px(8)
                        clip: true
                        color: FaifoTheme.t.panelBgSubtle
                        border.color: FaifoTheme.t.panelBorder
                        Image { anchors.fill: parent; anchors.margins: 1; source: modelData.source; fillMode: Image.PreserveAspectCrop }
                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                        TapHandler { onTapped: host.window.openImages(host.block.images, index) }
                    }
                }
            }
            FaifoUserMessage { width: parent.width; text: host.block.text }
            Text {
                visible: host.block.type === "steer"
                anchors.right: parent.right
                text: "Sent while " + host.provider + " was working · joined the running turn"
                color: FaifoTheme.t.textMuted
                font.family: FaifoTheme.fontFamily
                font.pixelSize: host.px(12)
            }
        }
    }

    // turn.queued: a message waiting for the running turn to end.
    Component {
        id: queued
        Note {
            iconName: "clock"
            label: "Queued"
            message: host.block.text + "  ·  sends when this turn ends"
            FaifoButton { text: "Send now"; controlSize: FaifoTheme.ControlSize.Small; onClicked: host.window.notify("Steered the running turn") }
            FaifoButton { text: "Remove"; controlSize: FaifoTheme.ControlSize.Small; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: host.window.notify("Removed the queued message") }
        }
    }

    // agentMessage with phase "commentary": what the agent says between steps.
    Component {
        id: commentary
        MarkdownView {
            window: host.window
            markdown: host.block.text
            onLinkActivated: link => host.window.notify("Opened " + link)
        }
    }

    // agentMessage with phase "final_answer", then the copy action.
    Component {
        id: answer
        Column {
            spacing: host.px(10)
            MarkdownView {
                width: parent.width
                window: host.window
                markdown: host.block.markdown
                onLinkActivated: link => host.window.notify("Opened " + link)
            }
            Text {
                visible: host.block.status === "interrupted"
                text: "Stopped before the answer finished"
                color: FaifoTheme.t.textMuted
                font.family: FaifoTheme.fontFamily
                font.pixelSize: host.px(12)
            }
            FaifoIconButton { iconName: "copy"; text: "Copy answer"; onClicked: host.window.notify("Copied the answer") }
        }
    }

    // A run of item.started/item.completed steps, grouped by the daemon's activity index.
    Component {
        id: activity
        FaifoActivityGroup {
            text: host.block.summary
            expanded: host.block.expanded !== false
            Repeater {
                model: host.block.steps
                TranscriptActivityItem {
                    required property var modelData
                    step: modelData
                    window: host.window
                }
            }
        }
    }

    Component {
        id: changes
        FaifoChangedFiles {
            files: host.block.files
            note: host.block.note || "Not committed"
            onFileActivated: host.window.notify("Opened the diff")
            footer: FaifoButton { text: "Review changes"; controlSize: FaifoTheme.ControlSize.Small; onClicked: host.window.notify("Opened Changes") }
        }
    }

    // approval.requested kind "input" (AskUserQuestion and Codex questions); answered,
    // deferred and expired questions fold into a note.
    Component {
        id: question
        Loader {
            sourceComponent: (host.block.state || "pending") === "pending" ? pendingQuestion : closedQuestion
            Component {
                id: pendingQuestion
                FaifoQuestionCard {
                    width: host.width
                    label: host.block.header ? "Your input is needed · " + host.block.header : "Your input is needed"
                    step: host.block.step || ""
                    question: host.block.question
                    Repeater {
                        model: host.block.options
                        FaifoChoice {
                            required property var modelData
                            required property int index
                            width: parent.width
                            kind: host.block.multi ? FaifoTheme.ToggleKind.Checkbox : FaifoTheme.ToggleKind.Radio
                            checked: index === 0
                            text: modelData.label
                            description: modelData.description || ""
                        }
                    }
                    FaifoTextField {
                        visible: !!host.block.allowCustom
                        width: parent.width
                        placeholderText: "Other: type your own answer"
                    }
                    footer: [
                        FaifoButton { text: "Answer"; variant: FaifoTheme.ButtonVariant.Primary; onClicked: host.window.notify("Answered") },
                        FaifoButton { text: "Later"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: host.window.notify("Deferred the question") }
                    ]
                }
            }
            Component {
                id: closedQuestion
                Note {
                    width: host.width
                    iconName: host.block.state === "answered" ? "check" : "clock"
                    iconColor: host.block.state === "answered" ? FaifoTheme.t.success : FaifoTheme.t.textMuted
                    label: host.block.state === "answered" ? "Answered" : host.block.state === "deferred" ? "Deferred" : "Question expired"
                    message: host.block.question + (host.block.answer ? "  ·  " + host.block.answer : "")
                }
            }
        }
    }

    // approval.requested kinds command, mcp_tool_call, claude_tool and cursor_tool.
    Component {
        id: approval
        Loader {
            sourceComponent: (host.block.state || "pending") === "pending" ? pendingApproval : closedApproval
            Component {
                id: pendingApproval
                FaifoQuestionCard {
                    width: host.width
                    label: "Approval needed · " + host.block.tool
                    question: host.block.reason
                    FaifoCodeBlock { width: parent.width; code: host.block.command; language: "sh" }
                    footer: [
                        FaifoButton { text: "Allow once"; variant: FaifoTheme.ButtonVariant.Primary; onClicked: host.window.notify("Allowed once") },
                        FaifoButton { text: "Allow in this conversation"; onClicked: host.window.notify("Allowed for this conversation") },
                        FaifoButton { text: "Deny"; variant: FaifoTheme.ButtonVariant.GhostDanger; onClicked: host.window.notify("Denied") }
                    ]
                }
            }
            Component {
                id: closedApproval
                Note {
                    width: host.width
                    iconName: host.block.state === "denied" ? "close" : host.block.state === "expired" ? "clock" : "shield"
                    iconColor: host.block.state === "denied" ? FaifoTheme.t.danger : FaifoTheme.t.success
                    label: host.block.state === "denied" ? "Denied" : host.block.state === "expired" ? "Approval expired" : "Approved"
                    message: host.block.tool + " · " + host.block.command
                }
            }
        }
    }

    // agent_message.state of an outgoing request, reply or notice.
    Component {
        id: agent
        AgentCard {
            readonly property var states: ({
                    sent: "Sent",
                    replied: "Replied",
                    failed: "Not delivered",
                    expired: "Expired",
                    held: "Held until the turn ends"
                })
            label: (host.block.kind === "reply" ? "Reply to" : host.block.kind === "notice" ? "Notice to" : "Message to") + " @agent/" + host.block.peer.number
            details: host.block.peer.title + " · " + host.block.peer.provider + " · " + states[host.block.state] + (host.block.expectReply && host.block.state === "sent" ? " · reply requested" : "")
            message: host.block.text || ""
            iconColor: host.block.state === "failed" ? FaifoTheme.t.danger : FaifoTheme.t.accentText
        }
    }

    // Session events between turns: compaction, provider and model changes, forks, a new
    // worktree, a rename.
    Component {
        id: event
        Column {
            spacing: host.px(4)
            FaifoDayDivider { width: parent.width; text: host.block.text }
            Text {
                visible: !!host.block.detail
                anchors.horizontalCenter: parent.horizontalCenter
                text: host.block.detail || ""
                color: FaifoTheme.t.textMuted
                font.family: FaifoTheme.fontFamily
                font.pixelSize: host.px(12)
            }
        }
    }

    // runtime.error with will_retry: the provider stream reconnecting.
    Component {
        id: reconnect
        Row {
            spacing: host.px(8)
            FaifoActivityIndicator { anchors.verticalCenter: parent.verticalCenter; color: FaifoTheme.t.warning }
            Text {
                text: host.block.text
                color: FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: host.px(13)
            }
        }
    }

    // runtime.error that ends the turn.
    Component {
        id: error
        FaifoBanner {
            tone: FaifoTheme.BannerTone.Danger
            title: host.block.title
            message: host.block.message
            actionText: host.block.action || "Retry"
            onActionTriggered: host.window.notify(host.block.action || "Retrying")
        }
    }

    Component {
        id: working
        Row {
            spacing: host.px(8)
            FaifoActivityIndicator { anchors.verticalCenter: parent.verticalCenter }
            Text {
                text: "Working · " + host.block.text
                color: FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: host.px(13)
            }
        }
    }

    // turn.completed: how the turn ended, its length, context and (Claude) cost.
    Component {
        id: turn
        Line {
            readonly property string status: host.block.status || "completed"
            iconName: status === "failed" ? "error" : status === "interrupted" ? "stop-circle" : "success"
            iconColor: status === "failed" ? FaifoTheme.t.danger : status === "interrupted" ? FaifoTheme.t.textMuted : FaifoTheme.t.success
            label: status === "failed" ? "Failed" : status === "interrupted" ? "Stopped" : "Completed"
            message: host.block.text
        }
    }

    // turn.completed while the conversation still owns a live managed job (ADR 0127 §7a):
    // not Completed, but what the turn waits on. Show job opens the task bar's row.
    Component {
        id: wait
        Row {
            spacing: host.px(8)
            FaifoIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: host.block.mark
                box: host.px(14)
                color: host.block.mark === "warning" ? FaifoTheme.t.warning : FaifoTheme.t.accentText
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: "<b>Turn finished</b>&nbsp;&nbsp;" + host.block.text
                textFormat: Text.StyledText
                color: FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: host.px(13)
            }
            FaifoButton {
                visible: !!host.block.action
                anchors.verticalCenter: parent.verticalCenter
                text: host.block.action || ""
                controlSize: FaifoTheme.ControlSize.Small
                variant: FaifoTheme.ButtonVariant.Ghost
                onClicked: host.window.showJob()
            }
        }
    }

    // Detail the journal compacted (ketvietlab/faifocode#128).
    Component {
        id: note
        Note {
            iconName: "archive"
            iconColor: FaifoTheme.t.textMuted
            label: "Detail trimmed"
            message: host.block.text
            FaifoButton { text: "Storage settings"; controlSize: FaifoTheme.ControlSize.Small; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: host.window.showScreen("settings/storage") }
        }
    }
}
