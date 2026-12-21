// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data

// Worktrees of every repository: what they take, what still uses them, and which can go. Cleanup
// checks each worktree again when it runs, because the preview may be old by then. Fixture only.
QtObject {
    id: model

    property var worktrees: []
    property var selected: ({})
    property string repo: ""
    property string machine: ""
    // "" shows all, "clean" those that can go, "kept" those that stay.
    property string show: ""
    // Machines out of reach, as the attention inbox knows them (WorkflowStore).
    property var offline: ({})
    // Why a folder is needed by something that runs, by branchKey() (WorkflowStore).
    property var inUse: ({})
    // Removed worktrees, by id and by branchKey(): nothing can take files from them any more.
    property var gone: ({})
    property int serial: 0
    signal removed(var worktree)
    property var preview: null
    property var results: []
    property var changedSince: ({})
    property var failures: ({})

    readonly property var rows: worktrees.filter(w => (!repo || w.repo === repo) && (!machine || w.machine === machine)
        && (!show || (show === "clean") === (reasonFor(w) === ""))).sort((a, b) => b.gb - a.gb)
    readonly property var chosen: worktrees.filter(w => selected[w.id] && reasonFor(w) === "")
    readonly property real chosenGb: total(chosen)
    readonly property real totalGb: total(worktrees)
    readonly property real cleanGb: total(worktrees.filter(w => reasonFor(w) === ""))

    Component.onCompleted: load("")

    function load(state) {
        worktrees = Data.worktrees.map(w => Object.assign({}, w))
        selected = ({}); repo = ""; machine = ""; show = ""; preview = null; results = []; serial = 0; gone = ({})
        changedSince = Object.assign({}, Data.changedSincePreview)
        failures = Object.assign({}, Data.cleanupFailures)
        if (["selected", "preview", "results"].includes(state)) selectAll()
        if (["preview", "results"].includes(state)) openPreview()
        if (state === "results") clean()
    }
    function total(list) { return Math.round(list.reduce((sum, w) => sum + w.gb, 0) * 10) / 10 }
    function branchKey(repo, branch) { return repo + "/" + branch }
    function find(repo, branch) { return worktrees.find(w => w.repo === repo && w.branch === branch) || null }
    // Why a worktree stays, or "" when it can go. The first reason that holds is the one to fix.
    function reasonFor(w) {
        if (offline[w.machine]) return w.machine + " is offline. Its state is from " + offline[w.machine] + "."
        if (w.main) return "The repository's main folder"
        if (w.busy) return "@agent/" + w.agent + " is working here"
        const user = inUse[branchKey(w.repo, w.branch)]
        if (user) return user
        if (w.uncommitted) return w.uncommitted === 1 ? "1 file is not committed" : w.uncommitted + " files are not committed"
        if (w.unpushed) return w.unpushed === 1 ? "1 commit is only here" : w.unpushed + " commits are only here"
        if (w.request && w.requestState === "Open") return "#" + w.request + " is still open"
        return ""
    }
    function whyClean(w) {
        return w.request ? "#" + w.request + " is " + w.requestState.toLowerCase() + " and everything is pushed" : "Nothing here differs from its base branch"
    }
    function toggle(id) {
        const w = worktrees.find(x => x.id === id)
        if (!w || reasonFor(w) !== "") return false
        const next = Object.assign({}, selected)
        if (next[id]) delete next[id]
        else next[id] = true
        selected = next
        return true
    }
    function selectAll() {
        const next = Object.assign({}, selected)
        for (const w of rows) if (reasonFor(w) === "") next[w.id] = true
        selected = next
    }
    function clearSelection() { selected = ({}) }
    function patch(id, values) { worktrees = worktrees.map(w => w.id === id ? Object.assign({}, w, values) : w) }
    // An id is never used twice: what belonged to a removed worktree must not find the next one.
    function add(entry) {
        if (find(entry.repo, entry.branch)) return
        const left = Object.assign({}, gone)
        delete left[branchKey(entry.repo, entry.branch)]
        gone = left
        // `fresh` holds until something changes in it: until then it has no diff.
        worktrees = worktrees.concat([Object.assign({ id: "w-new-" + (++serial), gb: 1.6, days: 0, active: "Now",
                                                      agent: entry.conversation || "", unpushed: 0, fresh: true }, entry)])
    }
    // A merge says nothing about the agent: a worktree with a running turn still stays.
    function setRequest(number, state) { worktrees = worktrees.map(w => w.request === number ? Object.assign({}, w, { requestState: state }) : w) }

    function openPreview() {
        if (!chosen.length) return false
        results = []
        preview = { items: chosen.map(w => Object.assign({}, w)), gb: chosenGb }
        return true
    }
    function closePreview() { preview = null; results = [] }
    function check(id) {
        const found = changedSince[id]
        if (found) {
            const next = Object.assign({}, changedSince)
            delete next[id]
            changedSince = next
            patch(id, found)
        }
        const w = worktrees.find(x => x.id === id)
        const reason = w ? reasonFor(w) : "It is already gone"
        if (reason) return { status: "kept", text: reason }
        if (failures[id]) {
            const text = failures[id]
            const next = Object.assign({}, failures)
            delete next[id]
            failures = next
            return { status: "failed", text: text }
        }
        worktrees = worktrees.filter(x => x.id !== id)
        gone = Object.assign({}, gone, { [id]: true, [branchKey(w.repo, w.branch)]: true })
        removed(w)
        return { status: "removed", text: "Removed. The branch stays." }
    }
    function clean() {
        if (!preview || results.length) return false
        results = preview.items.map(w => Object.assign({ id: w.id, branch: w.branch, repo: w.repo, gb: w.gb }, check(w.id)))
        selected = ({})
        return true
    }
    function retry(id) {
        if (!results.some(r => r.id === id && r.status === "failed")) return false
        results = results.map(r => r.id === id ? Object.assign({}, r, check(id)) : r)
        return true
    }
    readonly property real freedGb: total(results.filter(r => r.status === "removed"))
}
