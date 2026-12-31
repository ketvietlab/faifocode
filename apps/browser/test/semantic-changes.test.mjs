// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import test from "node:test";
import { diffSemanticTrees, replaySemanticDelta } from "../src/semantic-delta.mjs";
import { LIMITS } from "../src/protocol.mjs";
import { EXPECTED_ITEMS } from "./fixtures/semantic-baseline/site.mjs";
import { nodes, setup } from "./fixtures/semantic-view.mjs";

const tree = { mode: "tree", depth: 32, maxBytes: 32000 };
const changes = ({ view }, options) => ({ mode: "changes", baseVersion: view.version, ...options });
const code = (expected) => (error) => error.code === expected;
const click = (name) => ({ type: "click", target: { role: "button", name } });
const bytes = (view) => Buffer.byteLength(JSON.stringify(view), "utf8");

function decode(text) {
  return nodes(text).map(({ id, parent, ref, role, description }) => {
    const [, name, label, state] = /^(?: ("(?:[^"\\]|\\.)*"))?(?: label=("(?:[^"\\]|\\.)*"))?(.*)$/.exec(description);
    return { id, parentId: parent, role, ...(name && { name: JSON.parse(name) }),
      ...(label && { label: JSON.parse(label) }), ...(state && { states: state.trim().split(" ") }),
      ...(ref && { actionable: true }) };
  });
}

// A client only receives the wire data. Reattach by final anchors on each
// sibling list, then walk it in order to construct the next tree.
function apply(before, { remove, insert, move, update }) {
  const removed = new Set(remove);
  const moved = new Map(move.map((step) => [step.id, step]));
  const updates = new Map(update.map(({ id, fields }) => [id, fields]));
  const groups = new Map();
  const group = (parent) => {
    if (!groups.has(parent)) groups.set(parent, { stationary: [], incoming: new Map() });
    return groups.get(parent);
  };
  const nodeMap = new Map();
  for (const node of before) {
    if (removed.has(node.id)) continue;
    const position = moved.get(node.id);
    const parentId = position ? position.parentId : node.parentId;
    if (position) group(parentId).incoming.set(position.before, node.id);
    else group(parentId).stationary.push(node.id);
    nodeMap.set(node.id, updates.has(node.id) ? { id: node.id, parentId, ...updates.get(node.id) } : { ...node, parentId });
  }
  for (const { before: anchor, ...node } of insert) {
    group(node.parentId).incoming.set(anchor, node.id);
    nodeMap.set(node.id, node);
  }
  const result = [];
  const visit = (parent) => {
    const { stationary, incoming } = group(parent);
    const add = (id) => {
      if (incoming.has(id)) {
        const predecessor = incoming.get(id);
        incoming.delete(id);
        add(predecessor);
      }
      if (id === null) return;
      result.push(nodeMap.get(id));
      visit(id);
    };
    for (const id of [...stationary, null]) add(id);
    assert.equal(incoming.size, 0, "every position anchor was resolved");
  };
  visit(null);
  assert.equal(result.length, nodeMap.size, "every node is reachable");
  return result;
}

test("20 changes replay to the same scoped tree as fresh reads through pushState", async (t) => {
  const fixture = await setup(t);
  const tracked = await fixture.open("/board");
  const fresh = await fixture.open("/board");
  for (const page of [tracked, fresh]) {
    // Give the delta a realistic unchanged branch to avoid a cheaper reset.
    await page.record.page.locator("#board").evaluate((board) => {
      board.insertAdjacentHTML("beforeend", "<p>Unchanged business context</p>".repeat(45));
    });
  }
  const scope = { rootSelector: "#board" };
  let current = await tracked.observe(tree, scope);
  let model = decode(current.view.text);
  assert.deepEqual(model, decode((await fresh.observe(tree, scope)).view.text));
  const initialIds = model.filter(({ name }) => ["Item A", "Item B"].includes(name)).map(({ id }) => id);
  assert.equal(current.view.baseReady, true);
  for (let step = 1; step <= 20; step++) {
    const action = click("Next change");
    const input = { action, observe: { view: changes(current) } };
    const result = await tracked.act(input);
    await fresh.act({ action });
    current = result.observation;
    assert.equal(result.outcome, "applied");
    assert.equal(current.view.status, "delta", `step ${step}`);
    assert.equal(current.view.baseVersion, input.observe.view.baseVersion);
    assert.equal(current.view.snapshotId, current.snapshotId);
    model = apply(model, current.view.delta);
    assert.deepEqual(model, decode((await fresh.observe(tree, scope)).view.text));
    assert.deepEqual(model.filter(({ name }) => /^Item /.test(name ?? "")).map(({ name }) => name.slice(5)),
      EXPECTED_ITEMS[step].split(" "));
    assert.deepEqual(model.filter(({ name }) => ["Item A", "Item B"].includes(name)).map(({ id }) => id), initialIds);
    if (step % 4 === 0) assert.equal(result.navigation, "same-document");
  }
});

