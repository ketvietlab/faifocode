// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { BrowserService } from "../src/browser-service.mjs";
import { DESKTOP_CASES, MATRIX, RESPONSIVE_CASES } from "./fixtures/design-parity/expected.mjs";
import { cellKey, cellUrl, contract, pair, readReport, reconcile, sessionOptions } from "./fixtures/design-parity/replay.mjs";
import { startParityFixture } from "./fixtures/design-parity/site.mjs";

const byteBudget = 2_048;

test("design parity replays the required cells and checks comparative coverage", async (t) => {
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "parity-matrix-"));
  const fixture = await startParityFixture();
  const service = new BrowserService({ artifactsDir, stateDir: path.join(artifactsDir, "state"),
    engine: { preference: "playwright", allowDownload: false }, windowRequested: false });
  t.after(async () => {
    try { await service.close(); } finally {
      try { await fixture.close(); } finally { await fs.rm(artifactsDir, { recursive: true, force: true }); }
    }
  });

  let peakBytes = 0;
  let allocations = 0;
  let captures = 0;
  const store = service.parityEvidence.set.bind(service.parityEvidence);
  service.parityEvidence.set = (...args) => {
    allocations++;
    const stored = store(...args);
    peakBytes = Math.max(peakBytes, service.parityEvidence.bytes);
    return stored;
  };
  const capture = service.captureLocked.bind(service);
  service.captureLocked = (...args) => { captures++; return capture(...args); };

  async function withPair(cell, run) {
    const { sessionId, environment } = await service.createSession(sessionOptions(cell, fixture.origin));
    const pages = [];
    const files = [];
    try {
      for (const side of ["reference", "candidate"]) {
        const { pageId } = await service.open({ sessionId, url: cellUrl(fixture.origin, cell, side) });
        const page = { sessionId, pageId };
        assert.equal((await service.wait({ ...page, condition: { type: "settled" } })).outcome, "satisfied");
        pages.push(page);
      }
      const observe = async (page, options = {}, limits) => {
        const read = await service.observe({ ...page, parity: true, includeScreenshot: true, ...options }, limits);
        if (read.capturePath) files.push(read.capturePath);
        return read;
      };
      return await run({ pages, observe, environment });
    } finally {
      assert.equal((await service.closeSession({ sessionId })).outcome, "closed", `Session ${sessionId}`);
      assert.equal(service.parityEvidence.bytes, 0);
      for (const file of files) await assert.rejects(fs.access(file), { code: "ENOENT" });
    }
  }

  const results = [];
  for (const cell of MATRIX) {
    assert.equal(cell.key, cellKey(cell));
    if (!cell.capture) continue;
    results.push(await withPair(cell, async ({ pages, observe, environment }) => {
      const reference = await observe(pages[0]);
      const candidate = await observe(pages[1]);
      assert.deepEqual([reference.page.url, candidate.page.url],
        [cellUrl(fixture.origin, cell, "reference"), cellUrl(fixture.origin, cell, "candidate")]);
      assert.deepEqual(reference.environment, environment);
      const evidence = { reference: pair(reference), candidate: pair(candidate) };
      const request = { ...evidence, parity: contract(cell), maxBytes: byteBudget };
      const report = await readReport((args) => service.compare(args), request);
      assert.deepEqual(report.header.evidence, evidence);
      assert.deepEqual(report.header.complete, [true, true], cell.key);
      assert.equal(report.header.disposition, cell.expected, cell.key);
      assert.ok(!JSON.stringify(report).match(/Open Contact [AB]|capturePath|diffPath/));
      const clipping = report.records.filter(({ kind, aspect }) => kind === "residual" && aspect === "clipping");
      if (cell.expected === "mismatch") {
        assert.equal(clipping.length, 13, cell.key);
        const widths = report.records.filter(({ kind, aspect }) => kind === "raw-finding" && aspect === "geometry");
        assert.equal(widths.length, 7, cell.key);
        assert.ok(widths.every(({ delta }) => delta.width === RESPONSIVE_CASES[cell.viewport.width].geometry.contacts.width));
      } else {
        assert.deepEqual(clipping, []);
      }
      if (cell.fixture === "changed-data") {
        assert.ok(report.records.some(({ kind, aspect, disposition }) =>
          kind === "residual" && aspect === "text" && disposition === "uncertain"));
        const rules = [{ key: "edit-6", aspect: "text", expect: "variable" }];
        const expected = await readReport((args) => service.compare(args), { ...request, parity: contract(cell, rules) });
        assert.equal(expected.header.disposition, "uncertain");
        assert.ok(expected.records.some(({ aspect, disposition }) => aspect === "text" && disposition === "expected"));
        assert.ok(expected.records.some(({ aspect, disposition }) => aspect === "aria" && disposition === "uncertain"));
      }
      return { key: cell.key, environment, candidateEnvironment: candidate.environment, evidence,
        coverage: report.header.complete, disposition: report.header.disposition, clipping: clipping.length };
    }));
  }
  const matrix = reconcile(MATRIX, results);
  assert.equal(matrix.disposition, "mismatch");
  assert.deepEqual(matrix.cells.filter(({ skipped }) => skipped).map(({ key }) => key),
    MATRIX.filter(({ capture: recorded }) => !recorded).map(({ key }) => key));
  const passing = results.filter(({ disposition }) => disposition === "match");
  assert.equal(reconcile(MATRIX.filter(({ expected }) => expected === "match" || expected === "unverified"),
    passing).disposition, "unverified");
  assert.throws(() => reconcile(MATRIX, [results[0], results[0]]), /duplicate result/);
  assert.throws(() => reconcile(MATRIX, [{ ...results[0], candidateEnvironment: { ...results[0].environment, theme: "dark" } }]),
    /Mismatched pair environment/);

  const baseCell = MATRIX[0];
  const calibrations = {};
  for (const name of ["inset", "gap", "no-ids"]) {
    const cell = { ...baseCell, fixture: name };
    calibrations[name] = await withPair(cell, async ({ pages, observe }) => {
      const scope = { rootSelector: "main" };
      const reference = await observe(pages[0], scope);
      const candidate = await observe(pages[1], scope);
      const request = { reference: pair(reference), candidate: pair(candidate), parity: contract(cell), maxBytes: byteBudget };
      const report = await readReport((args) => service.compare(args), request);
      assert.equal(report.header.disposition, DESKTOP_CASES[name].disposition);
      assert.equal(report.header.rasterMode, "contextOnly");
      const groups = report.records.filter(({ kind }) => kind === "group");
      assert.equal(groups.length, DESKTOP_CASES[name].groups.length);
      const measurements = report.records.filter(({ kind }) => kind === "measurement");
      assert.deepEqual(measurements.map(({ property, expected, actual }) => ({ property, from: expected, to: actual })),
        DESKTOP_CASES[name].groups.map(({ property, from, to }) => ({ property, from, to })));
      const raw = report.records.filter(({ kind }) => kind === "raw-finding");
      const rawGeometry = raw.filter(({ aspect }) => aspect === "geometry").length;
      if (groups.length) {
        assert.equal(groups[0].affected, DESKTOP_CASES[name].groups[0].members.length);
        const members = report.records.filter(({ kind, groupId }) => kind === "member" && groupId === groups[0].id);
        assert.equal(new Set(members.map(({ findingId }) => findingId)).size, groups[0].affected);
        const geometryIds = raw.filter(({ aspect }) => aspect === "geometry").map(({ id }) => id);
        const linkedIds = report.records.filter(({ kind, field }) => kind === "finding-link" && field === "rawFindingIds")
          .map(({ value }) => value);
        assert.ok(geometryIds.every((id) => linkedIds.includes(id)), "Every raw geometry finding remains linked");
      }
      const residuals = report.records.filter(({ kind }) => kind === "residual");
      if (name === "gap") {
        assert.equal(residuals.length, 1);
        assert.deepEqual(residuals[0].fields, ["color"]);
      }
      return { groups: groups.length, members: groups[0]?.affected ?? 0, rawGeometry, residuals: residuals.length,
        unexplainedRaster: residuals.filter(({ aspect }) => aspect === "raster").length };
    });
  }

  await withPair({ ...baseCell, fixture: "clean" }, async ({ pages, observe }) => {
    const page = service.sessions.get(pages[0].sessionId).pages.get(pages[0].pageId).page;
    const evaluateHandle = page.evaluateHandle.bind(page);
    let walks = 0;
    page.evaluateHandle = (...args) => { walks++; return evaluateHandle(...args); };
    const before = { allocations, captures };
    await service.observe(pages[0]);
    assert.equal(walks, 1, "One default DOM collection");
    assert.deepEqual({ allocations, captures }, before, "No default parity allocation or capture");
    await service.observe({ ...pages[0], includeScreenshot: true });
    assert.equal(walks, 2, "Capturing adds no observation walk");
    assert.deepEqual({ allocations, captures }, { allocations: before.allocations, captures: before.captures + 1 });

    const left = await observe(pages[0]);
    const partial = await observe(pages[1], {}, { parityLimits: { records: 2 } });
    assert.ok(partial.parity.reasons.includes("recordLimit"));
    const request = { reference: pair(left), candidate: pair(partial), parity: contract(baseCell), maxBytes: byteBudget };
    assert.equal((await service.compare(request)).disposition, "unverified");
    await assert.rejects(service.compare({ ...request, candidate: { snapshotId: partial.snapshotId } }), { code: "CAPTURE_NOT_FOUND" });
    const firstPage = await service.compare({ ...request, maxBytes: 1024 });
    assert.ok(firstPage.nextCursor);
    assert.equal((await service.act({ ...pages[1], action: { type: "reload" } })).outcome, "applied");
    await assert.rejects(service.compare({ ...request, parity: { ...request.parity, cursor: firstPage.nextCursor } }),
      { code: "PARITY_CURSOR_STALE" });
    const refreshed = await observe(pages[1]);
    await assert.rejects(service.compare({ ...request, candidate: { ...pair(refreshed), captureId: partial.captureId } }),
      { code: "EVIDENCE_MISMATCH" });
  });

  assert.equal(service.sessions.size, 0);
  t.diagnostic(JSON.stringify({
    matrix: matrix.cells.map(({ key, disposition, clipping, skipped }) => ({ key, disposition, clipping, skipped })),
    calibrations, peakBytes,
  }));
});
