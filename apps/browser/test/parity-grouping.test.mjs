// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { mkdtemp, rm } from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { BrowserService } from "../src/browser-service.mjs";
import { compareParityEvidence, explainParity } from "../src/parity-comparison.mjs";
import { DESKTOP_CASES, RESPONSIVE_CASES } from "./fixtures/design-parity/expected.mjs";
import { PROJECTION_CASES } from "./fixtures/design-parity/projections.mjs";
import { fixturePath, startParityFixture } from "./fixtures/design-parity/site.mjs";

const contract = {
  version: 1, screen: "contacts", referenceRevision: "a", candidateRevision: "b", state: "populated",
};

// Real collector evidence for two sides read in one session.
async function open(t, viewport = { width: 800, height: 600 }) {
  const site = await startParityFixture();
  const diffs = await mkdtemp(path.join(os.tmpdir(), "parity-grouping-"));
  const service = new BrowserService({ engine: { preference: "playwright", allowDownload: false }, windowRequested: false });
  t.after(async () => {
    try { await service.close(); } finally {
      await site.close();
      await rm(diffs, { recursive: true, force: true });
    }
  });
  const { sessionId } = await service.createSession({ viewport,
    allowedOrigins: [site.origin], reducedMotion: "reduce" });
  const { pageId } = await service.open({ sessionId, url: site.origin + fixturePath("clean", "reference", "populated") });
  const { page } = service.sessions.get(sessionId).pages.get(pageId);
  let sequence = 0;
  const read = async (options) => {
    const snapshot = await service.observe({ sessionId, pageId, includeScreenshot: true, parity: true, ...options });
    return service.loadParityEvidence("Fixture", snapshot);
  };
  const compare = async (load, options = { rootSelector: "main" }) => {
    await load("reference");
    const reference = await read(options);
    await load("candidate");
    const candidate = await read(options);
    return { reference, candidate, report: await compareParityEvidence({
      reference, candidate, contract, diffPath: path.join(diffs, `${++sequence}.png`) }) };
  };
  return {
    fixture: (name, options) => compare((side) => page.goto(site.origin + fixturePath(name, side, "populated")), options),
    // `html` is one document, or a [reference, candidate] pair.
    content: (html, referenceStyle, candidateStyle, options) => compare((side) => page.setContent(
      `<style>* { box-sizing: border-box; margin: 0; } button { display: block; width: 100px; height: 20px; }
       ${side === "reference" ? referenceStyle : `${referenceStyle} ${candidateStyle}`}</style>${
        Array.isArray(html) ? html[side === "reference" ? 0 : 1] : html}`), options),
  };
}

// Reports use side-local IDs. Tests name records by their authored identity.
function view({ reference, report }) {
  const keys = new Map(reference.projection.records.map((record) => [record.id, record.canonicalId]));
  const byId = new Map(report.findings.map((finding) => [finding.id, finding]));
  const key = (id) => keys.get(byId.get(id).referenceId);
  return {
    groups: report.groups.map((group) => ({
      basis: group.basis, owner: keys.get(group.referenceId),
      properties: group.measurements.map(({ property }) => property), members: group.members.map(key).sort(),
    })),
    geometry: report.findings.filter(({ aspect }) => aspect === "geometry"),
    residuals: report.residuals.map((id) => [key(id), byId.get(id).aspect, byId.get(id).reason]),
    of: (name) => report.findings.find(({ aspect, referenceId }) => aspect === "geometry" && keys.get(referenceId) === name),
  };
}

const sorted = (values) => [...values].sort();

