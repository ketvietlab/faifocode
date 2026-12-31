// SPDX-License-Identifier: MPL-2.0

// Independent layout landmarks. Row aliases in the fixture are test labels;
// they are not DOM IDs or input to the comparator's identity matching.
export const CONTACTS = {
  key: "contacts", parent: null, x: 16, y: 16, width: 448, height: 208,
  paddingTop: 0, rowGap: 8,
  rows: [
    { row: "row-1", parent: "contacts", action: "edit-1", y: 16 },
    { row: "row-2", parent: "contacts", action: "edit-2", y: 52 },
    { row: "row-3", parent: "contacts", action: "edit-3", y: 88 },
    { row: "row-4", parent: "contacts", action: "edit-4", y: 124 },
    { row: "row-5", parent: "contacts", action: "edit-5", y: 160 },
    { row: "row-6", parent: "contacts", action: "edit-6", y: 196 },
  ],
  rowHeight: 28,
};

const actions = ["edit-1", "edit-2", "edit-3", "edit-4", "edit-5", "edit-6"];
const all = ["contacts", ...actions];
const changes = (keys, delta) => Object.fromEntries(keys.map((key) => [key, delta]));

export const DESKTOP_CASES = {
  clean: { geometry: {}, groups: [], residuals: [], disposition: "match" },
  translation: {
    geometry: changes(all, { x: 1 }), groups: [], residuals: [], disposition: "match",
  },
  inset: {
    geometry: { contacts: { height: 12 }, ...changes(actions, { y: 12 }) },
    groups: [{ owner: "contacts", property: "padding.top", from: 0, to: 12, members: all }],
    residuals: [], disposition: "mismatch",
  },
  gap: {
    geometry: { contacts: { height: 20 }, "edit-2": { y: 4 }, "edit-3": { y: 8 },
      "edit-4": { y: 12 }, "edit-5": { y: 16 }, "edit-6": { y: 20 } },
    groups: [{ owner: "contacts", property: "rowGap", from: 8, to: 12,
      members: ["contacts", "edit-2", "edit-3", "edit-4", "edit-5", "edit-6"] }],
    residuals: [{ kind: "style", property: "color", members: ["edit-6"] }], disposition: "mismatch",
  },
  reordered: {
    geometry: { "edit-1": { y: 36 }, "edit-2": { y: -36 } },
    rows: ["row-2", "row-1", "row-3", "row-4", "row-5", "row-6"],
    moved: ["edit-1", "edit-2"], actionParents: { "edit-1": "row-1", "edit-2": "row-2" },
    groups: [], residuals: [{ kind: "order", members: ["edit-1", "edit-2"] }], disposition: "mismatch",
  },
  swapped: {
    geometry: { "edit-1": { y: 36 }, "edit-2": { y: -36 } },
    moved: ["edit-1", "edit-2"], actionParents: { "edit-1": "row-2", "edit-2": "row-1" },
    groups: [], residuals: [{ kind: "wrong-parent", members: ["edit-1", "edit-2"] }], disposition: "mismatch",
  },
  "no-ids": {
    geometry: {}, groups: [], residuals: [{ kind: "ambiguous-identity", members: actions }], disposition: "uncertain",
  },
  overflow: { geometry: {}, groups: [], residuals: [], disposition: "match" },
  "long-label": { geometry: {}, groups: [], residuals: [], disposition: "match" },
  "changed-data": {
    geometry: {}, groups: [], residuals: [{ kind: "text", members: ["edit-6"] }], disposition: "uncertain",
  },
};

export const RESPONSIVE_CASES = {
  390: { width: 358, candidateWidth: 480, geometry: changes(all, { width: 122 }),
    clipped: all, groups: [], residuals: [{ kind: "geometry", members: all }, { kind: "clipping", members: all }],
    disposition: "mismatch" },
  479: { width: 447, candidateWidth: 480, geometry: changes(all, { width: 33 }),
    clipped: all, groups: [], residuals: [{ kind: "geometry", members: all }, { kind: "clipping", members: all }],
    disposition: "mismatch" },
  480: { width: 448, candidateWidth: 448, ...DESKTOP_CASES.overflow, clipped: [] },
};

function cell(fixture, width, height, theme, state, expected, capture = true) {
  const screen = "contacts";
  const referenceRevision = "fixture-v1";
  const candidateRevision = "fixture-v2";
  return {
    key: [screen, fixture, referenceRevision, candidateRevision, state, `${width}x${height}`, theme, "en-US", 1, "reduce"].join("/"),
    screen, fixture, referenceRevision, candidateRevision, state, theme, viewport: { width, height },
    deviceScaleFactor: 1, locale: "en-US", reducedMotion: "reduce", expected, capture,
  };
}

export const MATRIX = [
  cell("overflow", 800, 600, "light", "populated", "match"),
  cell("overflow", 800, 600, "light", "restricted", "match"),
  cell("overflow", 800, 600, "dark", "populated", "match"),
  cell("overflow", 800, 600, "dark", "restricted", "match"),
  cell("overflow", 390, 844, "light", "populated", "mismatch"),
  cell("overflow", 390, 844, "light", "restricted", "mismatch"),
  cell("overflow", 390, 844, "dark", "populated", "mismatch"),
  cell("overflow", 390, 844, "dark", "restricted", "mismatch"),
  cell("overflow", 479, 844, "light", "populated", "mismatch"),
  cell("overflow", 480, 844, "light", "populated", "match"),
  cell("long-label", 390, 844, "dark", "populated", "match"),
  cell("changed-data", 800, 600, "light", "populated", "uncertain"),
  cell("clean", 390, 844, "dark", "restricted", "unverified", false),
];
