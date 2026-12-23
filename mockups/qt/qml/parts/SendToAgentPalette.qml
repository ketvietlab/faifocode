// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import FaifoCodeMock
import "TerminalSamples.js" as Samples

// Send to Agent…: the conversation whose composer gets the terminal's text. It opens that
// conversation with the attachment beside what was typed there. Nothing is sent.
FaifoCommandPalette {
    id: palette

    required property var window
    property bool noConversations: false // editor/send-empty
    readonly property var conversations: {
        const rows = []
        for (const repository of window.repositoryNames)
            for (const item of window.conversationsOf(repository))
                rows.push({ id: repository + ":" + item.number, iconName: "bot",
                            title: "@agent/" + item.number + "  " + item.title,
                            detail: [item.provider || "Codex",
                                     item.status === FaifoTheme.ConversationStatus.Working ? "working" : "",
                                     repository].filter(part => part).join(" · "),
                            repository: repository, conversation: item })
        return rows
    }

    placeholderText: "Send to which conversation?"
    emptyTitle: noConversations ? "No conversations yet" : "No matching conversations"
    emptyMessage: noConversations ? "Start one in Agent, then choose Send to Agent again."
                                  : "Search by number, title or folder."
    groups: noConversations ? []
                            : [{ title: "Attach to a conversation · you press Send there",
                                 items: Samples.matches(conversations, query) }]
    onActivated: item => window.attachTerminalText(item.repository, item.conversation)
}
