// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data

// Watching a pull request with a limit. The watch wakes one agent for a failed check, a conflict
// or a comment, a set number of times, and stops as soon as the user takes over. An event that
// repeats, or that belongs to an older commit, is written down and wakes nobody.
QtObject {
    id: model

    property var watches: ({})
    property var positions: ({})
    signal merged(int number)

    Component.onCompleted: load("")

    function load(state) {
        const next = ({})
        for (const w of Data.watches)
            next[w.number] = Object.assign({}, w, { on: false, owner: "agent", paused: "", fixTurns: 0, commentTurns: 0,
                extraTurns: 0, state: "Open", draft: w.number === Data.storyRequest, checks: "", seen: [], lastSeq: 0, log: [] })
        watches = next
        positions = ({})
        const steps = ({ watching: 5, limit: 8, yours: 9, merged: 12 })[state]
        if (steps) {
            setOn(Data.storyRequest, true)
            for (let i = 0; i < steps; ++i) next_(Data.storyRequest)
        }
    }
    function of(number) { return watches[number] || null }
    function patch(number, values) {
        const next = Object.assign({}, watches)
        next[number] = Object.assign({}, next[number], values)
        watches = next
    }
    function record(number, event, result, tone) {
        patch(number, { log: of(number).log.concat([{ at: event.at || "", text: event.text, result: result, tone: tone }]) })
    }
    function setOn(number, on) {
        const w = of(number)
        if (!w || w.on === on || w.state === "Merged") return false
        patch(number, { on: on, paused: "" })
        record(number, { text: on ? "You turned the watch on" : "You turned the watch off" }, "", "neutral")
        return true
    }
    readonly property int fixLimit: Data.fixLimit
    readonly property int commentLimit: Data.commentLimit
    // What the watch does now: off, watching, paused, limit, yours or merged.
    function status(number) {
        const w = of(number)
        if (!w) return "off"
        if (w.state === "Merged") return "merged"
        if (!w.on) return "off"
        if (w.owner === "user") return "yours"
        if (w.paused) return w.paused === "limit" ? "limit" : "paused"
        return "watching"
    }
    function receive(number, event) {
        const w = of(number)
        if (!w || !w.on || w.state === "Merged") return "off"
        if (w.seen.includes(event.id)) {
            record(number, event, "Ignored · already handled", "neutral")
            return "duplicate"
        }
        patch(number, { seen: w.seen.concat([event.id]) })
        // A push may name the commit it replaces; everything else must be about the current one.
        const late = event.kind === "push" ? event.seq < w.lastSeq : event.head !== w.head || event.seq < w.lastSeq
        if (late) {
            record(number, event, event.head !== w.head ? "Ignored · for older commit " + event.head : "Ignored · arrived late", "neutral")
            return "late"
        }
        patch(number, { lastSeq: event.seq })
        if (event.kind === "merged") {
            patch(number, { state: "Merged", checks: "Passed", paused: "" })
            record(number, event, "The watch ended", "success")
            merged(number)
            return "merged"
        }
        if (event.kind === "push") {
            patch(number, { head: event.head, checks: "Running" })
            if (event.by === "user") {
                patch(number, { owner: "user" })
                record(number, event, "You have it now · nobody is woken", "accent")
                return "takeover"
            }
            record(number, event, "New commit to watch", "neutral")
            return "push"
        }
        if (event.kind === "pass" || event.kind === "ready") {
            patch(number, event.kind === "pass" ? { checks: "Passed" } : { draft: false })
            record(number, event, "No turn needed", "success")
            return "quiet"
        }
        if (event.kind === "ci") patch(number, { checks: "Failed" })
        if (w.owner === "user") {
            record(number, event, "Not sent · you have this pull request", "accent")
            return "yours"
        }
        if (w.paused) {
            record(number, event, "Not sent · the watch is paused", "warning")
            return "paused"
        }
        const comment = event.kind === "comment"
        const used = comment ? w.commentTurns : w.fixTurns
        const limit = comment ? commentLimit : fixLimit
        if (used >= limit) {
            patch(number, { paused: "limit" })
            record(number, event, "Paused · all " + limit + (comment ? " comment" : " fix") + " turns are used", "warning")
            return "limit"
        }
        patch(number, comment ? { commentTurns: used + 1 } : { fixTurns: used + 1 })
        record(number, event, "Woke @agent/" + w.agent + " · " + (comment ? "comment" : "fix") + " turn " + (used + 1) + " of " + limit, "info")
        return "woke"
    }
    // The fixture's next event, in the order it arrives.
    function next_(number) {
        const event = nextEvent(number)
        if (!event) return ""
        const next = Object.assign({}, positions)
        next[number] = (positions[number] || 0) + 1
        positions = next
        return receive(number, event)
    }
    function nextEvent(number) { return (Data.watchEvents[number] || [])[positions[number] || 0] || null }
    function turns(number) {
        const w = of(number)
        return w ? w.fixTurns + w.commentTurns + w.extraTurns : 0
    }
    function takeOver(number) {
        if (!["watching", "paused", "limit"].includes(status(number))) return false
        patch(number, { owner: "user" })
        record(number, { text: "You took over" }, "Nobody is woken until you hand it back", "accent")
        return true
    }
    // Handing back does not replay what arrived meanwhile, and does not refill the turns.
    function handBack(number) {
        if (status(number) !== "yours") return false
        const w = of(number)
        patch(number, { owner: "agent", paused: w.fixTurns >= fixLimit ? "limit" : "" })
        record(number, { text: "You handed it back to @agent/" + w.agent }, "Only new events can wake it", "neutral")
        return true
    }
    function pause(number) {
        if (status(number) !== "watching") return false
        patch(number, { paused: "user" })
        record(number, { text: "You paused the watch" }, "", "neutral")
        return true
    }
    function resume(number) {
        if (status(number) !== "paused") return false
        patch(number, { paused: "" })
        record(number, { text: "You resumed the watch" }, "", "neutral")
        return true
    }
    // One more turn by hand. It is outside the limit and leaves the watch paused.
    function continueOnce(number) {
        if (!["limit", "paused"].includes(status(number))) return false
        const w = of(number)
        patch(number, { extraTurns: w.extraTurns + 1 })
        record(number, { text: "You continued once" }, "Woke @agent/" + w.agent + " · the watch stays paused", "info")
        return true
    }
}
