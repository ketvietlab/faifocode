// SPDX-License-Identifier: MPL-2.0
// How much context a team's members carry on with. The leader and the reviewers compact after
// a turn that ends above their limit; a developer never compacts and instead starts a new
// context on a later wake, by size, turns or rest. 0 turns a limit off.
.pragma library

var kinds = {
    leader: { standard: 150000, least: 100000, most: 1000000, choices: [100000, 150000, 200000, 300000, 500000], unit: "%1 tokens" },
    developer: { standard: 150000, least: 100000, most: 1000000, choices: [100000, 150000, 200000, 300000, 500000], unit: "%1 tokens" },
    reviewer: { standard: 150000, least: 100000, most: 1000000, choices: [100000, 150000, 200000, 300000, 500000], unit: "%1 tokens" },
    turns: { standard: 12, least: 4, most: 100, choices: [8, 12, 20, 40], unit: "%1 turns" },
    idle: { standard: 60, least: 5, most: 1440, choices: [30, 60, 120, 240], unit: "%1 minutes" }
}
var order = ["leader", "reviewer", "developer", "turns", "idle"]

function defaults() {
    var limits = {}
    order.forEach(function(kind) { limits[kind] = kinds[kind].standard })
    return limits
}
function grouped(value) { return String(value).replace(/\B(?=(\d{3})+(?!\d))/g, ",") }
// A whole number, plain or grouped by thousands ("175000", "175,000", "175.000"); else -1.
// A typed 0 is also -1: only the Off choice turns a limit off.
function parse(text) {
    var trimmed = String(text).trim()
    if (!/^(\d{1,9}|\d{1,3}([,. ]\d{3}){1,2})$/.test(trimmed))
        return -1
    return Number(trimmed.replace(/[,. ]/g, "")) || -1
}
// `saved` is what the team has now. The daemon takes a wider range than this form offers, so a
// value set elsewhere stays valid until it is changed here.
function valid(kind, value, saved) {
    return value === 0 || (value === saved && value > 0)
        || (value >= kinds[kind].least && value <= kinds[kind].most)
}
function same(a, b) { return order.every(function(kind) { return a[kind] === b[kind] }) }
function range(copy, kind) {
    return copy("From %1 to %2.").arg(grouped(kinds[kind].least)).arg(grouped(kinds[kind].most))
}
function error(copy, kind) {
    return copy("Enter a whole number from %1 to %2.").arg(grouped(kinds[kind].least)).arg(grouped(kinds[kind].most))
}
function amount(copy, kind, value) {
    return value === 0 ? copy("off") : copy(kinds[kind].unit).arg(grouped(value))
}
function brief(copy, value) {
    return value === 0 ? copy("off") : value >= 1000000 ? value / 1000000 + "M" : value / 1000 + "k"
}
// The menu's second line.
function summary(copy, limits, reviewers) {
    var equal = limits.leader === limits.developer && (reviewers === 0 || limits.leader === limits.reviewer)
    if (equal)
        return limits.leader === 0 ? copy("No limit for any role")
                                   : copy("%1 tokens for every role").arg(grouped(limits.leader))
    var text = copy("Leader %1 · Developers %2").arg(brief(copy, limits.leader)).arg(brief(copy, limits.developer))
    return reviewers === 0 ? text : text + copy(" · Reviewers %1").arg(brief(copy, limits.reviewer))
}
// The team's update: only what changed.
function changes(copy, before, after) {
    var names = { leader: copy("leader"), reviewer: copy("reviewers"), developer: copy("developers"),
                  turns: copy("developers"), idle: copy("developers") }
    return copy("Context limits: ") + order.filter(function(kind) { return before[kind] !== after[kind] })
        .map(function(kind) { return names[kind] + " " + amount(copy, kind, before[kind]) + " → " + amount(copy, kind, after[kind]) })
        .join(", ")
}
