// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"

TestCase {
    name: "WorktreeSetup"
    readonly property string repo: "cinder-trail"
    WorktreeSetupModel { id: setup; autoplay: false }
    SignalSpy { id: created; target: setup; signalName: "created" }
    function init() { setup.load(""); setup.folders = []; created.clear() }
    function steps() { return setup.run.steps.map(s => s.status) }
    function test_a_changed_command_ends_the_approval() {
        verify(setup.isApproved(repo, "develop"))
        setup.edit(repo, { commands: ["cmake --preset dev", "tools/fetch-tiles.sh --all"] })
        verify(!setup.isApproved(repo, "develop"))
        verify(!setup.start(repo, "feat/a", "develop"))
        compare(setup.changes(repo, "develop").map(c => c.kind), ["same", "remove", "add"])
        verify(setup.approve(repo, "develop"))
        verify(setup.start(repo, "feat/a", "develop"))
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
        verify(!setup.start(repo, "feat/a", "integration"))
        verify(setup.otherChanges(repo, "integration").some(t => t.includes("new content")))
        verify(setup.isApproved(repo, "develop"))
    }
    function test_a_new_worktree_is_ready_without_a_setup() {
        setup.create(repo, "feat/a", "develop")
        compare(created.count, 1)
        compare(setup.runs.length, 0)
        compare(setup.latest.branch, "feat/a")
        // Neither does a repository whose commands nobody approved, or one without any.
        setup.create("cinder-trail-lab", "feat/b", "main")
        setup.create("cinder-trail-maps", "feat/c", "main")
        compare([created.count, setup.runs.length], [3, 0])
    }
    function test_run_fail_retry_and_done() {
        setup.failCommand = "tools/fetch-tiles.sh --small"
        verify(setup.start(repo, "feat/a", "develop"))
        setup.advance(); setup.advance()
        compare(setup.run.status, "failed")
        compare(steps(), ["done", "failed"])
        verify(setup.retry())
        compare(steps(), ["done", "running"])
        setup.advance()
        compare(setup.run.status, "done")
    }
    function test_one_setup_at_a_time_on_a_machine() {
        verify(setup.start(repo, "feat/a", "develop"))
        verify(setup.start(repo, "feat/b", "develop"))
        verify(!setup.start(repo, "feat/b", "develop"))
        compare(setup.runs.map(r => r.status), ["running", "waiting"])
        compare(setup.holderOf(setup.run).branch, "feat/a")
        setup.approve("cinder-trail-lab", "main")
        verify(setup.start("cinder-trail-lab", "feat/c", "main"))
        compare(setup.run.status, "running")
        setup.failCommand = "cmake --preset dev"
        setup.advance()
        compare(setup.runs.map(r => r.status), ["failed", "running", "running"])
        // A retry takes its turn like any other setup.
        setup.shown = setup.runs[0].id
        verify(setup.retry())
        compare(setup.run.status, "waiting")
        verify(setup.skipRest())
        compare(setup.run.status, "skipped")
    }
    function test_only_what_was_read_is_approved() {
        const seen = setup.currentKey(repo, "integration")
        setup.changeScript(repo, "integration")
        verify(!setup.approve(repo, "integration", "", seen))
        verify(setup.approve(repo, "integration", "", setup.currentKey(repo, "integration")))
    }
    function test_each_place_has_its_own_approval() {
        verify(setup.isApproved(repo, "develop"))
        verify(!setup.isApproved(repo, "develop", "linux-x64"))
        verify(setup.approve(repo, "develop", "linux-x64"))
        verify(!setup.isApproved(repo, "develop", "windows-x64"))
        setup.changeScript(repo, "develop")
        verify(!setup.isApproved(repo, "develop") && !setup.isApproved(repo, "develop", "linux-x64"))
    }
    function test_a_changed_command_cannot_be_retried_on_the_old_approval() {
        setup.failCommand = "cmake --preset dev"
        setup.start(repo, "feat/a", "develop")
        setup.advance()
        compare(setup.run.status, "failed")
        setup.edit(repo, { commands: ["cmake --preset release"] })
        verify(!setup.retry())
        verify(setup.skipRest())
        compare(steps(), ["failed", "skipped"])
    }
    function test_a_change_in_the_queue_is_not_run() {
        setup.start(repo, "feat/a", "develop")
        setup.start(repo, "feat/b", "develop")
        setup.start(repo, "feat/c", "develop")
        setup.changeScript(repo, "develop")
        setup.advance(); setup.advance()
        compare(setup.runs.map(r => r.status), ["done", "blocked", "blocked"])
        verify(!setup.canRetry(setup.runs[1]))
        verify(setup.runs[1].steps.every(s => s.status === "waiting"))
        // New approval, new run. The other one stays stopped until the user says so.
        verify(setup.approve(repo, "develop"))
        verify(setup.start(repo, "feat/b", "develop"))
        compare(setup.run.status, "running")
        compare(setup.runs.find(r => r.branch === "feat/c").status, "blocked")
    }
    function test_a_setup_runs_in_the_folder_that_was_shown() {
        setup.approve("cinder-trail-lab", "main")
        const seen = { path: "/srv/work/cinder-trail-lab-journal", conversation: "6188" }
        verify(setup.start("cinder-trail-lab", "feat/journal-storage", "main", seen))
        compare([setup.run.path, setup.run.conversation], [seen.path, "6188"])
    }
    function test_each_setup_can_be_opened_again() {
        setup.failCommand = "cmake --preset dev"
        setup.start(repo, "feat/a", "develop")
        setup.start(repo, "feat/b", "develop")
        setup.advance()
        compare(setup.run.branch, "feat/b")
        setup.shown = setup.idOf(repo, "feat/a")
        verify(setup.retry())
        compare(setup.run.status, "waiting")
    }
    function test_a_folder_belongs_to_one_worktree_on_a_machine() {
        const add = (repo, branch) => {
            setup.create(repo, branch, "develop")
            setup.folders = setup.folders.concat([{ machine: setup.latest.machine, path: setup.latest.path, id: setup.idOf(repo, branch) }])
            return setup.latest.path
        }
        compare(add(repo, "feat/badge"), "/workspace/cinder-trail-badge")
        compare(add(repo, "fix/badge"), "/workspace/cinder-trail-fix-badge")
        compare(add(repo, "x/fix-badge"), "/workspace/cinder-trail-x-fix-badge")
        // Capitals make no other folder on a Mac.
        compare(add(repo, "docs/Badge"), "/workspace/cinder-trail-docs-Badge")
        // One repository's name can start another's, and a repository has its own folder.
        compare(add(repo, "x/lab"), "/workspace/cinder-trail-x-lab")
        compare(new Set(setup.folders.map(f => f.path.toLowerCase())).size, setup.folders.length)
        compare(setup.folderFor(repo, "feat/badge"), "/workspace/cinder-trail-badge")
        // The same folder name on another machine is another folder.
        setup.folders = [{ machine: "Elsewhere", path: "/workspace/cinder-trail-badge", id: "other" }]
        compare(setup.folderFor(repo, "feat/badge"), "/workspace/cinder-trail-badge")
    }
    function test_branch_names() {
        compare(setup.branchError("feat/ok", []), "")
        verify(setup.branchError("", []) !== "")
        verify(setup.branchError("has space", []) !== "")
        verify(setup.branchError("develop", ["develop"]) !== "")
    }
}
