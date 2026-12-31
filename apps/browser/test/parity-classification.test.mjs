// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import test from "node:test";
import { classifyParityRecords, summarizeParityFindings } from "../src/parity-classification.mjs";
import { normalizeParityContract } from "../src/parity-contract.mjs";
import { INVALID_PROJECTIONS, PROJECTION_CASES } from "./fixtures/design-parity/projections.mjs";
import { assertProjectionV1 } from "./fixtures/design-parity/validate-v1.mjs";

const contract = {
  version: 1, screen: "contacts", referenceRevision: "a", candidateRevision: "b", state: "populated",
};

function classify(reference, candidate, rules = [], options) {
  assertProjectionV1(reference);
  assertProjectionV1(candidate);
  return classifyParityRecords(reference, candidate, { ...contract, rules }, options);
}

for (const [name, fixture] of Object.entries(PROJECTION_CASES)) {
  test(`classifies the independent projection evidence: ${name}`, () => {
    const result = classify(fixture.reference, fixture.candidate, fixture.rules);
    assert.equal(result.disposition, fixture.disposition);
    assert.deepEqual(result.pairs.map(({ referenceId, candidateId }) => [referenceId, candidateId]), fixture.pairs);
    if (fixture.issues) {
      const keys = (projection) => new Map(projection.records.map((record) => [record.id, record.canonicalId]));
      const reference = keys(fixture.reference);
      const candidate = keys(fixture.candidate);
      assert.deepEqual(result.findings.map(({ referenceId, candidateId, aspect, disposition }) =>
        [reference.get(referenceId) ?? candidate.get(candidateId), aspect, disposition]), fixture.issues);
    }
  });
}

test("the frozen v1 validator rejects malformed inputs before the matcher test seam", () => {
  const { reference } = PROJECTION_CASES.clean;
  for (const [label, mutate, expected] of INVALID_PROJECTIONS) {
    const invalid = structuredClone(reference);
    mutate(invalid);
    assert.throws(() => classify(reference, invalid), expected, label);
  }
});

const variable = { key: "customer-name", aspect: "text", expect: "variable" };
const optional = { key: "tax", aspect: "presence", expect: "optional-extra" };

test("text rules leave independent names, role, style and aggregate changes visible", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES["unruled-text"]);
  const changes = candidate.records[1].semantic;
  changes.name = "An unrelated accessible name";
  changes.role = "link";
  changes.styles.color = "#112233";
  const result = classify(reference, candidate, [variable], { ariaChanged: true, rasterAboveThreshold: true });
  assert.equal(result.disposition, "mismatch");
  assert.deepEqual(result.findings.map(({ aspect, disposition }) => [aspect, disposition]), [
    ["role", "mismatch"], ["text", "expected"], ["name", "uncertain"], ["style", "mismatch"],
    ["aria", "uncertain"], ["raster", "uncertain"],
  ]);
  assert.deepEqual(result.findings.find(({ aspect }) => aspect === "text").fields, ["text"]);
  assert.equal(result.counts.uncertain, 3);
  for (const privateValue of ["customer-name", "An unrelated accessible name", "#112233"]) {
    assert.ok(!JSON.stringify(result).includes(privateValue));
  }
});

test("expected text accounts for a duplicate name, while exact text requires equality", () => {
  const { reference, candidate } = PROJECTION_CASES["unruled-text"];
  const variableResult = classify(reference, candidate, [variable]);
  assert.equal(variableResult.disposition, "match");
  assert.deepEqual(variableResult.findings[0].fields, ["text", "name"]);
  const exactResult = classify(reference, candidate, [{ ...variable, expect: "exact" }]);
  assert.equal(exactResult.disposition, "mismatch");
  assert.equal(exactResult.findings[0].aspect, "text");
});

test("one optional extra cannot excuse clipping, a different rule target or a missing reference field", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES["unruled-extra"]);
  candidate.records[2].layout.clipped = true;
  const result = classify(reference, candidate, [optional]);
  assert.equal(result.disposition, "mismatch");
  assert.deepEqual(result.findings.map(({ aspect, disposition }) => [aspect, disposition]), [
    ["presence", "extension"], ["clipping", "mismatch"],
  ]);
  assert.equal(classify(candidate, reference, [optional]).disposition, "mismatch");
  assert.equal(classify(reference, candidate, [{ ...optional, key: "Tax" }]).findings[0].disposition, "uncertain");
});