test("diff replays sibling anchors and moves an intact branch by its root", () => {
  const node = (id, parentId = null) => ({ id, parentId, role: "group" });
  const [table, a, b, button, other, inserted] = [node("1"), node("2", "1"), node("3", "1"),
    node("4", "3"), node("5"), node("6", "1")];
  const before = [table, a, b, button, other];
  const reordered = [table, a, inserted, b, button, other];
  const insertion = diffSemanticTrees(before, reordered);
  assert.deepEqual(insertion, { remove: [], insert: [{ ...inserted, before: b.id }], move: [], update: [] });
  assert.deepEqual(apply(before, insertion), reordered);
  const after = [table, inserted, other, { ...b, parentId: other.id }, button];
  const movement = diffSemanticTrees(reordered, after);
  assert.deepEqual(movement, { remove: [a.id], insert: [], move: [{ id: b.id, parentId: other.id, before: null }], update: [] });
  assert.deepEqual(apply(reordered, movement), after);
  assert.deepEqual(diffSemanticTrees(before, [table, other]).remove, [button.id, b.id, a.id]);
  for (const malformed of [[table, table], [node("8", "9"), node("9", "8")], [node("9", "42")]]) {
    assert.equal(diffSemanticTrees(before, malformed), null);
  }
  for (const move of [
    [{ id: b.id, parentId: button.id, before: null }],
    [{ id: b.id, parentId: "50", before: null }],
    [{ id: b.id, parentId: table.id, before: "50" }],
    [{ id: a.id, parentId: table.id, before: null }, { id: b.id, parentId: table.id, before: null }],
    [{ id: a.id, parentId: table.id, before: b.id }, { id: b.id, parentId: table.id, before: a.id }],
  ]) assert.equal(replaySemanticDelta(before, { remove: [], insert: [], update: [], move }), null);
});

test("a subtree replaces the baseline and only a continuous complete read enables changes", async (t) => {
  const fixture = await setup(t, `<main><section aria-label="Rows"><button>A</button><button>B</button></section>
    <aside><button>Outside</button></aside></main>`);
  const { observe, record } = await fixture.open();
  const full = await observe(tree);
  const root = nodes(full.view.text).find(({ role }) => role === "region");
  const subtree = { ...tree, mode: "subtree", rootKey: root.id, baseVersion: full.view.version };
  const pending = await observe(subtree, { maxNodes: 1 });
  assert.equal(pending.view.baseReady, false);
  assert.equal(pending.view.baseReason, "continuation");
  const reset = await observe(changes(pending));
  assert.equal(reset.view.status, "reset");
  assert.equal(reset.view.resetReason, "incompleteBaseline");
  assert.equal(reset.view.baseReady, false);
  assert.doesNotMatch(reset.view.text, /Outside/);
  await assert.rejects(observe({ mode: "subtree", cursor: pending.view.nextCursor }), code("STALE_VIEW_CURSOR"));
  await record.page.evaluate(() => history.pushState({}, "", "?same"));
  let continued = reset;
  while (continued.view.nextCursor) {
    continued = await observe({ mode: "changes", cursor: continued.view.nextCursor });
    assert.equal(continued.view.baseReady, !continued.view.nextCursor);
    assert.equal(continued.view.version, reset.view.version);
  }
  const unchanged = await observe(changes(continued));
  assert.equal(unchanged.view.status, "unchanged");
  assert.equal(unchanged.view.baseReady, true);
  await observe({ mode: "outline" });
  const afterOutline = await observe(changes(unchanged));
  assert.equal(afterOutline.view.status, "unchanged");
  assert.equal((await observe(changes(full))).view.status, "reset");
});

