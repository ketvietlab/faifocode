// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data

// Preparing a new worktree with a repository's own commands. The commands run only after the
// user approved exactly these commands, scripts, folder and machine. Any change asks again.
// Fixture only: every run is simulated.
QtObject {
    id: model

    property var configs: ({})
    // What the user approved, by repository: { key, commands }. Null until the first approval.
    property var approvals: ({})
    property var run: null
    // The command that fails next, or "". A retry goes through.
    property string failCommand: ""
    property bool autoplay: true
    property Timer clock: Timer {
        interval: 900
        repeat: true
        running: model.autoplay && !!model.run && model.run.status === "running"
        onTriggered: model.advance()
    }
    signal created(var worktree)

    Component.onCompleted: load("")

    function load(state) {
        run = null
        failCommand = ""
        approvals = ({})
        configs = JSON.parse(JSON.stringify(Data.setups))
        for (const repo of Object.keys(configs))
            if (configs[repo].approved) approve(repo, baseOf(repo))
        if (["running", "failed", "done"].includes(state)) {
            if (state === "failed") failCommand = configs["cinder-trail"].commands[1]
            start("cinder-trail", "feat/sync-badge", "develop", true)
            for (let i = 0; i < (state === "running" ? 1 : 4); ++i) advance()
        }
    }
    function baseOf(repo) { return Data.bases[repo][0] }
    // The setup a new worktree gets: the repository's, or the one its base branch carries.
    function setupFor(repo, base) {
        const own = configs[repo]
        return own ? Object.assign({}, own, (Data.branchSetups[repo] || {})[base] || {}) : null
    }
    function keyOf(setup) { return JSON.stringify([setup.machine, setup.folder, setup.commands, setup.scripts]) }
    function isApproved(repo, base) {
        const setup = setupFor(repo, base)
        return !!setup && !!approvals[repo] && approvals[repo].key === keyOf(setup)
    }
    function approve(repo, base) {
        const setup = setupFor(repo, base)
        if (!setup || setupError(setup) || !setup.commands.length) return false
        const next = Object.assign({}, approvals)
        next[repo] = { key: keyOf(setup), commands: setup.commands.slice(), machine: setup.machine, folder: setup.folder, scripts: setup.scripts }
        approvals = next
        return true
    }
    // The commands beside the ones approved before: { kind: same | add | remove, text }.
    function changes(repo, base) {
        const setup = setupFor(repo, base)
        const old = approvals[repo] ? approvals[repo].commands : []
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
    function otherChanges(repo, base) {
        const setup = setupFor(repo, base)
        const old = approvals[repo]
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

    // Starts the worktree. With `withSetup` it needs a valid approval, or nothing starts.
    function start(repo, branch, base, withSetup) {
        const setup = setupFor(repo, base)
        if (!setup || (run && run.status === "running") || (withSetup && (!isApproved(repo, base) || setupError(setup)))) return false
        const steps = [{ title: "Create the worktree", command: "", status: "running", output: "" }]
        if (withSetup)
            for (const command of setup.commands)
                steps.push({ title: command, command: command, status: "waiting", output: "" })
        run = { repo: repo, branch: branch, base: base, machine: setup.machine, folder: setup.folder, path: folderFor(repo, branch),
                key: withSetup ? keyOf(setup) : "", steps: steps, status: "running", ready: false }
        return true
    }
    function setStep(index, values, status) {
        const steps = run.steps.map((s, i) => i === index ? Object.assign({}, s, values) : s)
        run = Object.assign({}, run, { steps: steps, status: status || run.status })
    }
    function advance() {
        if (!run || run.status !== "running") return
        const index = run.steps.findIndex(s => s.status === "running")
        const step = run.steps[index]
        if (step.command && step.command === failCommand) {
            failCommand = ""
            setStep(index, { status: "failed", output: Data.setupFailure }, "failed")
            return
        }
        setStep(index, { status: "done", output: step.command ? Data.setupOutput[step.command] || "Finished" : run.path })
        if (index === 0) {
            run = Object.assign({}, run, { ready: true })
            created({ repo: run.repo, branch: run.branch, machine: run.machine, path: run.path })
        }
        if (index + 1 < run.steps.length) setStep(index + 1, { status: "running" })
        else run = Object.assign({}, run, { status: "done" })
    }
    // Starts again at the command that failed; what already passed is not repeated.
    function retry() {
        if (!run || run.status !== "failed") return false
        if (!isApproved(run.repo, run.base) || keyOf(setupFor(run.repo, run.base)) !== run.key) return false
        setStep(run.steps.findIndex(s => s.status === "failed"), { status: "running", output: "" }, "running")
        return true
    }
    // Keeps the worktree and leaves the remaining commands out.
    function skipRest() {
        if (!run || run.status !== "failed") return false
        run = Object.assign({}, run, { status: "skipped",
            steps: run.steps.map(s => s.status === "waiting" ? Object.assign({}, s, { status: "skipped" }) : s) })
        return true
    }
    function reset() { run = null }
}
