// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import test from "node:test";
import { parseParams } from "../src/protocol.mjs";
import { jsonBytes } from "../src/reply-size.mjs";
import { nodes, setup } from "./fixtures/semantic-view.mjs";

const tree = { mode: "tree", depth: 32, maxBytes: 32000 };
const code = (expected) => (error) => error.code === expected;
const row = (id, name, status) => `<tr id="${id}"><th scope="row">${name}</th><td>${status}</td><td><button>Edit</button></td></tr>`;
const members = `<main><h1>Members</h1>
  <table aria-label="Members"><thead><tr><th>Name</th><th>Status</th><th>Actions</th></tr></thead>
  <tbody>${row("a", "Alex", "Active")}${row("b", "Blair", "Invited")}${row("c", "Casey", "Active")}</tbody></table>
  <button id="next">Next</button></main>
  <script>
    document.querySelector('#next').addEventListener('click', () => {
      document.querySelector('tbody').innerHTML = ${JSON.stringify(row("d", "Drew", "Blocked") + row("e", "Eli", "Active"))};
    });
  </script>`;

const tableKey = ({ view }) => nodes(view.text).find(({ role }) => role === "table").id;

async function open(t, markup = members) {
  const fixture = await setup(t, markup);
  const page = await fixture.open();
  const inspect = (query) => fixture.call("inspect", { pageId: page.pageId, query });
  return { fixture, ...page, inspect };
}

test("find tells duplicates apart, returns usable refs and preserves the snapshot", async (t) => {
  const { record, observe, act, inspect } = await open(t);
  const view = await observe(tree);
  const refs = record.handles.size;
  const found = await inspect({ type: "find", version: view.view.version, role: "button", name: "Edit" });
  assert.equal(found.status, "complete");
  assert.equal(found.matchCount, 3);
  assert.equal(found.snapshotId, view.snapshotId);
  assert.equal(record.lastSnapshotId, view.snapshotId);
  assert.equal(record.handles.size, refs);
  const lines = nodes(found.text);
  for (const name of ["Alex", "Blair", "Casey"]) assert.ok(found.text.includes(`label="${name}"`), found.text);
  const matched = lines.filter(({ id }) => found.matches.includes(id));
  assert.equal(matched.length, 3);
  assert.ok(matched.every(({ ref }) => ref));
  assert.ok(lines.filter(({ id }) => !found.matches.includes(id)).every(({ ref }) => !ref));
  assert.equal(await record.handles.get(matched[1].ref).evaluate((button) => button.closest("tr").id), "b");

  const partial = await inspect({ type: "find", version: view.view.version, role: "rowheader", name: "bla", exact: false });
  assert.equal(partial.matchCount, 1);
  const blairRow = nodes(view.view.text).find(({ id }) => id === nodes(partial.text).find(({ id }) => id === partial.matches[0]).parent);
  const scoped = await inspect({ type: "find", version: view.view.version, rootKey: blairRow.id, role: "button" });
  assert.equal(scoped.matchCount, 1);
  assert.equal((await inspect({ type: "find", version: view.view.version, name: "Nobody" })).matchCount, 0);
  assert.equal((await act({ expectedSnapshotId: view.snapshotId, action: { type: "click", target: { nodeRef: matched[1].ref } } })).outcome, "applied");
  await assert.rejects(inspect({ type: "find", version: view.view.version, role: "button" }), code("STALE_VIEW"));
});

test("relations reads parents, children, siblings and the current path", async (t) => {
  const { record, observe, act, inspect } = await open(t);
  const view = await observe(tree);
  const { version } = view.view;
  const found = await inspect({ type: "find", version, role: "rowheader", name: "Blair" });
  const header = found.matches[0];
  const relations = (key, relation, extra) => inspect({ type: "relations", key, version: extra ?? version, relation });
  const parent = await relations(header, "parent");
  const rowKey = nodes(parent.text)[0].id;
  assert.equal(nodes(parent.text)[0].role, "row");
  assert.deepEqual(nodes((await relations(rowKey, "children")).text).map(({ role }) => role), ["rowheader", "cell", "cell"]);
  assert.deepEqual(nodes((await relations(header, "siblings")).text).map(({ role }) => role), ["cell", "cell"]);
  const before = await relations(rowKey, "path");
  assert.equal(before.status, "complete");
  assert.match(before.path, /^[1-9]\d*(\.[1-9]\d*)+$/);
  assert.ok(!view.view.text.includes(before.path));

  await record.page.locator("tbody").evaluate((body) => body.prepend(body.querySelector("#b")));
  await assert.rejects(relations(rowKey, "path"), code("STALE_VIEW"));
  const moved = await observe(tree);
  assert.notEqual(moved.view.version, version);
  await assert.rejects(relations(rowKey, "path"), code("STALE_VIEW"));
  const after = await relations(rowKey, "path", moved.view.version);
  assert.notEqual(after.path, before.path);
  const [last, previous] = [after.path, before.path].map((path) => path.split("."));
  assert.deepEqual(last.slice(0, -1), previous.slice(0, -1));
  assert.deepEqual([previous.at(-1), last.at(-1)], ["3", "2"]);
  await assert.rejects(act({ expectedSnapshotId: moved.snapshotId, action: { type: "click", target: { nodeRef: after.path } } }),
    code("NODE_NOT_FOUND"));
  assert.throws(() => parseParams("browser.inspect", { sessionId: "s", pageId: "p",
    query: { type: "relations", key: after.path, version, relation: "path" } }), code("INVALID_PARAMS"));
});

