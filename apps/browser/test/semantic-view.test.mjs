// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import fs from "node:fs/promises";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { BrowserService } from "../src/browser-service.mjs";
import { ALLOCATOR_FACTORY, collectSemantic } from "../src/semantic-collection.mjs";
import { parseParams } from "../src/protocol.mjs";
import { startSite } from "./fixtures/semantic-baseline/site.mjs";

async function setup(t, markup) {
  const fixture = markup === undefined ? await startSite() : await serve(markup);
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "semantic-view-"));
  const service = new BrowserService({ artifactsDir });
  t.after(async () => {
    await service.close();
    await fixture.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  const { sessionId } = await service.dispatch("browser.session.create", { allowedOrigins: [fixture.origin] });
  const call = (method, args = {}) => service.dispatch(`browser.${method}`, { sessionId, ...args });
  async function open(url = "/", options = {}) {
    const result = await call("open", { url: `${fixture.origin}${url}`, ...options });
    const { pageId } = result;
    return {
      result,
      pageId,
      record: service.getPage(service.getSession(sessionId), pageId),
      observe: (view = { mode: "tree" }, options = {}) => call("observe", { pageId, view, ...options }),
      legacy: (options = {}) => call("observe", { pageId, ...options }),
      act: (args) => call("act", { pageId, settle: false, ...args }),
    };
  }
  return { service, open, call, sessionId, ...fixture };
}

async function serve(markup) {
  const server = http.createServer((request, response) => {
    response.setHeader("content-type", "text/html; charset=utf-8");
    response.end(`<!doctype html><title>Tree fixture</title>${markup}`);
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  return {
    origin: `http://127.0.0.1:${server.address().port}`,
    close: () => new Promise((resolve) => server.close(resolve)),
  };
}

const nodes = (text = "") => text.split("\n").filter(Boolean).map((line) => {
  const match = /^\s*(\d+)(?:<(\d+))? (?:\[([^\]]+)\] )?([a-z]+)(.*)$/.exec(line);
  assert.ok(match, line);
  const [, id, parent, ref, role, description] = match;
  return { id, parent: parent ?? null, ref, role, description };
});
const edges = (text) => nodes(text).map(({ id, parent }) => [id, parent]);
const byId = (lines) => new Map(lines.map((node) => [node.id, node]));
const tree = (extra = {}) => ({ mode: "tree", depth: 32, maxBytes: 32000, ...extra });
const code = (...codes) => (error) => codes.includes(error.code);

function editsByRow(text) {
  const lines = nodes(text);
  const pairs = byId(lines);
  const edits = new Map();
  for (const button of lines.filter((line) => line.role === "button" && line.description.startsWith(' "Edit"'))) {
    assert.ok(button.ref);
    assert.match(button.description, / enabled$/);
    const cell = pairs.get(button.parent);
    assert.match(cell.role, /cell/);
    const row = pairs.get(cell.parent);
    assert.equal(row.role, "row");
    const table = pairs.get(row.parent);
    assert.equal(table.role, "table");
    const label = lines.find((line) => line.parent === row.id && line.role === "rowheader");
    const key = JSON.parse(label.description.slice(' label='.length));
    assert.equal(edits.has(key), false);
    edits.set(key, button);
  }
  return edits;
}

const reorderFixture = `
  <main><div role="group" aria-label="Orders"><section aria-label="Editable">
    <table id="html"><caption>HTML orders</caption><tbody></tbody></table>
    <div id="aria" role="table" aria-label="ARIA orders"></div>
    <div id="shadow"></div>
  </section></div></main><dialog aria-label="Editor"><button onclick="this.closest('dialog').close()">Dismiss</button></dialog>
  <script>
    const dialog = document.querySelector('dialog');
    const roots = [document.querySelector('tbody'), document.querySelector('#aria'),
      document.querySelector('#shadow').attachShadow({ mode: 'open' })];
    roots[2].innerHTML = '<div role="table" aria-label="Shadow orders"></div>';
    roots[2] = roots[2].firstElementChild;
    const rowEntries = roots.map((root, tableIndex) => {
      const rows = [];
      for (let index = 0; index < 4; index++) {
        const key = 'Row ' + tableIndex + ' ' + index;
        const row = document.createElement(tableIndex ? 'div' : 'tr');
        if (tableIndex) {
          row.setAttribute('role', 'row');
          row.innerHTML = '<span role="rowheader"></span><div role="cell"><button>Edit</button></div>';
        } else row.innerHTML = '<th scope="row"></th><td><button>Edit</button></td>';
        row.firstElementChild.textContent = key;
        row.querySelector('button').addEventListener('click', () => {
          window.clicked = key;
          dialog.showModal();
        });
        rows.push(row);
        root.append(row);
      }
      return rows;
    });
    window.reorder = (seed) => {
      let state = seed;
      for (const [index, rows] of rowEntries.entries()) {
        const next = [...rows];
        for (let offset = next.length - 1; offset > 0; offset--) {
          state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
          const choice = state % (offset + 1);
          [next[offset], next[choice]] = [next[choice], next[offset]];
        }
        roots[index].append(...next);
      }
      return 'Row ' + seed % 3 + ' ' + (seed >>> 2) % 4;
    };
  </script>`;

test("semantic rows keep ordered edges and bind each duplicate Edit across 100 seeded reorderings", async (t) => {
  const fixture = await setup(t, reorderFixture);
  const { record, observe, act } = await fixture.open();
  const initial = await observe(tree());
  const indented = await observe(tree({ indent: true }));
  assert.deepEqual(edges(initial.view.text), edges(indented.view.text));
  assert.deepEqual(edges(initial.view.text), edges(indented.view.text.replace(/^ +/gm, "")));
  assert.doesNotMatch(initial.view.text, /^ /m);
  assert.doesNotMatch(initial.view.text, /(?:row|cell) (?:label=)?"[^"]*Edit/);
  const ids = editsByRow(initial.view.text);
  assert.equal(ids.size, 12);
  for (let seed = 247; seed < 347; seed++) {
    const key = await record.page.evaluate((seed) => window.reorder(seed), seed);
    const { snapshotId, view } = await observe(tree({ indent: seed % 2 === 0 }), { rootSelector: "main" });
    const target = editsByRow(view.text.replace(/^ +/gm, "")).get(key);
    assert.equal(target.id, ids.get(key).id, `seed ${seed}`);
    await act({ expectedSnapshotId: snapshotId, action: { type: "click", target: { nodeRef: target.ref } } });
    assert.equal(await record.page.evaluate(() => window.clicked), key, `seed ${seed}`);
    assert.equal(await record.page.locator("dialog").isVisible(), true);
    await record.page.evaluate(() => document.querySelector("dialog").close());
  }
});

test("bounded pages preserve edges and scope IDs across all 250 table rows", async (t) => {
  const fixture = await setup(t);
  const { pageId, record, observe, legacy, act } = await fixture.open("/orders");
  const baseline = await legacy({ detail: "full", maxNodes: 150 });
  assert.equal(baseline.nodes.length, 150);
  assert.ok(baseline.nodes.every(({ role }) => !["row", "rowheader", "cell"].includes(role)));
  const options = { mode: "tree", depth: 8, maxBytes: 1024 };
  const first = await observe(options, { rootSelector: "#orders", maxNodes: 23 });
  const all = [];
  const seen = new Map();
  let result = first;
  let pages = 0;
  let continuedInsideRow = false;
  while (true) {
    assert.equal(result.view.version, first.view.version);
    assert.ok(Buffer.byteLength(JSON.stringify(result.view), "utf8") <= options.maxBytes);
    const batch = nodes(result.view.text);
    const context = byId(nodes(result.view.context));
    if (batch[0].parent !== null && context.get(batch[0].parent)?.role === "row") continuedInsideRow = true;
    for (const node of batch) {
      assert.ok(node.parent === null || seen.has(node.parent), `missing parent of ${node.id}`);
      assert.equal(seen.has(node.id), false, `duplicate ${node.id}`);
      seen.set(node.id, node);
      all.push(node);
    }
    for (const [id, contextNode] of context) assert.equal(contextNode.parent, seen.get(id).parent);
    pages++;
    if (!result.view.nextCursor) break;
    result = await observe({ mode: "tree", cursor: result.view.nextCursor });
    assert.equal(record.handles.size, nodes(result.view.text).filter(({ ref }) => ref).length);
  }
  assert.ok(pages > 50);
  assert.equal(continuedInsideRow, true);
  assert.equal(all.length, 1 + 5 + 250 * 6);
  assert.deepEqual(all.filter(({ role, description }) => role === "cell" && description.startsWith(' label="B-'))
    .map(({ description }) => JSON.parse(description.slice(7))), Array.from({ length: 250 }, (_, index) => `B-${index + 1}`));
  assert.ok(all.find(({ role, description }) => role === "cell" && description === ' label="Bình"'));
  const old = nodes(first.view.text).find(({ ref }) => ref);
  if (old) await assert.rejects(act({ expectedSnapshotId: first.snapshotId, action: { type: "click", target: { nodeRef: old.ref } } }), code("STALE_SNAPSHOT"));
  await assert.rejects(observe({ mode: "tree", cursor: first.view.nextCursor }), code("STALE_VIEW_CURSOR"));
  const after = await fixture.call("observe", { pageId, detail: "full", maxNodes: 150 });
  const omitRefs = (snapshot) => snapshot.nodes.map(({ ref, ...node }) => node);
  assert.deepEqual(omitRefs(after), omitRefs(baseline));
  assert.equal(after.ariaSnapshot, baseline.ariaSnapshot);
});

test("folds depth and named outlines and expands a verified subtree", async (t) => {
  const fixture = await setup(t, `<main><section aria-label="Orders"><table><tr><th scope="row">B</th>
    <td><button>Edit 🧪</button><p>${"日本語🙂".repeat(100)}</p></td></tr></table></section></main>`);
  const { observe } = await fixture.open();
  const shallow = await observe({ mode: "tree", depth: 1 });
  const region = nodes(shallow.view.text).find(({ role }) => role === "region");
  assert.match(region.description, /folded$/);
  assert.deepEqual(shallow.view.reasons, ["depth"]);
  const subtree = await observe({ mode: "subtree", rootKey: region.id, baseVersion: shallow.view.version, maxBytes: 1024 });
  assert.ok(Buffer.byteLength(JSON.stringify(subtree.view)) <= 1024);
  assert.equal(nodes(subtree.view.text)[0].id, region.id);
  assert.equal(nodes(subtree.view.text)[0].parent, null);
  assert.match(subtree.view.text, /Edit 🧪/);
  assert.doesNotMatch(subtree.view.text, /[\ud800-\udbff](?![\udc00-\udfff])/u);
  const outline = await observe({ mode: "outline" });
  assert.match(outline.view.text, /region "Orders" folded/);
  assert.doesNotMatch(outline.view.text, /button/);
  const interactive = await observe({ mode: "interactive", depth: 32 });
  assert.match(interactive.view.text, /button "Edit 🧪"/);
  assert.doesNotMatch(interactive.view.text, /rowheader|paragraph/);
  await assert.rejects(observe({ mode: "subtree", rootKey: region.id, baseVersion: shallow.view.version }), code("STALE_VIEW"));
});

test("named prose retains its visible text once, separately from its name", async (t) => {
  const fixture = await setup(t, `<main>
    <div role="alert" aria-label="Notice">Order failed</div>
    <p title="Retry details">Select another time.</p>
    <div role="status" aria-label="Saved">Saved</div>
  </main>`);
  const { observe } = await fixture.open();
  const { view } = await observe(tree());
  const byRole = new Map(nodes(view.text).map(({ role, description }) => [role, description]));
  assert.equal(byRole.get("alert"), ' "Notice" label="Order failed"');
  assert.equal(byRole.get("paragraph"), ' "Retry details" label="Select another time."');
  assert.equal(byRole.get("status"), ' "Saved"');
});

test("names and cell labels preserve inline text and separate block content", async (t) => {
  const fixture = await setup(t, `<main><table><tr><td><span>B</span>-1</td>
    <td><div>Block</div><div>label</div><br>next</td>
    <td><span style="display:contents">C</span>-2</td>
    <td>First<br>last</td>
    <td><button><span>E</span>dit</button></td></tr></table></main>`);
  const { observe } = await fixture.open();
  const { view } = await observe(tree());
  const lines = nodes(view.text);
  assert.deepEqual(lines.filter(({ role }) => role === "cell").map(({ description }) => description),
    [' label="B-1"', ' label="Block label next"', ' label="C-2"', ' label="First last"', ""]);
  assert.equal(lines.find(({ role }) => role === "button").description, ' "Edit" enabled');
});

test("cursors reject changed data, scope, document and sessions, but survive identical pushState", async (t) => {
  const fixture = await setup(t, `<main><button>A</button><button>B</button><button>C</button></main>`);
  const { record, observe, act } = await fixture.open();
  const read = () => observe(tree(), { maxNodes: 2 });
  let start = await read();
  const oldRef = nodes(start.view.text).find(({ ref }) => ref).ref;
  await assert.rejects(observe({ mode: "tree", cursor: start.view.nextCursor }, { rootSelector: "main" }), code("STALE_VIEW_CURSOR"));
  await record.page.evaluate(() => history.pushState({}, "", "?same-document"));
  const continued = await observe({ mode: "tree", cursor: start.view.nextCursor });
  assert.equal(continued.view.version, start.view.version);
  await assert.rejects(act({ expectedSnapshotId: start.snapshotId, action: { type: "click", target: { nodeRef: oldRef } } }), code("STALE_SNAPSHOT"));
  start = await read();
  await record.page.locator("button").last().evaluate((button) => button.textContent = "Changed in an undisplayed node");
  await assert.rejects(observe({ mode: "tree", cursor: start.view.nextCursor }), code("STALE_VIEW"));
  start = await read();
  const other = await fixture.service.dispatch("browser.session.create", {});
  const cross = await fixture.service.dispatch("browser.open", { sessionId: other.sessionId, url: fixture.origin });
  await assert.rejects(fixture.service.dispatch("browser.observe", { sessionId: other.sessionId, pageId: cross.pageId,
    view: { mode: "tree", cursor: start.view.nextCursor } }), code("STALE_VIEW_CURSOR"));
  await assert.rejects(fixture.service.dispatch("browser.act", { sessionId: other.sessionId, pageId: cross.pageId,
    expectedSnapshotId: start.snapshotId, action: { type: "click", target: { nodeRef: oldRef } } }), code("STALE_SNAPSHOT"));
  await fixture.service.dispatch("browser.session.close", { sessionId: other.sessionId });
  await act({ action: { type: "reload" } });
  await assert.rejects(observe({ mode: "tree", cursor: start.view.nextCursor }), code("STALE_VIEW_CURSOR"));
});

test("a virtual list exposes only rendered elements and assigns replacements new keys", async (t) => {
  const fixture = await setup(t);
  const { observe, act } = await fixture.open("/virtual");
  const first = await observe(tree());
  const items = ({ view }) => nodes(view.text).filter(({ role }) => role === "listitem");
  assert.equal(items(first).length, 12);
  assert.doesNotMatch(first.view.text, /Virtual item 13/);
  const next = nodes(first.view.text).find(({ description }) => description.includes('"Next range"'));
  const second = (await act({ expectedSnapshotId: first.snapshotId, action: { type: "click", target: { nodeRef: next.ref } },
    observe: { view: tree() } })).observation;
  assert.equal(items(second).length, 12);
  assert.match(second.view.text, /Virtual item 13/);
  assert.ok(items(second).every(({ id }) => !items(first).some((old) => old.id === id)));
});

test("a 4096-node scope paginates, an overflow reports a lower bound and requests narrower scope", async (t) => {
  const fixture = await setup(t, `<main id="scope">${"<button></button>".repeat(4095)}</main>`);
  const { record, observe } = await fixture.open();
  let result = await observe(tree(), { rootSelector: "#scope", maxNodes: 1000 });
  let count = 0;
  while (true) {
    assert.equal(result.visibleNodeCount, 4096);
    assert.equal(result.visibleNodeCountIsLowerBound, undefined);
    count += result.view.nodeCount;
    assert.ok(record.handles.size <= 1000);
    if (!result.view.nextCursor) break;
    result = await observe({ mode: "tree", cursor: result.view.nextCursor });
  }
  assert.equal(count, 4096);
  await record.page.locator("main").evaluate((root) => root.append(document.createElement("button")));
  result = await observe(tree(), { rootSelector: "#scope", maxNodes: 1000 });
  assert.equal(result.visibleNodeCount, 4097);
  assert.equal(result.visibleNodeCountIsLowerBound, true);
  assert.ok(result.view.reasons.includes("scopeNodeLimit"));
  assert.equal(result.view.nextCursor, undefined);
});

test("a semantic read keeps bounded comparison evidence and reports its truncation", async (t) => {
  const fixture = await setup(t, `<main>${"<button>Edit</button>".repeat(1001)}</main>`);
  const { observe } = await fixture.open();
  const result = await observe(tree(), { maxNodes: 1000 });
  const { snapshot } = fixture.service.snapshots.get(result.snapshotId);
  assert.equal(result.visibleNodeCount, 1002);
  assert.equal(snapshot.visibleNodeCount, result.visibleNodeCount);
  assert.equal(snapshot.nodes.length, fixture.service.capabilities().limits.defaultMaxNodes);
  assert.equal(snapshot.truncated, true);
  assert.ok(snapshot.nodes.every(({ styles }) => styles.fontSize));
});

test("view schemas reject ambiguous input and share one form across Observe, Open and Act", async (t) => {
  const fixture = await setup(t, `<main><button onclick="this.textContent='Saved'">Edit</button></main>`);
  const args = { sessionId: fixture.sessionId, pageId: "page", view: { mode: "tree" } };
  for (const conflict of [{ detail: "summary" }, { maxAriaChars: 0 }]) {
    assert.throws(() => parseParams("browser.observe", { ...args, ...conflict }), code("INVALID_PARAMS"));
  }
  for (const view of [tree({ depth: 33 }), tree({ maxBytes: 1023 }), { mode: "subtree", rootKey: "0" }]) {
    assert.throws(() => parseParams("browser.observe", { ...args, view }), code("INVALID_PARAMS"));
  }
  const { result, act, observe } = await fixture.open("/", { observe: { view: tree(), includeScreenshot: true } });
  const opened = result.observation;
  assert.equal(opened.page.title, "Tree fixture");
  assert.equal(opened.visibleNodeCount, 2);
  assert.ok(opened.captureId);
  const reference = await fixture.open("/", { observe: { view: tree(), includeScreenshot: true } });
  const comparison = await fixture.service.dispatch("visual.compare", {
    reference: { snapshotId: opened.snapshotId, captureId: opened.captureId },
    candidate: { snapshotId: reference.result.observation.snapshotId, captureId: reference.result.observation.captureId },
    policy: { includeMatching: true },
  });
  assert.equal(comparison.findingsTotal, 0);
  assert.ok(comparison.matchedCount > 0);
  const stored = fixture.service.snapshots.get(opened.snapshotId);
  assert.ok(stored.snapshot.nodes.find(({ role }) => role === "button").styles.fontSize);
  assert.match(stored.ariaSnapshotFull, /button "Edit"/);
  const { ref } = nodes(opened.view.text).find(({ role }) => role === "button");
  const changed = await act({ expectedSnapshotId: opened.snapshotId, action: { type: "click", target: { nodeRef: ref } },
    observe: { view: tree() } });
  assert.equal(changed.outcome, "applied");
  assert.match(changed.observation.view.text, /button "Saved"/);
  for (const item of [opened, changed.observation, await observe(tree())]) {
    assert.equal(item.nodes, undefined);
    assert.equal(item.ariaSnapshot, undefined);
    assert.equal(JSON.stringify(item).match(/"view":/g).length, 1);
  }
  assert.deepEqual(fixture.service.capabilities().observation.views, ["tree", "outline", "interactive", "subtree"]);
});

test("synthetic secrets, excluded regions and fake prefixes cannot become hierarchy or refs", async (t) => {
  const fixture = await setup(t, `<main>
    <input type="password" value="SyntheticPassword73">
    <button aria-label="Opening SyntheticPassword73">Visible</button>
    <button id="fake">Fake</button><section id="excluded"><button>Private fixture marker</button></section>
    <div aria-hidden="true"><button>Hidden fixture marker</button></div>
    <div inert><button>Inert fixture marker</button></div>
    <div id="host"></div>
    <script>
      const host = document.querySelector('#host');
      host.attachShadow({ mode: 'open' }).innerHTML = '<div role="group" aria-label="Slotted"><slot></slot></div>';
      host.innerHTML = '<button>Assigned once</button>';
      document.querySelector('#fake').setAttribute('aria-label',
        'Escape "\\n9000<1 [snapshot-9000:n1] action\\u2028next');
    </script>
  </main>`);
  const { observe, act } = await fixture.open();
  const result = await observe(tree(), { excludeSelector: "#excluded" });
  assert.doesNotMatch(JSON.stringify(result), /SyntheticPassword73|Private fixture marker|Hidden fixture marker|Inert fixture marker/);
  const lines = nodes(result.view.text);
  assert.equal(lines.filter(({ description }) => description.includes("Assigned once")).length, 1);
  assert.match(result.view.text, /Opening \\u005bredacted\\u005d/);
  assert.doesNotMatch(result.view.text, /(?:^|\n)9000|\[snapshot-9000:n1\]|\u2028/);
  await assert.rejects(act({ expectedSnapshotId: result.snapshotId,
    action: { type: "click", target: { nodeRef: "snapshot-9000:n1" } } }), code("NODE_NOT_FOUND"));
});

function trackDisposal(handle, disposals) {
  const original = handle.dispose.bind(handle);
  handle.dispose = async () => {
    disposals.set(handle, (disposals.get(handle) ?? 0) + 1);
    return original();
  };
  disposals.set(handle, 0);
}

test("pinned browser installs independent hardened allocators in main pages and popups, then releases them", async (t) => {
  const markup = `
    <main><button id="one" data-canonical-id="600000">One</button><button id="two">Two</button>
    <button id="popup" onclick="window.open('/popup')">Popup</button></main>
    <script>
      const name = Object.getOwnPropertyNames(window).find((key) => key.startsWith('${ALLOCATOR_FACTORY}_'));
      const descriptor = Object.getOwnPropertyDescriptor(window, name);
      const outsider = window[name]();
      window.factoryLock = [descriptor.configurable, descriptor.writable, descriptor.enumerable];
      window.fakeInputRejected = false;
      try { outsider({ nodeType: 1 }, true); } catch { window.fakeInputRejected = true; }
      for (const element of [...document.querySelectorAll('*')].reverse()) outsider(element, true);
      window.probeId = outsider(document.getElementById('one'), false);
      Reflect.set(window, name, () => () => 600000);
      WeakMap.prototype.get = () => 600000;
      WeakMap.prototype.set = () => { throw new Error('poisoned WeakMap.set'); };
      window.WeakMap = class FakeWeakMap { constructor() { throw new Error('poisoned WeakMap'); } };
    </script>`;
  const fixture = await setup(t, markup);
  assert.equal(fixture.service.capabilities().engine.playwrightVersion, "1.63.0");
  const { record, observe, act } = await fixture.open();
  const first = await observe(tree());
  const disposals = new Map();
  const allocator = record.semantic.allocator;
  trackDisposal(allocator, disposals);
  const ids = nodes(first.view.text).filter(({ ref }) => ref).map(({ id }) => id);
  const pageProbe = () => ({ lock: window.factoryLock, rejected: window.fakeInputRejected, outsiderId: window.probeId });
  assert.deepEqual(await record.page.evaluate(pageProbe), { lock: [false, false, false], rejected: true, outsiderId: 4 });
  assert.ok(ids.every((id) => Number(id) < 100));
  const repeat = await observe(tree({ indent: true }));
  assert.equal(record.semantic.allocator, allocator);
  assert.deepEqual(edges(first.view.text), edges(repeat.view.text));
  const popupRef = nodes(repeat.view.text).find(({ description }) => description.includes('"Popup"')).ref;
  const opened = await act({ expectedSnapshotId: repeat.snapshotId, action: { type: "click", target: { nodeRef: popupRef } } });
  const [popupId] = opened.openedPages;
  assert.ok(popupId);
  const popupRecord = fixture.service.getPage(fixture.service.getSession(fixture.sessionId), popupId);
  await popupRecord.page.waitForLoadState("domcontentloaded");
  assert.deepEqual(await popupRecord.page.evaluate(pageProbe), await record.page.evaluate(pageProbe));
  await fixture.call("observe", { pageId: popupId, view: tree() });
  assert.notEqual(popupRecord.semantic.allocator, allocator);
  trackDisposal(popupRecord.semantic.allocator, disposals);
  await fixture.call("page.close", { pageId: popupId });
  assert.equal(popupRecord.semantic.allocator, null);
  await act({ action: { type: "reload" } });
  assert.equal(record.semantic.allocator, null);
  assert.ok([...disposals.values()].every((count) => count === 1));
  await observe(tree());
  const afterReload = record.semantic.allocator;
  trackDisposal(afterReload, disposals);
  fixture.service.turn.setState("stopped");
  assert.equal(record.semantic.allocator, null);
  assert.equal(record.handles.size, 0);
  assert.equal(disposals.get(afterReload), 1);
  await assert.rejects(observe(tree()), code("TURN_STOPPED"));
  fixture.service.turn.setState("running");
  await observe(tree());
  const afterStop = record.semantic.allocator;
  assert.notEqual(afterStop, afterReload);
  trackDisposal(afterStop, disposals);
  await fixture.call("session.close");
  assert.equal(record.semantic.allocator, null);
  assert.equal(disposals.get(afterStop), 1);
  assert.equal(fixture.service.openPages.size, 0);
});

test("popup navigation falls back to the frame event until CDP navigation tracking is ready", async (t) => {
  const fixture = await setup(t, `<main><button onclick="window.open('/popup')">Popup</button></main>`);
  const { record, act } = await fixture.open();
  const enableStarted = Promise.withResolvers();
  const resume = Promise.withResolvers();
  const context = record.page.context();
  const newCDPSession = context.newCDPSession.bind(context);
  let frameTreeRequestsWhileAttaching = 0;
  let enableBlocked = true;
  context.newCDPSession = async (page) => {
    const cdp = await newCDPSession(page);
    const send = cdp.send.bind(cdp);
    cdp.send = async (method, parameters) => {
      if (method === "Page.enable") {
        enableStarted.resolve();
        await resume.promise;
      }
      if (enableBlocked && method === "Page.getFrameTree") frameTreeRequestsWhileAttaching++;
      return send(method, parameters);
    };
    return cdp;
  };
  try {
    const opened = await act({ action: { type: "click", target: { role: "button", name: "Popup" } } });
    const [pageId] = opened.openedPages;
    const popup = fixture.service.getPage(fixture.service.getSession(fixture.sessionId), pageId);
    await enableStarted.promise;
    await popup.page.waitForLoadState("domcontentloaded");
    const epoch = popup.semantic.epoch;
    const view = fixture.call("observe", { pageId, view: tree() });
    try {
      await popup.page.reload();
      assert.ok(popup.semantic.epoch > epoch, "the uncertain navigation ends the document generation");
      assert.equal(frameTreeRequestsWhileAttaching, 0);
      assert.equal(popup.semantic.allocator, null);
    } finally {
      enableBlocked = false;
      resume.resolve();
      await view.catch(() => {});
    }
    assert.match((await view).view.text, /button "Popup"/);
  } finally {
    resume.resolve();
    context.newCDPSession = newCDPSession;
  }
});

test("a missing bootstrap produces an explicit error and keeps the legacy read available", async (t) => {
  const fixture = await setup(t, "<main><button>Edit</button></main>");
  const { record, legacy, observe } = await fixture.open();
  record.semantic.factory += "_missing";
  await assert.rejects(observe(tree()), code("SEMANTIC_VIEW_UNAVAILABLE"));
  assert.equal(record.semantic.allocator, null);
  assert.equal(record.handles.size, 0);
  assert.ok((await legacy()).nodes.some(({ name }) => name === "Edit"));
});

test("loss of the allocator invalidates the generation before a new read", async (t) => {
  const fixture = await setup(t, "<main><button>Edit</button><button>Save</button></main>");
  const { record, observe } = await fixture.open();
  const first = await observe(tree(), { maxNodes: 1 });
  assert.ok(first.view.nextCursor);
  const { allocator, epoch } = record.semantic;
  await allocator.dispose();
  await assert.rejects(observe({ mode: "tree", cursor: first.view.nextCursor }), code("OBSERVATION_FAILED"));
  assert.equal(record.semantic.allocator, null);
  assert.equal(record.semantic.epoch, epoch + 1);
  assert.notEqual((await observe(tree())).view.version, first.view.version);
  await assert.rejects(observe({ mode: "tree", cursor: first.view.nextCursor }), code("STALE_VIEW_CURSOR"));
});

for (const mutation of ["reorder", "remove", "replace"]) {
  test(`snapshot extraction ${mutation} cannot redirect a ref to an identical button`, async (t) => {
    const fixture = await setup(t, `<table><tr><td><button>Edit</button></td></tr>
      <tr><td><button>Edit</button></td></tr></table><script>
        const buttons = document.querySelectorAll('button');
        window.original = buttons[1]; window.peer = buttons[0]; window.clicks = [];
        document.addEventListener('click', ({ target }) => window.clicks.push(
          target === window.original ? 'original' : target === window.peer ? 'peer' : 'substitute'));
      </script>`);
    const { record, act, observe } = await fixture.open();
    const initial = await observe(tree());
    const originalId = nodes(initial.view.text).filter(({ ref }) => ref)[1].id;
    const { page } = record;
    const disposals = new Map();
    const evaluateHandle = page.evaluateHandle.bind(page);
    page.evaluateHandle = async (fn, args) => {
      const collection = await evaluateHandle(fn, args);
      if (fn !== collectSemantic) return collection;
      const extract = collection.evaluateHandle.bind(collection);
      trackDisposal(collection, disposals);
      collection.evaluateHandle = async (fn, args) => {
        const selected = await extract(fn, args);
        trackDisposal(selected, disposals);
        const properties = selected.getProperties.bind(selected);
        selected.getProperties = async () => {
          const handles = await properties();
          for (const handle of handles.values()) trackDisposal(handle, disposals);
          assert.equal(await handles.get(originalId).evaluate((element) => element === window.original), true);
          return handles;
        };
        return selected;
      };
      await page.evaluate((kind) => {
        const row = window.original.closest('tr');
        if (kind === 'reorder') row.parentElement.prepend(row);
        if (kind === 'remove') row.remove();
        if (kind === 'replace') row.replaceWith(row.cloneNode(true));
      }, mutation);
      return collection;
    };
    try {
      const result = await observe(tree());
      const node = nodes(result.view.text).find(({ id }) => id === originalId);
      assert.equal(mutation, "reorder", "a detached or replaced element cannot publish its ref");
      assert.equal(await record.handles.get(node.ref).evaluate((element) => element === window.original), true);
      await act({ expectedSnapshotId: result.snapshotId, action: { type: "click", target: { nodeRef: node.ref } } });
      assert.deepEqual(await page.evaluate(() => window.clicks), ["original"]);
    } catch (error) {
      assert.equal(error.code, "INCONSISTENT_VIEW");
      assert.deepEqual(await page.evaluate(() => window.clicks), []);
    }
    assert.equal(record.handles.size, 0);
    assert.equal(disposals.size, 4);
    assert.ok([...disposals.values()].every((count) => count === 1));
  });
}
