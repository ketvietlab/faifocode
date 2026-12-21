// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data
import "DiffLines.js" as Lines

// The user's own notes on a diff, gathered and sent to one conversation as one batch. The diff is a
// worktree's, or a pull request's at one commit; `worktree` is the key of either. A note keeps the lines it was written on, so a diff that changed underneath is noticed by
// content and not only by line number. Fixture only: `received` stands for the agent's inbox.
QtObject {
    id: model

    property var sets: ({})
    property var notes: []
    property int serial: 0
    // The batch a worktree is sending, or could not confirm: { id, status, target, notes, text }.
    // status: sending, failed (it never left) or unconfirmed (it left, no receipt came back).
    // `left` stays set once a try may have arrived, so a later failure does not unlock the batch.
    property var outgoing: ({})
    property int batchSerial: 0
    // By inboxKey(): conversation numbers repeat across repositories.
    property var received: ({})
    property var sent: []
    // How the next batch that is sent ends: "ok", "offline" or "lost" (the receipt is lost).
    property string nextOutcome: "ok"
    property bool autoplay: true
    property Timer clock: Timer {
        interval: 700
        // Batches of several diffs can be on their way; each gets its own turn.
        onTriggered: {
            model.finishSending()
            if (model.sending()) start()
        }
    }
    signal delivered(string worktree, var batch)

    Component.onCompleted: load("")

    function load(state) {
        clock.stop()
        notes = []; outgoing = ({}); received = ({}); sent = []; serial = 0; batchSerial = 0; nextOutcome = "ok"
        const story = Object.assign({}, Data.reviewSet, { files: Data.reviewFiles("first"), target: Data.reviewSet.owner })
        sets = ({ [story.worktree]: story })
        if (!state) return
        for (const note of Data.sampleNotes)
            addNote(story.worktree, note.path, note.hunk, note.first, note.last, note.text)
        if (state === "changed") setVersion(story.worktree, "edited")
        if (["failed", "unconfirmed", "sent"].includes(state)) {
            nextOutcome = ({ failed: "offline", unconfirmed: "lost", sent: "ok" })[state]
            send(story.worktree)
            finishSending()
        }
    }
    // Branch names repeat across repositories; the story's repository keeps the plain name. Git
    // allows no ":" in a branch, so "a/b" there and branch b of repository a stay two keys.
    function keyFor(repo, branch) { return repo === Data.reviewSet.repo ? branch : repo + ":" + branch }
    function inboxKey(repo, number) { return repo + "/" + number }
    function receivedBy(repo, number) { return received[inboxKey(repo, number)] || [] }
    // Whether a conversation is in a turn, which decides if notes wait for its end.
    function setBusy(repo, number, busy) {
        const next = ({})
        for (const key of Object.keys(sets))
            next[key] = sets[key].repo !== repo ? sets[key] : Object.assign({}, sets[key], {
                targets: sets[key].targets.map(t => t.number === number ? Object.assign({}, t, { busy: busy }) : t) })
        sets = next
    }
    // A worktree without review data of its own takes the given files. Every conversation that
    // opens its diff can get the notes; the last one that did is the target until the user picks.
    function ensure(repo, conversation, files) {
        const key = keyFor(repo, conversation.worktree)
        const known = sets[key]
        const target = { number: conversation.number, title: conversation.title, role: "This conversation", busy: false }
        if (known && (known.review || locked(key))) return
        const targets = known ? known.targets : []
        const next = Object.assign({}, sets)
        next[key] = Object.assign({ worktree: key, branch: conversation.worktree, repo: repo, task: "", request: 0, version: "first", files: files, review: null },
                                  known || {}, { owner: target.number, target: target.number,
                                  targets: [target].concat(targets.filter(t => t.number !== target.number)
                                                                  .map(t => Object.assign({}, t, { role: "Same worktree" }))) })
        sets = next
    }
    // `request` is { key, slug, request, title, repo, base, branch, commit, targets, target, review }. A
    // diff that is `reading`, or has notes, stays at its commit; the user moves to a newer one.
    function openRequest(request, files, reading) {
        const known = sets[request.key]
        const stays = !!known && (reading || notesOf(request.key).length > 0)
        const next = Object.assign({}, sets)
        next[request.key] = stays ? Object.assign({}, known, { targets: request.targets, target: known.target || request.target })
                                  : Object.assign({ worktree: request.key, version: request.commit, files: files }, request)
        sets = next
    }
    // A worktree that is gone takes its diff and its notes with it. What was sent stays sent.
    function forget(worktree) {
        const next = Object.assign({}, sets)
        delete next[worktree]
        sets = next
        notes = notes.filter(n => n.worktree !== worktree)
        sent = sent.filter(b => b.worktree !== worktree)
        setOutgoing(worktree, null)
    }
    // What the notes are about. A batch that may have arrived stays about the commit it was sent for.
    function reference(worktree) {
        const set = setOf(worktree)
        if (!set) return ""
        if (!set.slug) return (set.repo === Data.reviewSet.repo ? "" : set.repo + "/") + set.branch + (set.request ? " · #" + set.request : "")
        return set.slug + " #" + set.request + " at commit " + (locked(worktree) ? outgoing[worktree].version : set.version)
    }
    function setOf(worktree) { return sets[worktree] || null }
    function pathOf(file) { return (file.path ? file.path + "/" : "") + file.name }
    function fileOf(worktree, path) {
        const set = setOf(worktree)
        return set ? set.files.find(f => pathOf(f) === path) || null : null
    }
    function hunksOf(worktree, path) {
        const file = fileOf(worktree, path)
        return file ? Lines.hunksOf(file.diff) : []
    }
    function notesOf(worktree) { return notes.filter(n => n.worktree === worktree) }
    function staleOf(worktree) { return notesOf(worktree).filter(n => n.stale) }
    function fileCount(worktree) { return new Set(notesOf(worktree).map(n => n.path)).size }
    // Once a batch may have arrived, its notes stay as they were sent until that is known.
    function locked(worktree) {
        const batch = outgoing[worktree]
        return !!batch && batch.status !== "failed"
    }

    function placed(worktree, path, hunk, first, last) {
        const lines = (hunksOf(worktree, path)[hunk] || { lines: [] }).lines
        const from = Math.min(first, last)
        const to = Math.max(first, last)
        if (from < 0 || to >= lines.length) return null
        return { path: path, hunk: hunk, first: from, last: to, label: Lines.label(lines, from, to),
                 excerpt: Lines.excerpt(lines, from, to), stale: false, moved: false,
                 commit: setOf(worktree).slug ? setOf(worktree).version : "" }
    }
    function addNote(worktree, path, hunk, first, last, text) {
        const place = placed(worktree, path, hunk, first, last)
        if (!place || !text.trim() || locked(worktree)) return ""
        const id = "n" + (++serial)
        notes = notes.concat([Object.assign({ id: id, worktree: worktree, text: text.trim() }, place)])
        return id
    }
    function editNote(id, text) {
        const note = notes.find(n => n.id === id)
        if (!note || !text.trim() || locked(note.worktree)) return false
        notes = notes.map(n => n.id === id ? Object.assign({}, n, { text: text.trim() }) : n)
        return true
    }
    function removeNote(id) {
        const note = notes.find(n => n.id === id)
        if (!note || locked(note.worktree)) return false
        notes = notes.filter(n => n.id !== id)
        if (!notesOf(note.worktree).length) setOutgoing(note.worktree, null)
        return true
    }
    // Puts a note whose lines changed onto the lines the user picked again.
    function reselect(id, path, hunk, first, last) {
        const note = notes.find(n => n.id === id)
        const place = note && !locked(note.worktree) ? placed(note.worktree, path, hunk, first, last) : null
        if (!place) return false
        notes = notes.map(n => n.id === id ? Object.assign({}, n, place) : n)
        return true
    }
    // The diff changed. A note follows its lines only while they appear exactly once.
    function setVersion(worktree, version) { setFiles(worktree, Data.reviewFiles(version), version) }
    function setFiles(worktree, files, version) {
        const next = Object.assign({}, sets)
        next[worktree] = Object.assign({}, next[worktree], { files: files, version: version })
        sets = next
        notes = notes.map(note => {
            if (note.worktree !== worktree) return note
            const hunks = hunksOf(worktree, note.path)
            const found = Lines.find(hunks, note.excerpt)
            if (found.length !== 1) return Object.assign({}, note, { stale: true, moved: false })
            const place = placed(worktree, note.path, found[0].hunk, found[0].first, found[0].last)
            return Object.assign({}, note, place, { moved: note.moved || place.label !== note.label })
        })
    }

    function targetOf(worktree) {
        const set = setOf(worktree)
        return set ? set.targets.find(t => t.number === set.target) || null : null
    }
    function setTarget(worktree, number) {
        const set = setOf(worktree)
        if (!set || locked(worktree) || !set.targets.some(t => t.number === number)) return false
        const next = Object.assign({}, sets)
        next[worktree] = Object.assign({}, set, { target: number })
        sets = next
        return true
    }
    function message(worktree) {
        const set = setOf(worktree)
        if (!set) return ""
        const parts = ["Notes on " + reference(worktree) + ":"]
        notesOf(worktree).forEach((note, index) => {
            parts.push((index + 1) + ". " + note.path + ", " + note.label + "\n"
                       + note.excerpt.map(l => "   " + Lines.sign(l.kind) + l.text).join("\n") + "\n   " + note.text)
        })
        return parts.join("\n\n")
    }
    // Why the batch cannot be sent, or "".
    function blocker(worktree) {
        const count = notesOf(worktree).length
        const stale = staleOf(worktree).length
        const batch = outgoing[worktree]
        if (!count) return "Add a note first."
        if (batch && batch.status === "sending") return "Sending…"
        if (stale && !locked(worktree)) return stale === 1 ? "1 note needs its lines selected again." : stale + " notes need their lines selected again."
        if (!targetOf(worktree)) return "Choose who gets the notes."
        return ""
    }
    function setOutgoing(worktree, batch) {
        const next = Object.assign({}, outgoing)
        if (batch) next[worktree] = batch
        else delete next[worktree]
        outgoing = next
    }
    // Sends the notes, or sends them again. A second try keeps the batch's id: the receiver
    // drops an id it already has.
    function send(worktree) {
        if (blocker(worktree)) return false
        const before = outgoing[worktree]
        const batch = before && before.status === "unconfirmed" ? Object.assign({}, before, { status: "sending", outcome: nextOutcome, left: true })
            : { id: before ? before.id : "B-" + (++batchSerial), status: "sending", outcome: nextOutcome, target: setOf(worktree).target,
                version: setOf(worktree).version, notes: notesOf(worktree), text: message(worktree) }
        nextOutcome = "ok"
        setOutgoing(worktree, batch)
        if (autoplay && !clock.running) clock.start()
        return true
    }
    // The diff whose batch is on its way, the oldest first, or "".
    function sending() { return Object.keys(outgoing).find(w => outgoing[w].status === "sending") || "" }
    function finishSending() {
        const worktree = sending()
        if (!worktree) return
        const batch = outgoing[worktree]
        const outcome = batch.outcome
        if (outcome === "offline") {
            setOutgoing(worktree, Object.assign({}, batch, { status: batch.left ? "unconfirmed" : "failed" }))
            return
        }
        const repo = setOf(worktree).repo
        const source = setOf(worktree).slug ? "#" + setOf(worktree).request + " at " + batch.version : "the diff"
        const inbox = receivedBy(repo, batch.target)
        const busy = !!(setOf(worktree).targets.find(t => t.number === batch.target) || {}).busy
        if (!inbox.some(b => b.id === batch.id)) {
            const next = Object.assign({}, received)
            next[inboxKey(repo, batch.target)] = inbox.concat([{ id: batch.id, worktree: worktree, text: batch.text, count: batch.notes.length, source: source, queued: busy }])
            received = next
        }
        if (outcome === "lost") {
            setOutgoing(worktree, Object.assign({}, batch, { status: "unconfirmed" }))
            return
        }
        const ids = batch.notes.map(n => n.id)
        notes = notes.filter(n => !ids.includes(n.id))
        setOutgoing(worktree, null)
        const receipt = { id: batch.id, worktree: worktree, target: batch.target, count: ids.length, text: batch.text, queued: busy }
        sent = sent.concat([receipt])
        delivered(worktree, receipt)
    }
    function lastSent(worktree) {
        const mine = sent.filter(b => b.worktree === worktree)
        return mine.length ? mine[mine.length - 1] : null
    }
}
