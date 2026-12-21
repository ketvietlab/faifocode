// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"

TestCase {
    name: "WorktreeResources"
    WorktreeResourceModel { id: resources }
    function init() { resources.load(""); resources.offline = ({}) }
    function ids(list) { return list.map(w => w.id).sort() }
    function test_every_kept_worktree_says_why() {
        const reason = id => resources.reasonFor(resources.worktrees.find(w => w.id === id))
        verify(reason("w-develop").includes("main folder"))
        verify(reason("w-pending-sync").includes("working"))
        verify(reason("w-queued-uploads").includes("#421"))
        verify(reason("w-trail-picker").includes("not committed"))
        verify(reason("w-docs").includes("only here"))
        verify(reason("w-journal").includes("only here"))
        resources.offline = { "Linux · cinder-build": "14:02" }
        verify(reason("w-journal").includes("offline"))
        compare(reason("w-restore-note"), "")
    }
    function test_only_free_worktrees_can_be_selected() {
        verify(!resources.toggle("w-develop"))
        verify(resources.toggle("w-restore-note"))
        verify(resources.toggle("w-restore-note"))
        compare(resources.chosen.length, 0)
        resources.selectAll()
        compare(ids(resources.chosen), ["w-gpx", "w-preview-pilot", "w-restore-note", "w-sync-timeout"])
        compare(resources.chosenGb, 12.2)
    }
    function test_filters() {
        resources.repo = "cinder-trail"
        verify(resources.rows.every(w => w.repo === "cinder-trail"))
        resources.show = "clean"
        compare(ids(resources.rows), ["w-restore-note"])
        resources.repo = ""; resources.show = ""; resources.machine = "Linux · cinder-build"
        compare(ids(resources.rows), ["w-journal"])
    }
    function test_preview_removes_nothing_and_each_item_has_a_result() {
        resources.selectAll()
        verify(resources.openPreview())
        compare(resources.worktrees.length, 10)
        verify(resources.clean())
        verify(!resources.clean())
        const status = id => resources.results.find(r => r.id === id).status
        compare(status("w-restore-note"), "removed")
        compare(status("w-sync-timeout"), "kept")
        compare(status("w-gpx"), "failed")
        compare(resources.freedGb, 9.5)
        verify(resources.retry("w-gpx"))
        compare(status("w-gpx"), "removed")
        compare(resources.worktrees.length, 7)
        verify(!resources.retry("w-sync-timeout"))
    }
    function test_a_new_worktree_never_gets_a_used_id() {
        const make = branch => { resources.add({ repo: "cinder-trail", branch: branch, machine: "This Mac", path: "/x" })
                                 return resources.worktrees[resources.worktrees.length - 1].id }
        const first = make("a")
        const second = make("b")
        verify(resources.toggle(first))
        resources.openPreview()
        resources.clean()
        compare(resources.results[0].status, "removed")
        resources.closePreview()
        const third = make("c")
        verify(third !== second && third !== first)
        verify(resources.toggle(third))
        compare(resources.chosen.map(w => w.branch), ["c"])
        resources.openPreview()
        resources.clean()
        verify(resources.worktrees.some(w => w.branch === "b"))
    }
    function test_a_merged_request_frees_its_worktree_once_the_turn_ended() {
        resources.setRequest(418, "Merged")
        verify(resources.reasonFor(resources.worktrees.find(w => w.id === "w-pending-sync")).includes("working"))
        resources.patch("w-pending-sync", { busy: false })
        compare(resources.reasonFor(resources.worktrees.find(w => w.id === "w-pending-sync")), "")
    }
}
