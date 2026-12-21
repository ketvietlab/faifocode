// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"

// The flows share one fixture: from a new worktree through review and merge to cleanup.
TestCase {
    name: "WorkflowStore"
    WorkflowStore { id: store }
    function init() { store.load("", ""); store.setup.autoplay = false; store.review.autoplay = false }
    function worktree(branch) { return store.resources.worktrees.find(w => w.branch === branch) }
    function test_the_fixture_agrees_with_itself() {
        const w = worktree("feat/pending-sync")
        const set = store.review.setOf("feat/pending-sync")
        const pull = store.pulls.of(418)
        compare([w.request, w.agent, w.task], [set.request, set.owner, set.task])
        compare([pull.target, pull.head], [w.agent, set.review.commit])
        compare([store.rewind.conversation, store.rewind.worktree], [w.agent, w.branch])
    }
    function test_an_offline_machine_shows_in_both_lists() {
        store.load("resources", "offline")
        verify(store.resources.reasonFor(worktree("feat/journal-storage")).includes("offline"))
        store.attention.reconnect("Linux · cinder-build")
        verify(!store.resources.reasonFor(worktree("feat/journal-storage")).includes("offline"))
    }
    function test_from_setup_to_cleanup() {
        store.setup.create("cinder-trail", "feat/sync-badge", "develop")
        compare(store.resources.reasonFor(worktree("feat/sync-badge")), "")
        verify(store.setup.start("cinder-trail", "feat/sync-badge", "develop"))
        for (let i = 0; i < 2; ++i) store.setup.advance()
        compare(store.setup.run.status, "done")
        store.review.addNote("feat/pending-sync", "src/sync/SyncQueue.cpp", 0, 3, 6, "Keep it")
        store.review.send("feat/pending-sync")
        store.review.finishSending()
        compare(store.review.receivedBy("cinder-trail", "8215").length, 1)
        verify(store.resources.reasonFor(worktree("feat/pending-sync")) !== "")
        while (store.pulls.step()) {}
        compare(store.request({ number: 418, state: "Open", draft: true, checks: "Running" }).state, "Merged")
        // The merge does not end the agent's turn, and both lists say so.
        verify(store.rewind.busy)
        verify(store.resources.reasonFor(worktree("feat/pending-sync")).includes("working"))
        store.rewind.stopTurn()
        verify(!store.review.targetOf("feat/pending-sync").busy)
        compare(store.resources.reasonFor(worktree("feat/pending-sync")), "")
        verify(store.resources.toggle(worktree("feat/pending-sync").id))
        store.resources.openPreview()
        store.resources.clean()
        compare(store.resources.results[0].status, "removed")
        compare(worktree("feat/pending-sync"), undefined)
    }
    function test_a_new_worktree_takes_its_conversation() {
        const placed = () => store.placed("cinder-trail", [{ number: "9410", worktree: "develop" }])[0]
        store.setup.create("cinder-trail", "feat/a", "develop", "9410")
        compare([placed().worktree, worktree("feat/a").agent], ["feat/a", "9410"])
        compare(store.placed("cinder-trail-lab", [{ number: "9410", worktree: "main" }])[0].worktree, "main")
        // It has no diff until something changes in it, and then cleanup keeps it.
        const files = store.review.setOf("feat/pending-sync").files
        store.openReview("cinder-trail", placed(), files)
        compare(store.review.setOf("feat/a").files.length, 0)
        compare(store.review.targetOf("feat/a").number, "9410")
        compare(store.resources.reasonFor(worktree("feat/a")), "")
        store.editFiles("cinder-trail", "feat/a", files)
        compare(store.review.setOf("feat/a").files.length, files.length)
        verify(store.resources.reasonFor(worktree("feat/a")).includes("not committed"))
        compare(store.setup.runs.length, 0)
    }
    function test_a_conversation_goes_back_when_its_worktree_is_removed() {
        const placed = () => store.placed("cinder-trail", [{ number: "9410", worktree: "develop" }])[0].worktree
        store.setup.create("cinder-trail", "feat/a", "develop", "9410")
        store.resources.toggle(worktree("feat/a").id)
        store.resources.openPreview()
        store.resources.clean()
        compare(placed(), "develop")
        verify(!store.setup.start("cinder-trail", "feat/a", "develop"))
        // The same branch can get a worktree again.
        store.setup.create("cinder-trail", "feat/a", "develop", "9410")
        verify(store.setup.start("cinder-trail", "feat/a", "develop"))
        store.load("", "")
        compare(placed(), "develop")
    }
    function test_a_running_setup_keeps_its_worktree() {
        store.setup.create("cinder-trail", "feat/a", "develop")
        store.setup.create("cinder-trail", "feat/b", "develop")
        store.setup.start("cinder-trail", "feat/a", "develop")
        store.setup.start("cinder-trail", "feat/b", "develop")
        verify(store.resources.reasonFor(worktree("feat/a")).includes("running"))
        verify(store.resources.reasonFor(worktree("feat/b")).includes("waits"))
        verify(!store.resources.toggle(worktree("feat/a").id))
        for (let i = 0; i < 4; ++i) store.setup.advance()
        compare(store.resources.reasonFor(worktree("feat/a")), "")
        // One that is cleaned up takes its setup with it.
        verify(store.resources.toggle(worktree("feat/a").id))
        store.resources.openPreview()
        store.resources.clean()
        compare(store.setup.runs.map(r => r.branch), ["feat/b"])
    }
    function test_a_setup_that_starts_after_the_preview_keeps_the_worktree() {
        store.setup.create("cinder-trail", "feat/a", "develop")
        store.resources.toggle(worktree("feat/a").id)
        store.resources.openPreview()
        store.setup.start("cinder-trail", "feat/a", "develop")
        store.resources.clean()
        compare(store.resources.results[0].status, "kept")
    }
    function test_undo_brings_back_the_diff_from_before_that_rewind() {
        store.rewind.stopTurn()
        store.rewind.choose(14)
        store.rewind.rewind()
        const after = JSON.stringify(store.review.setOf("feat/pending-sync").files)
        store.rewind.choose(12)
        store.rewind.rewind()
        verify(store.rewind.undo())
        compare(store.rewind.turns.map(t => t.n), [13, 12, 9])
        compare(JSON.stringify(store.review.setOf("feat/pending-sync").files), after)
        compare(store.review.fileOf("feat/pending-sync", "tests/sync-tests.cpp"), null)
    }
    // Ends the agent's turn, closes the request and cleans the story's worktree up.
    function removeStory() {
        store.rewind.stopTurn()
        store.resources.setRequest(418, "Merged")
        verify(store.resources.toggle("w-pending-sync"))
        store.resources.openPreview()
        store.resources.clean()
        compare(worktree("feat/pending-sync"), undefined)
    }
    function test_a_branch_made_again_gets_nothing_from_the_worktree_before() {
        const files = store.review.setOf("feat/pending-sync").files
        store.review.addNote("feat/pending-sync", "src/sync/SyncQueue.cpp", 0, 3, 6, "Keep it")
        store.review.nextOutcome = "offline"
        store.review.send("feat/pending-sync")
        store.review.finishSending()
        store.rewind.stopTurn()
        store.resources.setRequest(418, "Merged")
        verify(store.resources.reasonFor(worktree("feat/pending-sync")).includes("not sent"))
        verify(!store.resources.toggle("w-pending-sync"))
        store.review.removeNote(store.review.notes[0].id)
        removeStory()
        compare(store.review.setOf("feat/pending-sync"), null)
        // Its own conversation finds no diff there any more.
        store.openReview("cinder-trail", { number: "8215", title: "Offline settings", worktree: "feat/pending-sync" }, files)
        compare(store.review.setOf("feat/pending-sync").files.length, 0)
        store.setup.create("cinder-trail", "feat/pending-sync", "develop", "9410")
        store.openReview("cinder-trail", { number: "9410", title: "Profile cold start", worktree: "feat/pending-sync" }, files)
        const set = store.review.setOf("feat/pending-sync")
        compare([set.files.length, set.target, set.targets.length, set.request], [0, "9410", 1, 0])
        compare([store.review.notesOf("feat/pending-sync").length, store.review.outgoing["feat/pending-sync"]], [0, undefined])
        // The old turns do not reach the new folder either.
        store.rewind.choose(14)
        verify(!store.rewind.rewind())
        verify(store.rewind.blocker(14).includes("cleaned up"))
    }
    function test_a_new_worktree_never_drops_notes_that_wait() {
        const files = store.review.setOf("feat/pending-sync").files
        store.openReview("cinder-trail", { number: "3366", title: "Onboarding", worktree: "feat/offline-onboarding" }, files)
        verify(store.review.addNote("feat/offline-onboarding", "src/sync/SyncQueue.cpp", 0, 3, 6, "Keep it") !== "")
        store.setup.create("cinder-trail", "feat/offline-onboarding", "develop", "9410")
        compare(store.review.notesOf("feat/offline-onboarding").length, 1)
        compare(store.review.setOf("feat/offline-onboarding").files.length, files.length)
    }
    function test_two_branches_never_share_a_folder() {
        store.setup.create("cinder-trail", "fix/pending-sync", "develop")
        compare(worktree("fix/pending-sync").path, "/workspace/cinder-trail-fix-pending-sync")
        store.setup.create("cinder-trail", "x/lab-pilot", "develop")
        const paths = store.resources.worktrees.map(w => w.machine + w.path)
        compare(new Set(paths).size, paths.length)
        // Once the folder is free, a branch can have it.
        removeStory()
        store.setup.create("cinder-trail", "bug/pending-sync", "develop")
        compare(worktree("bug/pending-sync").path, "/workspace/cinder-trail-pending-sync")
    }
    function test_a_change_in_an_old_worktree_keeps_it() {
        store.editFiles("cinder-trail", "feat/pending-sync", [])
        store.rewind.stopTurn()
        store.resources.setRequest(418, "Merged")
        compare(store.resources.reasonFor(worktree("feat/pending-sync")), "1 file is not committed")
        // It does not hide what was there before.
        store.editFiles("cinder-trail", "fix/trail-picker", [])
        compare(worktree("fix/trail-picker").uncommitted, 2)
    }
    function test_an_agent_edit_and_a_rewind_keep_the_worktree() {
        store.agentEdits()
        compare([store.review.setOf("feat/pending-sync").version, worktree("feat/pending-sync").uncommitted], ["edited", 1])
        store.rewind.stopTurn()
        store.rewind.choose(12)
        verify(store.rewind.rewind())
        compare(worktree("feat/pending-sync").uncommitted, store.rewind.result.files.length)
        verify(store.rewind.undo())
        compare(worktree("feat/pending-sync").uncommitted, 1)
    }
    function test_undo_keeps_what_was_edited_after_the_rewind() {
        store.rewind.stopTurn()
        store.resources.setRequest(418, "Merged")
        const files = JSON.stringify(store.review.setOf("feat/pending-sync").files)
        store.rewind.choose(14)
        verify(store.rewind.rewind())
        store.editFiles("cinder-trail", "feat/pending-sync", [])
        verify(store.rewind.undo())
        compare(JSON.stringify(store.review.setOf("feat/pending-sync").files), files)
        compare(store.resources.reasonFor(worktree("feat/pending-sync")), "1 file is not committed")
        verify(!store.resources.toggle("w-pending-sync"))
        verify(store.rewind.result.text.includes("stays"))
        // An edit that shows in the diff stays there.
        store.rewind.choose(14)
        verify(store.rewind.rewind())
        store.agentEdits()
        verify(store.rewind.undo())
        compare(store.review.setOf("feat/pending-sync").version, "edited")
        // Only edits after the last rewind count.
        store.load("", "")
        store.rewind.stopTurn()
        store.rewind.choose(14)
        verify(store.rewind.rewind())
        verify(store.rewind.undo())
        compare(worktree("feat/pending-sync").uncommitted, 0)
        verify(!store.rewind.result.text.includes("stays"))
    }
    function test_a_chosen_conversation_lists_the_request() {
        const rows = [{ repo: "cinder-labs/cinder-trail", number: 424, team: "release", state: "Open", checks: "Running", conversations: [] }]
        const of = (repo, number) => store.requestsFor(rows, "", repo, number).length
        compare(of("cinder-trail", "8215"), 0)
        verify(store.pulls.choose(424, "8215"))
        compare([of("cinder-trail", "8215"), of("cinder-trail", "8213"), of("cinder-trail-lab", "8215")], [1, 0, 0])
        compare(store.requestsFor(rows, "release", "", "").length, 1)
    }
    function test_a_rewind_marks_notes_whose_lines_are_gone() {
        store.review.load("drafts")
        store.rewind.stopTurn()
        store.rewind.choose(14)
        verify(store.rewind.rewind())
        compare(store.review.staleOf("feat/pending-sync").length, 1)
        store.rewind.undo()
        verify(store.review.fileOf("feat/pending-sync", "tests/sync-tests.cpp") !== null)
    }
}