test("explains the controlled layout perturbations once and keeps raw evidence", async (t) => {
  const { fixture } = await open(t);

  await t.test("inset", async () => {
    const result = await fixture("inset");
    const { groups, geometry, residuals } = view(result);
    assert.deepEqual(groups, [{ basis: "inset", owner: "contacts", properties: ["padding.top"],
      members: sorted(DESKTOP_CASES.inset.groups[0].members) }]);
    const { report } = result;
    assert.equal(report.disposition, "mismatch");
    assert.equal(geometry.length, 7);
    assert.deepEqual(residuals, []);
    assert.equal(report.raw.status, "failed");
    assert.deepEqual(report.raw.summary.byKind, { geometry: 7 });
    assert.deepEqual(sorted(geometry.flatMap(({ rawFindingIds }) => rawFindingIds)), [1, 2, 3, 4, 5, 6, 7]);
    assert.deepEqual(report.groups[0].measurements, [{ property: "padding.top", expected: 0, actual: 12 }]);
    assert.ok(!JSON.stringify(report.raw.findings).match(/Edit|contacts/));
  });

  await t.test("gap keeps the independent color change", async () => {
    const result = await fixture("gap");
    const { groups, residuals, of } = view(result);
    assert.deepEqual(groups, [{ basis: "gap", owner: "contacts", properties: ["rowGap"],
      members: sorted(DESKTOP_CASES.gap.groups[0].members) }]);
    assert.deepEqual([2, 3, 4, 5, 6].map((index) => of(`edit-${index}`).explained.y), [4, 8, 12, 16, 20]);
    assert.deepEqual(of("contacts").explained, { height: 20 });
    assert.deepEqual(residuals, [["edit-6", "style", undefined]]);
    assert.deepEqual(result.report.findings.find(({ aspect }) => aspect === "style").fields, ["color"]);
    assert.deepEqual(result.report.raw.summary.byKind, { geometry: 6, style: 1 });
  });

  await t.test("an unfiltered whole page read groups the same inset", async () => {
    const { report } = await fixture("inset", {});
    assert.equal(report.groups.length, 1);
    assert.equal(report.groups[0].basis, "inset");
    assert.equal(report.coverage.reference.raster, "viewport");
    // The shifted controls change fewer pixels than the raster threshold.
    assert.ok(report.raw.raster.differentPixels > 0);
    assert.ok(report.findings.every(({ aspect }) => aspect === "geometry"));
  });

  await t.test("legacy controls stay clean", async () => {
    for (const name of ["clean", "translation"]) {
      const { report } = await fixture(name);
      assert.equal(report.disposition, "match", name);
      assert.deepEqual([report.groups, report.findings], [[], []], name);
    }
  });

  await t.test("mobile overflow, missing identity and changed data gain no layout group", async () => {
    const narrow = await open(t, { width: 390, height: 844 });
    const overflow = view(await narrow.fixture("overflow"));
    assert.deepEqual(overflow.groups, []);
    assert.deepEqual(overflow.geometry.map(({ delta }) => delta.width), Array(7).fill(RESPONSIVE_CASES[390].geometry.contacts.width));
    // Clipping stays independent on the list, its six declared rows and their actions.
    const clipped = overflow.residuals.filter(([, aspect]) => aspect === "clipping").map(([key]) => key);
    assert.equal(clipped.length, 13);
    assert.ok(RESPONSIVE_CASES[390].clipped.every((key) => clipped.includes(key)));
    for (const name of ["no-ids", "changed-data"]) {
      const { report } = await fixture(name);
      assert.deepEqual([report.disposition, report.groups], ["uncertain", []], name);
    }
  });

  await t.test("reordered and swapped rows are not explained by layout properties", async () => {
    const reordered = view(await fixture("reordered"));
    assert.deepEqual(reordered.groups, []);
    assert.deepEqual(reordered.geometry.map(({ reason, delta }) => [reason, delta.y]), [["order", 36], ["order", -36]]);
    assert.ok(reordered.geometry.every(({ relatedFindingIds }) => relatedFindingIds.length > 0));
    const swapped = view(await fixture("swapped"));
    assert.deepEqual(swapped.groups, []);
    assert.deepEqual(swapped.geometry.map(({ reason }) => reason), ["wrong-parent", "wrong-parent"]);
  });
});

const list = `<main data-canonical-id="page"><section data-canonical-id="list">
  <div><button data-canonical-id="a">A</button></div>
  <div><button data-canonical-id="b">B</button></div>
  <div><button data-canonical-id="c">C</button></div></section></main>`;
const stack = "section { display: flex; flex-direction: column; gap: 8px; width: 200px; }";

