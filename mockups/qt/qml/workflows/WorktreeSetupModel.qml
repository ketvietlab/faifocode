// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data

// A new worktree is ready to read, edit and review at once. Preparing it with the repository's
// commands is a separate step that runs only when the user asks. It needs an approval of exactly
// these commands, scripts, folder and place; any change asks again. Fixture only: every run is
// simulated.
QtObject {
    id: model

    property var configs: ({})
    // What the user approved, by approvalKey(): { key, commands, … }.
    property var approvals: ({})
    // Setups of worktrees on their own machines, oldest first, and the one the dialog shows.
    property var runs: []
    property string shown: ""
    readonly property var run: runs.find(r => r.id === shown) || null
    // How many setups may run on one machine. The others wait, whichever team asked.
    readonly property int limit: 1
    // The worktree created last, until the user sets it up or closes the note about it.
    property var latest: null
    // The command that fails next, or "". A retry goes through.
    property string failCommand: ""
    property bool autoplay: true
    property Timer clock: Timer {
        interval: 900
        repeat: true
        running: model.autoplay && model.runs.some(r => r.status === "running")
        onTriggered: model.advance()
    }
    signal created(var worktree)

    Component.onCompleted: load("")

    function load(state) {
        runs = []; shown = ""; latest = null; failCommand = ""; approvals = ({})
        configs = JSON.parse(JSON.stringify(Data.setups))
        for (const repo of Object.keys(configs))
            if (configs[repo].approved) approve(repo, baseOf(repo))
        if (state === "created") create("cinder-trail", "feat/sync-badge", "develop")
        if (["running", "queued", "failed", "done"].includes(state)) {
            if (state === "queued") {
                create("cinder-trail", "docs/tile-guide", "develop")
                start("cinder-trail", "docs/tile-guide", "develop")
            }
            if (state === "failed") failCommand = configs["cinder-trail"].commands[1]
            create("cinder-trail", "feat/sync-badge", "develop")
            start("cinder-trail", "feat/sync-badge", "develop")
            for (let i = 0; i < ({ failed: 2, done: 2 })[state] || 0; ++i) advance()
        }
    }
    function baseOf(repo) { return Data.bases[repo][0] }
    function approvalKey(repo, label) { return label ? repo + " on " + label : repo }
    // The setup of a worktree: the repository's, or the one its base branch carries. With a label
    // it is a whole build on a Runner: the same setup, then the build and the tests.
    function setupFor(repo, base, label) {
        const own = configs[repo]
        if (!own) return null
        const setup = Object.assign({}, own, (Data.branchSetups[repo] || {})[base] || {})
        if (own.changedScripts) setup.scripts = Object.assign({}, setup.scripts, own.changedScripts)
        if (!label) return setup
        const build = Data.buildCommands[repo]
        return Object.assign(setup, { machine: "A Runner with " + label, commands: setup.commands.concat([build.build, build.test]) })
    }
    function keyOf(setup) { return JSON.stringify([setup.machine, setup.folder, setup.commands, setup.scripts]) }
    function currentKey(repo, base, label) {
        const setup = setupFor(repo, base, label)
        return setup ? keyOf(setup) : ""
    }
    function approvalOf(repo, label) { return approvals[approvalKey(repo, label)] || null }
    function isApproved(repo, base, label) {
        const old = approvalOf(repo, label)
        return !!old && old.key === currentKey(repo, base, label)
    }
    // `seen` is the key of what the user read. Anything newer is not approved with it.
    function approve(repo, base, label, seen) {
        const setup = setupFor(repo, base, label)
        if (!setup || setupError(setup) || !setup.commands.length || (seen !== undefined && seen !== keyOf(setup))) return false
        const next = Object.assign({}, approvals)
        next[approvalKey(repo, label)] = { key: keyOf(setup), commands: setup.commands.slice(), machine: setup.machine,
                                           folder: setup.folder, scripts: setup.scripts }
        approvals = next
        return true
    }
    // The commands beside the ones approved before: { kind: same | add | remove, text }.
    function changes(repo, base, label) {
        const setup = setupFor(repo, base, label)
        const old = approvalOf(repo, label) ? approvalOf(repo, label).commands : []
        if (!setup) return []
        const result = []
        const rest = old.slice()
        // A removed command stays next to the one that took its place.
        function dropRemoved() { while (rest.length && !setup.commands.includes(rest[0])) result.push({ kind: "remove", text: rest.shift() }) }
        for (const c of setup.commands) {
            dropRemoved()
            result.push({ kind: !old.length || old.includes(c) ? "same" : "add", text: c })
            if (rest.includes(c)) rest.splice(rest.indexOf(c), 1)
        }
        dropRemoved()
        return result
    }
    // What else differs from the approval, in words.
    function otherChanges(repo, base, label) {
        const setup = setupFor(repo, base, label)
        const old = approvalOf(repo, label)
        if (!setup || !old) return []
        const result = []
        if (old.machine !== setup.machine) result.push("Runs on " + setup.machine + " instead of " + old.machine)
        if (old.folder !== setup.folder) result.push("Runs in " + setup.folder + " instead of " + old.folder)
        for (const name of Object.keys(setup.scripts))
            if (old.scripts[name] && old.scripts[name] !== setup.scripts[name]) result.push(name + " has new content")
        return result
    }
    function edit(repo, values) {
        const next = Object.assign({}, configs)
        next[repo] = Object.assign({}, next[repo], values)
        configs = next
    }
    // Someone changes the content of a setup's script, on whichever branch it comes from.
    function changeScript(repo, base) {
        const name = Object.keys(setupFor(repo, base).scripts)[0]
        if (name) edit(repo, { changedScripts: { [name]: "77aa01b" } })
    }
    function editCommands(repo, text) { edit(repo, { commands: text.split("\n").map(l => l.trim()).filter(l => l !== "") }) }
    function setupError(setup) {
        const folder = setup.folder.trim()
        if (folder === "" || folder.startsWith("/") || folder.startsWith("~") || folder.split("/").includes(".."))
            return "Use a folder inside the worktree, such as . or tools."
        return ""
    }
    function branchError(name, taken) {
        if (!name.trim()) return "Name the branch."
        if (/\s|\.\.|[~^:?*\[\\]/.test(name) || name.startsWith("/") || name.endsWith("/")) return "A branch name has no spaces or special characters."
        if (taken.includes(name)) return "A worktree for this branch already exists."
        return ""
    }
    function folderFor(repo, branch) { return "/workspace/" + repo + "-" + branch.split("/").pop() }
    function machineOf(repo) { return configs[repo] ? configs[repo].machine : Data.mac }

    // Git makes the worktree. Nothing else runs and nothing waits for a setup.
    function create(repo, branch, base) {
        latest = { repo: repo, branch: branch, base: base, machine: machineOf(repo), path: folderFor(repo, branch) }
        created(latest)
    }
    function idOf(repo, branch) { return repo + "/" + branch }
    function start(repo, branch, base) {
        const setup = setupFor(repo, base)
        const id = idOf(repo, branch)
        if (!setup || !isApproved(repo, base) || setupError(setup)) return false
        if (runs.some(r => r.id === id && ["running", "waiting"].includes(r.status))) return false
        const steps = setup.commands.map(c => ({ title: c, command: c, status: "waiting", output: "" }))
        runs = runs.filter(r => r.id !== id).concat([{ id: id, repo: repo, branch: branch, base: base, machine: setup.machine,
            folder: setup.folder, path: folderFor(repo, branch), key: keyOf(setup), steps: steps, status: "waiting" }])
        shown = id
        if (latest && idOf(latest.repo, latest.branch) === id) latest = null
        startWaiting()
        return true
    }
    // Starts the oldest waiting setup of each machine that has room.
    function startWaiting() {
        for (const r of runs) {
            if (r.status !== "waiting" || runs.filter(o => o.machine === r.machine && o.status === "running").length >= limit) continue
            patch(r.id, { status: "running", steps: r.steps.map((s, i) => i === r.steps.findIndex(x => x.status !== "done")
                                                                          ? Object.assign({}, s, { status: "running", output: "" }) : s) })
        }
    }
    function patch(id, values) { runs = runs.map(r => r.id === id ? Object.assign({}, r, values) : r) }
    // What a waiting setup waits for.
    function holderOf(r) { return runs.find(o => o.machine === r.machine && o.status === "running") || null }
    function advance() {
        for (const r of runs.filter(x => x.status === "running")) {
            const index = r.steps.findIndex(s => s.status === "running")
            const failed = r.steps[index].command === failCommand
            if (failed) failCommand = ""
            const steps = r.steps.map((s, i) => i === index ? Object.assign({}, s, failed ? { status: "failed", output: Data.setupFailure }
                    : { status: "done", output: Data.setupOutput[s.command] || "Finished" })
                : i === index + 1 && !failed ? Object.assign({}, s, { status: "running" }) : s)
            patch(r.id, { steps: steps, status: failed ? "failed" : index + 1 < steps.length ? "running" : "done" })
        }
        startWaiting()
    }
    // Starts again at the command that failed; what already passed is not repeated.
    function canRetry(r) { return !!r && r.status === "failed" && isApproved(r.repo, r.base) && currentKey(r.repo, r.base) === r.key }
    function retry() {
        if (!canRetry(run)) return false
        patch(run.id, { status: "waiting" })
        startWaiting()
        return true
    }
    // Keeps the worktree and leaves the remaining commands out.
    function skipRest() {
        if (!run || !["failed", "waiting"].includes(run.status)) return false
        patch(run.id, { status: "skipped", steps: run.steps.map(s => s.status === "waiting" ? Object.assign({}, s, { status: "skipped" }) : s) })
        return true
    }
    // Forgets a setup that ended, or one whose worktree is gone.
    function forget(id) {
        runs = runs.filter(r => r.id !== id)
        if (shown === id) shown = ""
        if (latest && idOf(latest.repo, latest.branch) === id) latest = null
    }
    function reset() { forget(shown) }
}
