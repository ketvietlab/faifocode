// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo
import "DiffLines.js" as Lines

// One hunk whose lines can be selected: click, drag or Shift-click, or with the arrow keys.
// The note editor and the notes sit under it. Code scrolls sideways; it never wraps.
Column {
    id: root
    required property var review
    required property string worktree
    required property string path
    required property int hunkIndex
    required property var hunk
    property var notes: []
    property string language
    // The text being written. The pane keeps it while the user picks other lines.
    property string draft
    // The note that waits for new lines, or "".
    property string reselecting
    property bool active: false
    property int anchor: -1
    property int cursor: -1
    readonly property int first: Math.min(anchor, cursor)
    readonly property int last: Math.max(anchor, cursor)
    readonly property bool selected: anchor >= 0 && active
    readonly property string label: selected ? Lines.label(hunk.lines, first, last) : ""
    property bool composing: false
    readonly property bool locked: review.locked(worktree)
    signal activated()
    signal draftEdited(string text)
    signal noteAdded()
    signal picked(int first, int last)

    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    function clear() { anchor = -1; cursor = -1; composing = false }
    function select(from, to) {
        if (locked)
            return
        activated()
        anchor = from
        cursor = to
    }
    function compose() {
        if (!selected || reselecting)
            return
        composing = true
        editor.text = draft
        editor.focusInput()
    }
    onActiveChanged: if (!active) clear()
    onHunkChanged: clear()
    onLockedChanged: if (locked) clear()

    FontMetrics {
        id: metrics
        font.family: FaifoTheme.monoFontFamily
        font.pixelSize: diff.recipe.fontPixels
    }

    Flickable {
        id: flick
        width: parent.width
        height: diff.implicitHeight
        contentWidth: diff.width
        contentHeight: height
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        Basic.ScrollBar.horizontal: Basic.ScrollBar { policy: Basic.ScrollBar.AsNeeded }

        FaifoDiffView {
            id: diff
            readonly property real codeWidth: {
                let widest = 0
                for (const line of root.hunk.lines)
                    widest = Math.max(widest, metrics.advanceWidth(line.text))
                return Math.ceil(widest) + recipe.numberWidth + recipe.signWidth + recipe.codeGap + recipe.paddingEnd
            }
            width: Math.max(flick.width, codeWidth)
            language: root.language
            lines: [{ kind: "hunk", number: 0, text: root.hunk.header }].concat(root.hunk.lines)
        }

        // Notes already on these lines, and the selection, over the kit's tints.
        Repeater {
            model: root.notes.filter(n => !n.stale)
            Rectangle {
                required property var modelData
                y: lines.y + modelData.first * lines.lineHeight
                width: root.px(3)
                height: (modelData.last - modelData.first + 1) * lines.lineHeight
                color: FaifoTheme.t.accentText
            }
        }
        Rectangle {
            visible: root.selected
            y: lines.y + root.first * lines.lineHeight
            width: diff.width
            height: (root.last - root.first + 1) * lines.lineHeight
            color: Qt.alpha(FaifoTheme.t.accentText, 0.16)
            border.width: 1
            border.color: FaifoTheme.t.accentText
        }
        Rectangle {
            visible: lines.activeFocus && !root.selected
            y: lines.y
            width: diff.width
            height: lines.height
            color: "transparent"
            border.width: 2
            border.color: FaifoTheme.t.focusBorder
        }

        MouseArea {
            id: lines
            objectName: "reviewLines" + root.hunkIndex
            readonly property real lineHeight: diff.recipe.lineHeight
            readonly property int count: root.hunk.lines.length
            y: diff.implicitHeight - height - diff.recipe.paddingBlock
            width: diff.width
            height: count * lineHeight
            enabled: !root.locked
            preventStealing: true
            activeFocusOnTab: true
            cursorShape: Qt.PointingHandCursor
            Accessible.role: Accessible.List
            Accessible.name: "Lines of " + root.path + ", " + (root.hunk.title || "hunk " + (root.hunkIndex + 1))
            Accessible.description: root.selected ? "Selected " + root.label
                                                  : "Arrow keys select a line, Shift extends, Return writes a note"
            function lineAt(y) { return Math.max(0, Math.min(count - 1, Math.floor(y / lineHeight))) }
            onPressed: mouse => {
                forceActiveFocus()
                const line = lineAt(mouse.y)
                const extend = mouse.modifiers & Qt.ShiftModifier && root.selected
                root.select(extend ? root.anchor : line, line)
            }
            onPositionChanged: mouse => { if (pressed) root.cursor = lineAt(mouse.y) }
            onReleased: root.compose()
            Keys.onPressed: event => {
                const step = event.key === Qt.Key_Down ? 1 : event.key === Qt.Key_Up ? -1 : 0
                if (step) {
                    const next = root.selected ? Math.max(0, Math.min(count - 1, root.cursor + step)) : step > 0 ? 0 : count - 1
                    root.select(event.modifiers & Qt.ShiftModifier && root.selected ? root.anchor : next, next)
                } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    if (root.reselecting && root.selected)
                        root.picked(root.first, root.last)
                    else
                        root.compose()
                } else if (event.key === Qt.Key_Escape && root.selected) {
                    root.clear()
                } else {
                    return
                }
                event.accepted = true
            }
        }
    }

    // The whole hunk in one step.
    Item {
        width: parent.width
        height: wholeHunk.implicitHeight + root.px(8)
        visible: !root.selected && !root.locked
        FaifoButton {
            id: wholeHunk
            objectName: "reviewWholeHunk" + root.hunkIndex
            x: root.px(8)
            y: root.px(4)
            text: root.reselecting ? "Use this whole hunk" : "Note on this hunk"
            iconName: "plus"
            variant: FaifoTheme.ButtonVariant.Ghost
            controlSize: FaifoTheme.ControlSize.Small
            onClicked: {
                root.select(0, root.hunk.lines.length - 1)
                if (root.reselecting)
                    root.picked(root.first, root.last)
                else
                    root.compose()
            }
        }
    }

    Item {
        width: parent.width
        height: below.implicitHeight + (below.implicitHeight > 0 ? root.px(20) : 0)
        Column {
            id: below
            x: root.px(16)
            y: root.px(10)
            width: Math.min(parent.width - 2 * x, root.px(680))
            spacing: root.px(8)

            Row {
                visible: root.selected && root.reselecting !== ""
                spacing: root.px(8)
                FaifoButton {
                    objectName: "reviewUseLines"
                    text: "Use " + root.label
                    variant: FaifoTheme.ButtonVariant.Primary
                    controlSize: FaifoTheme.ControlSize.Small
                    onClicked: root.picked(root.first, root.last)
                }
                FaifoButton { text: "Clear"; variant: FaifoTheme.ButtonVariant.Ghost; controlSize: FaifoTheme.ControlSize.Small; onClicked: root.clear() }
            }
            ReviewNoteEditor {
                id: editor
                visible: root.selected && root.composing && root.reselecting === ""
                width: parent.width
                label: root.label
                onTextChanged: if (visible) root.draftEdited(text)
                onAccepted: text => {
                    if (root.review.addNote(root.worktree, root.path, root.hunkIndex, root.first, root.last, text)) {
                        root.draftEdited("")
                        root.clear()
                        root.noteAdded()
                    }
                }
                onCanceled: { root.draftEdited(""); root.clear(); lines.forceActiveFocus() }
            }
            Repeater {
                model: root.notes.filter(n => !n.stale)
                ReviewNoteCard {
                    required property var modelData
                    width: below.width
                    review: root.review
                    note: modelData
                }
            }
        }
    }
}
