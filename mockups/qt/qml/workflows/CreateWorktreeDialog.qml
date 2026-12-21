// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import "WorkflowData.js" as Data

// A new worktree for the current conversation. It is ready as soon as Git made it; setting it up
// is off until the user asks, here or later (BuildDialog). The dialog also shows how a setup goes;
// closing it leaves the setup running (WorktreeSetupBar).
FaifoDialog {
    id: dialog
    objectName: "createWorktreeDialog"
    required property var window
    readonly property var setup: window.flows.setup
    readonly property var run: setup.run
    property bool showingRun: false
    property string repo: "cinder-trail"
    readonly property var bases: Data.bases[repo] || []
    property string base: bases[0] || ""
    readonly property bool hasSetup: !!setup.setupFor(repo, base) && setup.setupFor(repo, base).commands.length > 0
    property bool setUp: false
    property bool tried: false
    readonly property string branchProblem: setup.branchError(name.text, taken)
    // Every worktree the repository has: the cleanup list's, the picker's and the conversations',
    // without those that were cleaned up.
    readonly property var taken: {
        const known = Fixtures.pickerRepositories.find(r => r.name === repo)
        const home = Fixtures.repositories.find(r => r.name === repo)
        return window.flows.resources.worktrees.filter(w => w.repo === repo).map(w => w.branch)
            .concat(known ? known.worktrees.map(w => w.branch) : [], home ? home.conversations.map(c => c.worktree) : [])
            .filter(branch => !window.flows.isGone(repo, branch))
    }
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }

    // A form for the named repository, or the conversation's own.
    function openForm(branch, repository, withSetup) {
        repo = repository || window.repository
        base = bases[0]
        name.text = branch || ""
        tried = false
        setUp = !!withSetup
        approval.reset()
        showingRun = false
        open()
    }
    // A setup by its id, or the one that started last.
    function openRun(id) {
        if (id) setup.shown = id
        showingRun = true
        open()
    }
    function create() {
        tried = true
        const branch = name.text.trim()
        if (branchProblem || (setUp && !approval.approve())) return
        window.navigator.createWorktree(repo, branch, base)
        if (setUp && setup.start(repo, branch, base, setup.latest)) showingRun = true
        else accept()
    }

    title: !showingRun ? "Create worktree" : "Setup of " + (run ? run.branch : "")
    width: parent ? Math.min(px(600), parent.width - 2 * recipe.margin) : px(600)

    Basic.ScrollView {
        id: body
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredHeight: dialog.showingRun ? running.implicitHeight : form.implicitHeight
        contentWidth: availableWidth
        // Without this an invisible bar takes the clicks on the last row.
        Basic.ScrollBar.horizontal.policy: Basic.ScrollBar.AlwaysOff
        contentHeight: Layout.preferredHeight
        clip: true

        Item {
            width: body.availableWidth
            height: dialog.showingRun ? running.implicitHeight : form.implicitHeight

            Column {
                id: form
                visible: !dialog.showingRun
                width: parent.width
                spacing: dialog.px(14)
                FaifoFieldRow {
                    width: parent.width
                    label: "Branch name"
                    help: "A new folder next to the repository: " + (name.text.trim() ? dialog.setup.folderFor(dialog.repo, name.text.trim()) : dialog.repo + "-<name>")
                    error: dialog.tried ? dialog.branchProblem : ""
                    FaifoTextField { id: name; objectName: "worktreeBranch"; width: parent.width; invalid: dialog.tried && dialog.branchProblem !== ""; placeholderText: "feat/sync-badge"; Accessible.name: "Branch name" }
                }
                FaifoFieldRow {
                    width: parent.width
                    label: "Start from"
                    FaifoSelect {
                        objectName: "worktreeBase"
                        width: parent.width
                        Accessible.name: "Start from"
                        model: dialog.bases
                        currentIndex: dialog.bases.indexOf(dialog.base)
                        onActivated: index => dialog.base = dialog.bases[index]
                    }
                }
                Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
                FlowText { font.weight: Font.DemiBold; color: FaifoTheme.t.textMain; text: "Setup" }
                FlowText { visible: !dialog.hasSetup; width: parent.width; text: "This repository has no setup commands. They come from a YAML file in its .faifocode folder." }
                FaifoCheckbox {
                    objectName: "worktreeSetUp"
                    visible: dialog.hasSetup
                    width: parent.width
                    wordWrap: true
                    text: "Set it up on " + dialog.setup.machineOf(dialog.repo) + " now"
                    checked: dialog.setUp
                    onToggled: { dialog.setUp = checked; checked = Qt.binding(() => dialog.setUp) }
                }
                FlowText {
                    visible: dialog.hasSetup && !dialog.setUp
                    width: parent.width
                    text: "You can read, edit and review without it. Set it up later, or build it on a Runner, when something needs it."
                }
                SetupApproval {
                    id: approval
                    visible: dialog.hasSetup && dialog.setUp
                    width: parent.width
                    setup: dialog.setup
                    repo: dialog.repo
                    base: dialog.base
                    path: name.text.trim() ? dialog.setup.folderFor(dialog.repo, name.text.trim()) : ""
                }
                FlowText { width: parent.width; text: dialog.repo === dialog.window.repository
                    ? "@agent/" + dialog.window.conversation.number + " moves to the new worktree. A turn that is running ends where it started."
                    : "A new conversation starts in the new worktree. @agent/" + dialog.window.conversation.number + " stays in " + dialog.window.repository + "." }
            }

            Column {
                id: running
                visible: dialog.showingRun
                width: parent.width
                spacing: dialog.px(14)
                FaifoBanner {
                    objectName: "setupFailed"
                    width: parent.width
                    visible: !!dialog.run && dialog.run.status === "failed"
                    tone: FaifoTheme.BannerTone.Danger
                    title: "A setup command failed"
                    message: "You can go on working in the worktree. Trying again starts at this command."
                }
                FaifoBanner {
                    objectName: "setupRetryBlocked"
                    width: parent.width
                    visible: dialog.stopped && !dialog.canRetry
                    tone: FaifoTheme.BannerTone.Warning
                    title: dialog.blocked ? "The setup changed while this one waited" : "The setup changed after this run started"
                    message: (dialog.blocked ? "Nothing ran after the change. " : "") + "The new commands need your approval first, or leave the rest out."
                    actionText: "Read the new commands"
                    onActionTriggered: { dialog.close(); dialog.window.navigator.askBuild(dialog.run, "local") }
                }
                FaifoBanner {
                    objectName: "setupWaiting"
                    width: parent.width
                    visible: !!dialog.run && dialog.run.status === "waiting"
                    tone: FaifoTheme.BannerTone.Info
                    title: "Waiting for another setup on " + (dialog.run ? dialog.run.machine : "")
                    message: "One setup at a time runs there" + (dialog.holder ? ". " + dialog.holder.branch + " is first" : "") + ". You can work in the worktree meanwhile."
                }
                SetupProgress { width: parent.width; run: dialog.run }
                FlowText {
                    width: parent.width
                    visible: !!dialog.run && ["done", "skipped"].includes(dialog.run.status)
                    text: !dialog.run ? "" : dialog.run.status === "done" ? "The worktree is set up." : "The worktree stays ready to edit, without the commands that were left out."
                }
            }
        }
    }
    readonly property bool canRetry: setup.canRetry(run)
    // Its commands changed before its turn came.
    readonly property bool blocked: !!run && run.status === "blocked"
    readonly property bool stopped: !!run && ["failed", "blocked"].includes(run.status)
    readonly property var holder: run ? setup.holderOf(run) : null

    actions: [
        FixtureMenu {
            visible: !dialog.showingRun && dialog.setUp
            events: [
                { text: "A script changes", run: () => dialog.setup.changeScript(dialog.repo, dialog.base) },
                { text: "Next run fails", run: () => { const c = dialog.setup.setupFor(dialog.repo, dialog.base).commands; dialog.setup.failCommand = c[c.length > 1 ? 1 : 0] } }
            ]
        },
        FaifoButton {
            visible: !dialog.showingRun
            text: "Cancel"
            variant: FaifoTheme.ButtonVariant.Ghost
            onClicked: dialog.reject()
        },
        FaifoButton {
            objectName: "worktreeCreate"
            visible: !dialog.showingRun
            text: !dialog.setUp ? "Create" : approval.approved ? "Create and set up" : "Approve, create and set up"
            variant: FaifoTheme.ButtonVariant.Primary
            enabled: !dialog.setUp || approval.ready
            onClicked: dialog.create()
        },
        FaifoButton {
            objectName: "setupSkipRest"
            visible: dialog.showingRun && !!dialog.run && (dialog.stopped || dialog.run.status === "waiting")
            text: dialog.run && dialog.run.status !== "failed" ? "Leave out the setup" : "Leave out the rest"
            onClicked: dialog.setup.skipRest()
        },
        FaifoButton {
            objectName: "setupRetry"
            visible: dialog.showingRun && dialog.stopped
            enabled: dialog.canRetry
            text: "Try again"
            iconName: "refresh"
            variant: FaifoTheme.ButtonVariant.Primary
            onClicked: dialog.setup.retry()
        },
        FaifoButton {
            objectName: "setupClose"
            visible: dialog.showingRun && !!dialog.run && !dialog.stopped
            text: dialog.run && ["running", "waiting"].includes(dialog.run.status) ? "Continue in the background" : "Done"
            onClicked: { if (!["running", "waiting"].includes(dialog.run.status)) dialog.setup.reset(); dialog.accept() }
        }
    ]
}
