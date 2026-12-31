// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";
import { PNG } from "pngjs";
import { BrowserService } from "../src/browser-service.mjs";
import { ParityEvidenceStore } from "../src/parity-evidence.mjs";
import { CONTACTS, DESKTOP_CASES } from "./fixtures/design-parity/expected.mjs";
import { PROJECTION_CASES } from "./fixtures/design-parity/projections.mjs";
import { fixturePath, startParityFixture } from "./fixtures/design-parity/site.mjs";
import { assertProjectionV1 } from "./fixtures/design-parity/validate-v1.mjs";

async function open(t) {
  const site = await startParityFixture();
  t.after(() => site.close());
  const service = new BrowserService({ engine: { preference: "playwright", allowDownload: false }, windowRequested: false });
  t.after(() => service.close());
  const { sessionId } = await service.createSession({ viewport: { width: 800, height: 600 },
    allowedOrigins: [site.origin], reducedMotion: "reduce" });
  const { pageId } = await service.open({ sessionId,
    url: site.origin + fixturePath("clean", "reference", "populated") });
  const record = service.sessions.get(sessionId).pages.get(pageId);
  const { page } = record;
  const read = (options = {}, limits) => service.observe({
    sessionId, pageId, includeScreenshot: true, parity: true, rootSelector: "main", ...options,
  }, { parityLimits: limits });
  const load = (snapshot) => {
    const evidence = service.loadParityEvidence("Fixture", snapshot);
    const { snapshot: stored, projection } = evidence;
    assertProjectionV1(projection, { ariaText: stored.ariaSnapshotFull ?? undefined });
    assert.deepEqual(snapshot.parity, { version: 1, ...projection.coverage });
    return evidence;
  };
  return { site, service, sessionId, pageId, record, page, read, load };
}

const keyRecord = (evidence, key) => evidence.projection.records.find(({ canonicalId }) => canonicalId === key);
const localRecord = (evidence, id) => evidence.projection.records.find((item) => item.id === id);

test("collects the six generic owners and ContactList layout from A", async (t) => {
  const { page, site, read, load } = await open(t);
  for (const [fixture, side] of [["clean", "reference"], ["inset", "candidate"], ["gap", "candidate"],
    ["reordered", "candidate"], ["swapped", "candidate"], ["no-ids", "candidate"]]) {
    if (fixture !== "clean") await page.goto(site.origin + fixturePath(fixture, side, "populated"));
    const snapshot = await read();
    const evidence = load(snapshot);
    const root = keyRecord(evidence, "contacts");
    const expected = DESKTOP_CASES[fixture];
    assert.ok(snapshot.parity.complete, `${fixture} coverage: ${snapshot.parity.reasons.join(", ")}`);
    assert.equal(snapshot.parity.raster, "contextOnly");
    assert.equal(snapshot.nodes.length, 7);
    assert.deepEqual(root.layout.box, { x: CONTACTS.x, y: CONTACTS.y, width: CONTACTS.width,
      height: CONTACTS.height + (expected.geometry.contacts?.height ?? 0) });
    assert.equal(root.parentId, null);
    assert.equal(root.layout.offset, null);
    assert.equal(root.layout.padding.top, fixture === "inset" ? 12 : 0);
    assert.equal(root.layout.rowGap, fixture === "gap" ? 12 : CONTACTS.rowGap);
    assert.equal(root.children.length, 6);
    const byRow = new Map(CONTACTS.rows.map((row) => [row.row, row]));
    for (const [index, id] of root.children.entries()) {
      const slot = CONTACTS.rows[index];
      const rowKey = expected.rows?.[index] ?? slot.row;
      const row = localRecord(evidence, id);
      const action = localRecord(evidence, row.children[0]);
      assert.equal(row.canonicalId, fixture === "no-ids" ? null : rowKey);
      assert.equal(row.semantic, null);
      assert.equal(row.parentId, root.id);
      assert.equal(row.componentParentId, root.id);
      assert.equal(action.parentId, row.id);
      assert.equal(action.componentParentId, row.id);
      const actionKey = Object.entries(expected.actionParents ?? {}).find(([, parent]) => parent === rowKey)?.[0];
      assert.equal(action.canonicalId, fixture === "no-ids" ? null : actionKey ?? byRow.get(rowKey).action);
      assert.equal(row.layout.box.y, slot.y + (fixture === "inset" ? 12 : fixture === "gap" ? index * 4 : 0));
      assert.deepEqual(row.layout.box, action.layout.box);
      assert.deepEqual(action.layout.offset, { x: 0, y: 0 });
    }
  }
});

