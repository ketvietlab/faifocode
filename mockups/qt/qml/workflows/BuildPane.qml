// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo

// One build of a conversation, step by step, its other builds, and the Runners that every team shares.
Basic.ScrollView {
    id: pane
    required property var window
    required property var conversation
    readonly property var builds: window.flows.builds
    readonly property var subject: window.navigator.subjectOf(conversation)
    readonly property var build: builds.shownFor(window.repository, conversation.number, conversation.worktree)
    readonly property var others: builds.othersFor(window.repository, conversation.number, build ? build.id : "")
    readonly property bool gone: !!build && !!builds.gone[build.worktree]
    readonly property bool ended: !!build && !builds.active(build)
    readonly property bool failed: !!build && ["failed", "lost"].includes(build.status)
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    function statusText(b) { return ({ waiting: "Waiting", running: "Running", done: "Passed", failed: "Failed", lost: "Interrupted", stopped: "Stopped" })[b.status] }
    // Commands that changed since need a new approval first.
    function again(same) {
        if (builds.again(build.id, same)) builds.playing = true
        else window.dialogs.build.ask(build, "runner", build.label, same ? { name: build.snapshot, revision: build.revision } : null)
    }
    objectName: "buildPane"
    clip: true
    contentWidth: availableWidth
    // Without this an invisible bar takes the clicks on the last row.
    Basic.ScrollBar.horizontal.policy: Basic.ScrollBar.AlwaysOff
    contentHeight: column.implicitHeight + px(32)

    Column {
        id: column
        x: pane.px(16)
        y: pane.px(16)
        width: pane.availableWidth - 2 * x
        spacing: pane.px(14)

        FlowText {
            width: parent.width
            visible: !pane.build
            text: "Reading, editing and review need no setup. When tools or tests do, set up this folder or send a build to a Runner."
        }
        Flow {
            width: parent.width
            spacing: pane.px(8)
            FaifoButton { objectName: "buildOpen"; text: "Set up or test…"; onClicked: pane.window.dialogs.build.ask(pane.subject) }
            FixtureMenu {
                events: {
                    const online = name => pane.builds.runners.some(r => r.name === name && r.online)
                    const flip = name => ({ text: name + (online(name) ? " goes offline" : " comes back"),
                                            run: () => { pane.builds.setOnline(name, !online(name)); pane.builds.playing = true } })
                    return [
                        { text: "Next step", run: () => pane.builds.advance() },
                        { text: "Next setup fails", run: () => pane.builds.failNext = "setup" },
                        flip("runner-linux-1"), flip("runner-linux-2"),
                        { text: "runner-linux-1 clears old files", run: () => pane.builds.clearCaches("runner-linux-1") },
                        { text: "The files change", enabled: !pane.window.flows.isGone(pane.subject.repo, pane.subject.branch), run: () => pane.window.navigator.editFiles(pane.subject.repo, pane.subject.branch) }
                    ]
                }
            }
        }
        Column {
            visible: !!pane.build
            width: parent.width
            spacing: pane.px(12)
            Flow {
                width: parent.width
                spacing: pane.px(8)
                FaifoBadge {
                    id: status
                    objectName: "buildStatus"
                    text: pane.build ? pane.statusText(pane.build) : ""
                    tone: pane.failed ? FaifoTheme.BadgeTone.Danger : pane.build && pane.build.status === "done" ? FaifoTheme.BadgeTone.Success : FaifoTheme.BadgeTone.Neutral
                }
                FlowText {
                    objectName: "buildRunner"
                    width: Math.min(implicitWidth, parent.width)
                    height: Math.max(implicitHeight, status.height)
                    verticalAlignment: Text.AlignVCenter
                    color: FaifoTheme.t.textMain
                    text: pane.build ? [pane.build.runner || "No Runner yet", pane.build.label, pane.build.branch, pane.build.snapshot].filter(t => t).join(" · ") : ""
                }
            }
            FaifoBanner {
                objectName: "buildWaiting"
                width: parent.width
                visible: !!pane.build && pane.build.status === "waiting"
                tone: FaifoTheme.BannerTone.Info
                title: "Waiting for a Runner"
                message: pane.build ? pane.builds.availability(pane.build.label) + " It does not run on " + pane.build.source + " instead. You can go on working." : ""
            }
            FaifoBanner {
                objectName: "buildFailed"
                width: parent.width
                visible: pane.failed
                tone: FaifoTheme.BannerTone.Danger
                title: pane.build && pane.build.status === "lost" ? "The Runner went offline" : pane.build ? pane.builds.stepName(pane.build) + " failed" : ""
                message: "The steps after it did not run." + (pane.build && pane.build.team ? " " + pane.build.teamTitle + " decides what happens next." : "")
            }
            FaifoBanner {
                objectName: "buildOutdated"
                width: parent.width
                visible: pane.ended && pane.builds.outdated(pane.build)
                tone: FaifoTheme.BannerTone.Warning
                title: "The files changed since"
                message: pane.build ? "This result is about " + pane.build.snapshot + " only." : ""
            }
            FlowText {
                objectName: "buildFilesGone"
                visible: pane.ended && pane.gone
                width: parent.width
                text: "The worktree was cleaned up, so there are no current files to build." + (pane.build && pane.build.snapshot ? " Its snapshot can run again." : "")
            }
            SetupProgress { width: parent.width; stepName: "buildStep"; skippedText: "did not run"; run: pane.build }
            Flow {
                width: parent.width
                spacing: pane.px(8)
                FaifoButton { objectName: "buildStop"; visible: !!pane.build && !pane.ended; text: "Stop"; iconName: "stop"; onClicked: pane.builds.stop(pane.build.id) }
                FaifoButton { objectName: "buildAgain"; visible: pane.ended; enabled: !pane.gone; text: "Run with the current files"; onClicked: pane.again(false) }
                FaifoButton {
                    objectName: "buildSame"
                    visible: pane.ended && pane.build.snapshot !== ""
                    text: "Run " + (pane.build ? pane.build.snapshot : "") + " again"
                    variant: FaifoTheme.ButtonVariant.Ghost
                    onClicked: pane.again(true)
                }
            }
        }
        Rectangle { visible: pane.others.length > 0; width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
        FlowText { visible: pane.others.length > 0; size: 15; font.weight: Font.Medium; color: FaifoTheme.t.textMain; text: "Other builds here" }
        Repeater {
            model: pane.others
            Item {
                id: other
                required property var modelData
                width: column.width
                implicitHeight: Math.max(name.implicitHeight, show.implicitHeight)
                FlowText {
                    id: name
                    anchors.verticalCenter: parent.verticalCenter
                    width: show.x - pane.px(8)
                    text: [other.modelData.branch, other.modelData.label, pane.statusText(other.modelData)].join(" · ")
                }
                FaifoButton {
                    id: show
                    objectName: "buildShow-" + other.modelData.id
                    anchors.right: parent.right
                    text: "Show"
                    controlSize: FaifoTheme.ControlSize.Small
                    onClicked: pane.builds.show(other.modelData.id)
                }
            }
        }
        Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
        FlowText { size: 15; font.weight: Font.Medium; color: FaifoTheme.t.textMain; text: "Runners" }
        FlowText { width: parent.width; text: "Every team uses the same Runners. A build takes a free one with its label; which team is next is not guaranteed." }
        Repeater {
            model: pane.builds.runners
            Column {
                id: runner
                required property var modelData
                readonly property var holder: pane.builds.holderOf(modelData.name)
                width: column.width
                spacing: pane.px(2)
                FlowText { width: parent.width; color: FaifoTheme.t.textMain; text: runner.modelData.name + " · " + runner.modelData.label }
                FlowText {
                    objectName: "runnerState-" + runner.modelData.name
                    width: parent.width
                    size: 13
                    text: !runner.modelData.online ? "Offline" : !runner.holder ? "Free"
                          : (runner.holder.teamTitle || runner.holder.title) + " · " + runner.holder.branch + " · " + pane.builds.stepName(runner.holder)
                }
            }
        }
        Repeater {
            model: pane.builds.waiting
            FlowText {
                required property var modelData
                width: column.width
                size: 13
                text: "Waiting for " + modelData.label + ": " + (modelData.teamTitle || modelData.title) + " · " + modelData.branch
            }
        }
    }
}
