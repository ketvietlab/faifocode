// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"

TestCase {
    name: "Attention"
    readonly property string linux: "Linux · cinder-build"
    AttentionModel { id: attention }
    function init() { attention.load("") }
    function test_one_decision_counts_once() {
        compare(attention.items.filter(i => i.decisionId === "D-1").length, 2)
        compare(attention.entries.filter(e => e.decisionId === "D-1").length, 1)
        compare(attention.find("D-1").also, ["8213"])
        const c = attention.counts("cinder-trail")
        compare([c.reply, c.check, c.done], [6, 2, 1])
    }
    function test_filters_by_repository_machine_and_group() {
        attention.show("cinder-trail-lab", "")
        verify(attention.inGroup("reply").every(e => e.repo === "cinder-trail-lab"))
        attention.machine = linux
        compare(attention.inGroup("reply").length, 1)
        compare(attention.inGroup("done").length, 0)
        attention.repo = ""
        attention.machine = "This Mac"
        compare(attention.inGroup("reply").length, 6)
    }
    function test_viewing_never_answers() {
        verify(attention.find("D-1").isNew)
        attention.view("D-1")
        verify(!attention.find("D-1").isNew)
        compare(attention.counts("cinder-trail").reply, 6)
        verify(!attention.answer("D-1", " "))
        verify(attention.answer("D-1", "Bundled trail dataset"))
        compare(attention.find("D-1"), null)
        compare(attention.counts("cinder-trail").reply, 5)
    }
    function test_viewing_a_result_reads_it_and_a_failure_stays() {
        attention.view("a-8213")
        compare(attention.counts("cinder-trail").done, 0)
        attention.view("a-6120")
        compare(attention.counts("cinder-trail").check, 2)
        verify(attention.resolve("a-6120"))
        compare(attention.counts("cinder-trail").check, 1)
        verify(!attention.resolve("D-1"))
    }
    function test_offline_keeps_entries_and_reconnecting_loses_none() {
        attention.disconnect(linux, "14:02")
        verify(attention.find("Q-6188") !== null)
        verify(!attention.answer("Q-6188", "Compact it"))
        verify(!attention.resolve("a-6203"))
        verify(attention.reconnect(linux))
        compare(attention.entries.filter(e => e.decisionId === "Q-6188").length, 1)
        verify(attention.find("Q-1187") !== null)
        compare(attention.find("a-6203"), null)
        verify(attention.answer("Q-6188", "Compact it"))
        verify(!attention.reconnect(linux))
    }
    function test_an_answered_question_does_not_come_back() {
        verify(attention.answer("Q-6188", "Compact it"))
        attention.disconnect(linux, "14:02")
        verify(attention.reconnect(linux))
        compare(attention.find("Q-6188"), null)
        verify(attention.find("Q-1187") !== null)
        verify(attention.answer("Q-1187", "Describe this place"))
        attention.disconnect(linux, "14:20")
        attention.reconnect(linux)
        compare(attention.find("Q-1187"), null)
        compare(attention.answersOf("cinder-trail-lab", "1187").length, 1)
        compare(attention.answersOf("cinder-trail", "1187").length, 0)
    }
}
