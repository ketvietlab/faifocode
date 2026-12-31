// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import test from "node:test";
import { LIMITS, parseParams } from "../src/protocol.mjs";
import { collectSemantic } from "../src/semantic-collection.mjs";
import { nodes, setup } from "./fixtures/semantic-view.mjs";

const tree = { mode: "tree", depth: 32, maxBytes: 32000 };
const changes = ({ view }) => ({ mode: "changes", baseVersion: view.version });
const code = (expected) => (error) => error.code === expected;
const target = ({ ref }) => ({ type: "click", target: { nodeRef: ref } });
const buttons = ({ view }) => nodes(view.text).filter(({ role }) => role === "button");
const query = ({ view }, key) => ({ type: "self", key, version: view.version });
const table = `<main><p id="status" role="status">Ready</p>
  <table><tr id="a"><th scope="row">A</th><td><button>Edit</button></td></tr>
  <tr id="b"><th scope="row">B</th><td><button>Edit</button></td></tr></table>
  ${"<p>Business context</p>".repeat(25)}</main>
  <script>
    window.original = document.querySelector('#b button');
    window.peer = document.querySelector('#a button');
    window.clicks = [];
    document.addEventListener('click', ({ target }) => window.clicks.push(
      target === window.original ? 'original' : target === window.peer ? 'peer' : 'substitute'));
  </script>`;

test("self resolves the duplicate Edit by key after delta and unchanged and keeps the snapshot", async (t) => {
  const fixture = await setup(t, table);
  const { record, pageId, observe, act } = await fixture.open();
  const inspect = (query) => fixture.call("inspect", { pageId, query });
  const full = await observe(tree);
  const [peer, original] = buttons(full);
  await record.page.locator("#status").evaluate((status) => status.textContent = "Saved");
  const patched = await observe(changes(full));
  assert.equal(patched.view.status, "delta");
  assert.equal(record.handles.size, 0);
  const recovered = await inspect(query(patched, original.id));
  assert.ok(recovered.actionable);
  assert.equal(recovered.snapshotId, patched.snapshotId);
  assert.equal(await record.handles.get(recovered.nodeRef).evaluate((element) => element === window.original), true);
  assert.deepEqual(await inspect(query(patched, original.id)), recovered);
  assert.equal(record.handles.size, 1);
  const hovered = await act({ expectedSnapshotId: recovered.snapshotId, action: { type: "hover", target: { nodeRef: recovered.nodeRef } },
    observe: { view: changes(patched) } });
  assert.equal(hovered.outcome, "applied");
  const unchanged = hovered.observation;
  assert.equal(unchanged.view.status, "unchanged");
  assert.notEqual(unchanged.snapshotId, recovered.snapshotId);
  assert.notEqual(unchanged.view.version, patched.view.version);
  assert.equal(record.handles.size, 0);
  await assert.rejects(act({ expectedSnapshotId: recovered.snapshotId, action: target({ ref: recovered.nodeRef }) }), code("STALE_SNAPSHOT"));
  await assert.rejects(act({ expectedSnapshotId: unchanged.snapshotId, action: target({ ref: recovered.nodeRef }) }), code("NODE_NOT_FOUND"));
  await assert.rejects(inspect(query(patched, original.id)), code("STALE_VIEW"));
  await assert.rejects(inspect(query(unchanged, "999999")), code("STALE_VIEW"));
  const otherPage = await fixture.open();
  const other = await otherPage.observe(tree);
  await assert.rejects(inspect(query(other, original.id)), code("STALE_VIEW"));
  const { sessionId } = await fixture.service.dispatch("browser.session.create");
  const isolated = await fixture.service.dispatch("browser.open", { sessionId, url: fixture.origin, observe: { view: tree } });
  await assert.rejects(inspect(query(isolated.observation, original.id)), code("STALE_VIEW"));
  await fixture.service.dispatch("browser.session.close", { sessionId });
  const heading = nodes(full.view.text).find(({ role }) => role === "status");
  const status = await inspect(query(unchanged, heading.id));
  assert.equal(status.actionable, false);
  assert.equal(status.nodeRef, undefined);
  const resolvedPeer = await inspect(query(unchanged, peer.id));
  // Simulate an otherwise full handle store without holding a thousand DOM
  // objects just to exercise the last free slot and refusal path.
  Object.defineProperty(record.handles, "size", { configurable: true, value: LIMITS.maxNodes });
  try {
    assert.deepEqual(await inspect(query(unchanged, peer.id)), resolvedPeer);
    await assert.rejects(inspect(query(unchanged, original.id)), code("VIEW_HANDLE_LIMIT"));
  } finally {
    delete record.handles.size;
  }
  const resolved = await inspect(query(unchanged, original.id));
  assert.equal((await act({ expectedSnapshotId: resolved.snapshotId, action: target({ ref: resolved.nodeRef }) })).outcome, "applied");
  assert.deepEqual(await record.page.evaluate(() => window.clicks), ["original"]);

  const before = await observe(tree);
  await record.page.locator("#b button").evaluate((button) => button.replaceWith(button.cloneNode(true)));
  await assert.rejects(inspect(query(before, original.id)), code("STALE_VIEW"));
  const replaced = await observe(changes(before));
  assert.equal(replaced.view.status, "delta");
  assert.ok(replaced.view.delta.remove.includes(original.id));
  await assert.rejects(inspect(query(replaced, original.id)), code("STALE_VIEW"));
  const inserted = replaced.view.delta.insert.find(({ role }) => role === "button");
  assert.notEqual(inserted.id, original.id);
  await assert.rejects(act({ expectedSnapshotId: before.snapshotId, action: target(buttons(before)[1]) }), code("STALE_SNAPSHOT"));
});