test("separates measured causes from uncertain movement in real layouts", async (t) => {
  const { content } = await open(t);

  await t.test("gap across anonymous row wrappers", async () => {
    const result = await content(list, stack, "section { gap: 12px; }");
    const { groups, residuals } = view(result);
    assert.deepEqual(groups, [{ basis: "gap", owner: "list", properties: ["rowGap"], members: ["b", "c", "list", "page"] }]);
    assert.deepEqual(residuals, []);
    assert.ok(result.report.informational.length > 0);
  });

  await t.test("column gap", async () => {
    const { groups } = view(await content(list, "section { display: flex; gap: 8px; width: 400px; }",
      "section { gap: 12px; }"));
    assert.deepEqual(groups, [{ basis: "gap", owner: "list", properties: ["columnGap"], members: ["b", "c"] }]);
  });

  await t.test("mixed axes split one finding", async () => {
    const result = await content(list, stack,
      "section { padding-top: 12px; } [data-canonical-id=c] { position: relative; left: 5px; }");
    const { of, residuals } = view(result);
    assert.deepEqual(of("c").explained, { y: 12 });
    assert.deepEqual(of("c").residual, { x: 5 });
    assert.equal(of("c").reason, "unmeasured-cause");
    assert.ok(residuals.some(([name]) => name === "c"));
  });

  await t.test("a left inset explains offsets and filled widths", async () => {
    const rows = `<main data-canonical-id="page"><section data-canonical-id="list">
      <button data-canonical-id="a">A</button><button data-canonical-id="b">B</button></section></main>`;
    const result = await content(rows, "section { width: 200px; } button { width: 100%; }", "section { padding-left: 12px; }");
    const { groups, of, residuals } = view(result);
    assert.deepEqual(groups, [{ basis: "inset", owner: "list", properties: ["padding.left"], members: ["a", "b"] }]);
    assert.deepEqual(of("a").explained, { x: 12, width: -12 });
    assert.deepEqual(residuals, []);
  });

  await t.test("a shifted parent correlates its children without naming a property", async () => {
    const result = await content(list, stack, "section { position: relative; top: 30px; }");
    const { groups, of } = view(result);
    assert.deepEqual(groups, [{ basis: "parent-shift", owner: "list", properties: ["offset.y"], members: ["a", "b", "c"] }]);
    assert.equal(result.report.groups[0].certain, false);
    assert.equal(of("list").groupId, null);
    assert.equal(of("list").reason, "unmeasured-cause");
  });

  await t.test("unmeasured child margins never become a gap", async () => {
    const { groups, geometry } = view(await content(list, stack, "div + div { margin-top: 4px; }"));
    assert.ok(groups.every(({ basis }) => basis !== "gap" && basis !== "inset"));
    assert.equal(geometry.filter(({ reason }) => reason === "unmeasured-cause").length, geometry.length);
  });

  await t.test("competing inset and gap changes stay uncertain", async () => {
    const { of } = view(await content(list, stack, "section { gap: 12px; padding-top: 12px; }"));
    assert.equal(of("b").groupId, null);
    assert.equal(of("b").reason, "competing-causes");
    assert.deepEqual(of("b").candidateCauses.map(({ basis }) => basis), ["inset", "gap"]);
    assert.deepEqual(of("a").explained, { y: 12 });
  });

  await t.test("a wrapping stack is not explained by its gap", async () => {
    const { groups, geometry } = view(await content(list,
      "section { display: flex; flex-wrap: wrap; gap: 8px; width: 220px; }", "section { gap: 12px; }"));
    assert.ok(groups.every(({ basis }) => basis !== "gap"));
    assert.ok(geometry.length > 0);
  });

  await t.test("a transparent wrapper carries no penalty", async () => {
    const plain = `<main data-canonical-id="page"><button data-canonical-id="a">A</button></main>`;
    const { report } = await content(`${plain}`, "main { width: 100px; }", "");
    assert.equal(report.disposition, "match");
    const wrapped = explainParity(PROJECTION_CASES.clean.reference, withWrapper(PROJECTION_CASES.clean.candidate), contract);
    assert.equal(wrapped.disposition, "match");
    assert.equal(wrapped.informational.length, 1);
  });

  await t.test("accessibility and role changes stay outside the layout group", async () => {
    const changedRole = list.replace('<button data-canonical-id="b">', '<button role="switch" data-canonical-id="b">');
    const result = await content([list, changedRole], stack, "section { padding-top: 12px; }");
    const { report } = result;
    assert.deepEqual(view(result).groups.map(({ basis }) => basis), ["inset"]);
    for (const aspect of ["role", "aria"]) {
      const finding = report.findings.find((item) => item.aspect === aspect);
      assert.ok(finding && finding.groupId === undefined && report.residuals.includes(finding.id), aspect);
      assert.ok(report.groups.every(({ members }) => !members.includes(finding.id)), aspect);
    }
    assert.equal(report.raw.summary.byKind["accessibility-tree"], 1);
  });

  await t.test("a renamed row leaves its content unresolved, not reparented", async () => {
    const row = `<main data-canonical-id="page"><div data-canonical-id="row-a"><button data-canonical-id="a">A</button></div></main>`;
    const result = await content([row, row.replace("row-a", "row-x")], "",
      "[data-canonical-id=row-x] { position: relative; top: 36px; }");
    const finding = view(result).of("a");
    assert.equal(finding.reason, "unresolved-parent");
    assert.equal(finding.groupId, null);
    assert.deepEqual(finding.relatedFindingIds.map((id) =>
      result.report.findings.find((item) => item.id === id).aspect), ["unresolved-parent"]);
  });

  await t.test("content of a reparented non-semantic container is linked to it", async () => {
    const a = `<div data-canonical-id="row-a"><button data-canonical-id="a">A</button></div>`;
    const b = `<button data-canonical-id="b">B</button>`;
    const result = await content([`<main data-canonical-id="page">${a}<div data-canonical-id="row-b">${b}</div></main>`,
      `<main data-canonical-id="page"><div data-canonical-id="row-b">${b}${a}</div></main>`], "", "");
    const finding = view(result).of("a");
    assert.equal(finding.reason, "wrong-parent");
    assert.ok(finding.relatedFindingIds.map((id) => result.report.findings.find((item) => item.id === id))
      .some(({ aspect }) => aspect === "wrong-parent"));
  });

  await t.test("a blocked environment keeps the report shape and claims nothing", async () => {
    const { reference, candidate, report } = await content(list, stack, "");
    const dark = { ...candidate, capture: { ...candidate.capture,
      environment: { ...candidate.capture.environment, theme: "dark" } } };
    const blocked = await compareParityEvidence({ reference, candidate: dark, contract, diffPath: "unused.png" });
    assert.equal(blocked.disposition, "unverified");
    assert.deepEqual(blocked.raw, { status: "blocked", environmentMismatch: ["theme"] });
    assert.deepEqual(Object.keys(blocked).sort(), Object.keys(report).sort());
    assert.deepEqual(blocked.totals, { findings: 0, grouped: 0, groups: 0, residuals: 0 });
    assert.deepEqual(blocked.counts, report.counts);
  });

  await t.test("different scope modes cannot be compared", async () => {
    const first = await content(list, stack, "");
    const other = await content(list, stack, "", {});
    await assert.rejects(compareParityEvidence({ reference: first.reference, candidate: other.candidate, contract,
      diffPath: "unused.png" }), { code: "EVIDENCE_MISMATCH" });
  });
});

