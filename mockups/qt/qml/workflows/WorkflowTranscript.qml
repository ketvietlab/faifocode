// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// What the flows add to the end of a conversation: the notes a review sent to it, and the
// question or failure that waits there for the user.
Item {
    id: block
    required property var window
    required property var conversation
    readonly property var batches: window.flows.review.receivedBy(window.repository, conversation.number)
    readonly property var attention: window.flows.attention
    readonly property var fact: attention.cardFor(window.repository, conversation.number)
    readonly property var answers: attention.answersOf(window.repository, conversation.number)
    readonly property bool browsing: window.flows.browser.owner !== "" && window.flows.browser.owner === conversation.number
    property bool browserOffered: false
    signal browserRequested()
    signal grew()
    onBatchesChanged: if (batches.length) grew()
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }

    implicitHeight: browsing || batches.length || fact || answers.length ? column.implicitHeight + px(24) : 0
    Column {
        id: column
        x: (block.width - width) / 2
        width: Math.min(block.width - block.px(48), block.px(760))
        spacing: block.px(18)
        Loader {
            width: parent.width
            active: block.browsing
            visible: active
            sourceComponent: BrowserActivity {
                window: block.window
                offered: block.browserOffered
                onRequested: block.browserRequested()
            }
        }
        Loader {
            width: parent.width
            active: !!block.fact
            visible: active
            sourceComponent: AttentionCard {
                attention: block.attention
                entry: block.fact || ({ key: "", card: ({}) })
                onRetried: block.window.notify("Retrying the turn")
            }
        }
        Repeater {
            model: block.answers
            Column {
                required property var modelData
                width: column.width
                spacing: block.px(6)
                FlowText { width: parent.width; text: modelData.title }
                FaifoUserMessage { width: parent.width; text: modelData.option }
            }
        }
        Repeater {
            model: block.batches
            Column {
                required property var modelData
                objectName: "reviewBatch" + modelData.id
                width: column.width
                spacing: block.px(6)
                FaifoUserMessage { width: parent.width; text: modelData.text }
                FlowText {
                    width: parent.width
                    horizontalAlignment: Text.AlignRight
                    size: 12
                    color: FaifoTheme.t.textMuted
                    text: (modelData.count === 1 ? "1 note" : modelData.count + " notes") + " from " + modelData.source
                          + (modelData.queued ? " · Queued until this turn ends" : "")
                }
            }
        }
    }
}