for (const mutation of ["reorder", "remove", "replace"]) {
  test(`self releases an exact captured handle if rows ${mutation} during extraction`, async (t) => {
    const fixture = await setup(t, table);
    const { record, pageId, observe } = await fixture.open();
    const initial = await observe(tree);
    const original = buttons(initial)[1];
    const version = await observe(changes(initial));
    const { page } = record;
    const evaluateHandle = page.evaluateHandle.bind(page);
    const disposals = new Map();
    const track = (handle) => {
      const dispose = handle.dispose.bind(handle);
      disposals.set(handle, 0);
      handle.dispose = async () => {
        disposals.set(handle, disposals.get(handle) + 1);
        return dispose();
      };
    };
    page.evaluateHandle = async (fn, args) => {
      const collection = await evaluateHandle(fn, args);
      if (fn !== collectSemantic) return collection;
      track(collection);
      const extract = collection.evaluateHandle.bind(collection);
      collection.evaluateHandle = async (fn, args) => {
        const selected = await extract(fn, args);
        track(selected);
        const properties = selected.getProperties.bind(selected);
        selected.getProperties = async () => {
          const handles = await properties();
          const exact = handles.get(original.id);
          track(exact);
          assert.equal(await exact.evaluate((element) => element === window.original), true);
          return handles;
        };
        return selected;
      };
      await page.evaluate((kind) => {
        const row = window.original.closest("tr");
        if (kind === "reorder") row.parentElement.prepend(row);
        if (kind === "remove") row.remove();
        if (kind === "replace") row.replaceWith(row.cloneNode(true));
      }, mutation);
      return collection;
    };
    await assert.rejects(fixture.call("inspect", { pageId, query: query(version, original.id) }), code("STALE_VIEW"));
    assert.equal(record.lastSnapshotId, version.snapshotId);
    assert.equal(record.handles.size, 0);
    assert.equal(disposals.size, 3);
    assert.deepEqual([...disposals.values()], [1, 1, 1]);
    assert.deepEqual(await page.evaluate(() => window.clicks), []);
  });
}

test("action, stopped batch, failed wait and failed observation report separate outcomes", async (t) => {
  const fixture = await setup(t, `<main>
    <button id="first">First</button><button id="second">Second</button><button id="third">Third</button></main>
    <script>
      window.clicks = [];
      document.addEventListener('click', ({ target }) => window.clicks.push(target.id));
      document.querySelector('#first').onclick = () => {
        const second = document.querySelector('#second');
        second.replaceWith(second.cloneNode(true));
      };
    </script>`);
  const { pageId, record, observe, act } = await fixture.open();
  const full = await observe(tree);
  const result = await act({ expectedSnapshotId: full.snapshotId, actions: buttons(full).map(target),
    then: { type: "load" }, observe: { view: changes(full) } });
  assert.equal(result.outcome, "stopped");
  assert.deepEqual(result.steps.map(({ outcome }) => outcome), ["applied", "failed", "skipped"]);
  assert.equal(result.stopped.code, "NODE_CHANGED");
  assert.equal(result.then, undefined);
  assert.ok(result.observation.view.version);
  assert.equal(result.requiresObservation, false);
  assert.deepEqual(await record.page.evaluate(() => window.clicks), ["first"]);

  const wait = fixture.service.wait.bind(fixture.service);
  fixture.service.wait = (request) => wait({ ...request, timeoutMs: 60 });
  const waited = await act({ action: { type: "click", target: { role: "button", name: "Third" } },
    then: { type: "text", text: "Never present", exact: true }, observe: { view: changes(result.observation) } });
  assert.equal(waited.outcome, "applied");
  assert.equal(waited.then.outcome, "failed");
  assert.equal(waited.then.code, "TIMEOUT");
  assert.ok(waited.observation.view.version);
  assert.equal(waited.requiresObservation, false);

  const observed = await act({ action: { type: "click", target: { role: "button", name: "Third" } },
    then: { type: "load" }, observe: { rootSelector: "#absent", view: tree } });
  assert.equal(observed.outcome, "applied");
  assert.equal(observed.then.outcome, "satisfied");
  assert.equal(observed.observation.error.code, "OBSERVATION_ROOT_NOT_FOUND");
  assert.equal(observed.requiresObservation, true);
  const retry = await fixture.call("observe", { pageId, view: tree });
  assert.ok(retry.view.baseReady);
  assert.deepEqual(await record.page.evaluate(() => window.clicks), ["first", "third", "third"]);
});

test("protocol validates self and keeps legacy inspect targets mutually exclusive", () => {
  const request = { sessionId: "session", pageId: "page", query: { type: "self", key: "1", version: "v-example" } };
  assert.deepEqual(parseParams("browser.inspect", request), request);
  for (const fields of [{ fields: ["text"] }, { selector: "button" }, { target: { nodeRef: "ref" } },
    { expectedSnapshotId: "snap" }, { query: { ...request.query, key: "001" } }]) {
    assert.throws(() => parseParams("browser.inspect", { ...request, ...fields }), code("INVALID_PARAMS"));
  }
});
