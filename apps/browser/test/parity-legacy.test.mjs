// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { createRequire } from "node:module";
import path from "node:path";
import test from "node:test";
import { BrowserService } from "../src/browser-service.mjs";
import { CONTACTS, DESKTOP_CASES, RESPONSIVE_CASES } from "./fixtures/design-parity/expected.mjs";
import { fixturePath, startParityFixture } from "./fixtures/design-parity/site.mjs";

const require = createRequire(import.meta.url);
const playwrightPin = JSON.parse(await readFile(path.join(path.dirname(require.resolve("playwright-core/package.json")), "browsers.json"), "utf8"))
  .browsers.find(({ name }) => name === "chromium-headless-shell");

// This test-only read measures generic DOM rows that the legacy snapshot omits.
// The inputs and comparisons themselves still use the regular BrowserService.
async function measure(page) {
  return page.evaluate(async () => {
    await document.fonts.ready;
    await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
    const root = document.querySelector("main");
    const box = (element) => {
      const { x, y, width, height } = element.getBoundingClientRect();
      return { x, y, width, height };
    };
    const style = getComputedStyle(root);
    return {
      root: box(root), paddingTop: parseFloat(style.paddingTop), rowGap: parseFloat(style.rowGap),
      rows: [...root.querySelectorAll("[data-fixture-row]")].map((row) => {
        const action = row.querySelector("button");
        return {
          row: `row-${row.dataset.fixtureRow}`, parent: row.parentElement.dataset.canonicalId,
          rowIdentity: row.dataset.canonicalId ?? null,
          action: action.dataset.canonicalId ?? null, directAction: action.parentElement === row,
          rowBox: box(row), actionBox: box(action),
        };
      }),
    };
  });
}

function assertMeasurements(actual, fixture, width, changed) {
  const expected = changed ? DESKTOP_CASES[fixture] : DESKTOP_CASES.clean;
  const responsive = RESPONSIVE_CASES[width];
  const activeOverflow = fixture === "overflow" && changed && responsive;
  const measuredWidth = activeOverflow ? responsive.candidateWidth : responsive?.width ?? CONTACTS.width;
  const x = CONTACTS.x + (expected.geometry.contacts?.x ?? 0);
  assert.deepEqual(actual.root, { x, y: CONTACTS.y, width: measuredWidth,
    height: CONTACTS.height + (expected.geometry.contacts?.height ?? 0) });
  assert.equal(actual.paddingTop, changed && fixture === "inset" ? 12 : CONTACTS.paddingTop);
  assert.equal(actual.rowGap, changed && fixture === "gap" ? 12 : CONTACTS.rowGap);
  assert.deepEqual(actual.rows.map(({ row }) => row), expected.rows ?? CONTACTS.rows.map(({ row }) => row));
  for (const [index, row] of actual.rows.entries()) {
    const slot = CONTACTS.rows[index];
    const baseline = CONTACTS.rows.find(({ row: key }) => key === row.row);
    const idsRemoved = changed && fixture === "no-ids";
    const action = idsRemoved ? null :
      Object.keys(expected.actionParents ?? {}).find((key) => expected.actionParents[key] === row.row) ?? baseline.action;
    assert.equal(row.action, action);
    assert.equal(row.rowIdentity, idsRemoved ? null : baseline.row);
    assert.equal(row.parent, baseline.parent);
    assert.equal(row.directAction, true);
    const y = slot.y + (changed && fixture === "inset" ? 12 : 0) + (changed && fixture === "gap" ? index * 4 : 0);
    const box = { x, y, width: measuredWidth, height: CONTACTS.rowHeight };
    assert.deepEqual(row.rowBox, box, row.row);
    assert.deepEqual(row.actionBox, box, row.row);
  }
}

function findingDeltas(comparison, reference) {
  const keys = new Map(reference.nodes.map(({ ref, stableId }) => [ref, stableId]));
  return Object.fromEntries(comparison.findings.filter(({ kind }) => kind === "geometry").map(({ referenceNode, delta }) =>
    [keys.get(referenceNode), Object.fromEntries(Object.entries(delta).filter(([, value]) => value !== 0))]));
}