// Adds an anonymous box around one control, present on the candidate only.
function withWrapper(projection) {
  const copy = structuredClone(projection);
  const child = copy.records.find(({ canonicalId }) => canonicalId === "edit-b");
  const parent = copy.records.find(({ id }) => id === child.parentId);
  const wrapper = { ...structuredClone(child), id: 90, canonicalId: null, testId: null, domId: null,
    component: null, variant: null, semantic: null, children: [child.id] };
  parent.children[parent.children.indexOf(child.id)] = 90;
  child.parentId = 90;
  child.layout.offset = { x: 0, y: 0 };
  copy.records.splice(copy.records.indexOf(child), 0, wrapper);
  copy.coverage.retained += 1;
  copy.coverage.visited += 1;
  return copy;
}

test("claims no cause from cut or unstable evidence", () => {
  const { reference } = PROJECTION_CASES.clean;
  const candidate = structuredClone(PROJECTION_CASES.clean.candidate);
  candidate.records[0].layout.padding.top = 12;
  for (const record of candidate.records.slice(1)) record.layout.box.y += 12;
  const full = explainParity(reference, candidate, contract);
  assert.deepEqual(full.groups.map(({ basis, affected }) => [basis, affected]), [["inset", 2]]);

  const cut = structuredClone(candidate);
  Object.assign(cut.coverage, { complete: false, reasons: ["recordLimit"] });
  const partial = explainParity(reference, cut, contract);
  assert.deepEqual(partial.groups, []);
  assert.equal(partial.disposition, "mismatch");
  assert.ok(partial.findings.filter(({ aspect }) => aspect === "geometry")
    .every(({ reason }) => reason === "incomplete-coverage"));

  Object.assign(cut.coverage, { stable: false, reasons: ["geometryChanged"] });
  const unstable = explainParity(reference, cut, contract);
  assert.equal(unstable.disposition, "unverified");
});
