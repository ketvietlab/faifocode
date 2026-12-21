// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"

// Pull request events on the inbox's entries, one for each conversation.
TestCase {
    name: "PrStatus"
    WorkflowStore { id: store }
    readonly property var attention: store.attention
    readonly property var pulls: store.pulls
    function init() { store.load("", "") }
    function entriesOf(number) { return attention.entries.filter(e => e.conversation === number && !e.team) }
    function steps(count) { const r = []; for (let i = 0; i < count; ++i) r.push(pulls.step()); return r }
    function test_events_update_the_question_in_place() {
        const before = attention.counts("")
        steps(4)
        compare(entriesOf("4822").length, 1)
        const entry = entriesOf("4822")[0]
        compare([entry.key, entry.group], ["Q-4822", "reply"])
        compare(entry.lines, ["PR #430 · CI failed · 2 new comments"])
        compare(attention.counts(""), before)
        steps(4)
        compare(entriesOf("4822")[0].lines, ["PR #430 · CI passed · 2 new comments"])
        verify(attention.find("Q-4822") !== null)
    }
    function test_repeated_and_late_events_change_nothing() {
        compare(steps(2), ["updated", "duplicate"])
        steps(4)
        compare(pulls.of(430).checks, "Running")
        compare(pulls.step(), "late")
        compare(pulls.of(430).checks, "Running")
        pulls.step()
        compare(pulls.receive({ request: 430, id: "ci-late", kind: "failed", head: "a91c04d", seq: 4 }), "late")
        compare(pulls.receive({ request: 430, id: "ci-early", kind: "failed", head: "d02b9a4", seq: 5 }), "late")
        compare([pulls.of(430).head, pulls.of(430).checks], ["d02b9a4", "Passed"])
    }
    function test_a_conversation_joins_once_and_leaves_when_it_is_fixed() {
        compare(entriesOf("3372").length, 0)
        steps(5)
        compare(entriesOf("3372").length, 1)
        compare(entriesOf("3372")[0].group, "check")
        const total = attention.counts("").total
        pulls.receive({ request: 431, id: "c1", kind: "comment", seq: 2 })
        pulls.receive({ request: 431, id: "c2", kind: "comment", seq: 3 })
        compare(attention.counts("").total, total)
        attention.view("chat-cinder-trail/3372")
        compare(entriesOf("3372")[0].lines, ["PR #431 · CI failed"])
        steps(8)
        compare(entriesOf("3372").length, 0)
    }
    function test_comments_do_not_make_a_check_late() {
        pulls.receive({ request: 431, id: "c1", kind: "comment", seq: 9 })
        pulls.receive({ request: 431, id: "r1", kind: "changes", seq: 8 })
        compare(pulls.receive({ request: 431, id: "ci", kind: "passed", head: "5e2b7f0", seq: 2 }), "updated")
        compare(pulls.of(431).checks, "Passed")
    }
    function test_dismissing_hides_only_until_something_new() {
        steps(5)
        verify(attention.resolve("chat-cinder-trail/3372"))
        compare(entriesOf("3372").length, 0)
        compare(pulls.of(431).checks, "Failed")
        pulls.receive({ request: 431, id: "c1", kind: "comment", seq: 2 })
        compare(entriesOf("3372").length, 1)
    }
    function test_a_change_makes_the_entry_unread_and_opening_it_answers_nothing() {
        attention.view("Q-4822")
        verify(!attention.find("Q-4822").isNew)
        steps(1)
        verify(attention.find("Q-4822").isNew)
        attention.view("Q-4822")
        verify(attention.find("Q-4822") !== null)
    }
    function test_a_team_goes_on_and_attention_only_follows() {
        const review = JSON.stringify(store.review.setOf("feat/pending-sync").review)
        steps(11)
        compare(entriesOf("8215")[0].lines, ["PR #418 · CI failed · Conflicts · Changes requested · Cinder Trail 1.4 is on it"])
        attention.view("chat-cinder-trail/8215")
        compare(entriesOf("8215").length, 1)
        compare(JSON.stringify(store.review.setOf("feat/pending-sync").review), review)
        compare(Object.keys(store.review.received).length, 0)
        compare(attention.log.length, 0)
        verify(store.resources.worktrees.find(w => w.agent === "8215").busy)
    }
    function test_two_tasks_wait_for_the_user_to_choose() {
        steps(12)
        const entry = attention.find("choose-424")
        compare([entry.team, entry.conversation], ["release", ""])
        verify(!pulls.choose(424, "4821"))
        verify(pulls.choose(424, "8215"))
        compare(attention.find("choose-424"), null)
        compare(entriesOf("8215").length, 1)
        compare(entriesOf("8215")[0].lines.length, 2)
        // Once #418 is merged, the chosen request alone names its conversation.
        while (pulls.step()) {}
        compare(entriesOf("8215")[0].title, "Offline settings")
    }
    function test_one_entry_led_by_the_most_urgent_fact() {
        attention.items = attention.items.concat([
            { id: "x-1", group: "check", repo: "cinder-trail", machine: "This Mac", conversation: "3366", title: "Failed", detail: "", when: "" },
            { id: "x-2", group: "reply", decisionId: "Q-x", repo: "cinder-trail", machine: "This Mac", conversation: "6120", title: "Try again?", detail: "", when: "" }])
        compare(entriesOf("3366").map(e => [e.key, e.more]), [["Q-3366", 1]])
        compare(entriesOf("6120").map(e => [e.key, e.more]), [["Q-x", 1]])
        verify(attention.answer("Q-x", "Yes"))
        compare(entriesOf("6120").map(e => e.key), ["a-6120"])
    }
}
