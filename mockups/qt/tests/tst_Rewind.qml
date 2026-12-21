// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"

TestCase {
    name: "Rewind"
    RewindModel { id: rewind }
    function init() { rewind.gone = false; rewind.load("ready") }
    function action(turn, path) { return rewind.effects(turn).find(f => f.path === path).action }
    function test_a_running_turn_blocks_it() {
        rewind.load("")
        rewind.choose(14)
        verify(!rewind.rewind())
        verify(rewind.blocker(14).includes("still working"))
        rewind.stopTurn()
        compare(rewind.blocker(14), "")
    }
    function test_an_expired_point_and_an_empty_one() {
        rewind.choose(9)
        compare(rewind.chosen, 0)
        verify(rewind.blocker(9).includes("7 days"))
        verify(rewind.blocker(15).includes("No files"))
    }
    function test_the_preview_says_what_happens_to_each_file() {
        compare(action(14, "src/sync/SyncQueue.cpp"), "restore")
        compare(action(14, "tests/sync-tests.cpp"), "delete")
        verify(!rewind.effects(14).some(f => f.path === "src/settings/SyncSettings.qml"))
        compare(action(13, "docs/sync.md"), "recreate")
        compare(rewind.effects(12).find(f => f.path === "src/sync/SyncQueue.cpp").diffs.length, 2)
    }
    function test_files_the_user_changed_stay() {
        compare(action(13, "src/settings/SyncSettings.qml"), "keep")
        compare(action(14, "notes/field-check.md"), "keep")
        rewind.choose(13)
        verify(rewind.rewind())
        verify(!rewind.result.files.some(f => f.path === "src/settings/SyncSettings.qml"))
        compare(rewind.turns.map(t => t.n), [12, 9])
        verify(rewind.undo())
        compare(rewind.turns.length, 5)
        verify(!rewind.undo())
    }
    function test_a_removed_worktree_has_nothing_to_go_back_to() {
        rewind.choose(14)
        verify(rewind.rewind())
        rewind.gone = true
        verify(!rewind.undo())
        rewind.choose(13)
        verify(!rewind.rewind())
        verify(rewind.blocker(13).includes("cleaned up"))
        compare(rewind.turns.map(t => t.n), [13, 12, 9])
    }
    function test_a_failure_changes_nothing() {
        rewind.choose(13)
        rewind.failNext = true
        verify(!rewind.rewind())
        compare(rewind.result.status, "failed")
        verify(rewind.result.files.every(f => f.text === "Unchanged"))
        compare(rewind.turns.length, 5)
        verify(rewind.rewind())
        compare(rewind.result.status, "done")
    }
}
