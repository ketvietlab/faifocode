// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"

TestCase {
    name: "PrWatch"
    PrWatchModel { id: watch }
    function init() { watch.load(""); watch.setOn(418, true) }
    function play(count) { const r = []; for (let i = 0; i < count; ++i) r.push(watch.next_(418)); return r }
    function test_off_until_turned_on() {
        compare(watch.status(421), "off")
        compare(watch.next_(421), "off")
        compare(watch.turns(421), 0)
    }
    function test_repeated_and_late_events_wake_nobody() {
        compare(play(4), ["woke", "duplicate", "push", "late"])
        compare(watch.turns(418), 1)
    }
    function test_the_fix_limit_pauses() {
        compare(play(8).slice(4), ["woke", "woke", "woke", "limit"])
        const w = watch.of(418)
        compare([w.fixTurns, w.commentTurns], [3, 1])
        compare(watch.status(418), "limit")
        verify(watch.continueOnce(418))
        compare(watch.turns(418), 5)
        compare(watch.status(418), "limit")
    }
    function test_the_comment_limit_is_its_own() {
        for (let i = 0; i < 11; ++i)
            watch.receive(418, { id: "c" + i, kind: "comment", head: "c41f7e2", seq: i + 1, text: "Comment" })
        compare(watch.of(418).commentTurns, 10)
        compare(watch.of(418).fixTurns, 0)
        compare(watch.status(418), "limit")
    }
    function test_a_push_by_the_user_takes_over() {
        play(9)
        compare(watch.status(418), "yours")
        const turns = watch.turns(418)
        compare(watch.receive(418, { id: "x", kind: "ci", head: "e77a013", seq: 20, text: "Failed" }), "yours")
        compare(watch.turns(418), turns)
        verify(watch.handBack(418))
        compare(watch.status(418), "limit")
    }
    function test_take_over_hand_back_pause_and_resume() {
        verify(watch.takeOver(418))
        compare(play(1), ["yours"])
        verify(watch.handBack(418))
        compare(watch.status(418), "watching")
        compare(watch.turns(418), 0)
        verify(watch.pause(418))
        compare(watch.receive(418, { id: "y", kind: "ci", head: "c41f7e2", seq: 9, text: "Failed" }), "paused")
        verify(watch.resume(418))
        verify(!watch.continueOnce(418))
        compare(watch.turns(418), 0)
    }
    function test_merging_ends_the_watch() {
        play(12)
        compare(watch.status(418), "merged")
        verify(!watch.setOn(418, false))
        compare(watch.next_(418), "")
    }
}
