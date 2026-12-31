// SPDX-License-Identifier: MPL-2.0

// Rows are declared as ordered edges: [parent ID, child ID, role, name, states, optional ref].
// Sibling order is file order, so the encoders never supply the expected topology.
const form = [
  [null, "f", "main", "Form mẫu 🧪", []],
  ["f", "n", "group", "North", []],
  ["n", "ns", "button", "Save", [], "s1:n1"],
  ["f", "s", "group", "South", []],
  ["s", "ss", "button", "Save", ["disabled"], "s1:n2"],
  ["s", "i", "textbox", '  Tên "thử" 🧪\nline\t  ', ["focused"], "snapshot-999:n48"],
];
const chain = Array.from({ length: 33 }, (_, depth) => [
  depth === 0 ? null : `d${depth - 1}`, `d${depth}`, depth === 32 ? "button" : "group",
  depth === 32 ? "Finish" : `Level ${depth}`, [],
]);

const row = (number, parent = "table", buttonId = `b${number}`) => [
  [parent, `r${number}`, "row", `B-${number}`, []],
  [`r${number}`, `k${number}`, "cell", `B-${number}`, []],
  [`r${number}`, `n${number}`, "cell", ["An", "Bình", "Châu"][number % 3], []],
  [`r${number}`, `v${number}`, "cell", "Review", []],
  [`r${number}`, buttonId, "button", "Edit", [], `snapshot-7:n${number}`],
];
const root = [null, "table", "table", "Orders", []];
const archive = ["table", "archive", "rowgroup", "Archive", []];
const rows = Array.from({ length: 250 }, (_, index) => row(index + 1));
const flatten = (groups) => [root, ...groups.flat(), archive];

// Expected page starts are expressed as ID sequences, independent of all three renderers.
// On the table, a page starts at n1 and another at b247, both inside their rows.
const tableBreaks = ["n1", ...Array.from({ length: 61 }, (_, index) => `r${4 * index + 2}`), "b247"];

export const REFERENCE = [
  { name: "form", edges: form, breaks: ["ns", "ss"], target: { parent: "s", role: "button", name: "Save", id: "ss" } },
  { name: "depth-32", edges: chain, breaks: ["d8", "d16", "d24", "d32"],
    target: { parent: "d31", role: "button", name: "Finish", id: "d32" } },
  { name: "table-250", edges: flatten(rows), breaks: tableBreaks,
    target: { parent: "r247", role: "button", name: "Edit", id: "b247" } },
];

const inserted = [row(0), ...rows];
const moved = [root, ...row(0), ...rows.slice(0, 246).flat(), ...rows.slice(247).flat(),
  archive, ...row(247, "archive")];
const replaced = [...moved.slice(0, -1), row(247, "archive", "bReplacement").at(-1)];

export const EDITS = [
  { name: "insert-first-row", edges: flatten(inserted), added: 5, removed: 0, parent: "table", id: "b247" },
  { name: "move-target-row-to-archive", edges: moved, added: 0, removed: 0, parent: "archive", id: "b247" },
  { name: "replace-identical-button", edges: replaced, added: 1, removed: 1, parent: "archive", id: "bReplacement" },
];
