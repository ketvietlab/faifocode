// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/parts/TeamContext.js" as Context

TestCase {
    name: "TeamContext"
    function copy(source) { return source }

    function test_numbers_plain_or_grouped() {
        for (const text of ["175000", "175,000", "175.000", "175 000", " 175000 "])
            compare(Context.parse(text), 175000)
        for (const text of ["", "abc", "150k", "1.5", "-5", "1,50,000", "175,00", "0", "000", "0,000"])
            compare(Context.parse(text), -1)
        compare(Context.grouped(1000000), "1,000,000")
        compare(Context.grouped(60), "60")
    }
    function test_ranges() {
        for (const kind of ["leader", "reviewer", "developer"]) {
            verify(!Context.valid(kind, 99999, 150000) && Context.valid(kind, 100000, 150000))
            verify(Context.valid(kind, 1000000, 150000) && !Context.valid(kind, 1000001, 150000))
        }
        verify(!Context.valid("turns", 3, 12) && Context.valid("turns", 4, 12) && !Context.valid("turns", 101, 12))
        verify(!Context.valid("idle", 4, 60) && Context.valid("idle", 1440, 60) && !Context.valid("idle", 1441, 60))
        for (const kind of Context.order) {
            verify(Context.valid(kind, 0, 1) && !Context.valid(kind, -1, 1), "off is valid, no number is not")
            verify(Context.kinds[kind].choices.includes(Context.kinds[kind].standard))
        }
        verify(Context.valid("developer", 50000, 50000), "a value set elsewhere stays until it changes")
    }
    function test_summary_and_changes() {
        const limits = Context.defaults()
        compare(Context.summary(copy, limits, 1), "150,000 tokens for every role")
        const next = Object.assign({}, limits, { leader: 1000000, reviewer: 0, turns: 20 })
        compare(Context.summary(copy, next, 1), "Leader 1M · Developers 150k · Reviewers off")
        compare(Context.summary(copy, next, 0), "Leader 1M · Developers 150k")
        compare(Context.changes(copy, limits, next),
                "Context limits: leader 150,000 tokens → 1,000,000 tokens, reviewers 150,000 tokens → off, developers 12 turns → 20 turns")
        verify(Context.same(limits, Context.defaults()) && !Context.same(limits, next))
    }
}
