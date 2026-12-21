// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"
import "../qml/workflows/PullRequestData.js" as Requests

// The user's notes on a pull request at one commit, apart from the worktree's diff.
TestCase {
    name: "RequestDiff"
    WorkflowStore { id: store }
    readonly property var review: store.review
    readonly property string queue: "src/sync/SyncQueue.cpp"
    readonly property string story: Requests.keyOf(418)
    function init() { store.load("", ""); review.autoplay = false }
    function push() { return store.pulls.receive(store.pulls.pushOf(418)) }
    function openWithNotes() {
        store.openRequest(418, false)
        verify(review.addNote(story, queue, 0, 3, 6, "Keep the error branch.") !== "")
        verify(review.addNote(story, queue, 1, 2, 5, "Test the count.") !== "")
    }
    function test_every_commit_that_can_be_read_has_a_diff() {
        for (const number of Object.keys(Requests.ends)) {
            const end = Requests.ends[number]
            store.openRequest(Number(number), false)
            const set = review.setOf(Requests.keyOf(number))
            verify(set.files.length > 0, number)
            compare([set.slug, set.request, set.version], [Requests.slug, Number(number), store.headOf(Number(number))])
            verify(review.targetOf(Requests.keyOf(number)) !== null || number === "424", number)
            for (const commit of Object.keys(end.commits)) for (const file of end.commits[commit]) {
                review.setFiles(Requests.keyOf(number), end.commits[commit], commit)
                let added = 0, removed = 0
                for (const hunk of review.hunksOf(Requests.keyOf(number), review.pathOf(file))) {
                    const m = /^@@ -\d+,(\d+) \+\d+,(\d+) @@/.exec(hunk.header)
                    compare([hunk.lines.filter(l => l.kind !== "add").length, hunk.lines.filter(l => l.kind !== "remove").length],
                            [Number(m[1]), Number(m[2])], number + " " + commit + " " + file.name + hunk.header)
                    added += hunk.lines.filter(l => l.kind === "add").length
                    removed += hunk.lines.filter(l => l.kind === "remove").length
                }
                compare([added, removed], [file.added, file.removed], number + " " + commit + " " + file.name)
            }
        }
        // Every commit that an event brings has one too.
        while (store.pulls.step()) {}
        for (const r of Object.values(store.pulls.requests)) verify(Requests.filesOf(r.number, r.head).length > 0, r.number + " " + r.head)
    }
    function test_two_requests_of_one_developer_and_the_worktree_stay_apart() {
        openWithNotes()
        store.openRequest(427, false)
        const other = Requests.keyOf(427)
        compare([review.targetOf(story).number, review.targetOf(other).number], ["8215", "8215"])
        verify(JSON.stringify(review.setOf(story).files) !== JSON.stringify(review.setOf(other).files))
        compare([review.notesOf(story).length, review.notesOf(other).length, review.notesOf("feat/pending-sync").length], [2, 0, 0])
        // Edits in the worktree are not part of the pull request.
        const files = JSON.stringify(review.setOf(story).files)
        store.agentEdits()
        compare([JSON.stringify(review.setOf(story).files), review.staleOf(story).length], [files, 0])
        // Notes on a pull request do not keep the worktree.
        compare(store.foldersInUse["cinder-trail/feat/pending-sync"], undefined)
    }
    function test_a_branch_named_like_a_request_is_not_that_request() {
        openWithNotes()
        const before = JSON.stringify([review.setOf(story), review.notes])
        const branch = "cinder-labs/cinder-trail#418"
        compare(store.setup.branchError(branch, []), "")
        store.setup.create("cinder-trail", branch, "develop", "9410")
        store.openReview("cinder-trail", { number: "9410", title: "Profile cold start", worktree: branch }, [])
        compare(JSON.stringify([review.setOf(story), review.notes]), before)
        // Cleaning it up leaves the request alone too.
        verify(store.resources.toggle(store.resources.find("cinder-trail", branch).id))
        store.resources.openPreview()
        store.resources.clean()
        compare(store.resources.results[0].status, "removed")
        compare(JSON.stringify([review.setOf(story), review.notes]), before)
        // Nor does a branch meet another repository's.
        verify(review.keyFor("cinder-trail", "cinder-trail-lab/main") !== review.keyFor("cinder-trail-lab", "main"))
    }
    function test_batches_of_two_requests_are_both_delivered() {
        openWithNotes()
        store.openRequest(427, false)
        const other = Requests.keyOf(427)
        verify(review.addNote(other, "src/sync/SyncQueue.h", 0, 3, 4, "Say it shorter.") !== "")
        review.autoplay = true
        verify(review.send(story))
        review.nextOutcome = "offline"
        verify(review.send(other))
        // Each batch ends the way it was sent, whichever comes first.
        tryVerify(() => !Object.values(review.outgoing).some(b => b.status === "sending"), 3000)
        compare([review.outgoing[story], review.outgoing[other].status], [undefined, "failed"])
        verify(review.send(other))
        tryVerify(() => !Object.values(review.outgoing).some(b => b.status === "sending"), 3000)
        compare(review.receivedBy("cinder-trail", "8215").map(b => b.count), [2, 1])
        compare(review.notes.length, 0)
    }
    function test_a_new_commit_waits_for_the_user() {
        openWithNotes()
        const before = JSON.stringify([review.setOf(story), review.notes])
        compare(push(), "updated")
        store.openRequest(418, true)
        store.openRequest(418, false)
        compare(JSON.stringify([review.setOf(story), review.notes]), before)
        compare([review.setOf(story).version, store.headOf(418)], ["c41f7e2", "e77a013"])
        verify(review.message(story).startsWith("Notes on cinder-labs/cinder-trail #418 at commit c41f7e2:"))

        store.readNewest(418)
        compare([review.setOf(story).version, review.notes.map(n => n.stale), review.notes.map(n => n.commit)],
                ["e77a013", [true, false], ["c41f7e2", "e77a013"]])
        verify(!review.send(story))
        verify(review.reselect(review.notes[0].id, queue, 0, 4, 4))
        verify(review.send(story))
        review.finishSending()
        const batch = review.receivedBy("cinder-trail", "8215")[0]
        verify(batch.text.startsWith("Notes on cinder-labs/cinder-trail #418 at commit e77a013:"))
        compare([batch.source, batch.count], ["#418 at e77a013", 2])
    }
    function test_without_notes_the_newest_commit_opens_unless_the_diff_is_on_screen() {
        store.openRequest(418, false)
        push()
        store.openRequest(418, true)
        compare(review.setOf(story).version, "c41f7e2")
        store.openRequest(418, false)
        compare(review.setOf(story).version, "e77a013")
    }
    function test_a_lost_receipt_stays_about_its_commit() {
        openWithNotes()
        review.nextOutcome = "lost"
        review.send(story)
        review.finishSending()
        push()
        store.readNewest(418)
        verify(review.reference(story).endsWith("at commit c41f7e2"))
        verify(review.send(story))
        review.finishSending()
        const inbox = review.receivedBy("cinder-trail", "8215")
        compare(inbox.length, 1)
        verify(inbox[0].text.includes("at commit c41f7e2:"))
    }
    function test_a_request_of_two_tasks_needs_a_developer() {
        store.openRequest(424, false)
        const key = Requests.keyOf(424)
        review.addNote(key, "src/shared/OfflineBanner.qml", 0, 0, 1, "Say since when.")
        compare(review.blocker(key), "Choose who gets the notes.")
        store.pulls.choose(424, "8213")
        store.openRequest(424, true)
        compare([review.targetOf(key).number, review.blocker(key)], ["8213", ""])
    }
    function test_the_team_review_is_untouched() {
        const before = JSON.stringify([review.setOf("feat/pending-sync"), store.pulls.requests, store.attention.entries.length])
        openWithNotes()
        review.send(story)
        review.finishSending()
        compare(JSON.stringify([review.setOf("feat/pending-sync"), store.pulls.requests, store.attention.entries.length]), before)
    }
}
