// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"

TestCase {
    name: "WorktreeSetup"
    readonly property string repo: "cinder-trail"
    WorktreeSetupModel { id: setup; autoplay: false }
    SignalSpy { id: created; target: setup; signalName: "created" }
    function init() { setup.load(""); created.clear() }
    function steps() { return setup.run.steps.map(s => s.status) }
    function test_editing_a_command_ends_the_approval() {
        verify(setup.isApproved(repo, "develop"))
        setup.editCommands(repo, "cmake --preset dev\ntools/fetch-tiles.sh --all")
        verify(!setup.isApproved(repo, "develop"))
        verify(!setup.start(repo, "feat/a", "develop", true))
        compare(setup.changes(repo, "develop").map(c => c.kind), ["same", "remove", "add"])
        verify(setup.approve(repo, "develop"))
        verify(setup.start(repo, "feat/a", "develop", true))
    }
    function test_folder_machine_and_scripts_are_part_of_the_approval() {
        setup.edit(repo, { folder: "tools" })
        verify(!setup.isApproved(repo, "develop"))
        setup.edit(repo, { folder: ".", machine: "Linux · cinder-build" })
        verify(!setup.isApproved(repo, "develop"))
        compare(setup.otherChanges(repo, "develop").length, 1)
        setup.edit(repo, { machine: "This Mac", scripts: { "tools/fetch-tiles.sh": "new" } })
        verify(!setup.isApproved(repo, "develop"))
        setup.edit(repo, { folder: "../elsewhere" })
        verify(!setup.approve(repo, "develop"))
    }
    function test_a_branch_with_other_commands_asks_again() {
        verify(!setup.isApproved(repo, "integration"))
        verify(!setup.start(repo, "feat/a", "integration", true))
        verify(setup.otherChanges(repo, "integration").some(t => t.includes("new content")))
        verify(setup.isApproved(repo, "develop"))
    }
    function test_run_fail_retry_and_done() {
        setup.failCommand = "tools/fetch-tiles.sh --small"
        verify(setup.start(repo, "feat/a", "develop", true))
        for (let i = 0; i < 3; ++i) setup.advance()
        compare(setup.run.status, "failed")
        compare(steps(), ["done", "done", "failed"])
        compare(created.count, 1)
        verify(setup.retry())
        setup.advance()
        compare(setup.run.status, "done")
        compare(created.count, 1)
    }
    function test_a_changed_command_cannot_be_retried_on_the_old_approval() {
        setup.failCommand = "cmake --preset dev"
        setup.start(repo, "feat/a", "develop", true)
        setup.advance(); setup.advance()
        compare(setup.run.status, "failed")
        setup.editCommands(repo, "cmake --preset release")
        verify(!setup.retry())
        verify(setup.skipRest())
        compare(steps(), ["done", "failed", "skipped"])
    }
    function test_skip_needs_no_approval() {
        verify(!setup.isApproved("cinder-trail-lab", "main"))
        verify(setup.start("cinder-trail-lab", "feat/b", "main", false))
        setup.advance()
        compare(setup.run.status, "done")
        compare(setup.run.steps.length, 1)
    }
    function test_branch_names() {
        compare(setup.branchError("feat/ok", []), "")
        verify(setup.branchError("", []) !== "")
        verify(setup.branchError("has space", []) !== "")
        verify(setup.branchError("develop", ["develop"]) !== "")
    }
}