test("a duplicate canonical key cannot use a rule even after distinct alternate-ID matches", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES.clean);
  for (const record of [...reference.records.slice(1), ...candidate.records.slice(1)]) {
    record.canonicalId = "customer-name";
  }
  candidate.records[1].semantic.text = candidate.records[1].semantic.name = "Changed";
  const result = classify(reference, candidate, [variable]);
  assert.deepEqual(result.pairs.map(({ basis }) => basis), ["canonical-id", "test-id", "test-id"]);
  assert.equal(result.findings[0].disposition, "uncertain");
});

test("rules cannot resolve plausible replacements, duplicate keys or permission changes outside the exact key", () => {
  const { reference, candidate } = PROJECTION_CASES["conflicting-identity"];
  const result = classify(reference, candidate, [{ ...optional, key: "renamed-a" }, {
    key: "edit-a", aspect: "presence", expect: "review-rule",
  }]);
  assert.equal(result.disposition, "uncertain");
  assert.equal(result.counts.extension, 0);
  assert.equal(result.counts["rule-difference"], 0);
  const permission = PROJECTION_CASES["permission-review"];
  const restored = classify(permission.candidate, permission.reference, permission.rules);
  assert.equal(restored.disposition, "uncertain");
  assert.equal(restored.counts["rule-difference"], 1);
});

test("AS-005: changed text, an extra tax field and absent export are separate findings", () => {
  const { reference, rules: review } = PROJECTION_CASES["permission-review"];
  const { candidate } = PROJECTION_CASES["optional-field"];
  const required = { key: "export", aspect: "presence", expect: "required" };
  const table = [
    [[], ["uncertain", "mismatch", "uncertain"], "mismatch"],
    [[variable, optional], ["expected", "mismatch", "extension"], "mismatch"],
    [[variable, optional, required], ["expected", "mismatch", "extension"], "mismatch"],
    [[variable, optional, ...review], ["expected", "rule-difference", "extension"], "uncertain"],
  ];
  for (const [rules, [text, missing, extra], overall] of table) {
    const result = classify(reference, candidate, rules);
    assert.equal(result.disposition, overall);
    assert.deepEqual(result.findings.map(({ referenceId, candidateId, aspect, disposition }) =>
      [referenceId, candidateId, aspect, disposition]), [
      [9, 11, "text", text], [5, null, "presence", missing], [null, 37, "presence", extra],
    ]);
  }
});

test("a required key missing on both sides requires complete evidence to confirm absence", () => {
  const { reference, candidate } = PROJECTION_CASES.clean;
  const required = { key: "export", aspect: "presence", expect: "required" };
  assert.equal(classify(reference, candidate, [required]).disposition, "mismatch");
  assert.equal(classify(reference, PROJECTION_CASES["private-incomplete"].candidate, [required]).disposition, "unverified");
});

test("keeps incomplete coverage and uncertain evidence even when an independent mismatch wins", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES["variable-text-with-clipping"]);
  Object.assign(candidate.coverage, { complete: false, stable: false, reasons: ["mutation", "recordLimit"] });
  const result = classify(reference, candidate, [], { rasterAboveThreshold: true });
  assert.equal(result.disposition, "mismatch");
  assert.equal(result.counts.unverified, 1);
  assert.equal(result.counts.uncertain, 2);
  assert.deepEqual(result.coverage.candidate.reasons, ["mutation", "recordLimit"]);
  const permission = structuredClone(PROJECTION_CASES["permission-required"]);
  Object.assign(permission.candidate.coverage, { complete: false, reasons: ["traversalLimit"] });
  assert.equal(classify(permission.reference, permission.candidate, permission.rules).disposition, "unverified");
});

test("scoped raster remains context, and incompatible ARIA coverage is unverified", () => {
  const scoped = PROJECTION_CASES["excluded-aria"];
  assert.equal(classify(scoped.reference, scoped.candidate, [],
    { rasterAboveThreshold: true, ariaChanged: true }).disposition, "match");
  assert.equal(classify(PROJECTION_CASES.clean.reference, scoped.candidate).disposition, "unverified");
});