test("legacy comparator reproduces independent design parity controls on pinned Chromium", async (t) => {
  const fixture = await startParityFixture();
  const service = new BrowserService({ engine: { preference: "playwright", allowDownload: false }, windowRequested: false });
  t.after(async () => {
    try { await service.close(); } finally { await fixture.close(); }
  });

  async function check(fixtureName, width, height, run, { theme = "light", state = "populated" } = {}) {
    const { sessionId } = await service.createSession({ viewport: { width, height }, deviceScaleFactor: 1,
      locale: "en-US", theme, reducedMotion: "reduce", allowedOrigins: [fixture.origin] });
    try {
      async function read(side) {
        const { pageId } = await service.open({ sessionId, url: fixture.origin + fixturePath(fixtureName, side, state) });
        const page = service.sessions.get(sessionId).pages.get(pageId).page;
        assertMeasurements(await measure(page), fixtureName, width, side === "candidate");
        return service.observe({ sessionId, pageId, includeScreenshot: true, detail: "full" });
      }
      const reference = await read("reference");
      const candidate = await read("candidate");
      assert.equal(reference.environment.browserVersion, playwrightPin.browserVersion);
      assert.equal(reference.environment.browserEngine, "playwright");
      assert.equal(reference.nodes.length, 7);
      assert.equal(candidate.nodes.length, 7);
      const compare = (policy = {}) => service.compare({
        reference: { snapshotId: reference.snapshotId, captureId: reference.captureId },
        candidate: { snapshotId: candidate.snapshotId, captureId: candidate.captureId },
        policy: { includeMatching: true, ...policy }, image: false,
      });
      await run(reference, compare, candidate);
    } finally {
      assert.equal((await service.closeSession({ sessionId })).outcome, "closed");
    }
  }

  t.diagnostic(`Chromium ${playwrightPin.browserVersion} (Playwright headless shell revision ${playwrightPin.revision})`);
  for (const name of ["clean", "translation", "inset", "gap", "reordered", "swapped", "no-ids"]) {
    await t.test(name, () => check(name, 800, 600, async (reference, compare) => {
      const normal = await compare();
      const expected = DESKTOP_CASES[name];
      assert.deepEqual(findingDeltas(normal, reference), name === "translation" ? {} : expected.geometry);
      const style = normal.findings.filter(({ kind }) => kind === "style");
      assert.deepEqual(style.map(({ referenceNode, property }) => [reference.nodes.find(({ ref }) => ref === referenceNode).stableId, property]),
        name === "gap" ? [["edit-6", "color"]] : []);
      if (name === "clean") assert.equal(normal.status, "passed");
      if (name === "inset") assert.deepEqual(normal.summary.byKind, { geometry: 7 });
      if (name === "gap") assert.deepEqual(normal.summary.byKind, { geometry: 6, style: 1 });
      if (name === "translation") {
        const exact = await compare({ geometryTolerance: 0 });
        assert.equal(normal.status, "passed");
        assert.deepEqual(findingDeltas(exact, reference), expected.geometry);
        assert.equal(exact.status, "failed");
      }
      if (["clean", "reordered", "swapped", "no-ids"].includes(name)) assert.equal(normal.raster.differentPixels, 0);
      if (["reordered", "swapped", "no-ids"].includes(name)) {
        const strict = await compare({ pairRepeatedGroups: false });
        assert.equal(strict.raster.differentPixels, 0);
        if (name === "no-ids") {
          assert.equal(normal.status, "passed");
          assert.equal(normal.policy.pairRepeatedGroups, true);
          assert.equal(normal.findingsTotal, 0);
          assert.equal(normal.matching.filter(({ strategy, confidence }) => strategy === "role-name-order" && confidence === 0.5).length, 6);
          assert.equal(strict.status, "failed");
          assert.equal(strict.matchedCount, 1);
          assert.deepEqual(strict.summary.byKind, { "missing-element": 6, "extra-element": 6 });
        } else {
          assert.equal(normal.status, "failed");
          assert.deepEqual(strict.matching, normal.matching);
          assert.deepEqual(strict.summary.byKind, { geometry: 2 });
        }
        t.diagnostic(`${name}: ${normal.raster.differentPixels} changed pixels, repeat pairing on/off ${normal.status}/${strict.status}, findings ${normal.findingsTotal}/${strict.findingsTotal}`);
      }
    }));
  }

  for (const width of [390, 479, 480, 800]) {
    await t.test(`overflow at ${width}px`, () => check("overflow", width, width === 800 ? 600 : 844, async (reference, compare) => {
      const expected = RESPONSIVE_CASES[width] ?? { geometry: {}, clipped: [] };
      const result = await compare();
      assert.deepEqual(findingDeltas(result, reference), expected.geometry);
      const clipped = result.findings.filter(({ kind }) => kind === "clipping");
      assert.deepEqual(clipped.map(({ referenceNode }) => reference.nodes.find(({ ref }) => ref === referenceNode).stableId), expected.clipped);
      assert.equal(result.status, expected.clipped.length ? "failed" : "passed");
    }));
  }

  await t.test("long label in the restricted dark fixture", () => check("long-label", 390, 844, async (reference, compare) => {
    assert.equal(reference.nodes.find(({ stableId }) => stableId === "edit-1").name, "View");
    assert.equal(reference.nodes.find(({ stableId }) => stableId === "edit-6").name,
      "Open the full contact details and communication preferences");
    assert.equal((await compare()).status, "passed");
  }, { theme: "dark", state: "restricted" }));

  await t.test("changed data retains the action ID and reports the new label", () => check("changed-data", 800, 600,
    async (reference, compare, candidate) => {
      assert.equal(reference.nodes.find(({ stableId }) => stableId === "edit-6").name, "Open Contact A");
      assert.equal(candidate.nodes.find(({ stableId }) => stableId === "edit-6").name, "Open Contact B");
      const result = await compare();
      assert.deepEqual(findingDeltas(result, reference), {});
      assert.ok(result.findings.some(({ kind, actual }) => kind === "text" && actual === "Open Contact B"));
    }));
});
