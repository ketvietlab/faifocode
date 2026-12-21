// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data

// What pull requests report, for the conversations they belong to. It only keeps the current
// state: nothing here starts a turn, writes to GitHub or changes what a team does.
QtObject {
    id: model

    property var requests: ({})
    property int position: 0
    readonly property var nextEvent: Data.requestEvents[position] || null
    // Something the user may want to know. The same event never does this twice.
    signal changed(int number)
    signal merged(int number)

    Component.onCompleted: load("")

    function load(state) {
        const next = ({})
        for (const r of Data.linkedRequests)
            next[r.number] = Object.assign({ state: "Open", draft: false, review: "", conflict: false, comments: 0,
                                             last: ({}), known: [], quiet: false, target: confirmedTarget(r) }, r)
        requests = next
        position = 0
        for (const event of Data.requestEventsBefore) receive(event)
        for (let i = 0; i < (Data.requestSteps[state] || 0); ++i) step()
    }
    // The conversation a request belongs to, from a confirmed link or its only task. With more
    // than one task the user chooses; the number or the open window never decides.
    function confirmedTarget(r) {
        if (r.conversation) return r.conversation
        return r.tasks && r.tasks.length === 1 ? r.tasks[0].owner : ""
    }
    function of(number) { return requests[number] || null }
    function patch(number, values) {
        const next = Object.assign({}, requests)
        next[number] = Object.assign({}, next[number], values)
        requests = next
    }
    function step() {
        const event = nextEvent
        if (!event) return ""
        position += 1
        return receive(event)
    }
    // The next commit of one request, played out of turn; in its place later it is a repeat.
    function pushOf(number) {
        const r = of(number)
        return r && r.state === "Open" ? Data.requestEvents.find(e => e.request === number && e.kind === "push" && !r.known.includes(e.id)) || null : null
    }
    // Returns what the event did: updated, duplicate, late or closed.
    function receive(event) {
        const r = of(event.request)
        if (!r || r.state !== "Open") return "closed"
        if (r.known.includes(event.id)) return "duplicate"
        patch(event.request, { known: r.known.concat([event.id]) })
        // Checks and conflicts are about one commit. Only the current one counts.
        if (["running", "failed", "passed", "conflict"].includes(event.kind) && event.head !== r.head) return "late"
        // Each kind of news has its own order: a comment never makes a check result old.
        const about = ({ push: "commit", running: "checks", failed: "checks", passed: "checks", conflict: "conflict",
                         changes: "review", approved: "review" })[event.kind] || ""
        if (about && event.seq < (r.last[about] || 0)) return "late"
        const values = ({
            push: { head: event.head, checks: "Running", conflict: false },
            running: { checks: "Running" }, failed: { checks: "Failed" }, passed: { checks: "Passed" },
            conflict: { conflict: true }, changes: { review: "Changes requested" }, approved: { review: "Approved", draft: false },
            comment: { comments: r.comments + 1 }, merged: { state: "Merged", draft: false, checks: "Passed" }
        })[event.kind]
        const wants = ["failed", "conflict", "changes", "comment"].includes(event.kind)
        patch(event.request, Object.assign(about ? { last: Object.assign({}, r.last, { [about]: event.seq }) } : {}, values, wants ? { quiet: false } : {}))
        if (wants) changed(event.request)
        if (event.kind === "merged") merged(event.request)
        return "updated"
    }
    function hasTrouble(r) { return r.checks === "Failed" || r.conflict || r.review === "Changes requested" }
    // Whether the request alone is a reason to list its conversation.
    function listed(r) { return r.state === "Open" && !r.quiet && (hasTrouble(r) || r.comments > 0) }
    function line(r) {
        const parts = ["PR #" + r.number, "CI " + r.checks.toLowerCase()]
        if (r.conflict) parts.push("Conflicts")
        if (r.review) parts.push(r.review)
        if (r.comments) parts.push(r.comments + (r.comments === 1 ? " new comment" : " new comments"))
        if (r.team && hasTrouble(r)) parts.push(r.teamTitle + " is on it")
        return parts.join(" · ")
    }
    readonly property var open: Object.values(requests).filter(r => r.state === "Open")
    // Opening the conversation reads its comments. Failed checks stay until they pass.
    function read(repo, conversation) {
        for (const r of open) if (r.repo === repo && r.target === conversation && r.comments) patch(r.number, { comments: 0 })
    }
    // Hides the requests until they have something new. It changes nothing on them.
    function dismiss(numbers) { for (const n of numbers) patch(n, { quiet: true, comments: 0 }) }
    function choose(number, conversation) {
        const r = of(number)
        const task = r ? (r.tasks || []).find(t => t.owner === conversation) : null
        if (!task) return false
        patch(number, { target: conversation, conversationTitle: task.conversationTitle })
        return true
    }
}
