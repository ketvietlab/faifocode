// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import test from "node:test";
import { matchParityRecords } from "../src/parity-matching.mjs";
import { PROJECTION_CASES } from "./fixtures/design-parity/projections.mjs";
import { assertProjectionV1 } from "./fixtures/design-parity/validate-v1.mjs";

const match = (reference, candidate) => {
  assertProjectionV1(reference);
  assertProjectionV1(candidate);
  return matchParityRecords(reference, candidate);
};
const ids = (pairs) => pairs.map(({ referenceId, candidateId }) => [referenceId, candidateId]);

for (const [name, fixture] of Object.entries(PROJECTION_CASES)) {
  test(`matches the independent projection pairs: ${name}`, () => {
    const result = match(fixture.reference, fixture.candidate);
    assert.deepEqual(ids(result.pairs), fixture.pairs);
    if (fixture.moved) {
      const byId = new Map(fixture.reference.records.map((record) => [record.id, record.canonicalId]));
      assert.deepEqual(result.observations.filter(({ aspect }) => aspect === "order")
        .map(({ referenceId }) => byId.get(referenceId)), fixture.moved);
    }
    if (fixture.ambiguous) {
      for (const side of ["reference", "candidate"]) {
        const ambiguous = result.unmatched[side]
          .filter(({ reason }) => ["competing-key", "unresolved-parent", "plausible-replacement"].includes(reason));
        assert.deepEqual(ambiguous.map(({ id }) => id), fixture.ambiguous[side]);
      }
    }
  });
}

test("honors canonical identity ahead of competing unique test and DOM IDs", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES.clean);
  const [, left, right] = candidate.records;
  [left.testId, right.testId] = [right.testId, left.testId];
  [left.domId, right.domId] = [right.domId, left.domId];
  assert.deepEqual(match(reference, candidate).pairs, [
    { referenceId: 8, candidateId: 40, basis: "canonical-id" },
    { referenceId: 9, candidateId: 11, basis: "canonical-id" },
    { referenceId: 5, candidateId: 37, basis: "canonical-id" },
  ]);
});

test("rejects competing test and DOM proposals and resolves duplicates only with stable evidence", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES.clean);
  for (const record of [...reference.records.slice(1), ...candidate.records.slice(1)]) {
    record.canonicalId = "repeated";
  }
  assert.deepEqual(match(reference, candidate).pairs.map(({ basis }) => basis),
    ["canonical-id", "test-id", "test-id"]);
  const [, left, right] = candidate.records;
  [left.domId, right.domId] = [right.domId, left.domId];
  assert.deepEqual(ids(match(reference, candidate).pairs), [[8, 40]]);
});

test("uses supporting anchors within matched parents and keeps repeated labels ambiguous", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES.clean);
  for (const record of [...reference.records.slice(1), ...candidate.records.slice(1)]) {
    record.canonicalId = record.testId = record.domId = null;
  }
  assert.deepEqual(ids(match(reference, candidate).pairs), [[8, 40]]);
  reference.records[2].semantic.name = candidate.records[2].semantic.name = "Delete";
  assert.deepEqual(match(reference, candidate).pairs.map(({ basis }) => basis),
    ["canonical-id", "role-name", "role-name"]);
  candidate.records[2].semantic.name = "Remove";
  // Edit uses role/name. The other action has no independently unique anchor.
  assert.deepEqual(ids(match(reference, candidate).pairs), [[8, 40], [9, 11]]);
});

test("supports a unique changed label within a matched parent through independent structure", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES["unruled-text"]);
  reference.records[1].canonicalId = candidate.records[1].canonicalId = null;
  assert.deepEqual(match(reference, candidate).pairs, [
    { referenceId: 8, candidateId: 40, basis: "canonical-id" },
    { referenceId: 9, candidateId: 11, basis: "structure" },
  ]);
});

