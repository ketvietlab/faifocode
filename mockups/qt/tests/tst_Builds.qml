// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"

// Builds of two teams on one pool of Runners, and what a failure does to Attention.
TestCase {
    name: "Builds"
    WorkflowStore { id: store }
    readonly property var builds: store.builds
    readonly property string label: "linux-x64"
    property var subject
    function init() {
        store.load("", "")
        builds.autoplay = false; store.setup.autoplay = false
        subject = store.subjectFor("cinder-trail", "feat/pending-sync", { number: "8215", title: "Offline settings" }, { id: "release", name: "Cinder Trail 1.4" })
        store.setup.approve("cinder-trail", subject.base, label)
    }
    function mine() { return builds.latestFor("cinder-trail", "8215") }
    function step(id) { return builds.stepOf(mine(), id) }
    function finish() { for (let i = 0; i < 20 && builds.active(mine()); ++i) builds.advance() }
    function run() { verify(builds.start(subject, label) !== ""); finish() }
    function test_a_build_waits_for_the_other_team_and_then_learns_its_runner() {
        verify(builds.start(subject, label) !== "")
        compare([mine().status, mine().runner, mine().snapshot], ["waiting", "", ""])
        verify(builds.availability(label).includes("Docs refresh"))
        compare(builds.start(subject, label), "")
        builds.advance(); builds.advance()
        compare([mine().status, mine().runner], ["running", "runner-linux-1"])
        finish()
        compare(mine().status, "done")
        compare(mine().steps.map(s => s.id), ["wait", "snapshot", "cache", "setup", "build", "test"])
        verify(mine().steps.every(s => s.status === "done"))
    }
    function test_waiting_never_moves_to_this_computer() {
        for (const other of ["windows-x64", "linux-arm64"]) {
            store.setup.approve("cinder-trail", subject.base, other)
            builds.start(subject, other)
            for (let i = 0; i < 10; ++i) builds.advance()
            compare([mine().status, mine().runner], ["waiting", ""])
        }
        verify(builds.availability("windows-x64").includes("offline"))
        verify(builds.availability("linux-arm64").includes("No Runner"))
        compare(store.setup.runs.length, 0)
        verify(builds.stop(mine().id))
        compare(mine().status, "stopped")
    }
    function test_editing_and_review_do_not_wait() {
        builds.start(subject, label)
        verify(store.review.addNote("feat/pending-sync", "src/sync/SyncQueue.cpp", 0, 3, 6, "Keep it") !== "")
        verify(store.review.send("feat/pending-sync"))
        compare(mine().status, "waiting")
    }
    function test_files_are_used_again_only_on_the_same_runner_and_setup() {
        run()
        run()
        compare(step("setup").status, "reused")
        builds.setOnline("runner-linux-1", false); builds.setOnline("runner-linux-2", true)
        run()
        compare([mine().runner, step("setup").status], ["runner-linux-2", "done"])
        run()
        compare(step("setup").status, "reused")
        builds.clearCaches("runner-linux-2")
        run()
        compare(step("setup").status, "done")
        store.setup.changeScript("cinder-trail", subject.base)
        compare(builds.start(subject, label), "")
        store.setup.approve("cinder-trail", subject.base, label)
        run()
        compare(step("setup").status, "done")
        verify(step("cache").output.includes("changed"))
    }
    function test_another_worktree_does_not_get_the_files() {
        run()
        builds.start(Object.assign({}, subject, { worktree: "w-new-1" }), label)
        finish()
        compare(step("setup").status, "done")
    }
    function test_a_failed_setup_stops_the_rest_and_leaves_no_mark() {
        run()
        builds.clearCaches("runner-linux-1")
        builds.failNext = "setup"
        run()
        compare(mine().status, "failed")
        compare(mine().steps.slice(3).map(s => s.status), ["failed", "skipped", "skipped"])
        compare(builds.holderOf("runner-linux-1"), null)
        run()
        compare([mine().status, step("setup").status], ["done", "done"])
    }
    function test_a_lost_runner_does_not_start_the_build_again() {
        builds.start(subject, label)
        builds.advance(); builds.advance(); builds.advance()
        builds.setOnline("runner-linux-1", false); builds.setOnline("runner-linux-2", true)
        for (let i = 0; i < 5; ++i) builds.advance()
        compare(mine().status, "lost")
        compare(builds.failed.length, 1)
    }
    function test_a_result_is_about_its_snapshot() {
        builds.start(subject, label)
        builds.touch("w-pending-sync")
        finish()
        verify(step("snapshot").output.includes("changed while it waited"))
        verify(!builds.outdated(mine()))
        const first = mine()
        builds.touch("w-pending-sync")
        verify(builds.outdated(mine()))
        verify(builds.again(first.id, true) !== "")
        finish()
        compare(mine().snapshot, first.snapshot)
        verify(builds.outdated(mine()))
        verify(builds.again(mine().id, false) !== "")
        finish()
        verify(mine().snapshot !== first.snapshot && !builds.outdated(mine()))
    }
    function test_commands_that_change_in_the_queue_are_not_run() {
        builds.start(subject, label)
        store.setup.changeScript("cinder-trail", subject.base)
        finish()
        compare(mine().status, "failed")
        compare(step("snapshot").status, "failed")
        compare(step("setup").status, "skipped")
    }
    function test_a_waiting_build_keeps_its_folder() {
        store.setup.create("cinder-trail", "feat/a", "develop")
        const w = () => store.resources.worktrees.find(x => x.branch === "feat/a")
        store.setup.approve("cinder-trail", "develop", label)
        builds.start(store.subjectFor("cinder-trail", "feat/a", { number: "9410", title: "Profile cold start" }, null), label)
        verify(store.resources.reasonFor(w()).includes("build waits"))
        for (let i = 0; i < 3; ++i) builds.advance()
        compare(store.resources.reasonFor(w()), "")
    }
    function test_another_label_does_not_hide_a_failure() {
        builds.failNext = "setup"
        run()
        const failure = mine().id
        store.setup.approve("cinder-trail", subject.base, "windows-x64")
        builds.start(subject, "windows-x64")
        compare(mine().status, "waiting")
        compare(builds.failed.map(b => b.id), [failure])
        compare(store.attention.find("chat-cinder-trail/8215").build, failure)
        // The conversation shows the new build and can go back to the failed one.
        const shown = () => builds.shownFor("cinder-trail", "8215", "feat/pending-sync")
        compare(shown().id, mine().id)
        compare(builds.othersFor("cinder-trail", "8215", mine().id).map(b => b.id), [failure])
        builds.show(failure)
        compare(shown().id, failure)
        // Trying the same label again takes the failure's place.
        builds.start(subject, label)
        compare(builds.failed.length, 0)
        compare(shown().id, mine().id)
    }
    function test_dismissing_covers_every_failure_of_the_conversation() {
        builds.failNext = "setup"
        run()
        builds.setOnline("runner-windows-1", true)
        store.setup.approve("cinder-trail", subject.base, "windows-x64")
        builds.failNext = "build"
        builds.start(subject, "windows-x64")
        finish()
        compare(store.attention.find("chat-cinder-trail/8215").lines.length, 2)
        verify(store.attention.resolve("chat-cinder-trail/8215"))
        compare(store.attention.find("chat-cinder-trail/8215"), null)
    }
    function test_a_removed_worktree_has_no_current_files() {
        run()
        const first = mine()
        store.resources.patch("w-pending-sync", { busy: false, request: 0 })
        verify(store.resources.toggle("w-pending-sync"))
        store.resources.openPreview()
        store.resources.clean()
        compare(store.resources.results[0].status, "removed")
        compare(builds.again(first.id, false), "")
        // Its conversation cannot send it either, but the snapshot is still there.
        const now = store.subjectFor("cinder-trail", "feat/pending-sync", { number: "8215", title: "Offline settings" }, null)
        store.setup.approve("cinder-trail", now.base, label)
        compare(builds.start(now, label), "")
        store.setup.approve("cinder-trail", subject.base, label)
        verify(builds.again(first.id, true) !== "")
        finish()
        compare([mine().status, mine().snapshot], ["done", first.snapshot])
    }
    function test_a_snapshot_runs_again_after_its_commands_changed() {
        run()
        const first = mine()
        builds.touch("w-pending-sync")
        store.setup.changeScript("cinder-trail", subject.base)
        compare(builds.again(first.id, true), "")
        store.setup.approve("cinder-trail", subject.base, label)
        verify(builds.start(first, label, { name: first.snapshot, revision: first.revision }) !== "")
        verify(builds.inProgress(first, label) && !builds.inProgress(first, "windows-x64"))
        finish()
        compare([mine().status, mine().snapshot, mine().sameSnapshot], ["done", first.snapshot, true])
        verify(builds.outdated(mine()))
    }
    function test_numbers_repeat_across_repositories() {
        for (const [repo, base] of [["cinder-trail", "develop"], ["cinder-trail-lab", "main"]]) {
            store.attention.items = store.attention.items.filter(i => i.conversation !== "6120")
            store.setup.approve(repo, base, label)
            builds.start(store.subjectFor(repo, base, { number: "6120", title: repo }, null), label)
            while (builds.latestFor(repo, "6120").status === "waiting") builds.advance()
            builds.failNext = "setup"
            while (builds.active(builds.latestFor(repo, "6120"))) builds.advance()
        }
        const entries = store.attention.entries.filter(e => e.conversation === "6120")
        compare(entries.map(e => e.key), ["chat-cinder-trail/6120", "chat-cinder-trail-lab/6120"])
        compare(store.attention.view(entries[1].key).repo, "cinder-trail-lab")
        verify(store.attention.find(entries[0].key).isNew)
    }
    function test_a_failure_updates_the_entry_that_is_there() {
        store.load("attention", "pull-requests-team")
        const attention = store.attention
        const mineIn = () => attention.entries.filter(e => e.conversation === "8215" && !e.team)
        const total = attention.counts("").total
        attention.view("chat-cinder-trail/8215")
        store.setup.approve("cinder-trail", subject.base, label)
        builds.failNext = "setup"
        builds.start(subject, label)
        builds.failNext = ""
        while (mine().status === "waiting") builds.advance()
        builds.failNext = "setup"
        finish()
        compare(mineIn().length, 1)
        compare(mineIn()[0].lines.length, 2)
        verify(mineIn()[0].lines[1].includes("Setup failed"))
        verify(mineIn()[0].lines[1].includes("Cinder Trail 1.4 is on it"))
        verify(mineIn()[0].isNew)
        compare(attention.counts("").total, total)
        // Looking at it starts nothing; a build that passes takes the line away.
        const count = builds.builds.length
        attention.view("chat-cinder-trail/8215")
        compare(builds.builds.length, count)
        verify(store.rewind.busy)
        run()
        compare(mineIn()[0].lines.length, 1)
    }
    function test_a_failure_alone_adds_one_entry_and_a_question_keeps_its_place() {
        builds.failNext = ""
        const send = (number, title) => {
            builds.start(store.subjectFor("cinder-trail", "fix/" + number, { number: number, title: title }, null), label)
            while (builds.latestFor("cinder-trail", number).status === "waiting") builds.advance()
            builds.failNext = "setup"
            for (let i = 0; i < 6; ++i) builds.advance()
        }
        store.setup.approve("cinder-trail", "develop", label)
        const total = store.attention.counts("").total
        send("4822", "Prepare the hotfix")
        compare(store.attention.counts("").total, total)
        compare(store.attention.find("Q-4822").group, "reply")
        compare(store.attention.find("Q-4822").lines.filter(l => l.includes("Setup failed")).length, 1)
        send("9410", "Profile cold start")
        compare(store.attention.counts("").total, total + 1)
        verify(store.attention.resolve("chat-cinder-trail/9410"))
        compare(store.attention.counts("").total, total)
    }
}
