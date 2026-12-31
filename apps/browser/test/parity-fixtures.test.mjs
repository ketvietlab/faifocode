// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import test from "node:test";
import { CONTACTS, DESKTOP_CASES, MATRIX } from "./fixtures/design-parity/expected.mjs";
import { INVALID_PROJECTIONS, PROJECTION_CASES } from "./fixtures/design-parity/projections.mjs";
import { assertProjectionV1, V1_LIMITS } from "./fixtures/design-parity/validate-v1.mjs";
import { fixturePath } from "./fixtures/design-parity/site.mjs";

test("shared v1 fixtures preserve local identity, ambiguity and authored disposition examples", () => {
  for (const [name, { reference, candidate, pairs, ambiguous }] of Object.entries(PROJECTION_CASES)) {
    assertProjectionV1(reference);
    assertProjectionV1(candidate);
    for (const [column, side] of [[0, reference], [1, candidate]]) {
      const ids = side.records.map(({ id }) => id);
      const paired = pairs.map((pair) => pair[column]);
      assert.equal(new Set(paired).size, paired.length, name);
      assert.ok(paired.every((id) => ids.includes(id)), name);
      const unmatched = column === 0 ? ambiguous?.reference : ambiguous?.candidate;
      assert.ok(unmatched?.every((id) => ids.includes(id) && !paired.includes(id)) ?? true, name);
    }
  }
  const boxless = PROJECTION_CASES["boxless-declared-variant"].candidate.records;
  assert.deepEqual(boxless[0].children, [11]);
  assert.equal(boxless[1].layout, null);
  assert.equal(boxless[2].parentId, 40);
  assert.equal(boxless[2].componentParentId, 21);
});

test("shared v1 validator rejects malformed projections independently of matching", () => {
  for (const [name, change, error] of INVALID_PROJECTIONS) {
    const input = structuredClone(PROJECTION_CASES.clean.reference);
    change(input);
    assert.throws(() => assertProjectionV1(input), error, name);
  }
});

test("shared v1 validator counts encoded ARIA and distinguishes private evidence from public refs", () => {
  const projection = structuredClone(PROJECTION_CASES.clean.reference);
  const [root, row] = projection.records;
  projection.records = [root];
  root.children = [];
  for (let index = 1; index < V1_LIMITS.records; index += 1) {
    const item = structuredClone(row);
    item.id = 100 + index;
    item.semantic.publicRef = index <= 150 ? `snapshot-1:n${index}` : null;
    root.children.push(item.id);
    projection.records.push(item);
  }
  projection.coverage.visited = V1_LIMITS.visited;
  projection.coverage.retained = projection.records.length;
  projection.coverage.summaryTruncated = true;
  assertProjectionV1(projection);
  projection.records[151].semantic.publicRef = "snapshot-1:n151";
  assert.throws(() => assertProjectionV1(projection), /too many public refs/);
  projection.records[151].semantic.publicRef = null;
  projection.records.push(row);
  assert.throws(() => assertProjectionV1(projection), /records count/);

  const small = PROJECTION_CASES.clean.reference;
  const available = V1_LIMITS.bytes - Buffer.byteLength(JSON.stringify(small)) - 2;
  assertProjectionV1(small, { ariaText: "a".repeat(available) });
  assert.throws(() => assertProjectionV1(small, { ariaText: "a".repeat(available - 1) + "è" }), /byte limit/);
  assert.throws(() => assertProjectionV1(PROJECTION_CASES["excluded-aria"].candidate, { ariaText: "hidden" }), /requires full ARIA/);
});

test("matrix has exact unique keys and one deliberately uncaptured cell", () => {
  const keys = MATRIX.map(({ key }) => key);
  assert.equal(new Set(keys).size, keys.length);
  const principal = MATRIX.filter(({ fixture, viewport }) => fixture === "overflow" && [800, 390].includes(viewport.width));
  assert.equal(principal.length, 8);
  assert.deepEqual(principal.filter(({ expected }) => expected === "mismatch").map(({ viewport }) => viewport.width), [390, 390, 390, 390]);
  assert.deepEqual(MATRIX.filter(({ capture }) => !capture).map(({ expected }) => expected), ["unverified"]);
  for (const { fixture, state } of MATRIX) {
    assert.notEqual(fixturePath(fixture, "reference", state), fixturePath(fixture, "candidate", state));
  }
  assert.equal(CONTACTS.rows.length, 6);
  assert.equal(DESKTOP_CASES.inset.groups[0].members.length, 7);
  assert.deepEqual(Object.values(DESKTOP_CASES.gap.geometry).slice(1).map(({ y }) => y), [4, 8, 12, 16, 20]);
});