test("separates transparent wrappers from boxless declared variant changes with identical pixels", async (t) => {
  const { page, read, load } = await open(t);
  async function sample(wrapper) {
    await page.setContent(`<main aria-label="Contacts" data-canonical-id="contacts" data-design-component="Panel">
      ${wrapper}<button data-canonical-id="edit-a" data-design-component="Field">Edit</button>${wrapper && "</div>"}
      </main>`);
    return load(await read());
  }
  const plain = await sample("");
  const wrapped = await sample('<div style="display: contents">');
  const compact = await sample('<div style="display: contents" data-canonical-id="section" data-design-component="Section" data-design-variant="compact">');
  const wide = await sample('<div style="display: contents" data-canonical-id="section" data-design-component="Section" data-design-variant="wide">');
  const layout = (sample) => sample.projection.records.filter(({ layout }) => layout).map((item) => item.layout);
  assert.deepEqual(layout(wrapped), layout(plain));
  assert.equal(wrapped.projection.records.length, plain.projection.records.length);
  assert.equal(wrapped.projection.coverage.visited, plain.projection.coverage.visited + 1);
  const pixels = async (sample) => PNG.sync.read(await readFile(sample.capture.path)).data;
  assert.deepEqual(await pixels(wrapped), await pixels(plain));
  assert.deepEqual(await pixels(wide), await pixels(compact));
  const fixture = PROJECTION_CASES["boxless-declared-variant"];
  for (const [sample, expected] of [[compact, fixture.reference], [wide, fixture.candidate]]) {
    const boundary = keyRecord(sample, "section");
    const button = keyRecord(sample, "edit-a");
    assert.ok(sample.projection.coverage.complete);
    assert.equal(boundary.variant, expected.records[1].variant);
    assert.equal(boundary.layout, null);
    assert.equal(boundary.parentId, null);
    assert.equal(button.componentParentId, boundary.id);
    assert.equal(button.parentId, keyRecord(sample, "contacts").id);
  }
});

test("keeps private semantics past the public node and ARIA limits", async (t) => {
  const { page, record, read, load } = await open(t);
  for (const count of [150, 151]) {
    await page.setContent(`<div id="scope">${Array.from({ length: count }, (_, index) =>
      `<button aria-label="Item ${index}" data-canonical-id="item-${index}"></button>`).join("")}</div>`);
    const summary = await read({ rootSelector: "#scope" });
    const { projection } = load(summary);
    assert.equal(summary.visibleNodeCount, count);
    assert.equal(summary.nodes.length, 150);
    assert.equal(summary.truncated, count === 151);
    assert.equal(summary.parity.summaryTruncated, count === 151);
    assert.ok(projection.coverage.complete);
    const semantic = projection.records.flatMap(({ semantic }) => semantic ? [semantic] : []);
    assert.equal(semantic.length, count);
    assert.equal(record.handles.size, 150);
    assert.equal(semantic.filter(({ publicRef }) => publicRef !== null).length, 150);
    if (count === 151) assert.equal(semantic.at(-1).publicRef, null);
  }
  await page.setContent(`<div id="scope">${Array.from({ length: 100 }, (_, index) =>
    `<button aria-label="Contact details and communication preferences for account ${index}"></button>`).join("")}</div>`);
  const summary = await read({ rootSelector: "#scope" });
  const evidence = load(summary);
  assert.equal(summary.ariaSnapshot.length, 6000);
  assert.equal(summary.ariaSnapshotTruncated, true);
  assert.ok(evidence.snapshot.ariaSnapshotFull.length > 6000);
  assert.equal(evidence.projection.coverage.aria, "full");
  assert.ok(evidence.projection.coverage.complete);
  assert.ok(evidence.projection.coverage.summaryTruncated);
});

