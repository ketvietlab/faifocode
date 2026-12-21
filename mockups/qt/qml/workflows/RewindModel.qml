// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data

// Going back to the files as they were before one of the agent's turns, in a worktree that only
// this conversation uses. Files the user changed since stay as they are. Fixture only: no file is
// read or written.
QtObject {
    id: model

    readonly property string conversation: Data.rewind.conversation
    readonly property string worktree: Data.rewind.worktree
    property var turns: []
    property bool busy: true
    // The worktree was cleaned up (WorktreeResourceModel). A new one for the branch has no points.
    property bool gone: false
    property int chosen: 0
    // Paths whose diffs are open in the preview.
    property string openPath: ""
    property bool failNext: false
    // null, or { status: done | failed | undone, turn, files, text }
    property var result: null
    property var beforeRewind: null
    // Files changed after the last rewind (WorkflowStore). Undoing it leaves those edits alone.
    property bool editedSince: false
    signal rewound(int turn)
    signal undone()

    Component.onCompleted: load("")

    function load(state) {
        turns = Data.rewind.turns
        busy = state === "" || state === "busy"
        chosen = 0; openPath = ""; failNext = false; result = null; beforeRewind = null; editedSince = false
        if (["preview", "failed", "done"].includes(state)) choose(13)
        if (state === "failed") { failNext = true; rewind() }
        if (state === "done") rewind()
    }
    function available(number) { return number === conversation }
    // Why a turn cannot be chosen, or "".
    function blocker(turn) {
        if (gone) return "The worktree was cleaned up."
        if (busy) return "@agent/" + conversation + " is still working. Wait for its turn to end, or stop it."
        const entry = turns.find(t => t.n === turn)
        if (!entry) return "Choose a turn."
        if (entry.expired) return "This point is older than 7 days and was removed."
        if (!effects(turn).some(f => f.action !== "keep")) return "No files changed since this point."
        return ""
    }
    function stopTurn() { busy = false }
    function choose(turn) {
        if (turns.some(t => t.n === turn && !t.expired)) { chosen = turn; openPath = ""; result = null }
    }
    // Every file the agent changed from this turn on, and what going back does to it. A file the
    // user changed since then is kept whole; the user's own files are listed so it is clear that
    // they stay.
    function effects(turn) {
        const files = ({})
        const order = []
        for (const t of turns.slice().reverse()) {
            if (t.n < turn || t.expired) continue
            for (const change of t.changes) {
                if (!files[change.path]) { files[change.path] = { path: change.path, first: change.kind, diffs: [] }; order.push(change.path) }
                files[change.path].diffs.push({ turn: t.n, diff: change.diff })
            }
        }
        const result = order.map(path => {
            const file = files[path]
            const mine = Data.rewind.userChanges.find(u => u.path === path && u.after >= turn)
            return { path: path, diffs: file.diffs, note: mine ? mine.note : "",
                     action: mine ? "keep" : file.first === "added" ? "delete" : file.first === "deleted" ? "recreate" : "restore" }
        })
        for (const mine of Data.rewind.userChanges)
            if (mine.untracked) result.push({ path: mine.path, diffs: [], note: mine.note, action: "keep" })
        return result
    }
    function changed(turn) { return effects(turn).filter(f => f.action !== "keep") }
    function kept(turn) { return effects(turn).filter(f => f.action === "keep") }
    // All files change or none do: a failure half way puts back the ones already written.
    function rewind() {
        if (!chosen || blocker(chosen)) return false
        const files = changed(chosen)
        if (failNext) {
            failNext = false
            result = { status: "failed", turn: chosen, files: files.map(f => ({ path: f.path, text: "Unchanged" })),
                       text: "The disk is full. FaifoCode stopped at " + files[files.length - 1].path + " and put back what it had written." }
            return false
        }
        beforeRewind = turns
        editedSince = false
        result = { status: "done", turn: chosen, text: "",
            files: files.map(f => ({ path: f.path, text: ({ restore: "Restored", "delete": "Removed", recreate: "Brought back" })[f.action] })) }
        turns = turns.filter(t => t.n < chosen)
        rewound(chosen)
        return true
    }
    function undo() {
        if (!beforeRewind || gone) return false
        turns = beforeRewind
        beforeRewind = null
        result = { status: "undone", turn: chosen, files: [], text: "The files are back as they were before the rewind."
                                                                      + (editedSince ? " What was edited since then stays." : "") }
        undone()
        return true
    }
}
