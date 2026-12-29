// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo as Kit

Kit.FaifoQuestionCard {
    id: root
    objectName: "agentDecisionCard"

    required property var decision
    required property string decisionStatus
    required property bool actionsEnabled
    signal choiceSubmitted(string choiceId)

    readonly property var receipt: decision.receipt || ({})
    // A team decision shows as the board does: its question, context and every choice in full.
    readonly property string teamDecisionId: decision.team_decision_id || ""
    readonly property bool editable: actionsEnabled && (decisionStatus === "open" || decisionStatus === "error")
    label: teamDecisionId.length > 0 ? qsTr("Team decision %1").arg(teamDecisionId) : qsTr("Reply requested")
    question: decision.summary || ""
    // The engine's own link of a pull request the decision is about, never text of an agent.
    readonly property string pullRequestUrl: /^https:\/\/[^\s]+\/pull\/\d+$/.test(decision.pull_request_url || "")
                                             ? decision.pull_request_url : ""

    Text {
        objectName: "decisionContext"
        width: parent.width
        visible: text.length > 0
        text: root.decision.context || ""
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: Kit.FaifoTheme.t.textSecondary
        font.family: Kit.FaifoTheme.fontFamily
        font.pixelSize: Kit.FaifoTheme.px(13, Kit.FaifoTheme.zoom)
        lineHeight: 1.2
    }

    Kit.FaifoButton {
        objectName: "decisionPullRequest"
        visible: root.pullRequestUrl.length > 0
        text: qsTr("Open pull request")
        Accessible.description: root.pullRequestUrl
        activeFocusOnTab: true
        variant: Kit.FaifoTheme.ButtonVariant.Ghost
        controlSize: Kit.FaifoTheme.ControlSize.Small
        onClicked: Qt.openUrlExternally(root.pullRequestUrl)
    }

    Flow {
        width: parent.width
        spacing: Kit.FaifoTheme.px(8, Kit.FaifoTheme.zoom)

        Repeater {
            model: root.decision.choices || []
            Kit.FaifoButton {
                id: choice
                required property var modelData
                // Optimistic: a reply on its way shows as chosen until the daemon says otherwise.
                readonly property bool chosen: root.decisionStatus === "answered"
                                               ? root.receipt.choice_id === modelData.id
                                               : (root.decisionStatus === "pending" || root.decisionStatus === "sent")
                                                 && root.decision.pending_choice_id === modelData.id
                objectName: "decisionChoice-" + modelData.id
                text: (chosen ? "✓ " : "") + modelData.label + (modelData.recommended ? qsTr(" · Recommended") : "")
                Accessible.description: qsTr("Sends: %1").arg(modelData.reply)
                activeFocusOnTab: true
                enabled: root.editable
                variant: modelData.recommended ? Kit.FaifoTheme.ButtonVariant.Primary : Kit.FaifoTheme.ButtonVariant.Secondary
                controlSize: Kit.FaifoTheme.ControlSize.Small
                width: Math.min(implicitWidth, parent.width)
                implicitWidth: Math.max(recipe.height, buttonText.implicitWidth + leftPadding + rightPadding)
                implicitHeight: Math.max(recipe.height, buttonText.contentHeight + Kit.FaifoTheme.px(8, Kit.FaifoTheme.zoom))
                contentItem: Text {
                    id: buttonText
                    text: choice.text
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    font: choice.font
                    color: choice.recipe.text
                    verticalAlignment: Text.AlignVCenter
                }
                onClicked: {
                    if (root.editable)
                        root.choiceSubmitted(modelData.id);
                }
            }
        }
    }

    Repeater {
        model: root.editable ? (root.decision.choices || []) : []
        Text {
            required property var modelData
            // A team decision's choice is its own answer: nothing else is sent.
            visible: modelData.reply !== modelData.label
            width: parent.width
            text: qsTr("%1 sends “%2”").arg(modelData.label).arg(modelData.reply)
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Kit.FaifoTheme.t.textSecondary
            font.family: Kit.FaifoTheme.fontFamily
            font.pixelSize: Kit.FaifoTheme.px(12, Kit.FaifoTheme.zoom)
        }
    }

    Text {
        objectName: "decisionStatus"
        width: parent.width
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        text: {
            switch (root.decisionStatus) {
            case "pending":
            case "sent": return qsTr("Reply sent.");
            case "answered": {
                const when = root.receipt.sent_at ? Qt.locale().toString(new Date(root.receipt.sent_at), Locale.ShortFormat) : "";
                const label = root.receipt.label || qsTr("Typed reply");
                return when ? qsTr("Owner replied · %1 · %2").arg(label).arg(when)
                            : qsTr("Owner replied · %1").arg(label);
            }
            case "expired": return qsTr("This request is no longer active.");
            case "error": return root.decision.error || qsTr("Reply not confirmed. Try again or use the composer.");
            default: return root.teamDecisionId.length > 0
                     ? qsTr("Your answer here also closes %1 on the team board.").arg(root.teamDecisionId)
                     : qsTr("Choose a reply or write your own below.");
            }
        }
        color: Kit.FaifoTheme.t.textSecondary
        font.family: Kit.FaifoTheme.fontFamily
        font.pixelSize: Kit.FaifoTheme.px(12, Kit.FaifoTheme.zoom)
    }
}