test("enforces combined record, traversal, depth and encoded byte limits", async (t) => {
  const { page, read, load } = await open(t);
  for (const count of [1000, 1001]) {
    await page.setContent(`<main><div style="height:1px"></div>${'<div style="height:1px"></div>'.repeat(count - 3)}
      <button aria-label="Last"></button></main>`);
    const { projection } = load(await read());
    assert.equal(projection.coverage.visited, count);
    assert.equal(projection.records.length, 1000);
    assert.equal(projection.coverage.complete, count === 1000);
    assert.equal(projection.coverage.reasons.includes("recordLimit"), count === 1001);
  }

  await page.setContent(`<main><button aria-label="First"></button>${'<div style="display:contents"></div>'.repeat(4096)}</main>`);
  const large = load(await read()).projection;
  assert.equal(large.coverage.visited, 4096);
  assert.ok(large.coverage.reasons.includes("traversalLimit"));
  assert.ok(!large.coverage.complete);

  await page.setContent(`<main><button></button>${'<div style="display:contents">'.repeat(65)}<button aria-label="Too deep"></button>
    ${'</div>'.repeat(65)}</main>`);
  const deep = load(await read()).projection;
  assert.ok(deep.coverage.reasons.includes("depthLimit"));

  await page.setContent(`<div id="scope"><button aria-label="Visible"></button>${'<div style="height:1px"></div>'.repeat(15)}</div>`);
  const short = load(await read({ rootSelector: "#scope" }, { bytes: 2048 }));
  assert.ok(short.projection.coverage.reasons.includes("byteLimit"));
  assert.ok(short.projection.records.length < 17);
  assert.ok(Buffer.byteLength(JSON.stringify(short.projection)) +
    Buffer.byteLength(JSON.stringify(short.snapshot.ariaSnapshotFull)) <= 2048);

  await page.setContent(`<main><button aria-label="A"></button><input id="large" aria-label="Input"></main>`);
  await page.locator("#large").fill("測".repeat(1600));
  const largeAria = load(await read({}, { bytes: 4000 }));
  assert.equal(largeAria.projection.records.length, 3);
  assert.equal(largeAria.projection.coverage.aria, "missing");
  assert.equal(largeAria.snapshot.ariaSnapshotFull, null);
  assert.ok(largeAria.projection.coverage.reasons.includes("byteLimit"));
});

test("prunes excluded ancestry from names and respects frame boundaries", async (t) => {
  const { page, read, load } = await open(t);
  await page.setContent(`<main>
    <span class="omit" id="excluded-label">EXCLUDED_LABEL</span>
    <button aria-labelledby="excluded-label" title="Fallback">Before <span class="omit">EXCLUDED_CHILD</span> After</button>
    <div class="omit"><iframe srcdoc="<button aria-label='EXCLUDED_FRAME'></button>"></iframe></div>
    <input type="password" value="not-for-evidence">
    <p>not-for-evidence</p>
    </main>`);
  const excluded = load(await read({ excludeSelector: ".omit" }));
  assert.ok(excluded.projection.coverage.complete);
  assert.equal(excluded.projection.coverage.aria, "excluded");
  assert.equal(excluded.snapshot.ariaSnapshot, null);
  assert.ok(!JSON.stringify(excluded.projection).match(/EXCLUDED_|not-for-evidence/));
  const button = excluded.projection.records.find(({ semantic }) => semantic?.tag === "button").semantic;
  assert.deepEqual([button.name, button.text], ["Before After", "Before After"]);

  const embedded = load(await read());
  assert.ok(embedded.projection.coverage.reasons.includes("unsupported"));
  assert.ok(!JSON.stringify(embedded.projection).includes("EXCLUDED_FRAME"));
  assert.ok(!embedded.projection.coverage.complete);
  assert.equal(embedded.snapshot.subframeCount, 1);
  await page.setContent('<main><input type="password" value="same-secret"><p>same-secret</p></main>');
  const redacted = load(await read());
  assert.ok(redacted.projection.coverage.complete);
  assert.ok(!JSON.stringify(redacted).includes("same-secret"));
  assert.match(redacted.snapshot.ariaSnapshotFull, /\[redacted\]/);
  await page.setContent(`<main><input type="password" value="sensitive-code">
    <button aria-label="${"x".repeat(195)}sensitive-code"></button></main>`);
  const clipped = load(await read());
  const clippedName = clipped.projection.records.find(({ semantic }) => semantic?.tag === "button").semantic.name;
  assert.ok(clipped.projection.coverage.reasons.includes("missingRequired"));
  assert.ok(!clippedName.includes("sensi"));

});

test("preserves rendered line breaks in scoped semantic names and text", async (t) => {
  const { page, read, load } = await open(t);
  await page.setContent(`<main>
    <button data-canonical-id="rendered">Hello<br>World</button>
    <button data-canonical-id="hidden">Hel<br style="display:none">lo</button>
    <button data-canonical-id="excluded">Wor<br class="omit">ld</button>
    <button data-canonical-id="inline">con<span>tact</span></button>
    </main>`);
  const evidence = load(await read({ excludeSelector: ".omit" }));
  assert.ok(evidence.projection.coverage.complete);
  for (const [key, expected] of [["rendered", "Hello World"], ["hidden", "Hello"],
    ["excluded", "World"], ["inline", "contact"]]) {
    const { name, text } = keyRecord(evidence, key).semantic;
    assert.deepEqual([name, text], [expected, expected], key);
  }
});