test("a delta is compared with the whole tree after a paginated baseline", async (t) => {
  const context = "Đơn hàng đang chờ đối soát 🧪. ".repeat(4);
  const fixture = await setup(t, `<main id="scope"><p id="status" role="status">Ready</p>
    ${`<p>${context}</p>`.repeat(8)}</main><aside id="small"><button>A</button></aside>`);
  const { observe, record } = await fixture.open();
  const scope = { rootSelector: "#scope", maxNodes: 1 };
  const first = await observe({ ...tree, maxBytes: 1024 }, scope);
  assert.equal(first.view.baseReady, false);
  assert.ok(first.view.nextCursor);
  let current = first;
  const model = decode(first.view.text);
  while (current.view.nextCursor) {
    current = await observe({ mode: "tree", cursor: current.view.nextCursor });
    model.push(...decode(current.view.text));
  }
  assert.equal(current.view.baseReady, true);
  await record.page.locator("#status").evaluate((status) => status.textContent = 'Saved "B" 🧪');
  const patch = await observe(changes(current));
  assert.equal(patch.view.status, "delta");
  assert.ok(bytes(patch.view) > bytes(first.view));
  assert.ok(bytes(patch.view) <= 1024);
  const fresh = await observe(tree, { rootSelector: scope.rootSelector });
  assert.ok(bytes(fresh.view) > 1024);
  assert.deepEqual(apply(model, patch.view.delta), decode(fresh.view.text));

  const small = await observe(tree, { rootSelector: "#small" });
  await record.page.locator("#small button").evaluate((button) => button.textContent = "B");
  const reset = await observe(changes(small));
  assert.equal(reset.view.status, "reset");
  assert.equal(reset.view.resetReason, "deltaTooLarge");
  assert.equal(reset.view.baseReady, true);
});

test("folded, oversized, omitted, missing and uncertain baselines reset within the budget", async (t) => {
  const fixture = await setup(t, "<main><section aria-label='Rows'><button>A</button></section></main>");
  const { observe, record, act } = await fixture.open();
  let result = await observe({ ...tree, depth: 1 });
  assert.equal(result.view.baseReady, false);
  result = await observe(changes(result));
  assert.equal(result.view.status, "reset");
  assert.equal(result.view.resetReason, "depth");
  result = await observe(changes(result, { depth: 32 }));
  assert.equal(result.view.status, "reset");
  assert.equal(result.view.baseReady, true);
  result = await observe(changes(result), { excludeSelector: "button" });
  assert.equal(result.view.resetReason, "scopeChanged");
  await act({ action: { type: "reload" } });
  result = await observe(changes(result, { maxBytes: 1024 }));
  assert.equal(result.view.resetReason, "missingBaseline");
  assert.ok(bytes(result.view) <= 1024);
  const previous = result;
  const cdp = record.diagnostics.cdp;
  await cdp.detach();
  result = await observe(changes(previous));
  assert.equal(result.view.resetReason, "missingBaseline");
  assert.equal(record.diagnostics.cdp, null);
  await record.page.locator("button").evaluate((button) => button.textContent = "x".repeat(162));
  const clipped = await observe(tree);
  assert.equal(clipped.view.baseReason, "abbreviated");
  result = await observe(changes(clipped));
  assert.equal(result.view.resetReason, "abbreviated");
  await record.page.locator("section").evaluate((root) => {
    root.innerHTML = `<button>${"🧪".repeat(120)}</button>`.repeat(600);
  });
  let oversized = await observe(tree, { maxNodes: 1000 });
  assert.ok(oversized.view.nextCursor);
  do {
    assert.equal(oversized.view.baseReason, "baselineByteLimit");
    assert.equal(oversized.view.baseReady, false);
    assert.equal(record.semantic.baseline.nodes, null);
    assert.ok(bytes(record.semantic.baseline) <= LIMITS.maxViewBaselineBytes);
    if (!oversized.view.nextCursor) break;
    oversized = await observe({ mode: "tree", cursor: oversized.view.nextCursor });
  } while (true);
  assert.equal((await observe(changes(oversized))).view.resetReason, "baselineByteLimit");
  await record.page.locator("section").evaluate((root) => root.innerHTML = "<button>X</button>".repeat(4097));
  const overflow = await observe(tree);
  assert.equal(overflow.view.baseReason, "scopeNodeLimit");
  assert.equal((await observe(changes(overflow))).view.resetReason, "scopeNodeLimit");
});

