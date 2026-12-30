// SPDX-License-Identifier: MPL-2.0
.pragma library

// Other machines for the sidebar (specs/003), by review state. A repository's key names its
// machine, because two machines can hold a repository of the same name.
function chat(number, title, status, more) {
    return Object.assign({ number: number, title: title, status: status, transcript: "short",
                           worktree: "main" }, more || {})
}

function machines(state, Status) {
    const build = {
        id: "cinder-build", name: "cinder-build", route: "SSH", status: "connected",
        repositories: [
            { name: "cinder-trail", conversations: [
                chat("2210", "Linux package smoke test", Status.Working, { worktree: "release/1.4", transcript: "running",
                                                                          provider: "Claude", providerId: "claude", model: "Opus 5.5", effort: "Medium" }),
                chat("2216", "Offline tests on ARM", Status.NeedsInput, { transcript: "question" }),
                chat("2198", "Nightly build cache", Status.Completed) ] },
            { name: "trail-tiles", conversations: [
                chat("2174", "Rebuild the map tiles", Status.Completed) ] }
        ]
    }
    const lab = {
        id: "field-lab", name: "field-lab", route: "SSH", status: "connected",
        repositories: [ { name: "sensor-gateway", conversations: [
            chat("3105", "Read the wind sensor", Status.Completed) ] } ]
    }
    if (state === "machines-reconnecting") build.status = "reconnecting"
    if (state === "machines-offline") build.status = "offline"
    if (state === "machines-update") build.status = "update"
    if (state === "machines-empty") lab.repositories = []
    if (state === "machines-folded") build.folded = true
    if (state === "machines-relay") lab.route = "Relay"
    // An SSH machine is open in one window; the others only name it.
    if (state === "machines-elsewhere") {
        lab.status = "elsewhere"
        lab.repositories = []
    }
    if (state === "machines-long") {
        build.name = "build-server-behind-the-field-office-gateway"
        build.status = "reconnecting"
    }
    return state.startsWith("machines") ? [build, lab] : []
}
