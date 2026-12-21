// SPDX-License-Identifier: MPL-2.0
.pragma library

// A unified diff as hunks of lines, in the shape FaifoDiffView draws ({ kind, number, text }).
// A removed line has its number in the old file, every other line in the new one.
function hunksOf(diff) {
    var hunks = []
    var oldLine = 0
    var newLine = 0
    var rows = String(diff || "").split("\n")
    if (rows.length && rows[rows.length - 1] === "")
        rows.pop()
    for (var i = 0; i < rows.length; ++i) {
        var row = rows[i]
        var match = /^@@ -(\d+)(?:,\d+)? \+(\d+)(?:,\d+)? @@ ?(.*)$/.exec(row)
        if (match) {
            oldLine = Number(match[1])
            newLine = Number(match[2])
            hunks.push({ header: row, title: match[3], lines: [] })
        } else if (hunks.length) {
            var lines = hunks[hunks.length - 1].lines
            if (row.charAt(0) === "+") {
                lines.push({ kind: "add", number: newLine++, text: row.slice(1) })
            } else if (row.charAt(0) === "-") {
                lines.push({ kind: "remove", number: oldLine++, text: row.slice(1) })
            } else {
                lines.push({ kind: "context", number: newLine++, text: row.slice(1) })
                ++oldLine
            }
        }
    }
    return hunks
}

function excerpt(lines, first, last) {
    return lines.slice(first, last + 1).map(function (line) { return { kind: line.kind, text: line.text } })
}

function matchesAt(lines, start, wanted) {
    if (start + wanted.length > lines.length)
        return false
    for (var i = 0; i < wanted.length; ++i)
        if (lines[start + i].kind !== wanted[i].kind || lines[start + i].text !== wanted[i].text)
            return false
    return true
}

// Every place the excerpt appears in the hunks, compared by content and by side.
function find(hunks, wanted) {
    var found = []
    for (var h = 0; h < hunks.length; ++h)
        for (var i = 0; i < hunks[h].lines.length; ++i)
            if (matchesAt(hunks[h].lines, i, wanted))
                found.push({ hunk: h, first: i, last: i + wanted.length - 1 })
    return found
}

function range(numbers) {
    var first = numbers[0]
    var last = numbers[numbers.length - 1]
    return first === last ? "line " + first : "lines " + first + "–" + last
}

// "lines 40–42", "removed lines 43–46" or both sides, when the selection spans them.
function label(lines, first, last) {
    var picked = lines.slice(first, last + 1)
    var removed = picked.filter(function (l) { return l.kind === "remove" }).map(function (l) { return l.number })
    var kept = picked.filter(function (l) { return l.kind !== "remove" }).map(function (l) { return l.number })
    var parts = []
    if (kept.length)
        parts.push(range(kept))
    if (removed.length)
        parts.push("removed " + range(removed))
    return parts.join(" and ")
}

function sign(kind) { return kind === "add" ? "+" : kind === "remove" ? "-" : " " }
