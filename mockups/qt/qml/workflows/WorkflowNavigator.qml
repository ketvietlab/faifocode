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
    readonly property var workspaceFlows: ["review", "worktree", "build", "rewind"]
    readonly property var screenIds: [
        "workspace/review", "workspace/review-drafts", "workspace/review-changed", "workspace/review-failed",
        "workspace/review-unconfirmed", "workspace/review-sent",
        "attention", "attention/offline", "attention/reconnected", "attention/empty",
        "attention/pull-requests", "attention/pull-requests-team",
        "attention/pull-requests-choose", "attention/pull-requests-merged", "attention/build-failed",
        "workspace/worktree", "workspace/worktree-created", "workspace/worktree-changed", "workspace/worktree-running", "workspace/worktree-queued", "workspace/worktree-failed",
        "workspace/worktree-done", "settings/worktree-setup",
        "worktrees", "worktrees/selected", "worktrees/preview", "worktrees/results", "worktrees/offline",
        "workspace/build", "workspace/build-waiting", "workspace/build-unavailable", "workspace/build-running", "workspace/build-failed",
        "workspace/build-reused", "workspace/build-moved",
        "workspace/rewind", "workspace/rewind-ready", "workspace/rewind-preview", "workspace/rewind-failed", "workspace/rewind-done"
    ]
    // The repository whose setup Settings shows.
    property string setupRepository: Data.repositories[0]
    function showFlow(state) {
        const parts = state.split("-")
        const flow = parts[0]
        const step = parts.slice(1).join("-")
        store.load(({ worktree: "setup", build: "builds" })[flow] || flow, step)
        if (flow === "worktree") {
            openAgent("9410")
            if (step === "changed")
                store.setup.edit("cinder-trail", { commands: ["cmake --preset dev", "tools/fetch-tiles.sh --all"], scripts: { "tools/fetch-tiles.sh": "77aa01b" } })
            if (step !== "created")
                Qt.callLater(() => step === "" || step === "changed" ? app.dialogs.createWorktree.openForm("feat/sync-badge", "", step === "changed")
                                                                     : app.dialogs.createWorktree.openRun())
        }
        if (flow === "build") {
            openAgent(Data.storyAgent)
            openBuild()
        }
        if (flow === "rewind") {
            openAgent(Data.storyAgent)
            openHistory()
        }
        if (flow === "review") {
            openAgent(Data.storyAgent)
            workspace.setViewMode("git")
            workspace.sourceControl.selected = "SyncQueue.cpp"
        }
    }

    // A state of the inbox; "pull-requests-choose" goes on to the question on the team's page.
    function showAttention(state) {
        store.load("attention", state)
        if (state === "pull-requests-choose")
            Qt.callLater(() => openAttention("choose-424"))
    }
    function closeDialogs() {
        app.dialogs.closeAll()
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
            if (entry.choose)
                app.dialogs.prTarget.ask(entry.choose)
            return
        }
        openAgent(entry.conversation, entry.repo)
        workspace.setViewMode("chat")
        if (entry.report)
            workspace.openContent("report")
        else if (entry.own && entry.build)
            workspace.openContent("build")
        else if (entry.own && entry.request)
            workspace.openContent("pullRequests")
        else
            workspace.showTranscriptEnd()
    }
    function openWorktrees(repository) {
        store.resources.repo = repository || ""
        store.resources.machine = ""
        store.resources.show = ""
        app.screen = "worktrees"
    }
    function openSetupSettings(repository) {
        setupRepository = repository || Data.repositories[0]
        app.settingsTab = "worktree-setup"
        app.screen = "settings"
    }
    // The build of the current conversation, and the question where to set up or test.
    function openBuild() {
        app.screen = "workspace"
        workspace.setViewMode("chat")
        workspace.openContent("build")
    }
    function subjectOf(conversation) { return store.subjectFor(app.repository, conversation.worktree, conversation, app.teamOf(conversation.number)) }
    function askBuild(worktree) {
        app.dialogs.build.ask(worktree ? store.subjectFor(worktree.repo, worktree.branch, app.conversation, app.teamOf(app.conversation.number))
                                       : subjectOf(app.conversation))
    }
    function openHistory() {
        app.screen = "workspace"
        workspace.setViewMode("chat")
        workspace.openContent("rewind")
    }
    // The command palette's entries, "flow:<name>".
    function openCommand(name) {
        if (name === "attention") openInbox("", "")
        else if (name === "worktrees") openWorktrees("")
        else if (name === "new-worktree") app.dialogs.createWorktree.openForm("")
        else if (name === "setup") openSetupSettings(app.repository)
        else if (name === "build") openBuild()
        else if (name === "history") openHistory()
    }
    // A decision answered in one place is answered in the other.
    function answerDecision(id, option) {
        const done = store.attention.answer(id, option)
        teams.answerDecision(id, option)
        return done
    }
}
