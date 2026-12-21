// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data

// Builds on the Runners that every team shares. One build is one job: it waits for a Runner with
// its label, takes a snapshot of the worktree, checks for files from an earlier run, sets up when
// they do not fit, builds and tests. It never moves to the user's computer by itself. Which team
// gets a free Runner first is not promised anywhere. Fixture only: every step is simulated.
QtObject {
    id: model

    // The commands and their approvals (WorktreeSetupModel).
    property var setup: null
    property var runners: []
    property var builds: []
    // Set-up folders left on a Runner, by cacheKey(): what they were set up with.
    property var caches: ({})
    // How often the files of a worktree changed, by worktree id.
    property var revisions: ({})
    property var dismissed: ({})
    // The build a conversation shows instead of its last one, by chatKey().
    property var shown: ({})
    // Worktrees that were removed, by id (WorktreeResourceModel).
    property var gone: ({})
    // The step that fails next: "", setup, build or test.
    property string failNext: ""
    property int serial: 0
    property int snapshots: 0
    // A loaded state stands still until the user starts something or plays an event.
    property bool playing: false
    property bool autoplay: true
    property Timer clock: Timer {
        interval: 900
        repeat: true
        running: model.autoplay && model.playing && model.builds.some(b => b.status === "running")
        onTriggered: model.advance()
    }
    signal failedNow(var build)

    readonly property var waiting: builds.filter(b => b.status === "waiting")
    // Failures the user may have to look at. A newer build of the same worktree for the same label
    // takes a failure's place; one for another label says nothing about it.
    readonly property var failed: builds.filter(b => ["failed", "lost"].includes(b.status) && !dismissed[b.id] && isLast(b))

    Component.onCompleted: load("")

    function load(state) {
        runners = Data.runners.map(r => Object.assign({}, r))
        builds = []; caches = ({}); revisions = ({}); dismissed = ({}); shown = ({}); failNext = ""; serial = 0; snapshots = 0; playing = false
        if (!setup) return
        if (!setup.configs["cinder-trail"]) setup.load("")
        // Another team's build, which its own user approved, holds the only free Runner.
        add(Data.otherBuild, "linux-x64", null)
        for (let i = 0; i < 3; ++i) advance()
        if (!state) return
        const label = state === "unavailable" ? "windows-x64" : "linux-x64"
        setup.approve(Data.storyBuild.repo, Data.storyBuild.base, label)
        start(Data.storyBuild, label)
        if (["waiting", "unavailable"].includes(state)) return
        finish()
        if (state === "running") { while (stepOf(latestStory(), "setup").status !== "running") advance(); return }
        if (state === "failed" || state === "labels") failNext = "setup"
        finish(true)
        if (state === "failed") return
        if (state === "labels") {
            setup.approve(Data.storyBuild.repo, Data.storyBuild.base, "windows-x64")
            start(Data.storyBuild, "windows-x64")
            return
        }
        if (state === "moved") { setOnline("runner-linux-1", false); setOnline("runner-linux-2", true) }
        start(Data.storyBuild, label)
        finish(true)
    }
    function latestStory() { return latestFor(Data.storyBuild.repo, Data.storyBuild.conversation) }
    // Plays until the other team's build ended, or every build did.
    function finish(all) {
        for (let i = 0; i < 20 && builds.some(b => b.status === "running" && (all || b.team === Data.otherBuild.team)); ++i) advance()
    }

    function of(id) { return builds.find(b => b.id === id) || null }
    function latestFor(repo, conversation) {
        const mine = builds.filter(b => b.repo === repo && b.conversation === conversation)
        return mine.length ? mine[mine.length - 1] : null
    }
    function isLast(build) {
        return !builds.slice(builds.indexOf(build) + 1).some(b => chatKey(b) === chatKey(build) && b.branch === build.branch && b.label === build.label)
    }
    function chatKey(build) { return build.repo + "/" + build.conversation }
    // Opens a build in its conversation, until the conversation starts another one.
    function show(id) {
        const b = of(id)
        if (b) shown = Object.assign({}, shown, { [chatKey(b)]: id })
    }
    // What a conversation shows: the build it opened, or the last one of the worktree it is in.
    function shownFor(repo, conversation, branch) {
        const mine = builds.filter(b => b.repo === repo && b.conversation === conversation)
        return mine.find(b => b.id === shown[repo + "/" + conversation]) || mine.filter(b => b.branch === branch).pop() || null
    }
    // Its other builds, the last one for each worktree and label.
    function othersFor(repo, conversation, id) {
        return builds.filter(b => b.repo === repo && b.conversation === conversation && b.id !== id && isLast(b))
    }
    function stepOf(build, id) { return build.steps.find(s => s.id === id) }
    function active(build) { return ["waiting", "running"].includes(build.status) }
    function patch(id, values) { builds = builds.map(b => b.id === id ? Object.assign({}, b, values) : b) }
    function holderOf(runner) { return builds.find(b => b.status === "running" && b.runner === runner) || null }
    function cacheKey(runner, worktree) { return runner + "/" + worktree }

    // `subject` is { worktree, repo, branch, base, conversation, title, team, teamTitle, source }. The same
    // snapshot again gives `snapshot`; without it the build takes the files as they are at its turn,
    // which a removed worktree has none of.
    function start(subject, label, snapshot) {
        if (!setup.isApproved(subject.repo, subject.base, label) || (!snapshot && gone[subject.worktree])) return ""
        if (inProgress(subject, label)) return ""
        return add(subject, label, snapshot)
    }
    // A worktree has one build at a time for each label.
    function inProgress(subject, label) { return builds.some(b => active(b) && b.worktree === subject.worktree && b.label === label) }
    function add(subject, label, snapshot) {
        const plan = setup.setupFor(subject.repo, subject.base, label)
        const own = plan.commands.slice(0, -2)
        const step = (id, title) => ({ id: id, title: title, status: "waiting", output: "" })
        const id = "J-" + (++serial)
        builds = builds.concat([Object.assign({}, subject, { id: id, label: label, runner: "", snapshot: snapshot ? snapshot.name : "",
            sameSnapshot: !!snapshot, revision: snapshot ? snapshot.revision : -1, asked: revisions[subject.worktree] || 0,
            key: setup.keyOf(plan), environment: JSON.stringify([plan.folder, own, plan.scripts]), status: "waiting",
            steps: [Object.assign(step("wait", "Wait for a Runner with " + label), { status: "running" }), step("snapshot", "Snapshot"), step("cache", "Files from an earlier run"),
                    step("setup", "Set up: " + (own.join(", ") || "nothing")), step("build", "Build: " + plan.commands[own.length]),
                    step("test", "Test: " + plan.commands[own.length + 1])] })])
        shown = Object.assign({}, shown, { [chatKey(subject)]: "" })
        assign()
        return id
    }
    // Free Runners take the builds that wait for their label.
    function assign() {
        for (const b of waiting) {
            const runner = runners.find(r => r.online && r.label === b.label && !holderOf(r.name))
            if (!runner) continue
            patch(b.id, { runner: runner.name, status: "running" })
            endStep(b.id, "done", runner.name + " took it")
        }
    }
    // Which Runner a label finds now, or why a build waits. Nothing here offers this computer.
    function availability(label) {
        const fit = runners.filter(r => r.label === label)
        if (!fit.length) return "No Runner has the label " + label + ". Choose another one."
        const free = fit.find(r => r.online && !holderOf(r.name))
        if (free) return free.name + " is free."
        if (!fit.some(r => r.online)) return fit.length === 1 ? fit[0].name + " is offline." : "Every Runner with " + label + " is offline."
        const holders = fit.map(r => holderOf(r.name)).filter(b => b)
        return "Busy with " + holders.map(b => b.teamTitle || b.title).join(" and ") + "."
    }
    // Ends the current step and starts the next one, or the whole build with its last.
    function endStep(id, status, output) {
        const b = of(id)
        const index = b.steps.findIndex(s => !["done", "reused"].includes(s.status))
        const failed = status === "failed"
        const steps = b.steps.map((s, i) => i === index ? Object.assign({}, s, { status: status, output: output })
            : i < index ? s : failed ? Object.assign({}, s, { status: "skipped" })
            : i === index + 1 ? Object.assign({}, s, { status: "running" }) : s)
        patch(id, { steps: steps, status: failed ? "failed" : index + 1 < steps.length ? "running" : "done" })
        if (failed) failedNow(of(id))
    }
    function advance() {
        for (const b of builds.filter(x => x.status === "running")) work(b)
        assign()
    }
    function work(b) {
        const step = b.steps.find(s => s.status === "running").id
        const cache = cacheKey(b.runner, b.worktree)
        if (step === failNext) {
            failNext = ""
            endStep(b.id, "failed", Data.buildFailures[step])
            return
        }
        if (step === "snapshot") {
            takeSnapshot(b)
        } else if (step === "cache") {
            const reason = cacheMiss(b)
            endStep(b.id, "done", reason || "They fit. No setup needed.")
            // Setup that starts over must not leave the old mark behind if it stops half way.
            if (reason) setCache(cache, null)
            else endStep(b.id, "reused", "")
        } else {
            if (step === "setup") setCache(cache, environmentOf(b))
            endStep(b.id, "done", step === "setup" ? "Ready on " + b.runner : Data.buildOutput[step])
        }
    }
    function takeSnapshot(b) {
        if (b.sameSnapshot) { endStep(b.id, "done", b.snapshot + ", the same as before"); return }
        // The commands come with the files, so what was approved may be old by now.
        if (setup.currentKey(b.repo, b.base, b.label) !== b.key) {
            endStep(b.id, "failed", "The commands changed while this build waited. Read and approve them, then run it again.")
            return
        }
        const revision = revisions[b.worktree] || 0
        const name = "S-" + (++snapshots)
        patch(b.id, { snapshot: name, revision: revision })
        endStep(b.id, "done", name + ", with uncommitted and new files"
                + (revision !== b.asked ? ". The files changed while it waited; this has the newer ones." : ""))
    }
    function environmentOf(b) { return JSON.stringify([b.environment, runners.find(r => r.name === b.runner).tools]) }
    // Why the Runner cannot use what an earlier run left, or "".
    function cacheMiss(b) {
        const found = caches[cacheKey(b.runner, b.worktree)]
        if (!found) return "None on " + b.runner + ". Setting up."
        return found === environmentOf(b) ? "" : "The setup or the tools changed. Setting up again."
    }
    function setCache(key, value) {
        const next = Object.assign({}, caches)
        if (value) next[key] = value
        else delete next[key]
        caches = next
    }
    function clearCaches(runner) { for (const key of Object.keys(caches)) if (key.startsWith(runner + "/")) setCache(key, null) }
    function setOnline(name, online) {
        runners = runners.map(r => r.name === name ? Object.assign({}, r, { online: online }) : r)
        const lost = online ? null : holderOf(name)
        if (lost) {
            endStep(lost.id, "failed", name + " went offline. A build does not start again by itself.")
            patch(lost.id, { status: "lost" })
        }
        assign()
    }
    function touch(worktree) {
        const next = Object.assign({}, revisions)
        next[worktree] = (next[worktree] || 0) + 1
        revisions = next
    }
    // Whether the worktree changed after the snapshot, so the result is not about its files now.
    function outdated(build) { return build.revision >= 0 && (revisions[build.worktree] || 0) !== build.revision }
    function stop(id) {
        const b = of(id)
        if (!b || !active(b)) return false
        patch(id, { status: "stopped", steps: b.steps.map(s => ["waiting", "running"].includes(s.status) ? Object.assign({}, s, { status: "skipped" }) : s) })
        assign()
        return true
    }
    // Runs the same files again, or the files as they are now.
    function again(id, same) {
        const b = of(id)
        if (!b || active(b) || (same && !b.snapshot)) return ""
        return start(b, b.label, same ? { name: b.snapshot, revision: b.revision } : null)
    }
    // Until its snapshot is taken, a build needs the worktree's folder.
    function needsFolder(build) { return active(build) && !build.snapshot }

    function stepName(build) { return ({ wait: "Waiting", snapshot: "Snapshot", cache: "Checking files", setup: "Setup", build: "Build", test: "Tests" })
                                      [(build.steps.find(s => s.status === "failed") || build.steps.find(s => s.status === "running") || build.steps[0]).id] }
    function line(build) {
        const lost = build.status === "lost"
        return ["Build on " + (build.runner || build.label), lost ? "Runner went offline" : stepName(build) + " failed"]
            .concat(build.steps.some(s => s.status === "skipped") ? ["Later steps did not run"] : [])
            .concat(build.team ? [build.teamTitle + " is on it"] : []).join(" · ")
    }
    function dismiss(repo, conversation) {
        const next = Object.assign({}, dismissed)
        for (const b of failed) if (b.repo === repo && b.conversation === conversation) next[b.id] = true
        dismissed = next
    }
}
