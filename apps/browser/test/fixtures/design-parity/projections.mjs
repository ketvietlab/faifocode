// SPDX-License-Identifier: MPL-2.0

const zeros = { top: 0, right: 0, bottom: 0, left: 0 };

function layout(y, height, offset) {
  return {
    box: { x: 16, y, width: 240, height }, offset, padding: { ...zeros }, border: { ...zeros },
    display: "block", direction: "ltr", writingMode: "horizontal-tb", rowGap: null, columnGap: null,
    justifyContent: "normal", alignItems: "normal", overflowX: "visible", overflowY: "visible",
    scrollWidth: 240, scrollHeight: height, clipped: false,
  };
}

function semantic(role, tag, name, text = name) {
  return { role, name, text, tag, clipped: false, styles: {}, publicRef: null };
}

function item(id, fields) {
  return {
    id, parentId: null, children: [], componentParentId: null, canonicalId: null,
    testId: null, domId: null, component: null, variant: null, semantic: null, layout: null, ...fields,
  };
}

function projection(records, overrides = {}) {
  return { version: 1, records, coverage: { visited: records.length, retained: records.length,
    complete: true, stable: true, reasons: [], aria: "full", raster: "viewport", summaryTruncated: false,
    ...overrides } };
}

function panel(id, children, height = 72) {
  return item(id, { children, canonicalId: "contacts", component: "Panel",
    semantic: semantic("main", "main", "Contacts", ""), layout: layout(16, height, null) });
}

function field(id, parentId, key, label, offset, overrides = {}) {
  return item(id, { parentId, componentParentId: parentId, canonicalId: key, component: "Field",
    semantic: semantic("button", "button", label), layout: layout(16 + offset, 24, { x: 0, y: offset }), ...overrides });
}

function row(id, parentId, key, child, offset) {
  return item(id, { parentId, componentParentId: parentId, canonicalId: key, component: "Row",
    children: [child], layout: layout(16 + offset, 24, { x: 0, y: offset }) });
}

const reference = projection([
  panel(8, [9, 5]),
  field(9, 8, "edit-a", "Edit", 0, { testId: "action-a", domId: "button-a" }),
  field(5, 8, "edit-b", "Edit", 24, { testId: "action-b", domId: "button-b" }),
]);
const same = () => [panel(40, [11, 37]),
  field(11, 40, "edit-a", "Edit", 0, { testId: "action-a", domId: "button-a" }),
  field(37, 40, "edit-b", "Edit", 24, { testId: "action-b", domId: "button-b" })];

const nameReference = projection([panel(8, [9]), field(9, 8, "customer-name", "Contact A", 0)]);
const changedName = projection([panel(40, [11]), field(11, 40, "customer-name", "Contact B", 0)]);
const optionalField = field(37, 40, "tax", "Tax details", 24);
const permissionReference = projection([panel(8, [9, 5]), field(9, 8, "customer-name", "Contact A", 0),
  field(5, 8, "export", "Export", 24)]);
const reviewPermission = [{ key: "export", aspect: "presence", expect: "review-rule" }];

