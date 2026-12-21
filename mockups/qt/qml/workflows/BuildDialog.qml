// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import "WorkflowData.js" as Data

// Where to prepare a worktree that needs more than reading and editing: its own folder on its own
// machine, or a snapshot on a Runner that also builds and tests it. The user picks; nothing is
// preselected and one place never stands in for the other.
FaifoDialog {
    id: dialog
    objectName: "buildDialog"
    required property var window
    readonly property var setup: window.flows.setup
    readonly property var builds: window.flows.builds
    // The worktree and its conversation (WorkflowStore.subjectFor).
    property var subject: null
    // "", "local" or "runner"
    property string place: ""
    property string label: Data.runnerLabels[0]
    // The snapshot to run again, as { name, revision }, or null for the files as they are.
    property var snapshot: null
    readonly property string repo: subject ? subject.repo : ""
    readonly property string base: subject ? subject.base : ""
    readonly property bool hasSetup: !!setup.configs[repo] && setup.configs[repo].commands.length > 0
    readonly property bool localOffline: !!subject && !!window.flows.attention.offline[subject.source]
    // Cleaned up since: there are no files to set up or to send. A snapshot needs none.
    readonly property bool gone: !!subject && !snapshot && !!builds.gone[subject.worktree]
    readonly property bool noRunner: place === "runner" && !builds.runners.some(r => r.label === label)
    readonly property bool inProgress: place === "runner" && !!subject && builds.inProgress(subject, label)
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    function ask(worktree, where, runnerLabel, sameSnapshot) {
        subject = worktree
        snapshot = sameSnapshot || null
        place = where || ""
        if (runnerLabel) label = runnerLabel
        approval.reset()
        open()
    }
    function start() {
        if (!approval.approve()) return
        if (place === "local") {
            if (!setup.start(repo, subject.branch, base, subject)) return
            accept()
            window.dialogs.createWorktree.openRun()
        } else if (builds.start(subject, label, snapshot)) {
            builds.playing = true
            accept()
            window.navigator.openBuildOf(subject)
        }
    }

    title: snapshot ? "Run " + snapshot.name + " again" : "Set up or test " + (subject ? subject.branch : "")
    width: parent ? Math.min(px(600), parent.width - 2 * recipe.margin) : px(600)
    Basic.ScrollView {
        id: body
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredHeight: form.implicitHeight
        contentWidth: availableWidth
        // Without this an invisible bar takes the clicks on the last row.
        Basic.ScrollBar.horizontal.policy: Basic.ScrollBar.AlwaysOff
        contentHeight: form.implicitHeight
        clip: true
        Column {
            id: form
            width: body.availableWidth
            spacing: dialog.px(12)
            FlowText { width: parent.width; visible: !dialog.hasSetup; text: "This repository has no setup commands. They come from a YAML file in its .faifocode folder." }
            FaifoBanner {
                objectName: "buildWorktreeGone"
                width: parent.width
                visible: dialog.gone
                tone: FaifoTheme.BannerTone.Warning
                title: "This worktree was cleaned up"
                message: "Its files are gone from this machine; the branch stays. Create a worktree to go on."
            }
            FlowText {
                objectName: "buildSnapshot"
                visible: !!dialog.snapshot
                width: parent.width
                text: dialog.snapshot ? "A Runner gets the files of " + dialog.subject.branch + " as they were in " + dialog.snapshot.name + ", not the current ones." : ""
            }
            Repeater {
                model: dialog.hasSetup && dialog.subject && !dialog.gone && !dialog.snapshot ? [
                    { place: "local", text: "On " + dialog.subject.source,
                      detail: dialog.localOffline ? "It is offline." : "Set up this folder for tools that need it. One setup at a time runs on this machine." },
                    { place: "runner", text: "On a Runner", detail: "Set up, build and test a snapshot there. This folder stays as it is." }
                ] : []
                FaifoChoice {
                    required property var modelData
                    objectName: "buildPlace-" + modelData.place
                    width: form.width
                    kind: FaifoTheme.ToggleKind.Radio
                    checkable: true
                    enabled: modelData.place !== "local" || !dialog.localOffline
                    checked: dialog.place === modelData.place
                    text: modelData.text
                    description: modelData.detail
                    onClicked: { dialog.place = modelData.place; checked = Qt.binding(() => dialog.place === modelData.place) }
                }
            }
            FaifoFieldRow {
                visible: dialog.place === "runner" && !dialog.gone
                width: parent.width
                label: "Runner label"
                help: dialog.inProgress ? "A build of this worktree for " + dialog.label + " has not ended yet." : dialog.builds.availability(dialog.label)
                FaifoSelect {
                    objectName: "buildLabel"
                    width: parent.width
                    Accessible.name: "Runner label"
                    model: Data.runnerLabels
                    currentIndex: Data.runnerLabels.indexOf(dialog.label)
                    onActivated: index => dialog.label = Data.runnerLabels[index]
                }
            }
            SetupApproval {
                id: approval
                visible: dialog.hasSetup && dialog.place !== "" && !dialog.gone
                width: parent.width
                setup: dialog.setup
                repo: dialog.repo
                base: dialog.base
                label: dialog.place === "runner" ? dialog.label : ""
                path: dialog.place === "local" && dialog.subject ? dialog.subject.path : ""
            }
        }
    }
    actions: [
        FixtureMenu {
            visible: dialog.hasSetup
            events: [{ text: "A script changes", run: () => dialog.setup.changeScript(dialog.repo, dialog.base) }]
        },
        FaifoButton { text: "Cancel"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: dialog.reject() },
        FaifoButton {
            objectName: "buildStart"
            text: (approval.approved || !dialog.place ? "" : "Approve and ") + (dialog.place === "runner" ? (approval.approved ? "Send build" : "send build")
                                                                              : approval.approved || !dialog.place ? "Set up" : "set up")
            variant: FaifoTheme.ButtonVariant.Primary
            enabled: dialog.place !== "" && !dialog.gone && approval.ready && !dialog.noRunner && !dialog.inProgress && !(dialog.place === "local" && dialog.localOffline)
            onClicked: dialog.start()
        }
    ]
}