test("uses explicit layout child order for boxed components and marks both endpoints of each inversion", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES.swapped);
  // The arrays can be indexed differently from ordered layout edges.
  candidate.records = [candidate.records[0], candidate.records[2], candidate.records[1]];
  assert.deepEqual(match(reference, candidate).observations
    .filter(({ aspect }) => aspect === "order")
    .map(({ referenceId }) => referenceId), [9, 5]);
});

test("reindexing boxed component records leaves their order unchanged", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES.clean);
  candidate.records = [candidate.records[0], candidate.records[2], candidate.records[1]];
  const result = match(reference, candidate);
  assert.deepEqual(ids(result.pairs), [[8, 40], [9, 11], [5, 37]]);
  assert.deepEqual(result.observations, []);
});

test("compares the projection order of boxless component siblings", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES["boxless-declared-variant"]);
  const [, referenceSection] = reference.records;
  const [, candidateSection] = candidate.records;
  candidateSection.variant = referenceSection.variant;
  reference.records.splice(2, 0, { ...referenceSection, id: 3, canonicalId: "filters" });
  candidate.records.splice(1, 0, { ...candidateSection, id: 22, canonicalId: "filters" });
  for (const projection of [reference, candidate]) {
    projection.coverage.visited += 1;
    projection.coverage.retained += 1;
  }
  assert.deepEqual(match(reference, candidate).observations.map(({ referenceId, aspect }) => [referenceId, aspect]),
    [[2, "order"], [3, "order"]]);
});

function permutation(state, count) {
  const rows = Array.from({ length: count }, (_, index) => index);
  for (let index = rows.length - 1; index > 0; index -= 1) {
    state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
    const other = state % (index + 1);
    [rows[index], rows[other]] = [rows[other], rows[index]];
  }
  return rows;
}

function sixRows(order, side, changedActions = []) {
  const fixture = PROJECTION_CASES["actions-under-wrong-rows"].reference.records;
  const [panel, row, action] = structuredClone(fixture);
  const rootId = side === "reference" ? 1 : 100;
  panel.id = rootId;
  panel.children = order.map((index) => rootId + 1 + index * 2);
  const records = order.flatMap((index, position) => {
    const id = rootId + 1 + index * 2;
    const offset = position * 24;
    const key = changedActions[index] === undefined ? `edit-${index}` : changedActions[index];
    return [
      { ...row, id, canonicalId: `row-${index}`, parentId: rootId, componentParentId: rootId, children: [id + 1],
        layout: { ...row.layout, box: { ...row.layout.box, y: 16 + offset }, offset: { x: 0, y: offset } } },
      { ...action, id: id + 1, canonicalId: key, parentId: id, componentParentId: id,
        layout: { ...action.layout, box: { ...action.layout.box, y: 16 + offset } } },
    ];
  });
  return { version: 1, records: [panel, ...records], coverage: {
    visited: 13, retained: 13, complete: true, stable: true, reasons: [], aria: "full",
    raster: "viewport", summaryTruncated: false,
  } };
}

test("SC-002: 100 seeded row permutations retain stable pairs and reject missing or duplicate identities", () => {
  const original = [0, 1, 2, 3, 4, 5];
  const reference = sixRows(original, "reference");
  const stable = [[1, 100], [2, 101], [3, 102], [4, 103], [5, 104], [6, 105], [7, 106],
    [8, 107], [9, 108], [10, 109], [11, 110], [12, 111], [13, 112]];
  const adversarial = [[1, 100], [2, 101], [4, 103], [6, 105], [8, 107], [9, 108],
    [10, 109], [11, 110], [12, 111], [13, 112]];
  const orders = new Set();
  for (let seed = 1; seed <= 100; seed += 1) {
    const order = permutation(seed, original.length);
    orders.add(order.join(","));
    assert.deepEqual(ids(match(reference, sixRows(order, "candidate")).pairs), stable, `seed ${seed}`);
    const candidate = sixRows(order, "candidate", ["edit-0", "edit-0", null]);
    assert.deepEqual(ids(match(reference, candidate).pairs), adversarial, `adversarial seed ${seed}`);
  }
  assert.ok(orders.size >= 40);
});