test("rejects ambiguous, excluded or missing roots before capturing or publishing", async (t) => {
  const { service, page, record, read } = await open(t);
  await page.setContent('<main><div class="omit"><div id="blocked"></div></div></main><main></main>');
  const existing = [service.captures.size, service.snapshots.size];
  await assert.rejects(read(), { code: "PARITY_ROOT_AMBIGUOUS" });
  await assert.rejects(read({ rootSelector: "#blocked", excludeSelector: ".omit" }), { code: "PARITY_ROOT_EXCLUDED" });
  await assert.rejects(read({ rootSelector: "#missing" }), { code: "OBSERVATION_ROOT_NOT_FOUND" });
  await assert.rejects(read({ rootSelector: "[" }), { code: "INVALID_ARGUMENT" });
  assert.deepEqual([service.captures.size, service.snapshots.size], existing);
  assert.equal(service.parityEvidence.bytes, 0);
  assert.equal(record.handles.size, 0);
});

test("keeps semantic identity bound during a reorder and reports unstable geometry", async (t) => {
  const { page, record, service, read, load } = await open(t);
  await page.evaluate(() => {
    const rect = Element.prototype.getBoundingClientRect;
    Element.prototype.getBoundingClientRect = function () {
      if (this.getAttribute("data-canonical-id") === "edit-1") {
        Element.prototype.getBoundingClientRect = rect;
        const root = document.querySelector("main");
        root.prepend(root.children[1]);
      }
      return rect.call(this);
    };
  });
  const reordered = load(await read());
  assert.ok(reordered.projection.coverage.reasons.includes("mutation"));
  assert.ok(!reordered.projection.coverage.stable);
  for (const item of reordered.projection.records.filter(({ semantic }) => semantic?.publicRef)) {
    assert.equal(await record.handles.get(item.semantic.publicRef).getAttribute("data-canonical-id"), item.canonicalId);
  }

  // Stylesheet edits can move a box without producing any DOM mutation record.
  const capture = service.captureLocked.bind(service);
  service.captureLocked = async (...args) => {
    await page.evaluate(() => document.styleSheets[0].insertRule("button { transform: translateX(2px); }"));
    return capture(...args);
  };
  const moving = load(await read());
  assert.ok(moving.projection.coverage.reasons.includes("geometryChanged"));
  assert.ok(!moving.projection.coverage.complete);
});

test("marks pending fonts and records clipping through an ancestor outside the selected root", async (t) => {
  const { page, read, load } = await open(t);
  await page.setContent(`<div style="overflow:hidden;width:120px"><main style="width:240px">
    <button style="width:240px" aria-label="Clipped"></button></main></div>`);
  await page.evaluate(() => Object.defineProperty(document.fonts, "status", { value: "loading", configurable: true }));
  const evidence = load(await read());
  assert.ok(evidence.projection.coverage.reasons.includes("fontPending"));
  assert.ok(!evidence.projection.coverage.stable);
  assert.equal(evidence.projection.records.find(({ semantic }) => semantic?.tag === "button").layout.clipped, true);
});

test("rejects a scoped read whose secret cannot be redacted within the bound", async (t) => {
  const { page, service, record, read } = await open(t);
  await page.setContent(`<main><input type="password" value="${"x".repeat(2048)}"></main>`);
  await assert.rejects(read(), { code: "PARITY_REDACTION_LIMIT" });
  assert.equal(service.captures.size, 0);
  assert.equal(service.snapshots.size, 0);
  assert.equal(record.handles.size, 0);
});