test("page and session lifetimes fence replay, continuation, allocator handles and recovered refs", async (t) => {
  const fixture = await setup(t);
  const first = await fixture.open("/board");
  const second = await fixture.open("/board");
  const { sessionId } = await fixture.service.dispatch("browser.session.create");
  const foreign = await fixture.service.dispatch("browser.open", { sessionId, url: `${fixture.origin}/board` });
  const other = fixture.service.getPage(fixture.service.getSession(sessionId), foreign.pageId);
  const scope = { rootSelector: "#items" };
  const foreignRead = () => fixture.service.dispatch("browser.observe", { sessionId, pageId: foreign.pageId, view: tree, ...scope });
  const full = await first.observe(tree, scope);
  const independent = await second.observe(tree, scope);
  const isolated = await foreignRead();
  const versions = [full, independent, isolated].map(({ view }) => view.version);
  assert.equal(new Set(versions).size, versions.length);
  const key = nodes(full.view.text).find(({ ref }) => ref).id;
  const inspection = { type: "self", key, version: full.view.version };
  await assert.rejects(fixture.call("inspect", { pageId: second.pageId, query: inspection }), code("STALE_VIEW"));
  await assert.rejects(fixture.service.dispatch("browser.inspect", { sessionId, pageId: foreign.pageId, query: inspection }), code("STALE_VIEW"));

  const child = await first.observe({ ...tree, mode: "subtree", rootKey: key, baseVersion: full.view.version });
  await first.record.page.locator("#items button").first().evaluate((button) => button.replaceWith(button.cloneNode(true)));
  await assert.rejects(first.observe(changes(child)), code("STALE_VIEW"));
  const pending = await first.observe(tree, { ...scope, maxNodes: 1 });
  assert.ok(pending.view.nextCursor);
  await assert.rejects(second.observe({ mode: "tree", cursor: pending.view.nextCursor }), code("STALE_VIEW_CURSOR"));
  assert.equal(other.semantic.baseline.version, isolated.view.version);

  const disposed = new Map();
  for (const record of [first.record, second.record, other]) {
    for (const handle of [record.semantic.allocator, ...record.handles.values()]) {
      const dispose = handle.dispose.bind(handle);
      disposed.set(handle, 0);
      handle.dispose = async () => {
        disposed.set(handle, disposed.get(handle) + 1);
        return dispose();
      };
    }
  }
  const oldRef = nodes(independent.view.text).find(({ ref }) => ref).ref;
  fixture.service.turn.setState("stopped");
  await assert.rejects(first.observe(tree, scope), code("TURN_STOPPED"));
  for (const record of [first.record, second.record, other]) {
    assert.equal(record.semantic.baseline, null);
    assert.equal(record.semantic.latest, null);
    assert.equal(record.semantic.allocator, null);
    assert.equal(record.handles.size, 0);
  }
  assert.ok([...disposed.values()].every((count) => count === 1));
  fixture.service.turn.setState("running");
  await assert.rejects(first.observe({ mode: "tree", cursor: pending.view.nextCursor }), code("STALE_VIEW_CURSOR"));
  await assert.rejects(second.act({ expectedSnapshotId: independent.snapshotId,
    action: { type: "click", target: { nodeRef: oldRef } } }), code("STALE_SNAPSHOT"));
  const recovered = await second.observe(changes(independent), scope);
  assert.equal(recovered.view.resetReason, "missingBaseline");
  assert.equal(recovered.view.baseReady, true);
  await second.act({ action: { type: "reload" } });
  const reloaded = await second.observe(changes(recovered));
  assert.equal(reloaded.view.resetReason, "missingBaseline");
  assert.equal(reloaded.rootSelector, "#items");
  assert.deepEqual(decode(reloaded.view.text), decode((await second.observe(tree, scope)).view.text));
  assert.doesNotMatch(reloaded.view.text, /Next change/);
  const foreignFresh = await foreignRead();
  await fixture.service.dispatch("browser.session.close", { sessionId });
  assert.equal(other.semantic.baseline, null);
  assert.equal(other.semantic.allocator, null);
  assert.equal(other.handles.size, 0);
  assert.ok(!fixture.service.snapshots.has(foreignFresh.snapshotId));
  await fixture.call("page.close", { pageId: second.pageId });
  assert.equal(second.record.semantic.baseline, null);
  assert.equal(second.record.semantic.allocator, null);
  assert.equal(second.record.handles.size, 0);
});
