// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// The question or the failure an inbox entry stands for, at the end of its conversation.
Column {
    id: card
    required property var attention
    required property var entry
    readonly property bool offline: !!attention.offline[entry.machine]
    readonly property bool failure: entry.group === "check"
    signal retried()
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    objectName: "attentionCard" + entry.key
    spacing: px(10)

    FlowText {
        visible: card.offline
        width: parent.width
        color: FaifoTheme.t.warning
        text: card.entry.machine + " is offline. You can read this, but it cannot take an answer until it reconnects."
    }
    FaifoQuestionCard {
        visible: !card.failure
        width: parent.width
        label: "Reply requested"
        question: card.entry.title
        FlowText { width: parent.width; text: card.entry.card.text }
        Flow {
            width: parent.width
            spacing: card.px(8)
            Repeater {
                model: card.entry.card.options || []
                FaifoButton {
                    required property var modelData
                    required property int index
                    objectName: "attentionOption" + index
                    text: modelData
                    enabled: !card.offline
                    onClicked: card.attention.answer(card.entry.decisionId, modelData)
                }
            }
        }
    }
    FaifoBanner {
        visible: card.failure
        width: parent.width
        tone: FaifoTheme.BannerTone.Danger
        title: card.entry.title
        message: card.entry.card.text
        actionText: card.offline ? "" : "Retry"
        actionIcon: "refresh"
        onActionTriggered: { card.attention.resolve(card.entry.key); card.retried() }
    }
    FaifoCodeBlock {
        visible: card.failure && !!card.entry.card.log
        width: parent.width
        code: card.entry.card.log || ""
    }
}