test("incompatible raster modes remain unverified even when both reads have full ARIA", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES.clean);
  candidate.coverage.raster = "contextOnly";
  for (const rasterAboveThreshold of [false, true]) {
    for (const [from, to] of [[reference, candidate], [candidate, reference]]) {
      const result = classify(from, to, [], { rasterAboveThreshold });
      assert.equal(result.disposition, "unverified");
      assert.deepEqual(result.findings.map(({ aspect, disposition }) => [aspect, disposition]),
        [["coverage", "unverified"]]);
    }
  }
});

test("an added anonymous layout owner remains open for geometry evidence", () => {
  const { reference, candidate } = structuredClone(PROJECTION_CASES["unruled-extra"]);
  const extra = candidate.records[2];
  extra.canonicalId = extra.component = extra.semantic = null;
  const result = classify(reference, candidate);
  assert.equal(result.disposition, "uncertain");
  assert.deepEqual(result.unmatched.candidate, [{ id: 37, reason: "layout-only" }]);
  assert.equal(result.findings[0].aspect, "layout-only");
});

test("reduces independent findings with the specified priority and preserves all counts", () => {
  const table = [
    [[], "match"], [["expected"], "match"], [["extension", "expected"], "extension"],
    [["rule-difference", "extension"], "uncertain"], [["uncertain", "extension"], "uncertain"],
    [["rule-difference", "unverified", "extension"], "unverified"],
    [["unverified", "mismatch", "uncertain", "rule-difference", "extension", "expected"], "mismatch"],
  ];
  for (const [entries, expected] of table) {
    const result = summarizeParityFindings(entries.map((disposition) => ({ disposition })));
    assert.equal(result.disposition, expected);
    for (const [kind, count] of Object.entries(result.counts)) {
      assert.equal(count, entries.filter((entry) => entry === kind).length);
    }
  }
});

test("canonical digests depend on the contract, and ignore property and rule order", () => {
  const first = normalizeParityContract({ ...contract, rules: [variable, optional] });
  const second = normalizeParityContract({
    rules: [{ expect: "optional-extra", key: "tax", aspect: "presence" }, variable],
    state: "populated", candidateRevision: "b", referenceRevision: "a", screen: "contacts", version: 1,
  });
  assert.deepEqual(first, second);
  assert.deepEqual(first.contract.rules, [variable, optional]);
  assert.equal(first.digest, "1be7b61b554a65d8446a88993e0999f18883754c9d7286077913a613515649b9");
  assert.notEqual(first.digest, normalizeParityContract({ ...contract, state: "restricted", rules: [variable, optional] }).digest);
  assert.notEqual(first.digest, normalizeParityContract({ ...contract, rules: [variable] }).digest);
  assert.equal(normalizeParityContract(contract).digest, normalizeParityContract({ ...contract, rules: [] }).digest);
});

test("strictly validates bounds, caller-only fields, labels and compatible exact-key rules", () => {
  const invalid = [
    null, [], { ...contract, version: "1" }, { ...contract, version: 2 },
    { ...contract, cursor: "cursor" }, { ...contract, screen: "" }, { ...contract, screen: "x".repeat(65) },
    { ...contract, screen: "écran" }, { ...contract, screen: "contacts\n" }, { ...contract, screen: "a/b" },
    { ...contract, state: undefined }, { ...contract, rules: null }, { ...contract, rules: {} },
    { ...contract, rules: Array(65).fill(variable) }, { ...contract, rules: Array(1) },
    { ...contract, rules: [null] }, { ...contract, rules: [variable, { ...variable, expect: "exact" }] },
    { ...contract, rules: [{ ...variable, unknown: true }] },
    { ...contract, rules: [{ ...variable, key: "*" }] },
    { ...contract, rules: [{ ...variable, key: "a.*" }] },
    { ...contract, rules: [{ ...variable, key: "key\n" }] },
    { ...contract, rules: [{ ...variable, aspect: "presence" }] },
    { ...contract, rules: [{ ...variable, aspect: "geometry" }] },
    { ...contract, rules: [{ ...optional, aspect: "text" }] },
  ];
  for (const input of invalid) {
    assert.throws(() => normalizeParityContract(input), { code: "INVALID_PARAMS" });
  }
  const rules = Array.from({ length: 64 }, (_, index) => ({ ...optional, key: `field-${index}` }));
  assert.equal(normalizeParityContract({ ...contract, screen: "x".repeat(64), rules }).contract.rules.length, 64);
});
