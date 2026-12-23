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
            verify(Context.valid(kind, 0, 1) && !Context.valid(kind, -1, 1), "Native or Off is valid, no number is not")
            verify(Context.kinds[kind].choices.includes(Context.kinds[kind].standard))
            verify(Context.kinds[kind].suggested >= Context.kinds[kind].least, "a typed number starts from a usable one")
        }
        verify(Context.valid("developer", 50000, 50000), "a value set elsewhere stays until it changes")
    }
    function test_native_is_the_default_of_developers_and_reviewers() {
        const limits = Context.defaults()
        compare([limits.leader, limits.developer, limits.reviewer], [150000, 0, 0])
        compare([limits.turns, limits.idle], [12, 60])
        for (const kind of ["leader", "reviewer", "developer"]) {
            const labels = Context.labels(copy, kind)
            compare(labels[0], kind === "leader" ? "Native" : "Native (default)")
            verify(!labels.some(label => label.startsWith("Off")), "Native takes Off's place")
        }
        compare(Context.labels(copy, "leader")[2], "150,000 tokens (default)")
        for (const kind of ["turns", "idle"]) {
            const labels = Context.labels(copy, kind)
            verify(labels.includes("Off") && !labels.some(label => label.startsWith("Native")))
        }
    }
    function test_summary_and_changes() {
        const limits = Context.defaults()
        compare(Context.summary(copy, limits, 1), "Leader 150k · Others Native")
        compare(Context.summary(copy, limits, 0), "Leader 150k · Developers Native")
        const same = Object.assign({}, limits, { developer: 150000, reviewer: 150000 })
        compare(Context.summary(copy, same, 1), "150,000 tokens for every role")
        compare(Context.summary(copy, Object.assign({}, limits, { leader: 0 }), 1), "Native for every role")
        const next = Object.assign({}, same, { leader: 1000000, reviewer: 0, turns: 0 })
        compare(Context.summary(copy, next, 1), "Leader 1M · Developers 150k · Reviewers Native")
        compare(Context.summary(copy, next, 0), "Leader 1M · Developers 150k")
        compare(Context.changes(copy, same, next),
                "Context limits: leader 150,000 tokens → 1,000,000 tokens, reviewers 150,000 tokens → Native, developers 12 turns → off")
        verify(Context.same(limits, Context.defaults()) && !Context.same(limits, next))
    }
}
