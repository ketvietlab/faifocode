// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data

// What waits for the user, across repositories and machines, by what they have to do. One
// decision counts once, wherever it shows. Looking at an entry never answers it.
QtObject {
    id: model

    property var items: []
    property var seen: ({})
    // Machines out of reach, with when they were last heard from.
    property var offline: ({})
    property string repo: ""
    property string machine: ""
    property string group: ""
    property var log: []
    // What the user answered, by decision; a conversation shows it after its question.
    property var answered: ({})
    readonly property var groups: [
        { id: "reply", title: "Needs a reply" },
        { id: "check", title: "To check" },
        { id: "done", title: "Finished, unread" }
    ]
    readonly property var entries: {
        const byKey = ({})
        const result = []
        for (const item of items) {
            const key = keyOf(item)
            if (byKey[key]) {
                byKey[key].also = byKey[key].also.concat([item.conversation])
                continue
            }
            byKey[key] = Object.assign({}, item, { key: key, also: [], isNew: !seen[key] })
            result.push(byKey[key])
        }
        return result
    }

    Component.onCompleted: load("")

    function load(state) {
        items = Data.attention
        seen = ({}); offline = ({}); answered = ({}); repo = ""; machine = ""; group = ""; log = []
        if (state === "offline" || state === "reconnected") disconnect(Data.linux, "14:02")
        if (state === "reconnected") reconnect(Data.linux)
        if (state === "empty") items = []
    }
    function keyOf(item) { return item.decisionId || item.id }
    function matching(repoName, machineName) {
        return entries.filter(e => (!repoName || e.repo === repoName) && (!machineName || e.machine === machineName))
    }
    function inGroup(id) { return matching(repo, machine).filter(e => e.group === id) }
    function counts(repoName, machineName) {
        const list = matching(repoName, machineName || "")
        return { reply: list.filter(e => e.group === "reply").length, check: list.filter(e => e.group === "check").length,
                 done: list.filter(e => e.group === "done").length, total: list.length }
    }
    function summary(repoName) {
        const c = counts(repoName)
        const parts = []
        if (c.reply) parts.push(c.reply + (c.reply === 1 ? " needs" : " need") + " a reply")
        if (c.check) parts.push(c.check + " to check")
        if (c.done) parts.push(c.done + " finished, unread")
        return parts.join(" · ")
    }
    function find(key) { return entries.find(e => e.key === key) || null }
    // The entry a conversation shows as a card, because its transcript does not hold the fact.
    function cardFor(repoName, number) {
        return entries.find(e => e.repo === repoName && e.conversation === number && e.card) || null
    }
    function show(repoName, groupId) { repo = repoName || ""; machine = ""; group = groupId || "" }

    // Opening an entry clears its unread mark. Only a finished result leaves the list with it.
    function view(key) {
        const entry = find(key)
        if (!entry) return null
        const next = Object.assign({}, seen)
        next[key] = true
        seen = next
        if (entry.group === "done") items = items.filter(i => keyOf(i) !== key)
        return entry
    }
    // Opening a conversation reads what it holds. A team's decision is on the team's page, so
    // its entry stays unread.
    function viewConversation(repoName, number) {
        for (const e of entries.filter(e => e.repo === repoName && e.conversation === number && !e.team))
            view(e.key)
    }
    function hasResult(repoName, number) {
        return entries.some(e => e.group === "done" && e.repo === repoName && e.conversation === number)
    }
    function answersOf(number) {
        return Object.keys(answered).map(id => answered[id]).filter(a => a.card && a.conversation === number)
    }
    function answer(decisionId, option) {
        const entry = entries.find(e => e.decisionId === decisionId)
        if (!entry || !String(option || "").trim() || offline[entry.machine]) return false
        const next = Object.assign({}, answered)
        next[decisionId] = { option: String(option).trim(), title: entry.title, conversation: entry.conversation, card: !!entry.card }
        answered = next
        items = items.filter(i => i.decisionId !== decisionId)
        log = log.concat([decisionId + ": " + option])
        return true
    }
    // A failure leaves the list when the user retries or dismisses it.
    function resolve(key) {
        const entry = find(key)
        if (!entry || entry.group !== "check" || offline[entry.machine]) return false
        items = items.filter(i => keyOf(i) !== key)
        return true
    }
    function disconnect(name, lastSeen) {
        const next = Object.assign({}, offline)
        next[name] = lastSeen
        offline = next
    }
    // Everything the machine did meanwhile arrives at once; repeats of a known decision merge.
    function reconnect(name) {
        if (!offline[name]) return false
        const next = Object.assign({}, offline)
        delete next[name]
        offline = next
        let list = items
        for (const event of name === Data.linux ? Data.attentionAfterReconnect : []) {
            if (event.add && !list.some(i => i.id === event.add.id)) list = list.concat([event.add])
            if (event.resolve) {
                list = list.filter(i => i.id !== event.resolve)
                log = log.concat([event.text])
            }
        }
        items = list
        return true
    }
}
