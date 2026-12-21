// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// One note of the user on the diff. A note whose lines changed shows the lines it was written
// on and asks for new ones.
Item {
    id: card
    required property var review
    required property var note
    property bool reselecting: false
    property bool editing: false
    readonly property bool locked: review.locked(note.worktree)
    signal reselectRequested()
    signal reselectCanceled()
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }

    objectName: "reviewNote" + note.id
    implicitHeight: editing ? editor.implicitHeight : frame.implicitHeight

    ReviewNoteEditor {
        id: editor
        visible: card.editing
        width: parent.width
        label: card.note.label
        actionText: "Save"
        onAccepted: text => { card.review.editNote(card.note.id, text); card.editing = false }
        onCanceled: card.editing = false
    }

    Rectangle {
        id: frame
        visible: !card.editing
        width: parent.width
        implicitHeight: column.implicitHeight + card.px(18)
        radius: card.px(6)
        color: FaifoTheme.t.panelBg
        border.color: card.note.stale ? FaifoTheme.t.warning : FaifoTheme.t.panelBorder

        Column {
            id: column
            x: card.px(12)
            y: card.px(8)
            width: parent.width - 2 * x
            spacing: card.px(4)

            Item {
                width: parent.width
                implicitHeight: Math.max(place.implicitHeight, tools.implicitHeight)
                FlowText {
                    id: place
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - tools.width - card.px(8)
                    size: 12
                    color: FaifoTheme.t.textMuted
                    text: "Your note · " + (!card.note.stale ? card.note.label : !card.review.fileOf(card.note.worktree, card.note.path) ? card.note.path + " is not in the diff now"
                                               : "lines changed" + (card.note.commit ? " since " + card.note.commit : ""))
                          + (card.note.moved && !card.note.stale ? " · moved with its lines" : "")
                }
                Row {
                    id: tools
                    anchors.right: parent.right
                    visible: !card.locked
                    FaifoIconButton {
                        objectName: "reviewNoteEdit" + card.note.id
                        controlSize: FaifoTheme.ControlSize.Small
                        iconName: "edit"
                        text: "Edit note"
                        onClicked: { editor.text = card.note.text; card.editing = true; editor.focusInput() }
                    }
                    FaifoIconButton {
                        objectName: "reviewNoteRemove" + card.note.id
                        controlSize: FaifoTheme.ControlSize.Small
                        iconName: "trash"
                        text: "Delete note"
                        onClicked: card.review.removeNote(card.note.id)
                    }
                }
            }
            FlowText { width: parent.width; color: FaifoTheme.t.textMain; text: card.note.text }

            // The lines it was written on, while they are not in the diff any more.
            Item {
                visible: card.note.stale
                width: parent.width
                implicitHeight: old.implicitHeight + card.px(8)
                clip: true
                FaifoDiffView {
                    id: old
                    y: card.px(4)
                    width: parent.width
                    lines: card.note.stale ? card.note.excerpt.map(l => ({ kind: l.kind, number: 0, text: l.text })) : []
                }
            }
            Row {
                visible: card.note.stale && !card.locked
                spacing: card.px(8)
                FaifoButton {
                    objectName: "reviewNoteReselect" + card.note.id
                    text: card.reselecting ? "Cancel" : "Select lines again"
                    variant: card.reselecting ? FaifoTheme.ButtonVariant.Ghost : FaifoTheme.ButtonVariant.Secondary
                    controlSize: FaifoTheme.ControlSize.Small
                    onClicked: card.reselecting ? card.reselectCanceled() : card.reselectRequested()
                }
                FlowText {
                    visible: card.reselecting
                    anchors.verticalCenter: parent.verticalCenter
                    size: 12
                    text: "Now select lines below."
                }
            }
        }
    }
}