test("extract reads two columns across result parts and table pages", async (t) => {
  const { record, observe, act, inspect } = await open(t);
  const view = await observe(tree);
  const query = { type: "extract", key: tableKey(view), version: view.view.version, columns: ["Name", 2] };
  const all = await inspect(query);
  assert.equal(all.status, "complete");
  assert.deepEqual(all.rows.map(({ values }) => values), [["Alex", "Active"], ["Blair", "Invited"], ["Casey", "Active"]]);
  assert.equal((await inspect({ ...query, rows: 1 })).rows.length, 1);
  await assert.rejects(inspect({ ...query, columns: ["Missing"] }), code("TARGET_NOT_FOUND"));
  assert.equal(record.lastSnapshotId, view.snapshotId);

  const next = nodes(view.view.text).find(({ description }) => description.includes('"Next"'));
  const clicked = await act({ expectedSnapshotId: view.snapshotId, action: { type: "click", target: { nodeRef: next.ref } },
    observe: { view: tree } });
  const second = await inspect({ ...query, version: clicked.observation.view.version, key: tableKey(clicked.observation) });
  assert.deepEqual(second.rows.map(({ values }) => values), [["Drew", "Blocked"], ["Eli", "Active"]]);
});

test("query results continue within their byte budget without skipping rows", async (t) => {
  const many = Array.from({ length: 60 }, (_, index) => row(`r${index}`, `Member ${index} ${"é".repeat(40)}`, "Active")).join("");
  const { record, observe, inspect } = await open(t,
    `<table><thead><tr><th>Name</th><th>Status</th><th>Actions</th></tr></thead><tbody>${many}</tbody></table>`);
  const view = await observe({ mode: "tree", depth: 1 });
  const query = { type: "extract", key: tableKey(view), version: view.view.version, columns: ["Name", "Status"], maxBytes: 1500 };
  const seen = [];
  let cursor;
  let first;
  do {
    const part = await inspect({ ...query, ...(cursor && { cursor }) });
    assert.ok(part.sessionId && part.pageId);
    assert.ok(jsonBytes(part) <= 1500, `${jsonBytes(part)}`);
    seen.push(...part.rows.map(({ values }) => values[0]));
    first ??= part.nextCursor;
    cursor = part.nextCursor;
  } while (cursor);
  assert.deepEqual(seen.map((name) => Number(name.split(" ")[1])), Array.from({ length: 60 }, (_, index) => index));
  await assert.rejects(inspect({ ...query, columns: [1], cursor: first }), code("STALE_VIEW_CURSOR"));
  await assert.rejects(inspect({ ...query, cursor: "cursor-forged" }), code("STALE_VIEW_CURSOR"));
  await record.page.locator("#r59 td").first().evaluate((cell) => cell.textContent = "Changed");
  await assert.rejects(inspect(query), code("STALE_VIEW"));
});

test("queries redact secrets and cannot search for them or run caller strings", async (t) => {
  const { record, observe, inspect } = await open(t,
    `<main><input type="password" value="hunter2-marker"><button>hunter2-marker</button></main>`);
  const view = await observe(tree);
  const { version } = view.view;
  assert.equal((await inspect({ type: "find", version, name: "hunter2-marker" })).matchCount, 0);
  assert.equal((await inspect({ type: "find", version, name: "hunter2", exact: false })).matchCount, 0);
  const buttons = await inspect({ type: "find", version, role: "button" });
  assert.ok(!JSON.stringify(buttons).includes("hunter2-marker"));
  await inspect({ type: "find", version, name: "\"); window.ran = true; (\"" });
  assert.equal(await record.page.evaluate(() => window.ran), undefined);
});

