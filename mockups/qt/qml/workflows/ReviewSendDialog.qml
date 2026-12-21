// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo

// What the conversation will receive, before it does. It closes once the batch has arrived.
FaifoDialog {
    id: dialog
    objectName: "reviewSendDialog"
    required property var review
    required property string worktree
    // The newest commit of the pull request, when the notes are on one.
    property string newest: ""
    readonly property var set: review.setOf(worktree)
    readonly property var notes: review.notesOf(worktree)
    readonly property var batch: review.outgoing[worktree] || null
    readonly property var target: review.targetOf(worktree)
    readonly property bool sending: !!batch && batch.status === "sending"
    readonly property string blocker: review.blocker(worktree)
    signal noteRequested(var note)
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }

    title: notes.length === 1 ? "Send 1 note" : "Send " + notes.length + " notes"
    width: parent ? Math.min(px(640), parent.width - 2 * recipe.margin) : px(640)
    onNotesChanged: if (visible && !notes.length) accept()

    Basic.ScrollView {
        id: body
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredHeight: content.implicitHeight
        contentWidth: availableWidth
        // Without this an invisible bar takes the clicks on the last row.
        Basic.ScrollBar.horizontal.policy: Basic.ScrollBar.AlwaysOff
        clip: true

        Column {
            id: content
            width: body.availableWidth
            spacing: dialog.px(14)

            FaifoBanner {
                objectName: "reviewSendFailed"
                width: parent.width
                visible: !!dialog.batch && !dialog.sending
                tone: dialog.batch && dialog.batch.status === "failed" ? FaifoTheme.BannerTone.Danger : FaifoTheme.BannerTone.Warning
                title: dialog.batch && dialog.batch.status === "failed" ? "The notes were not sent" : "No receipt came back"
                message: dialog.batch && dialog.batch.status === "failed"
                         ? "FaifoEngine could not be reached. Your notes are kept. You can still change them."
                         : "The notes may have arrived. They stay as sent until that is known. Trying again does not send them twice."
            }
            FaifoFieldRow {
                width: parent.width
                stacked: true
                label: "To"
                help: dialog.target && dialog.target.busy ? "It is working now. It reads the notes after this turn." : ""
                FaifoSelect {
                    objectName: "reviewTarget"
                    width: parent.width
                    enabled: !dialog.review.locked(dialog.worktree)
                    Accessible.name: "Conversation that gets the notes"
                    model: dialog.set ? dialog.set.targets.map(t => "@agent/" + t.number + " · " + t.title + " · " + t.role) : []
                    currentIndex: dialog.set ? dialog.set.targets.findIndex(t => t.number === dialog.set.target) : 0
                    onActivated: index => dialog.review.setTarget(dialog.worktree, dialog.set.targets[index].number)
                }
            }
            FaifoFieldRow {
                width: parent.width
                visible: !!dialog.set && !!dialog.set.slug
                stacked: true
                label: "About"
                help: dialog.set && dialog.newest && dialog.newest !== dialog.set.version ? dialog.newest + " is newer. These notes are about the commit you read." : ""
                FlowText { objectName: "reviewReference"; width: parent.width; color: FaifoTheme.t.textMain; wrapMode: Text.Wrap; text: dialog.review.reference(dialog.worktree) }
            }
            FlowText {
                objectName: "reviewIndependent"
                width: parent.width
                visible: !!dialog.set && !!dialog.set.review
                text: dialog.set && dialog.set.review ? "The team review of " + dialog.set.review.task + " with @agent/" + dialog.set.review.reviewer
                      + " goes on by itself. These notes do not approve, reject or close it." : ""
            }

            Repeater {
                model: dialog.notes
                Rectangle {
                    id: row
                    required property var modelData
                    width: content.width
                    implicitHeight: rowColumn.implicitHeight + dialog.px(20)
                    radius: dialog.px(6)
                    color: FaifoTheme.t.panelBgSubtle
                    border.color: modelData.stale ? FaifoTheme.t.warning : FaifoTheme.t.panelBorder
                    Column {
                        id: rowColumn
                        x: dialog.px(12)
                        y: dialog.px(10)
                        width: parent.width - 2 * x
                        spacing: dialog.px(6)
                        FlowText {
                            width: parent.width
                            size: 12
                            wrapMode: Text.WrapAnywhere
                            text: row.modelData.path + " · " + (row.modelData.stale ? "lines changed" : row.modelData.label)
                        }
                        Item {
                            width: parent.width
                            implicitHeight: excerpt.implicitHeight
                            clip: true
                            FaifoDiffView {
                                id: excerpt
                                width: parent.width
                                lines: row.modelData.excerpt.map(l => ({ kind: l.kind, number: 0, text: l.text }))
                            }
                        }
                        FlowText { width: parent.width; color: FaifoTheme.t.textMain; text: row.modelData.text }
                        FaifoButton {
                            visible: !dialog.review.locked(dialog.worktree)
                            text: row.modelData.stale ? "Select lines again" : "Show in the diff"
                            variant: FaifoTheme.ButtonVariant.Ghost
                            controlSize: FaifoTheme.ControlSize.Small
                            onClicked: dialog.noteRequested(row.modelData)
                        }
                    }
                }
            }
        }
    }
    FlowText {
        objectName: "reviewBlocker"
        Layout.fillWidth: true
        Layout.topMargin: dialog.px(12)
        visible: dialog.blocker !== "" && !dialog.sending
        color: FaifoTheme.t.warning
        text: dialog.blocker
    }

    actions: [
        FaifoButton { text: dialog.sending ? "Hide" : "Keep as drafts"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: dialog.reject() },
        FaifoButton {
            objectName: "reviewSend"
            text: dialog.sending ? "Sending…" : !dialog.batch ? "Send" : dialog.batch.status === "failed" ? "Try again" : "Check and finish"
            iconName: "send"
            variant: FaifoTheme.ButtonVariant.Primary
            enabled: dialog.blocker === ""
            onClicked: dialog.review.send(dialog.worktree)
        }
    ]
}