// Expected pairs use local IDs on each side; issue keys use authored identities.
// Both the input and the outcome can be used without the browser or matcher.
export const PROJECTION_CASES = {
  clean: { reference, candidate: projection(same()), pairs: [[8, 40], [9, 11], [5, 37]], disposition: "match" },
  "transparent-wrapper": {
    reference, candidate: projection(same(), { visited: 4 }),
    pairs: [[8, 40], [9, 11], [5, 37]], disposition: "match",
  },
  "boxless-declared-variant": {
    reference: projection([panel(8, [9]), item(2, { canonicalId: "section", component: "Section", variant: "compact",
      componentParentId: 8 }), field(9, 8, "edit-a", "Edit", 0, { componentParentId: 2 })]),
    candidate: projection([panel(40, [11]), item(21, { canonicalId: "section", component: "Section", variant: "wide",
      componentParentId: 40 }), field(11, 40, "edit-a", "Edit", 0, { componentParentId: 21 })]),
    pairs: [[8, 40], [2, 21], [9, 11]], issues: [["section", "variant", "mismatch"]], disposition: "mismatch",
  },
  swapped: {
    reference, candidate: projection([
      panel(40, [11, 37]), field(11, 40, "edit-b", "Edit", 0, { testId: "action-b", domId: "button-b" }),
      field(37, 40, "edit-a", "Edit", 24, { testId: "action-a", domId: "button-a" }),
    ]), pairs: [[8, 40], [9, 37], [5, 11]], moved: ["edit-a", "edit-b"], disposition: "mismatch",
  },
  "actions-under-wrong-rows": {
    reference: projection([panel(8, [4, 6]), row(4, 8, "row-a", 9, 0), field(9, 4, "edit-a", "Edit", 0),
      row(6, 8, "row-b", 5, 24), field(5, 6, "edit-b", "Edit", 0, { layout: layout(40, 24, { x: 0, y: 0 }) })]),
    candidate: projection([panel(40, [16, 17]), row(16, 40, "row-a", 11, 0), field(11, 16, "edit-b", "Edit", 0),
      row(17, 40, "row-b", 37, 24), field(37, 17, "edit-a", "Edit", 0, { layout: layout(40, 24, { x: 0, y: 0 }) })]),
    pairs: [[8, 40], [4, 16], [9, 37], [6, 17], [5, 11]],
    issues: [["edit-a", "wrong-parent", "mismatch"], ["edit-b", "wrong-parent", "mismatch"]], disposition: "mismatch",
  },
  duplicate: {
    reference, candidate: projection([panel(40, [11, 37]), field(11, 40, "edit-a", "Edit", 0),
      field(37, 40, "edit-a", "Edit", 24)]), pairs: [[8, 40]],
    ambiguous: { reference: [9, 5], candidate: [11, 37] }, disposition: "uncertain",
  },
  "conflicting-identity": {
    reference, candidate: projection([panel(40, [11, 37]),
      field(11, 40, "renamed-a", "Edit", 0, { testId: "action-a", domId: "button-a" }),
      field(37, 40, "edit-b", "Edit", 24, { testId: "action-b", domId: "button-b" }),
    ]), pairs: [[8, 40], [5, 37]], ambiguous: { reference: [9], candidate: [11] }, disposition: "uncertain",
  },
  "no-identities": {
    reference, candidate: projection([panel(40, [11, 37]), field(11, 40, null, "Edit", 0), field(37, 40, null, "Edit", 24)]),
    pairs: [[8, 40]], ambiguous: { reference: [9, 5], candidate: [11, 37] }, disposition: "uncertain",
  },
  "optional-field": {
    reference: nameReference, candidate: projection([panel(40, [11, 37]), changedName.records[1], optionalField]),
    rules: [{ key: "customer-name", aspect: "text", expect: "variable" }, { key: "tax", aspect: "presence", expect: "optional-extra" }],
    pairs: [[8, 40], [9, 11]], issues: [["customer-name", "text", "expected"], ["tax", "presence", "extension"]],
    disposition: "extension",
  },
  "unruled-extra": {
    reference: nameReference, candidate: projection([panel(40, [11, 37]), field(11, 40, "customer-name", "Contact A", 0), optionalField]),
    pairs: [[8, 40], [9, 11]], issues: [["tax", "presence", "uncertain"]], disposition: "uncertain",
  },
  "unruled-text": {
    reference: nameReference, candidate: changedName, pairs: [[8, 40], [9, 11]],
    issues: [["customer-name", "text", "uncertain"]], disposition: "uncertain",
  },
  "variable-text-with-clipping": {
    reference: nameReference, candidate: projection([panel(40, [11]),
      field(11, 40, "customer-name", "Contact B", 0, { layout: { ...layout(16, 24, { x: 0, y: 0 }), clipped: true } })]),
    rules: [{ key: "customer-name", aspect: "text", expect: "variable" }], pairs: [[8, 40], [9, 11]],
    issues: [["customer-name", "text", "expected"], ["customer-name", "clipping", "mismatch"]], disposition: "mismatch",
  },
  "permission-review": {
    reference: permissionReference, candidate: projection([panel(40, [11]), field(11, 40, "customer-name", "Contact A", 0)]),
    rules: reviewPermission, pairs: [[8, 40], [9, 11]], issues: [["export", "presence", "rule-difference"]], disposition: "uncertain",
  },
  "permission-required": {
    reference: permissionReference, candidate: projection([panel(40, [11]), field(11, 40, "customer-name", "Contact A", 0)]),
    rules: [{ key: "export", aspect: "presence", expect: "required" }], pairs: [[8, 40], [9, 11]],
    issues: [["export", "presence", "mismatch"]], disposition: "mismatch",
  },
  "permission-unruled": {
    reference: permissionReference, candidate: projection([panel(40, [11]), field(11, 40, "customer-name", "Contact A", 0)]),
    pairs: [[8, 40], [9, 11]], issues: [["export", "presence", "mismatch"]], disposition: "mismatch",
  },
  "summary-clipped": {
    reference, candidate: projection(same(), { summaryTruncated: true }),
    pairs: [[8, 40], [9, 11], [5, 37]], disposition: "match",
  },
  "private-incomplete": {
    reference, candidate: projection(same(), { complete: false, aria: "missing", reasons: ["byteLimit"], summaryTruncated: true }),
    pairs: [[8, 40], [9, 11], [5, 37]], disposition: "unverified",
  },
  "excluded-aria": {
    reference: projection(reference.records, { aria: "excluded", raster: "contextOnly" }),
    candidate: projection(same(), { aria: "excluded", raster: "contextOnly" }),
    pairs: [[8, 40], [9, 11], [5, 37]], disposition: "match",
  },
};

export const INVALID_PROJECTIONS = [
  ["version", (input) => { input.version = 2; }, /version/],
  ["unknown field", (input) => { input.records[0].markup = "ignored"; }, /exactly/],
  ["duplicate local ID", (input) => { input.records[1].id = 8; }, /duplicate local ID/],
  ["dangling child", (input) => { input.records[0].children.push(99); }, /invalid layout child/],
  ["boxless layout edge", (input) => { input.records[1].layout = null; }, /boxless layout edge|invalid layout child/],
  ["no offset", (input) => { input.records[1].layout.offset = null; }, /parent offset/],
  ["non-finite coordinate", (input) => { input.records[1].layout.box.x = Infinity; }, /finite number/],
  ["negative size", (input) => { input.records[1].layout.box.width = -1; }, /finite number/],
  ["layout cycle", (input) => {
    input.records[0].parentId = 9;
    input.records[0].layout.offset = { x: 0, y: 0 };
    input.records[1].children = [8];
  }, /parentId cycle/],
  ["component cycle", (input) => { input.records[0].componentParentId = 9; }, /componentParentId cycle/],
  ["wrong component parent", (input) => { input.records[0].component = null; }, /declared component parent/],
  ["retained count", (input) => { input.coverage.retained -= 1; }, /records.length/],
  ["unstable as stable", (input) => { input.coverage.reasons = ["mutation"]; }, /stable contradicts/],
  ["duplicate reasons", (input) => { input.coverage.reasons = ["mutation", "mutation"]; }, /duplicate coverage/],
  ["missing ARIA as complete", (input) => { input.coverage.aria = "missing"; }, /complete contradicts/],
  ["over byte cap", (input) => { input.records[1].semantic.name = "è".repeat(530_000); }, /byte limit/],
];
