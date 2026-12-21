// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo

// One file's diff in Source Control or in a pull request, with the user's notes on its lines and
// the bar that sends them to a conversation.
ColumnLayout {
    id: pane
    required property var window
    required property var review
    required property string worktree
    required property string path
    property string heading: "Working tree · " + worktree
    property string staleTitle: "The diff changed while you were reviewing"
    // The newest commit of a pull request; a worktree has none.
    property string newest: ""
    // A file of the worktree can be opened whole.
    property bool canOpen: true
    property var changeEvents: {
        const set = review.setOf(worktree)
        return [{ text: "Agent edits SyncQueue.cpp", enabled: !!set && !!set.review && !review.locked(worktree), run: () => window.flows.agentEdits() }]
    }
    property int activeHunk: -1
    property string draft: ""
    property string reselecting: ""
    readonly property var file: review.fileOf(worktree, path)
    readonly property var hunks: review.hunksOf(worktree, path)
    readonly property var fileNotes: review.notesOf(worktree).filter(n => n.path === path)
    // Also those of a file that left the diff, which has no place of its own any more.
    readonly property var staleNotes: stale.filter(n => n.path === path || !review.fileOf(worktree, n.path))
    readonly property var allNotes: review.notesOf(worktree)
    readonly property var stale: review.staleOf(worktree)
    readonly property var batch: review.outgoing[worktree] || null
    readonly property var target: review.targetOf(worktree)
    readonly property var receipt: review.lastSent(worktree)
    readonly property string languageId: ({ qml: "js", cpp: "cpp", h: "cpp", py: "py" })[path.split(".").pop()] || ""
    signal fileRequested(string path)
    signal openRequested()

    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    function reveal(note) { fileRequested(note.path); if (note.stale) reselecting = note.id }
    function openSend() { sendDialog.open() }
    onPathChanged: { activeHunk = -1; scroll.contentItem.contentY = 0 }
    onWorktreeChanged: { activeHunk = -1; draft = ""; reselecting = "" }
    onStaleChanged: if (reselecting && !stale.some(n => n.id === reselecting)) reselecting = ""
    spacing: 0

    // Lines changed while the user was reading: the notes ask before they are sent.
    FaifoBanner {
        objectName: "reviewStaleBanner"
        Layout.fillWidth: true
        Layout.margins: pane.px(12)
        visible: pane.stale.length > 0 && !pane.batch
        tone: FaifoTheme.BannerTone.Warning
        title: pane.staleTitle
        message: pane.stale.length === 1 ? "The lines of 1 note are different now. Select them again, or delete the note."
                                         : "The lines of " + pane.stale.length + " notes are different now. Select them again, or delete the notes."
        actionText: pane.stale.length && !pane.staleNotes.length ? "Show the note" : ""
        onActionTriggered: pane.fileRequested(pane.stale[0].path)
    }

    Basic.ScrollView {
        id: scroll
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        contentWidth: availableWidth
        // Without this an invisible bar takes the clicks on the last row.
        Basic.ScrollBar.horizontal.policy: Basic.ScrollBar.AlwaysOff

        Column {
            width: scroll.availableWidth

            Item {
                width: parent.width
                height: Math.max(pane.px(46), title.implicitHeight + pane.px(16))
                FlowText {
                    id: title
                    x: pane.px(20)
                    anchors.verticalCenter: parent.verticalCenter
                    width: counts.x - x - pane.px(8)
                    wrapMode: Text.NoWrap
                    elide: Text.ElideMiddle
                    text: pane.heading
                }
                Row {
                    id: counts
                    anchors.right: parent.right
                    anchors.rightMargin: pane.px(20)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: pane.px(8)
                    Text { text: "+" + (pane.file ? pane.file.added : 0); color: FaifoTheme.t.success; font.family: FaifoTheme.monoFontFamily; font.pixelSize: pane.px(14) }
                    Text { text: "−" + (pane.file ? pane.file.removed : 0); color: FaifoTheme.t.danger; font.family: FaifoTheme.monoFontFamily; font.pixelSize: pane.px(14) }
                }
            }

            Column {
                x: pane.px(16)
                width: Math.min(parent.width - 2 * x, pane.px(680))
                spacing: pane.px(8)
                bottomPadding: pane.staleNotes.length ? pane.px(12) : 0
                visible: pane.staleNotes.length > 0
                Repeater {
                    model: pane.staleNotes
                    ReviewNoteCard {
                        required property var modelData
                        width: parent.width
                        review: pane.review
                        note: modelData
                        reselecting: pane.reselecting === modelData.id
                        onReselectRequested: pane.reselecting = modelData.id
                        onReselectCanceled: pane.reselecting = ""
                    }
                }
            }

            Repeater {
                model: pane.hunks
                ReviewHunk {
                    required property var modelData
                    required property int index
                    width: scroll.availableWidth
                    review: pane.review
                    worktree: pane.worktree
                    path: pane.path
                    hunkIndex: index
                    hunk: modelData
                    language: pane.languageId
                    notes: pane.fileNotes.filter(n => n.hunk === index)
                    draft: pane.draft
                    reselecting: pane.reselecting
                    active: pane.activeHunk === index
                    onActivated: pane.activeHunk = index
                    onDraftEdited: text => pane.draft = text
                    onNoteAdded: pane.activeHunk = -1
                    onPicked: (first, last) => {
                        if (pane.review.reselect(pane.reselecting, pane.path, index, first, last))
                            pane.window.notify("The note is on its new lines")
                        pane.reselecting = ""
                        pane.activeHunk = -1
                    }
                }
            }

            Item {
                width: parent.width
                height: pane.px(48)
                Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
                Row {
                    x: pane.px(20)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: pane.px(8)
                    FaifoIcon { name: "check"; box: pane.px(12); color: FaifoTheme.t.textMuted; anchors.verticalCenter: parent.verticalCenter }
                    FlowText { text: "End of changes"; color: FaifoTheme.t.textMuted }
                }
                FaifoButton {
                    visible: pane.canOpen
                    anchors.right: parent.right
                    anchors.rightMargin: pane.px(12)
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Open full file"
                    iconName: "arrow-up-right"
                    variant: FaifoTheme.ButtonVariant.Ghost
                    onClicked: pane.openRequested()
                }
            }
        }
    }

    // What is waiting to be sent, and where to.
    Rectangle {
        objectName: "reviewBar"
        Layout.fillWidth: true
        implicitHeight: bar.implicitHeight + pane.px(20)
        color: FaifoTheme.t.panelBgSubtle
        Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }

        Flow {
            id: bar
            x: pane.px(16)
            y: pane.px(10)
            width: parent.width - 2 * x
            spacing: pane.px(8)
            FlowText {
                id: status
                objectName: "reviewStatus"
                // Beside the buttons while there is room, above them when there is not.
                width: Math.max(bar.width - buttons.width - bar.spacing, Math.min(bar.width, pane.px(260)))
                height: Math.max(implicitHeight, bar.width - buttons.width - bar.spacing >= pane.px(260) ? buttons.height : 0)
                verticalAlignment: Text.AlignVCenter
                color: pane.batch && pane.batch.status !== "sending" ? FaifoTheme.t.danger : FaifoTheme.t.textSecondary
                text: {
                    const count = pane.allNotes.length
                    const files = pane.review.fileCount(pane.worktree)
                    if (pane.batch && pane.batch.status === "sending") return "Sending " + count + (count === 1 ? " note…" : " notes…")
                    if (pane.batch && pane.batch.status === "failed") return "The notes were not sent. They are still here."
                    if (pane.batch) return "It is not known whether the notes arrived. Checking again never sends them twice."
                    if (count) return count + (count === 1 ? " note" : " notes") + " in " + files + (files === 1 ? " file" : " files")
                                      + (pane.target ? " · To @agent/" + pane.target.number : " · Choose who gets them")
                    if (pane.receipt) return pane.receipt.count + (pane.receipt.count === 1 ? " note" : " notes") + " sent to @agent/" + pane.receipt.target
                                             + (pane.receipt.queued ? " · It reads them after this turn" : "")
                    return "Select lines to write a note for the Agent."
                }
            }
            Row {
                id: buttons
                spacing: pane.px(8)
                FixtureMenu {
                    objectName: "reviewMockEvents"
                    compact: bar.width < pane.px(480)
                    events: pane.changeEvents.concat([
                        { text: "Next send fails", run: () => pane.review.nextOutcome = "offline" },
                        { text: "Next receipt is lost", run: () => pane.review.nextOutcome = "lost" }
                    ])
                }
                FaifoButton {
                    objectName: "reviewSendOpen"
                    visible: pane.allNotes.length > 0
                    enabled: !pane.batch || pane.batch.status !== "sending"
                    text: pane.batch && pane.batch.status !== "sending" ? "Review and retry" : "Preview and send"
                    iconName: "send"
                    variant: FaifoTheme.ButtonVariant.Primary
                    controlSize: FaifoTheme.ControlSize.Small
                    onClicked: sendDialog.open()
                }
                FaifoButton {
                    visible: !pane.allNotes.length && !!pane.receipt && pane.receipt.target !== pane.window.conversation.number
                    text: "Open @agent/" + (pane.receipt ? pane.receipt.target : "")
                    controlSize: FaifoTheme.ControlSize.Small
                    onClicked: pane.window.navigator.openAgent(pane.receipt.target)
                }
            }
        }
    }

    ReviewSendDialog {
        id: sendDialog
        review: pane.review
        worktree: pane.worktree
        newest: pane.newest
        onNoteRequested: note => { sendDialog.close(); pane.reveal(note) }
    }
}
