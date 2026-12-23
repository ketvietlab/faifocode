// SPDX-License-Identifier: MPL-2.0
// How much context a team's members carry on with. With a limit, the leader and the reviewers
// compact after a turn that ends above it, and a developer starts a new context on a later wake.
// A developer also does that by turns and by rest, whatever its context limit is.
//
// 0 is a role's Native: the team sets no limit, and each conversation's own Auto-compact, as its
// provider runs it, is the only one. For turns and rest 0 is Off, since nothing else counts them.
.pragma library

var sizes = [0, 100000, 150000, 200000, 300000, 500000]
// `suggested` is where a typed number starts when the team has none.
var kinds = {
    leader: { standard: 150000, suggested: 150000, least: 100000, most: 1000000, choices: sizes, unit: "%1 tokens" },
    developer: { standard: 0, suggested: 150000, least: 100000, most: 1000000, choices: sizes, unit: "%1 tokens" },
    reviewer: { standard: 0, suggested: 150000, least: 100000, most: 1000000, choices: sizes, unit: "%1 tokens" },
    turns: { standard: 12, suggested: 12, least: 4, most: 100, choices: [8, 12, 20, 40, 0], unit: "%1 turns" },
    idle: { standard: 60, suggested: 60, least: 5, most: 1440, choices: [30, 60, 120, 240, 0], unit: "%1 minutes" }
}
var order = ["leader", "reviewer", "developer", "turns", "idle"]

function defaults() {
    var limits = {}
    order.forEach(function(kind) { limits[kind] = kinds[kind].standard })
    return limits
}
function grouped(value) { return String(value).replace(/\B(?=(\d{3})+(?!\d))/g, ",") }
// A whole number, plain or grouped by thousands ("175000", "175,000", "175.000"); else -1.
// A typed 0 is also -1: Native and Off are choices of their own.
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
function sized(kind) { return kinds[kind].choices === sizes }
function none(copy, kind) { return sized(kind) ? copy("Native") : copy("Off") }
// The choices as the closed control shows them, the default marked, then Custom….
function labels(copy, kind) {
    var rules = kinds[kind]
    return rules.choices.map(function(value) {
        return (value === 0 ? none(copy, kind) : copy(rules.unit).arg(grouped(value)))
            + (value === rules.standard ? copy(" (default)") : "")
    }).concat([copy("Custom…")])
}
function amount(copy, kind, value) {
    return value === 0 ? (sized(kind) ? copy("Native") : copy("off")) : copy(kinds[kind].unit).arg(grouped(value))
}
function brief(copy, value) {
    return value === 0 ? copy("Native") : value >= 1000000 ? value / 1000000 + "M" : value / 1000 + "k"
}
// The menu's second line.
function summary(copy, limits, reviewers) {
    var others = reviewers === 0 || limits.developer === limits.reviewer
    if (others && limits.leader === limits.developer)
        return limits.leader === 0 ? copy("Native for every role")
                                   : copy("%1 tokens for every role").arg(grouped(limits.leader))
    if (others && reviewers > 0)
        return copy("Leader %1 · Others %2").arg(brief(copy, limits.leader)).arg(brief(copy, limits.developer))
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
