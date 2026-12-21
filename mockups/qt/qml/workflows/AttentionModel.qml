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
    // Pull request state (PrStatusModel), shown on the entry of the conversation it belongs to.
    property var pulls: null
    // Builds on Runners (BuildModel); a failed one adds a line in the same way.
    property var builds: null
    // One entry for a decision and one for a conversation, led by its most urgent fact. A pull
    // request adds a line to that entry, and an entry only when the conversation has none.
    readonly property var entries: {
        const byKey = ({})
        const byChat = ({})
        const result = []
        const rank = e => groups.findIndex(g => g.id === e.group)
        for (const item of items) {
            const key = keyOf(item)
            if (byKey[key]) {
                byKey[key].also = byKey[key].also.concat([item.conversation])
                continue
            }
            const entry = Object.assign({}, item, { key: key, also: [], more: 0, requests: [], lines: [] })
            byKey[key] = entry
            const chat = item.team ? "" : item.repo + "/" + item.conversation
            const first = byChat[chat]
            if (chat && first) {
                if (rank(entry) < rank(first)) {
                    entry.more = first.more + 1
                    result[result.indexOf(first)] = entry
                    byChat[chat] = entry
                } else {
                    first.more += 1
                }
                continue
            }
            if (chat) byChat[chat] = entry
            result.push(entry)
        }
        // The conversation's entry, new only when it has none. Numbers repeat across repositories.
        function chatEntry(repo, conversation, title, machine) {
            const chat = repo + "/" + conversation
            if (!byChat[chat]) {
                byChat[chat] = { key: "chat-" + chat, own: true, group: "check", repo: repo, machine: machine, conversation: conversation,
                                 title: title, detail: "", when: "Now", also: [], more: 0, requests: [], lines: [] }
                result.push(byChat[chat])
            }
            return byChat[chat]
        }
        for (const r of pulls ? pulls.open : []) {
            if (!r.target) {
                if (pulls.listed(r))
                    result.push({ key: "choose-" + r.number, group: "check", choose: r.number, team: r.team, repo: r.repo, machine: r.machine,
                                  conversation: "", title: "Which conversation is #" + r.number + " for?", detail: r.teamTitle,
                                  when: "Now", also: [], more: 0, requests: [r.number], lines: [pulls.line(r)] })
                continue
            }
            const chat = r.repo + "/" + r.target
            // A request without news joins the entry of a question, not one made for other failures.
            if ((!byChat[chat] || byChat[chat].own) && !pulls.listed(r)) continue
            const entry = chatEntry(r.repo, r.target, r.conversationTitle, r.machine)
            entry.request = true
            entry.requests.push(r.number)
            entry.lines.push(pulls.line(r))
        }
        for (const b of builds ? builds.failed : []) {
            const entry = chatEntry(b.repo, b.conversation, b.title, b.source)
            entry.build = b.id
            entry.lines.push(builds.line(b))
        }
        for (const e of result) e.isNew = !seen[e.key]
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
        if (pulls && entry.conversation && !entry.team) pulls.read(entry.repo, entry.conversation)
        return entry
    }
    // Opening a conversation reads what it holds. A team's decision is on the team's page, so
    // its entry stays unread.
    function viewConversation(repoName, number) {
        for (const e of entries.filter(e => e.repo === repoName && e.conversation === number && !e.team))
            view(e.key)
    }
    // A pull request changed: its conversation's entry is unread again.
    function unread(number) {
        unreadEntry(entries.find(e => e.requests.includes(number)))
    }
    function unreadConversation(repoName, number) {
        unreadEntry(entries.find(e => e.repo === repoName && e.conversation === number && !e.team))
    }
    function unreadEntry(entry) {
        if (!entry || !seen[entry.key]) return
        const next = Object.assign({}, seen)
        delete next[entry.key]
        seen = next
    }
    function hasResult(repoName, number) {
        return entries.some(e => e.group === "done" && e.repo === repoName && e.conversation === number)
    }
    function answersOf(repoName, number) {
        return Object.keys(answered).map(id => answered[id]).filter(a => a.card && a.repo === repoName && a.conversation === number)
    }
    function answer(decisionId, option) {
        const entry = items.find(i => i.decisionId === decisionId)
        if (!entry || !String(option || "").trim() || offline[entry.machine]) return false
        const next = Object.assign({}, answered)
        next[decisionId] = { option: String(option).trim(), title: entry.title, repo: entry.repo, conversation: entry.conversation, card: !!entry.card }
        answered = next
        items = items.filter(i => i.decisionId !== decisionId)
        log = log.concat([decisionId + ": " + option])
        return true
    }
    // A failure leaves the list when the user retries or dismisses it. For a pull request this only
    // hides the notice until something new happens.
    function resolve(key) {
        const entry = find(key)
        if (!entry || entry.group !== "check" || offline[entry.machine]) return false
        if (entry.requests.length) pulls.dismiss(entry.requests)
        if (entry.build) builds.dismiss(entry.repo, entry.conversation)
        items = items.filter(i => keyOf(i) !== key)
        return true
    }
    function disconnect(name, lastSeen) {
        const next = Object.assign({}, offline)
        next[name] = lastSeen
        offline = next
    }
    // Everything the machine did meanwhile arrives at once. Repeats of a known decision merge, and
    // one that already has an answer does not come back.
    function reconnect(name) {
        if (!offline[name]) return false
        const next = Object.assign({}, offline)
        delete next[name]
        offline = next
        let list = items
        for (const event of name === Data.linux ? Data.attentionAfterReconnect : []) {
            if (event.add && answered[event.add.decisionId]) continue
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
