// SPDX-License-Identifier: MPL-2.0
import QtQuick

// The pages that one conversation's agent has open, as the daemon reports them
// (specs/002-agent-browser-tab-watch). Each page is one tab of the content pane; the screen adds and
// removes those tabs. Every event is simulated; no page is loaded.
QtObject {
    id: model

    // The conversation whose agent uses the browser; "" when none does.
    property string owner: ""
    property bool running: false
    property bool stopped: false
    property bool windowed: false
    // { id, title, origin, path, refused, picture, ended, filtered, opened }. `picture` is false until
    // the first one arrives. `ended` is "" while the page is open, then closed, turn_ended,
    // browser_exited or crashed. `filtered` and `opened` are what the sample page shows.
    property var pages: []
    // The page the agent used last.
    property string agentPage: ""
    // The user closed the last tab of an open page. No tab comes by itself until the next turn.
    property bool dismissed: false
    // Pages whose picture the user has seen. Only such a page has a last picture to keep.
    property var seen: ({})
    // Where the agent acted last, in the page's own pixels: { page, action, x, y }.
    property var pointer: null
    // The agent's calls in this turn, as the transcript lists them (TranscriptActivityItem). A call
    // names its target, never the text that was typed.
    property var steps: []
    // The picture arrives by itself a moment after a page opens. Review states wait instead.
    property bool playing: true

    readonly property size viewport: Qt.size(1280, 800)
    readonly property var samples: ({
        trails: { title: "Trails · Cinder Trail", origin: "http://localhost:5173", path: "/trails" },
        ridge: { title: "Ridge Loop · Cinder Trail", origin: "http://localhost:5173", path: "/trails/ridge-loop" },
        tiles: { title: "", origin: "https://tiles.example.com", path: "/preview", refused: true }
    })
    readonly property var openPages: pages.filter(p => !p.ended)
    readonly property var windowPage: {
        if (!windowed) return null
        const live = openPages.filter(p => !p.refused)
        return live.find(p => p.id === agentPage) || live[live.length - 1] || null
    }
    // The sample page the agent can type and click in.
    readonly property bool ready: openPages.some(p => p.id === "trails" && p.picture)

    // A page opened, or is over.
    signal opened(string id)
    signal finished(string id)

    function page(id) { return pages.find(p => p.id === id) || null }
    function isOpen(id) { return openPages.some(p => p.id === id) }
    function nameOf(id) { const p = page(id); return p ? p.title || p.origin.replace(/^https?:\/\//, "") : "" }
    function patch(id, values) { pages = pages.map(p => p.id === id ? Object.assign({}, p, values) : p) }
    function record(title, detail, error) {
        steps = steps.concat([{ kind: "browser", title: title, detail: detail, status: error ? "failed" : "completed", error: error || "" }])
    }

    function open(id) {
        if (!running) return
        const sample = samples[id]
        const fresh = !isOpen(id)
        pointer = null
        agentPage = id
        record("Opened", sample.origin.replace(/^https?:\/\//, "") + sample.path, sample.refused ? "browser_open: NAVIGATION_DENIED" : "")
        if (!fresh) return
        delete seen[id]
        pages = pages.filter(p => p.id !== id).concat([Object.assign(
            { id: id, refused: false, picture: false, ended: "", filtered: false, opened: false }, sample)])
        if (playing && !sample.refused) arrival.restart()
        opened(id)
    }
    function picture(id) { if (isOpen(id) && !page(id).refused) patch(id, { picture: true }) }
    function look(id) { seen[id] = true }
    function act(action, x, y, change) {
        if (!ready) return false
        agentPage = "trails"
        pointer = { page: "trails", action: action, x: x, y: y }
        patch("trails", change)
        return true
    }
    function type() { if (act("type", 470, 208, { filtered: true })) record("Typed", "“Filter trails”") }
    function click() { if (act("click", 470, 352, { opened: true })) record("Clicked", "“Ridge Loop”") }
    function close(id, why) {
        if (!isOpen(id)) return
        patch(id, { ended: why || "closed" })
        if (pointer && pointer.page === id) pointer = null
        if (agentPage === id) agentPage = openPages.length ? openPages[openPages.length - 1].id : ""
        finished(id)
    }
    function closeAll(why) {
        arrival.stop()
        openPages.map(p => p.id).forEach(id => close(id, why))
    }
    // Step 1 keeps no page after the turn, so the end of a turn closes every one.
    function end() { running = false; closeAll("turn_ended") }
    function stop() { stopped = true; end() }
    function crash() { closeAll("browser_exited") }
    function nextTurn() { running = true; stopped = false; dismissed = false; steps = [] }
    // The user closed a page's tab, and `left` others stay.
    function closedByUser(id, left) { if (!left && isOpen(id)) dismissed = true }

    property Timer arrival: Timer {
        interval: 900
        onTriggered: model.openPages.forEach(p => model.picture(p.id))
    }

    function load(step) {
        arrival.stop()
        owner = ""; running = false; stopped = false; windowed = false; pages = []; agentPage = ""
        dismissed = false; seen = {}; pointer = null; steps = []; playing = false
    }
    // A review state: "" is a watched page with the agent at work in it.
    function start(number, step, windowedSession) {
        load("")
        owner = number
        windowed = !!windowedSession
        nextTurn()
        if (step !== "idle") open(step === "refused" ? "tiles" : "trails")
        if (!["idle", "waiting", "refused"].includes(step)) {
            picture("trails")
            type()
        }
        if (["closed", "ended", "crashed"].includes(step)) look("trails")
        if (step === "pages") {
            open("ridge")
            picture("ridge")
        }
        if (step === "closed") close("trails")
        if (step === "ended") end()
        if (step === "crashed") crash()
        playing = true
    }
}
