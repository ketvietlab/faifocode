// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import "WorkflowData.js" as Data

// A new worktree for the current conversation: its branch, and the repository's setup commands
// with what they are, where and on which machine. It then shows how the setup goes; closing it
// leaves the setup running (WorktreeSetupBar).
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
    readonly property bool approved: setup.isApproved(repo, base)
    property bool read: false
    property bool tried: false
    readonly property string branchProblem: setup.branchError(name.text, window.flows.resources.worktrees.filter(w => w.repo === repo).map(w => w.branch))
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }

    // A form for the conversation's repository, or the run that is still open.
    function openForm(branch) {
        repo = Data.bases[window.repository] ? window.repository : "cinder-trail"
        base = bases[0]
        name.text = branch || ""
        tried = false
        read = false
        showingRun = !!run && run.status !== "done" && run.status !== "skipped"
        open()
    }
    function openRun() { showingRun = true; open() }
    function start(withSetup) {
        tried = true
        if (branchProblem) return
        if (withSetup && !approved) setup.approve(repo, base)
        if (setup.start(repo, name.text.trim(), base, withSetup)) showingRun = true
    }
    onBaseChanged: read = false

    title: !showingRun ? "Create worktree" : "Worktree " + (run ? run.branch : "")
    width: parent ? Math.min(px(600), parent.width - 2 * recipe.margin) : px(600)

    Basic.ScrollView {
        id: body
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredHeight: dialog.showingRun ? running.implicitHeight : form.implicitHeight
        contentWidth: availableWidth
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
                FlowText { visible: !dialog.hasSetup; width: parent.width; text: "This repository has no setup commands. Add them in Settings → Worktree setup." }
                SetupSummary {
                    visible: dialog.hasSetup
                    width: parent.width
                    setup: dialog.setup
                    repo: dialog.repo
                    base: dialog.base
                    path: name.text.trim() ? dialog.setup.folderFor(dialog.repo, name.text.trim()) : ""
                }
                FaifoCheckbox {
                    objectName: "setupRead"
                    visible: dialog.hasSetup && !dialog.approved
                    width: parent.width
                    wordWrap: true
                    text: "I read these commands and want to run them here"
                    checked: dialog.read
                    onToggled: dialog.read = checked
                }
                FlowText { width: parent.width; text: "This conversation moves to the new worktree from its next turn." }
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
                    message: "The worktree exists and you can work in it. Trying again starts at this command."
                }
                FaifoBanner {
                    objectName: "setupRetryBlocked"
                    width: parent.width
                    visible: !!dialog.run && dialog.run.status === "failed" && !dialog.canRetry
                    tone: FaifoTheme.BannerTone.Warning
                    title: "The setup changed after this run started"
                    message: "Leave the rest out here. The new commands need your approval first."
                    actionText: "Open setup"
                    onActionTriggered: { dialog.close(); dialog.window.navigator.openSetupSettings(dialog.run.repo) }
                }
                SetupProgress { width: parent.width; run: dialog.run }
                FlowText {
                    width: parent.width
                    visible: !!dialog.run && ["done", "skipped"].includes(dialog.run.status)
                    text: dialog.run ? (dialog.run.status === "done" ? "Ready. " : "Ready, without the commands that were left out. ")
                                       + "This conversation uses " + dialog.run.branch + " from its next turn." : ""
                }
            }
        }
    }
    readonly property bool canRetry: !!run && setup.isApproved(run.repo, run.base) && setup.keyOf(setup.setupFor(run.repo, run.base)) === run.key

    actions: [
        FixtureMenu {
            visible: !dialog.showingRun && dialog.hasSetup
            events: [
                { text: "A script changes", run: () => dialog.setup.edit(dialog.repo, { scripts: { "tools/fetch-tiles.sh": "77aa01b" } }) },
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
            objectName: "worktreeSkipSetup"
            visible: !dialog.showingRun && dialog.hasSetup
            text: "Create without setup"
            onClicked: dialog.start(false)
        },
        FaifoButton {
            objectName: "worktreeCreate"
            visible: !dialog.showingRun
            text: !dialog.hasSetup ? "Create" : dialog.approved ? "Create and set up" : "Approve and create"
            variant: FaifoTheme.ButtonVariant.Primary
            enabled: !dialog.hasSetup || dialog.approved || dialog.read
            onClicked: dialog.start(dialog.hasSetup)
        },
        FaifoButton {
            objectName: "setupSkipRest"
            visible: dialog.showingRun && !!dialog.run && dialog.run.status === "failed"
            text: "Leave out the rest"
            onClicked: dialog.setup.skipRest()
        },
        FaifoButton {
            objectName: "setupRetry"
            visible: dialog.showingRun && !!dialog.run && dialog.run.status === "failed"
            enabled: dialog.canRetry
            text: "Try again"
            iconName: "refresh"
            variant: FaifoTheme.ButtonVariant.Primary
            onClicked: dialog.setup.retry()
        },
        FaifoButton {
            objectName: "setupClose"
            visible: dialog.showingRun && !!dialog.run && dialog.run.status !== "failed"
            text: dialog.run && dialog.run.status === "running" ? "Continue in the background" : "Done"
            onClicked: { if (dialog.run.status !== "running") dialog.setup.reset(); dialog.accept() }
        }
    ]
}
