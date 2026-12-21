// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data

// Moves between the flows and the places they happen in, and opens their review states
// (Main.showScreen). Only showFlow() resets the fixture; moving around never does.
QtObject {
    id: nav
    required property var app
    required property var store
    required property var workspace
    required property var teams

    // Workspace states, "<flow>" or "<flow>-<step>".
    readonly property var workspaceFlows: ["review"]
    function showFlow(state) {
        const parts = state.split("-")
        const flow = parts[0]
        store.load(flow, parts.slice(1).join("-"))
        if (flow === "review") {
            openAgent(Data.storyAgent)
            workspace.setViewMode("git")
            workspace.sourceControl.selected = "SyncQueue.cpp"
        }
    }

    function openAgent(number, repository) {
        const found = app.findConversation(number, repository)
        if (found)
            app.openConversation(found.repository, found.conversation)
        return !!found
    }
    // The inbox, for one repository and one group, or for everything.
    function openInbox(repository, group) {
        store.attention.show(repository, group)
        app.screen = "attention"
    }
    // The fact behind an entry: the team's decision, the report, or the end of the transcript.
    function openAttention(key) {
        const entry = store.attention.view(key)
        if (!entry)
            return
        if (entry.team) {
            app.openTeam(entry.team)
            return
        }
        openAgent(entry.conversation, entry.repo)
        workspace.setViewMode("chat")
        if (entry.report)
            workspace.openContent("report")
        else
            workspace.showTranscriptEnd()
    }
    // A decision answered in one place is answered in the other.
    function answerDecision(id, option) {
        const done = store.attention.answer(id, option)
        teams.answerDecision(id, option)
        return done
    }
}
