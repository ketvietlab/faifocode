import assert from "node:assert/strict";
import test from "node:test";
import { PageDiagnostics } from "../src/page-diagnostics.mjs";
import { LIMITS } from "../src/protocol.mjs";

const ids = { sessionId: "session-1", pageId: "page-1" };
const jsonBytes = (result) => Buffer.byteLength(JSON.stringify(result), "utf8");

async function fixture() {
  const logs = new PageDiagnostics({
    on() {},
    context() { throw new Error("Fixture does not use CDP"); },
  });
  await logs.ready;
  return {
    add: (text, fields) => logs.addLog({ kind: "console", level: "error", text, source: null, ...fields }),
    query: (options = {}) => logs.queryLogs(options, ids),
  };
}

test("compact logs group nonadjacent records by kind, level and message within the selected page", async () => {
  const { add, query } = await fixture();
  const source = { url: "https://example.test/", line: 1, column: 1 };
  const stack = "🔥\n\"".repeat(800);
  add("same", { kind: "pageerror", source, stack });
  add("same", { kind: "pageerror", source, stack });
  add("different");
  add("same", { kind: "pageerror", source: { ...source, line: 2 }, stack });
  add("same", { level: "warning" });
  add("same");

  const summary = query({ detail: "summary" });
  assert.ok(jsonBytes(summary) <= LIMITS.defaultViewBytes);
  assert.deepEqual(summary.groups.map(({ kind, level, text, count }) => [kind, level, text, count]), [
    ["pageerror", "error", "same", 3],
    ["console", "error", "different", 1],
    ["console", "warning", "same", 1],
    ["console", "error", "same", 1],
  ]);
  assert.equal(summary.hasMore, false);
  const { seq } = summary.groups[0].sample;
  const full = query({ since: seq - 1, detail: "full", limit: 1 });
  assert.equal(full.entries[0].seq, seq);
  assert.equal(full.entries[0].stack, stack);
  const boundedFull = query({ since: seq - 1, detail: "full", maxBytes: LIMITS.minViewBytes });
  assert.ok(jsonBytes(boundedFull) <= LIMITS.minViewBytes);
  assert.equal(boundedFull.cursor, seq);
  assert.equal(boundedFull.hasMore, true);
  assert.equal(boundedFull.entries[0].truncated, true);
  assert.ok(stack.startsWith(boundedFull.entries[0].stack));
  assert.ok(boundedFull.entries[0].stack.length > 0);
  assert.equal(query().entries[0].stack, stack);
  assert.equal(query().entries[0].count, 2);
});

test("compact log pages progress past oversized UTF-8 records and never skip matching entries", async () => {
  const { add, query } = await fixture();
  for (let index = 0; index < 19; index += 1) {
    add(`${index} ${'🔥"\n'.repeat(240)}`);
  }
  add("filtered out", { level: "info" });
  const options = { maxBytes: LIMITS.minViewBytes, levels: ["error"] };
  const seen = [];
  let since = 0;
  for (;;) {
    const page = query({ ...options, since });
    assert.ok(jsonBytes(page) <= options.maxBytes);
    assert.ok(page.cursor > since);
    assert.ok(page.groups.length > 0);
    for (const group of page.groups) {
      assert.equal(group.truncated, true);
      assert.equal(group.text, group.text.toWellFormed());
      seen.push(group.sample.seq);
    }
    since = page.cursor;
    if (!page.hasMore) break;
  }
  assert.deepEqual(seen, query({ levels: options.levels }).entries.map(({ seq }) => seq));
  assert.equal(since, 20);
  assert.equal(query({ ...options, since: 25 }).cursor, 25);
});

test("logs report buffer evictions without counting repeats that stayed in the buffer", async () => {
  const { add, query } = await fixture();
  add("evicted");
  add("repeated");
  add("repeated");
  for (let index = 0; index < LIMITS.maxLogEntries - 1; index += 1) add(String(index));
  const first = query({ detail: "summary", limit: 1 });
  assert.equal(first.dropped, 1);
  assert.equal(first.cursor, 3);
  assert.equal(first.groups[0].count, 2);
  assert.equal(query({ since: 1 }).dropped, 0);
  assert.equal(query({ detail: "summary", since: first.cursor, limit: 1 }).groups[0].sample.seq, 4);
});