test("legacy reads do no parity collection and private evidence expires on Stop and close", async (t) => {
  const { page, service, sessionId, pageId, read, load } = await open(t);
  const evaluateHandle = page.evaluateHandle.bind(page);
  let parityEvaluations = 0;
  page.evaluateHandle = (script, args) => {
    if (args?.limits) parityEvaluations++;
    return evaluateHandle(script, args);
  };
  const legacy = await service.observe({ sessionId, pageId, includeScreenshot: true });
  assert.equal(parityEvaluations, 0);
  assert.equal(legacy.parity, undefined);
  assert.equal(service.parityEvidence.bytes, 0);
  const first = await read();
  assert.equal(parityEvaluations, 1);
  assert.equal(load(first).capture.captureId, first.captureId);
  const later = await service.capture({ sessionId, pageId });
  await assert.rejects(async () => service.loadParityEvidence("Fixture", { ...first, captureId: later.captureId }),
    { code: "EVIDENCE_MISMATCH" });

  service.turn.setState("stopped");
  assert.equal(service.parityEvidence.bytes, 0);
  assert.throws(() => load(first), { code: "PARITY_EVIDENCE_UNAVAILABLE" });
  service.turn.setState("running");
  const reopened = await read();
  assert.ok(load(reopened).projection.coverage.complete);
  await service.closeSession({ sessionId });
  assert.equal(service.parityEvidence.bytes, 0);
  assert.throws(() => load(reopened), { code: "SNAPSHOT_NOT_FOUND" });
});

test("evicts the oldest private pair and keeps the evidence budget exact", async (t) => {
  const { service, read, load } = await open(t);
  const first = await read();
  const one = service.parityEvidence.bytes;
  service.parityEvidence = new ParityEvidenceStore(one + 1000);
  const earlier = await read();
  const later = await read();
  assert.ok(service.parityEvidence.bytes <= one + 1000);
  assert.throws(() => load(first), { code: "PARITY_EVIDENCE_UNAVAILABLE" });
  assert.throws(() => load(earlier), { code: "PARITY_EVIDENCE_UNAVAILABLE" });
  assert.ok(load(later).projection.coverage.complete);
});

test("FIFO evidence eviction and Stop expire cursors and remove dependent report bytes", async (t) => {
  const { site, service, page, read, load } = await open(t);
  const pair = ({ snapshotId, captureId }) => ({ snapshotId, captureId });
  const parity = { version: 1, screen: "contacts", state: "populated", referenceRevision: "a", candidateRevision: "b" };
  const compare = (reference, candidate, cursor) => service.dispatch("visual.compare", {
    reference: pair(reference), candidate: pair(candidate), image: false, maxBytes: 1024,
    parity: { ...parity, ...(cursor && { cursor }) },
  });
  const first = await read();
  await page.goto(site.origin + fixturePath("inset", "candidate", "populated"));
  const second = await read();
  const pairBytes = service.parityEvidence.bytes;
  const report = await compare(first, second);
  assert.ok(report.nextCursor);
  const withReport = service.parityEvidence.bytes;
  assert.ok(withReport > pairBytes);
  service.parityEvidence.maxBytes = withReport;
  const newest = await read();
  assert.ok(service.parityEvidence.bytes <= withReport);
  assert.throws(() => load(first), { code: "PARITY_EVIDENCE_UNAVAILABLE" });
  await assert.rejects(compare(first, second, report.nextCursor), { code: "PARITY_CURSOR_STALE" });
  const retainedPairBytes = [second, newest].reduce((total, { snapshotId }) =>
    total + Buffer.byteLength(JSON.stringify(service.parityEvidence.get(snapshotId))), 0);
  assert.equal(service.parityEvidence.bytes, retainedPairBytes);
  assert.ok(load(newest).projection.coverage.complete);
  const afterEviction = await compare(second, newest);
  assert.ok(afterEviction.nextCursor);
  service.turn.setState("stopped");
  assert.equal(service.parityEvidence.bytes, 0);
  service.turn.setState("running");
  await assert.rejects(compare(second, newest, afterEviction.nextCursor), { code: "PARITY_CURSOR_STALE" });
});

test("Stop, session close and deadline during capture cannot leak a snapshot or handles", async (t) => {
  for (const interruption of ["stop", "close", "deadline"]) {
    await t.test(interruption, async (t) => {
      const { service, sessionId, record, read } = await open(t);
      const capture = service.captureLocked.bind(service);
      service.captureLocked = async (...args) => {
        if (interruption === "stop") service.turn.setState("stopped");
        else if (interruption === "close") await service.closeSession({ sessionId });
        else await new Promise((resolve) => setTimeout(resolve, 2100));
        return capture(...args);
      };
      const expected = { stop: "TURN_STOPPED", close: "CAPTURE_FAILED", deadline: "PARITY_DEADLINE" };
      await assert.rejects(read(), { code: expected[interruption] });
      assert.equal(service.snapshots.size, 0);
      assert.equal(service.captures.size, 0);
      assert.equal(service.parityEvidence.bytes, 0);
      assert.equal(record.handles.size, 0);
      assert.equal(record.lastSnapshotId, null);
    });
  }
});
