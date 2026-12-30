// SPDX-License-Identifier: MPL-2.0
import QtQuick
import FaifoCodeMock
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
    readonly property var workspaceFlows: ["review", "request", "worktree", "build", "rewind", "browser"]
    readonly property var screenIds: [
        "workspace/review", "workspace/review-drafts", "workspace/review-changed", "workspace/review-failed",
        "workspace/review-unconfirmed", "workspace/review-sent",
        "workspace/request", "workspace/request-diff", "workspace/request-drafts", "workspace/request-commit", "workspace/request-newest",
        "attention", "attention/offline", "attention/reconnected", "attention/empty",
        "attention/pull-requests", "attention/pull-requests-team",
        "attention/pull-requests-choose", "attention/pull-requests-merged", "attention/build-failed",
        "workspace/worktree", "workspace/worktree-created", "workspace/worktree-git", "workspace/worktree-changed", "workspace/worktree-running", "workspace/worktree-queued", "workspace/worktree-blocked", "workspace/worktree-failed",
        "workspace/worktree-done",
        "worktrees", "worktrees/selected", "worktrees/preview", "worktrees/results", "worktrees/offline",
        "workspace/build", "workspace/build-waiting", "workspace/build-unavailable", "workspace/build-running", "workspace/build-failed", "workspace/build-labels",
        "workspace/build-reused", "workspace/build-moved",
        "workspace/rewind", "workspace/rewind-ready", "workspace/rewind-preview", "workspace/rewind-failed", "workspace/rewind-done",
        "workspace/browser", "workspace/browser-appeared", "workspace/browser-hidden", "workspace/browser-waiting", "workspace/browser-pages",
        "workspace/browser-closed", "workspace/browser-ended", "workspace/browser-crashed", "workspace/browser-refused",
        "workspace/browser-windowed", "workspace/browser-chrome"
    ]
    function showFlow(state) {
        const parts = state.split("-")
        const flow = parts[0]
        const step = parts.slice(1).join("-")
        store.load(({ worktree: "setup", build: "builds" })[flow] || flow, step)
        if (flow === "worktree") {
            openAgent(Data.setupOwners["feat/sync-badge"])
            if (step === "changed")
                store.setup.edit("cinder-trail", { commands: ["cmake --preset dev", "tools/fetch-tiles.sh --all"], scripts: { "tools/fetch-tiles.sh": "77aa01b" } })
            if (step === "git") openGit()
            else if (step !== "created")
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
        if (flow === "browser") {
            openAgent(Data.browserAgent)
            workspace.setViewMode("chat")
            const windowed = step === "windowed" || step === "chrome"
            workspace.showBrowserFlow(windowed ? "" : step, windowed
                || (app.chromeWindowEnabled && !app.chromeWindowUnavailable))
            if (windowed) store.browser.click()
            if (step === "windowed") workspace.showBrowser()
            if (step === "chrome") Qt.callLater(() => app.showChrome())
        }
        if (flow === "request") {
            openAgent(Data.storyAgent)
            workspace.setViewMode("chat")
            workspace.openContent("pullRequests")
            if (step) {
                store.loadRequest(step)
                openRequestDiff(Data.storyRequest)
            }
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
        if (entry.build)
            store.builds.show(entry.build)
        if (entry.report)
            workspace.openContent("report")
        else if (entry.own && entry.build)
            workspace.openContent("build")
        else if (entry.own && entry.request)
            workspace.openContent("pullRequests")
        else
            workspace.showTranscriptEnd()
    }
    // The diff of one pull request, beside the open conversation. From a team's list it opens at the
    // Developer the pull request belongs to, once that is known.
    function openRequestDiff(number, fromTeam) {
        if (fromTeam) {
            const owner = store.ownerOf(number)
            if (!owner) {
                app.dialogs.prTarget.ask(number, () => openRequestDiff(number))
                return
            }
            openAgent(owner, "cinder-trail")
            workspace.setViewMode("chat")
        }
        store.openRequest(number, workspace.readsRequest(number))
        workspace.openRequestDiff(number)
    }
    function openWorktrees(repository) {
        store.resources.repo = repository || ""
        store.resources.machine = ""
        store.resources.show = ""
        app.screen = "worktrees"
    }
    // Makes a worktree for the open conversation, or for a new one when it is in another
    // repository: a conversation, its builds and its place in Attention stay with their repository.
    function createWorktree(repo, branch, base) {
        const now = app.conversation
        const mine = repo === app.repository ? now : app.startConversation(repo, "New conversation",
            { id: now.providerId || "claude", label: now.provider || "Claude", model: now.model || "Opus 5.5", effort: now.effort || "Medium" })
        store.setup.create(repo, branch, base, mine.number)
        if (mine !== now)
            openAgent(mine.number, repo)
        app.screen = "workspace"
    }
    // The open conversation follows its worktree; everything it shows comes from there.
    property Connections follow: Connections {
        target: nav.store
        function onMoved(repo, number) {
            const found = nav.app.repository === repo && nav.app.conversation.number === number ? nav.app.findConversation(number, repo) : null
            if (found)
                nav.app.conversation = Object.assign({}, nav.app.conversation, { worktree: found.conversation.worktree })
        }
    }
    // The sample diff of a worktree without one of its own, and an edit that gives it to a new one.
    function sampleChanges() { return Fixtures.gitChanges.concat(Fixtures.gitStaged.map(f => Object.assign({ staged: true }, f))) }
    function editFiles(repo, branch) { store.editFiles(repo, branch, sampleChanges()) }
    // The build of the current conversation, and the question where to set up or test.
    function openBuild() {
        app.screen = "workspace"
        workspace.setViewMode("chat")
        workspace.openContent("build")
    }
    function openGit() { app.openSourceControl() }
    function subjectOf(conversation) { return store.subjectFor(app.repository, conversation.worktree, conversation, app.teamOf(conversation.number)) }
    // For a new worktree or a setup of one: the conversation that asked for it, wherever the user is.
    function askBuild(worktree, place) {
        const owner = app.findConversation(worktree.conversation, worktree.repo).conversation
        app.dialogs.build.ask(store.subjectFor(worktree.repo, worktree.branch, owner, app.teamOf(owner.number)), place)
    }
    function openBuildOf(subject) {
        if (app.repository !== subject.repo || app.conversation.number !== subject.conversation)
            openAgent(subject.conversation, subject.repo)
        openBuild()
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
