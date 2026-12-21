// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"

TestCase {
    name: "DiffReview"
    readonly property string worktree: "feat/pending-sync"
    readonly property string queue: "src/sync/SyncQueue.cpp"
    readonly property string settings: "src/settings/SyncSettings.qml"
    DiffReviewModel { id: review; autoplay: false }
    function init() { review.load("") }
    function threeNotes() {
        verify(review.addNote(worktree, queue, 0, 3, 6, "Keep the error branch.") !== "")
        verify(review.addNote(worktree, queue, 1, 2, 5, "Test the count while uploading.") !== "")
        verify(review.addNote(worktree, settings, 1, 3, 3, "Say what it waits for.") !== "")
    }
    function test_fixture_has_files_with_several_hunks_and_the_owner_as_target() {
        const files = review.setOf(worktree).files
        verify(files.filter(f => review.hunksOf(worktree, review.pathOf(f)).length > 1).length >= 2)
        compare(review.targetOf(worktree).number, "8215")
    }
    function test_hunk_headers_match_their_lines() {
        for (const version of ["first", "edited", "rewound"]) {
            review.setVersion(worktree, version)
            for (const file of review.setOf(worktree).files) {
                let added = 0, removed = 0
                for (const hunk of review.hunksOf(worktree, review.pathOf(file))) {
                    const m = /^@@ -\d+,(\d+) \+\d+,(\d+) @@/.exec(hunk.header)
                    compare(hunk.lines.filter(l => l.kind !== "add").length, Number(m[1]), version + " " + file.name + hunk.header)
                    compare(hunk.lines.filter(l => l.kind !== "remove").length, Number(m[2]), version + " " + file.name + hunk.header)
                    added += hunk.lines.filter(l => l.kind === "add").length
                    removed += hunk.lines.filter(l => l.kind === "remove").length
                }
                compare(added, file.added, version + " " + file.name)
                compare(removed, file.removed, version + " " + file.name)
            }
        }
    }
    function test_notes_are_added_edited_and_removed() {
        threeNotes()
        compare(review.notesOf(worktree).length, 3)
        compare(review.fileCount(worktree), 2)
        compare(review.notes[0].label, "removed lines 43–46")
        verify(review.editNote("n1", "Keep it, please."))
        compare(review.notes[0].text, "Keep it, please.")
        verify(!review.editNote("n1", "  "))
        verify(review.removeNote("n2"))
        compare(review.notesOf(worktree).length, 2)
        compare(review.addNote(worktree, queue, 0, 0, 99, "Out of range"), "")
        compare(review.addNote(worktree, queue, 0, 0, 0, " "), "")
    }
    function test_one_batch_reaches_the_owner() {
        threeNotes()
        const text = review.message(worktree)
        verify(text.includes("-    if (!online_) {") && text.includes("Keep the error branch."))
        verify(review.send(worktree))
        verify(!review.send(worktree))
        review.finishSending()
        compare(review.receivedBy("cinder-trail", "8215").length, 1)
        compare(review.receivedBy("cinder-trail", "8215")[0].count, 3)
        compare(review.receivedBy("cinder-trail", "4821").length, 0)
        compare(review.notesOf(worktree).length, 0)
        verify(review.lastSent(worktree).queued)
    }
    function test_a_changed_diff_asks_to_select_again() {
        threeNotes()
        review.setVersion(worktree, "edited")
        compare(review.staleOf(worktree).map(n => n.id), ["n1"])
        const moved = review.notes.find(n => n.id === "n2")
        verify(moved.moved && !moved.stale)
        compare(moved.label, "lines 72–75")
        verify(!review.send(worktree))
        verify(review.blocker(worktree).includes("selected again"))
        verify(review.reselect("n1", queue, 0, 4, 5))
        compare(review.staleOf(worktree).length, 0)
        verify(review.send(worktree))
    }
    function test_lines_that_appear_twice_are_not_guessed() {
        const file = { name: "a.txt", path: "", added: 1, removed: 0, diff: "@@ -1,1 +1,2 @@\n one\n+same\n" }
        review.setFiles(worktree, [file], "x")
        verify(review.addNote(worktree, "a.txt", 0, 1, 1, "This one") !== "")
        review.setFiles(worktree, [Object.assign({}, file, { diff: "@@ -1,1 +1,3 @@\n one\n+same\n+same\n" })], "y")
        compare(review.staleOf(worktree).length, 1)
    }
    function test_a_failed_send_keeps_the_notes_and_the_batch() {
        threeNotes()
        review.nextOutcome = "offline"
        review.send(worktree)
        review.finishSending()
        compare(review.outgoing[worktree].status, "failed")
        compare(review.notesOf(worktree).length, 3)
        compare(review.receivedBy("cinder-trail", "8215").length, 0)
        verify(review.editNote("n1", "Edited before the retry"))
        verify(review.send(worktree))
        review.finishSending()
        compare(review.receivedBy("cinder-trail", "8215").length, 1)
        verify(review.receivedBy("cinder-trail", "8215")[0].text.includes("Edited before the retry"))
        compare(review.lastSent(worktree).id, "B-1")
    }
    function test_a_lost_receipt_is_retried_without_a_second_batch() {
        threeNotes()
        review.nextOutcome = "lost"
        review.send(worktree)
        review.finishSending()
        compare(review.outgoing[worktree].status, "unconfirmed")
        verify(review.locked(worktree))
        verify(!review.editNote("n1", "Too late"))
        verify(!review.removeNote("n1"))
        verify(!review.setTarget(worktree, "4821"))
        compare(review.notesOf(worktree).length, 3)
        // The diff may change meanwhile: the retry still confirms the batch as it was sent.
        review.setVersion(worktree, "edited")
        verify(review.send(worktree))
        review.finishSending()
        compare(review.receivedBy("cinder-trail", "8215").length, 1)
        compare(review.notesOf(worktree).length, 0)
        compare(review.sent.length, 1)
    }
    function test_a_batch_that_may_have_arrived_stays_locked_when_a_retry_fails() {
        threeNotes()
        review.nextOutcome = "lost"
        review.send(worktree)
        review.finishSending()
        for (const outcome of ["offline", "lost", "offline"]) {
            review.nextOutcome = outcome
            verify(review.send(worktree))
            review.finishSending()
            compare(review.outgoing[worktree].status, "unconfirmed")
            verify(!review.setTarget(worktree, "4821"))
            verify(!review.editNote("n1", "Too late"))
        }
        verify(review.send(worktree))
        review.finishSending()
        compare(review.receivedBy("cinder-trail", "8215").length, 1)
        compare(review.receivedBy("cinder-trail", "4821").length, 0)
        compare(review.notesOf(worktree).length, 0)
    }
    function test_the_same_number_in_two_repositories_has_two_inboxes() {
        const file = { name: "a.txt", path: "", added: 1, removed: 0, diff: "@@ -1,1 +1,2 @@\n one\n+two\n" }
        for (const repo of ["cinder-trail", "cinder-trail-lab"])
            review.ensure(repo, { number: "6120", title: repo, worktree: "main" }, [file])
        const key = review.keyFor("cinder-trail-lab", "main")
        verify(review.addNote(key, "a.txt", 0, 1, 1, "Only for the lab") !== "")
        review.send(key)
        review.finishSending()
        compare(review.receivedBy("cinder-trail-lab", "6120").length, 1)
        compare(review.receivedBy("cinder-trail", "6120").length, 0)
    }
    function test_the_team_review_is_untouched() {
        const before = JSON.stringify(review.setOf(worktree).review)
        threeNotes()
        review.send(worktree)
        review.finishSending()
        compare(JSON.stringify(review.setOf(worktree).review), before)
        compare(review.setOf(worktree).review.state, "In review")
    }
}
