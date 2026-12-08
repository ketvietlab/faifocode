import Faifo
import QtQuick
import Faifo as Kit

// An approval as the mock draws it: while the agent waits, the kit question card with what it
// asks to run in full; once decided or expired, one quiet note of how it ended.
Item {
    id: root
    objectName: "agentApprovalCard"

    required property string prompt
    required property string command
    required property bool pending
    required property var answerData
    required property var questions
    // What it asks to use ("Command", "faifocode_browser.browser_open") and how it ended.
    property string tool: ""
    property string status: ""

    readonly property bool answered: Object.keys(answerData || {}).length > 0
    readonly property string decision: (answerData || {}).decision || ""
    readonly property var decisionQuestion: questions.length > 0 ? questions[0] : ({})
    readonly property bool open: pending && !answered
    // The receipt holds the chosen option's label; another client's decision arrives as status.
    readonly property string outcome: answered ? (decision === "Decline" ? "denied" : "approved") : status
    readonly property string toolLabel: tool.length > 0 ? tool : "Tool"

    signal decisionSubmitted(var answers)

    function optionId(label) {
        for (const option of decisionQuestion.options || []) {
            if (option.label === label)
                return option.id;
        }
        return "";
    }

    function submit(label) {
        if (!open)
            return;
        const id = optionId(label);
        if (id.length === 0)
            return;
        decisionSubmitted({
            decision: {
                option_ids: [id],
                custom_answer: ""
            }
        });
    }

    // The settled note keeps the mock's block spacing from the activity around it.
    readonly property real noteLead: FaifoTheme.px(12, FaifoTheme.zoom)
    implicitHeight: open ? card.implicitHeight : note.implicitHeight + noteLead + FaifoTheme.px(8, FaifoTheme.zoom)

    Kit.FaifoQuestionCard {
        id: card
        objectName: "approvalPendingCard"
        width: parent.width
        visible: root.open
        label: "Approval needed · " + root.toolLabel
        // Without a reason, the command is the question; the code block below shows it.
        question: root.prompt.length > 0 ? root.prompt : "Allow the agent to continue?"
        Kit.FaifoCodeBlock {
            objectName: "approvalCommand"
            visible: root.command.length > 0
            width: parent.width
            code: root.command
            language: "sh"
        }
        footer: [
            Kit.FaifoButton {
                objectName: "approvalAcceptButton"
                text: "Allow once"
                variant: Kit.FaifoTheme.ButtonVariant.Primary
                controlSize: Kit.FaifoTheme.ControlSize.Small
                onClicked: root.submit("Accept")
            },
            Kit.FaifoButton {
                objectName: "approvalDeclineButton"
                text: "Deny"
                variant: Kit.FaifoTheme.ButtonVariant.GhostDanger
                controlSize: Kit.FaifoTheme.ControlSize.Small
                onClicked: root.submit("Decline")
            }
        ]
    }

    Rectangle {
        id: note
        objectName: "approvalOutcome"
        y: root.noteLead
        height: implicitHeight
        readonly property string label: root.outcome === "denied" ? "Denied" : root.outcome === "expired" ? "Approval expired" : root.outcome === "approved" ? "Approved" : "Approval closed"
        width: parent.width
        visible: !root.open
        implicitHeight: noteRow.implicitHeight + FaifoTheme.px(20, FaifoTheme.zoom)
        radius: FaifoTheme.px(6, FaifoTheme.zoom)
        color: FaifoTheme.t.panelBgSubtle
        border.color: FaifoTheme.t.panelBorder
        Accessible.role: Accessible.StaticText
        Accessible.name: label + ". " + noteText.message

        Row {
            id: noteRow
            x: FaifoTheme.px(14, FaifoTheme.zoom)
            y: FaifoTheme.px(10, FaifoTheme.zoom)
            width: parent.width - 2 * x
            spacing: FaifoTheme.px(8, FaifoTheme.zoom)
            Kit.FaifoIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: root.outcome === "denied" ? "close" : root.outcome === "expired" ? "clock" : "shield"
                box: FaifoTheme.px(14, FaifoTheme.zoom)
                color: root.outcome === "denied" ? FaifoTheme.t.danger : root.outcome === "approved" ? FaifoTheme.t.success : FaifoTheme.t.textMuted
            }
            Text {
                id: noteText
                objectName: "approvalOutcomeText"
                readonly property string message: root.toolLabel + (root.command.length > 0 ? " · " + root.command : "")
                width: parent.width - FaifoTheme.px(22, FaifoTheme.zoom)
                wrapMode: Text.Wrap
                // The command is the agent's text, so it is escaped for StyledText.
                text: "<b>" + note.label + "</b>&nbsp;&nbsp;" + message.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
                textFormat: Text.StyledText
                color: FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
            }
        }
    }
}