test("compact fields fit the byte budget and page long attributes; plain fields are unchanged", async (t) => {
  const long = "v".repeat(3000);
  const items = Array.from({ length: 30 }, (_, index) => `<li data-index="${index}" data-long="${long}">ü${index}</li>`).join("");
  const { fixture, record, pageId } = await open(t, `<input type="password" value="hunter2-marker">
    <ul>${items}</ul><p data-copy="hunter2-marker">x</p>`);
  const inspect = (args) => fixture.call("inspect", { pageId, ...args });
  const plain = await inspect({ selector: "li", fields: ["attributes", "text"], maxElements: 50 });
  assert.equal(plain.elements.length, 30);
  assert.equal(plain.elements[0].attributes["data-long"].length, 501);
  assert.equal(plain.compact, undefined);

  const request = { selector: "li", fields: ["attributes", "text"], maxElements: 50, compact: true, maxBytes: 2048 };
  const seen = [];
  let cursor;
  do {
    const part = await inspect({ ...request, ...(cursor && { cursor }) });
    assert.ok(jsonBytes(part) <= 2048, `${jsonBytes(part)}`);
    assert.equal(part.matchCount, 30);
    seen.push(...part.elements.map((element) => Number(element.attributes["data-index"])));
    cursor = part.nextCursor;
  } while (cursor);
  assert.deepEqual(seen, Array.from({ length: 30 }, (_, index) => index));

  const small = await inspect({ ...request, maxBytes: 1024 });
  assert.equal(small.elements[0].abbreviated, true);
  assert.ok(small.truncated);
  await record.page.locator("li").nth(29).evaluate((item) => item.dataset.index = "changed");
  await assert.rejects(inspect({ ...request, maxBytes: 1024, cursor: small.nextCursor }), code("STALE_VIEW_CURSOR"));
  const secret = await inspect({ selector: "p", fields: ["attributes"], compact: true });
  assert.equal(secret.elements[0].attributes["data-copy"], "[redacted]");
  await assert.rejects(inspect({ selector: "p", fields: ["text"], maxBytes: 2048 }), code("INVALID_PARAMS"));
});

test("every key a find prints can be asked about, on a view folded by depth", async (t) => {
  const { observe, inspect } = await open(t);
  const view = await observe({ mode: "tree", depth: 1 });
  const { version } = view.view;
  assert.ok(!view.view.text.includes('"Edit"'), view.view.text);
  const found = await inspect({ type: "find", version, role: "rowheader", name: "Blair" });
  for (const { id, role } of nodes(found.text)) {
    assert.ok((await inspect({ type: "self", key: id, version })).snapshotId, `${role} ${id}`);
  }
  const row = nodes(found.text).find(({ id }) => id === nodes(found.text).find((node) => node.id === found.matches[0]).parent);
  assert.equal((await inspect({ type: "relations", key: row.id, version, relation: "children" })).matchCount, 3);
  assert.equal((await inspect({ type: "find", version, rootKey: row.id, role: "button" })).matchCount, 1);
  await assert.rejects(inspect({ type: "find", version, rootKey: "999999", role: "button" }), code("STALE_VIEW"));
});

test("extract follows ARIA column spans and refuses cells spanning rows", async (t) => {
  const cell = (text, extra = "") => `<div role="cell" ${extra}>${text}</div>`;
  const header = (text, extra = "") => `<div role="columnheader" ${extra}>${text}</div>`;
  const grid = `<div role="table" aria-label="Plans"><div role="row">${header("Name", 'aria-colspan="2"')}${header("Status")}</div>
    <div role="row">${cell("Alex")}${cell("Admin")}${cell("Active")}</div></div>`;
  const spanned = `<table aria-label="Spanned"><thead><tr><th rowspan="2">Name</th><th>Contact</th></tr><tr><th>Mail</th></tr></thead>
    <tbody><tr><td>Alex</td><td>a@example.test</td></tr></tbody></table>`;
  const { observe, inspect } = await open(t, `<main>${grid}${spanned}</main>`);
  const view = await observe(tree);
  const [plans, other] = nodes(view.view.text).filter(({ role }) => role === "table");
  const query = { type: "extract", version: view.view.version };
  const rows = (await inspect({ ...query, key: plans.id, columns: ["Status", 2] })).rows;
  assert.deepEqual(rows.map(({ values }) => values), [["Active", "Admin"]]);
  await assert.rejects(inspect({ ...query, key: other.id, columns: ["Mail"] }), code("UNSUPPORTED_TABLE"));
});
