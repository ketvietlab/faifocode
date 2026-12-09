import QtQuick
import QtTest
import "../qml/parts/TeamPlanning.js" as Planning

TestCase {
    name: "TeamPlanning"

    function test_exactRevisionAndRetry() {
        const approved = Planning.fixture("approved")
        compare(Planning.publish(approved, []), null)
        const stale = Planning.draft(approved, "# Changed scope")
        verify(!Planning.eligible(stale))
        compare(Planning.act(stale, "merge").state, "draft")
        let next = Planning.act(stale, "submit")
        compare(Planning.act(next, "pass").state, "owner")
        next = Planning.act(next, "lock")
        verify(!Planning.eligible(next))
        next = Planning.act(next, "pass")
        verify(Planning.eligible(next))
        next = Planning.act(next, "merge")
        compare(Planning.publish(next, []), null)
        next = Planning.act(next, "fail")
        compare(Planning.publish(next, []), null)
        next = Planning.act(Planning.act(next, "merge"), "finish")
        compare(next.state, "merged")
        const tasks = Planning.publish(next, [])
        compare(tasks.length, 1)
        compare(tasks[0].state, "todo")
        compare(tasks[0].owner, "")
        compare(tasks[0].plan.revision, stale.revision)
    }

    function test_isolatedArtifactSources() {
        const first = Planning.draft(Planning.round("team-1", 1, 301), "# First team")
        const second = Planning.draft(Planning.round("team-2", 1, 302), "# Second team")
        verify(first.path !== second.path && first.branch !== second.branch && first.pr !== second.pr)
        const revised = Planning.draft(first, "# First team v2")
        const sources = Planning.documents([{ planning: revised }, { planning: second }])
        compare(sources[first.path], revised.markdown)
        compare(sources[second.path], second.markdown)
    }

    function test_reopenPreservesWorkAndRequiresOwnerDecision() {
        const first = Planning.fixture("merged")
        const running = Object.assign(Planning.task("T-1", first), { state: "doing", owner: "dev" })
        const waiting = Planning.task("T-2", first)
        const oldTasks = [running, waiting]
        let next = Planning.reopen("onboarding-planning", first, oldTasks, 302)
        verify(next.branch !== first.branch && next.pr !== first.pr && next.path !== first.path)
        compare(next.impactTask, "T-1")
        next = Planning.act(Planning.draft(next, "# Updated workspace route"), "submit")
        compare(Planning.act(next, "lock").state, "owner")
        const accepted = Planning.act(next, "approve-impact")
        let revised = Planning.act(Planning.draft(accepted, "# Different route"), "submit")
        compare(Planning.act(revised, "lock").state, "owner")
        compare(Planning.publish(accepted, oldTasks), null)
        revised = Planning.act(revised, "approve-impact")
        for (const action of ["lock", "pass", "merge", "finish"]) revised = Planning.act(revised, action)
        const result = Planning.publish(revised, oldTasks)
        compare(running.plan.path, first.path)
        compare(result[0].plan.path, revised.path)
        compare(result[0].state, "doing")
        compare(result[0].owner, "dev")
        compare(result[1].state, "todo")
        compare(result[1].owner, "")
        compare(result[2].plan.revision, revised.revision)
        compare(result[2].owner, "")
    }
}
