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
        const watch = store.watch.of(418)
        compare([w.request, w.agent, w.task], [set.request, set.owner, set.task])
        compare([watch.agent, watch.worktree], [w.agent, w.branch])
        compare(watch.head, set.review.commit)
        compare([store.rewind.conversation, store.rewind.worktree], [w.agent, w.branch])
    }
    function test_an_offline_machine_shows_in_both_lists() {
        store.load("resources", "offline")
        verify(store.resources.reasonFor(worktree("feat/journal-storage")).includes("offline"))
        store.attention.reconnect("Linux · cinder-build")
        verify(!store.resources.reasonFor(worktree("feat/journal-storage")).includes("offline"))
    }
    function test_from_setup_to_cleanup() {
        verify(store.setup.start("cinder-trail", "feat/sync-badge", "develop", true))
        for (let i = 0; i < 3; ++i) store.setup.advance()
        compare(store.setup.run.status, "done")
        verify(worktree("feat/sync-badge") !== undefined)
        store.review.addNote("feat/pending-sync", "src/sync/SyncQueue.cpp", 0, 3, 6, "Keep it")
        store.review.send("feat/pending-sync")
        store.review.finishSending()
        compare(store.review.received["8215"].length, 1)
        verify(store.resources.reasonFor(worktree("feat/pending-sync")) !== "")
        store.watch.setOn(418, true)
        for (let i = 0; i < 12; ++i) store.watch.next_(418)
        compare(store.request({ number: 418, state: "Open", draft: true, checks: "Running" }).state, "Merged")
        compare(store.resources.reasonFor(worktree("feat/pending-sync")), "")
        verify(store.resources.toggle(worktree("feat/pending-sync").id))
        store.resources.openPreview()
        store.resources.clean()
        compare(store.resources.results[0].status, "removed")
        compare(worktree("feat/pending-sync"), undefined)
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
