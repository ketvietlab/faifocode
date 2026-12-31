import assert from "node:assert/strict";
import test from "node:test";
import { PageDiagnostics } from "../src/page-diagnostics.mjs";
import { LIMITS } from "../src/protocol.mjs";

const pageIds = { sessionId: "session-1", pageId: "page-1" };
const jsonBytes = (payload) => Buffer.byteLength(JSON.stringify(payload));
const fixtureUrl = (index) => `https://example.test/api/${index}?q=${"a".repeat(480)}`;

async function fixtureDiagnostics() {
  const diagnostics = new PageDiagnostics({
    on() {},
    context() { throw new Error("Fixture does not use CDP"); },
  });
  await diagnostics.ready;
  return diagnostics;
}

async function finish(diagnostics, url, { method = "POST", status = 200, failure = null } = {}) {
  await diagnostics.finishRequest({
    url: () => url,
    method: () => method,
    resourceType: () => "fetch",
    response: async () => ({ status: () => status }),
    sizes: async () => ({ responseBodySize: 4096 }),
    timing: () => ({ responseEnd: 42, startTime: 1700000000000 }),
  }, failure);
}

test("network pages stay within budget and polling returns no previously read records", async (t) => {
  const diagnostics = await fixtureDiagnostics();
  const query = (params = {}) => diagnostics.queryNetwork(params, pageIds);
  // Previous behavior: count-only, unfiltered default query from since=0.
  const legacy = () => ({
    ...pageIds, entries: diagnostics.network.slice(0, 100), cursor: diagnostics.networkSequence,
    hasMore: false, pendingRequests: 0, dropped: 0,
  });
  for (let index = 0; index < 60; index += 1) {
    await finish(diagnostics, fixtureUrl(index));
  }
  const initialBytes = jsonBytes(legacy());
  const pages = [query()];
  while (pages.at(-1).hasMore) {
    const previous = pages.at(-1);
    const next = query({ since: previous.cursor });
    assert.ok(next.cursor > previous.cursor);
    pages.push(next);
  }
  const seen = pages.flatMap((page) => page.entries.map(({ seq }) => seq));
  assert.deepEqual(seen, legacy().entries.map(({ seq }) => seq));
  assert.ok(pages.every((page) => jsonBytes(page) <= LIMITS.networkPageBytes));
  const drained = pages.at(-1);
  assert.deepEqual(query({ since: drained.cursor }).entries, []);

  await finish(diagnostics, fixtureUrl(60));
  const before = legacy();
  const after = query({ since: drained.cursor });
  assert.deepEqual(after.entries.map(({ seq }) => seq), [61]);
  const previouslySeen = new Set(seen);
  const repeats = (page) => page.entries.filter(({ seq }) => previouslySeen.has(seq)).length;
  assert.equal(repeats(before), 60);
  assert.equal(repeats(after), 0);
  assert.ok(jsonBytes(after) < jsonBytes(before) / 10);
  t.diagnostic(`Initial JSON bytes: ${initialBytes} before; ${pages.map(jsonBytes).join(", ")} by page after.`);
  t.diagnostic(`Poll JSON bytes/repeated records: ${jsonBytes(before)}/${repeats(before)} before; ${jsonBytes(after)}/${repeats(after)} after.`);
});

test("network cursors respect filters, record limits and the completion watermark", async () => {
  const diagnostics = await fixtureDiagnostics();
  await finish(diagnostics, "https://example.test/api/first", { status: 404 });
  await finish(diagnostics, "https://example.test/api/get", { method: "GET", status: 500 });
  await finish(diagnostics, "https://example.test/api/last", { failure: "failed" });
  await finish(diagnostics, "https://example.test/api/ok");
  const filter = { urlContains: "/api/", methods: ["POST"], resourceTypes: ["fetch"], failedOnly: true, limit: 1 };
  const first = diagnostics.queryNetwork(filter, pageIds);
  assert.deepEqual(first.entries.map(({ seq }) => seq), [1]);
  assert.deepEqual(first.statistics, { byStatus: { 404: 1 }, byType: { fetch: 1 } });
  assert.equal(first.hasMore, true);
  assert.equal(first.cursor, 1);
  const last = diagnostics.queryNetwork({ ...filter, since: first.cursor }, pageIds);
  assert.deepEqual(last.entries.map(({ seq }) => seq), [3]);
  assert.deepEqual(last.statistics, { byStatus: { failed: 1 }, byType: { fetch: 1 } });
  assert.equal(last.hasMore, false);
  assert.equal(last.cursor, 4);
  assert.equal(diagnostics.queryNetwork({ ...filter, since: 5 }, pageIds).cursor, 5);
});

test("network pages report evicted requests before filtering and count the retained results", async () => {
  const diagnostics = await fixtureDiagnostics();
  for (let index = 1; index <= LIMITS.maxNetworkEntries + 3; index += 1) {
    await finish(diagnostics, `https://example.test/${index}`, { status: index % 2 ? 200 : 404 });
  }
  const first = diagnostics.queryNetwork({ since: 1, failedOnly: true, limit: 2 }, pageIds);
  assert.deepEqual(first.entries.map(({ seq }) => seq), [4, 6]);
  assert.equal(first.dropped, 2);
  assert.equal(first.cursor, 6);
  assert.deepEqual(first.statistics, { byStatus: { 404: 2 }, byType: { fetch: 2 } });
  const next = diagnostics.queryNetwork({ since: first.cursor, failedOnly: true, limit: 2 }, pageIds);
  assert.deepEqual(next.entries.map(({ seq }) => seq), [8, 10]);
  assert.equal(next.dropped, 0);
});

test("network summary measures UTF-8 JSON at the byte boundary and full detail recovers a large entry", async () => {
  const urlPrefix = "https://example.test/api?q=";
  const suffix = "&match=needle";
  const failure = 'Lỗi: "\n"';
  const baseline = await fixtureDiagnostics();
  await finish(baseline, urlPrefix + suffix, { failure });
  const padding = LIMITS.networkPageBytes - jsonBytes(baseline.queryNetwork({}, pageIds));

  for (const difference of [-1, 0, 1]) {
    const diagnostics = await fixtureDiagnostics();
    const url = urlPrefix + "a".repeat(padding + difference) + suffix;
    await finish(diagnostics, url, { failure });
    const filter = { urlContains: "match=needle", failedOnly: true };
    const summary = diagnostics.queryNetwork(filter, pageIds);
    if (difference <= 0) {
      assert.equal(jsonBytes(summary), LIMITS.networkPageBytes + difference);
      assert.equal(summary.entries[0].url, url);
      assert.equal(summary.entries[0].truncated, undefined);
    } else {
      assert.ok(jsonBytes(summary) <= LIMITS.networkPageBytes);
      assert.equal(summary.entries[0].truncated, true);
      assert.ok(!summary.entries[0].url.includes(suffix));
      const full = diagnostics.queryNetwork({ ...filter, detail: "full", limit: 1 }, pageIds);
      assert.equal(jsonBytes(full), LIMITS.networkPageBytes + 1);
      assert.equal(full.entries[0].url, url);

      await finish(diagnostics, urlPrefix + suffix, { failure });
      const first = diagnostics.queryNetwork({ ...filter, detail: "full" }, pageIds);
      assert.equal(first.entries.length, 1);
      assert.equal(first.hasMore, true);
      await finish(diagnostics, url, { failure });
      const next = diagnostics.queryNetwork({ ...filter, since: first.cursor }, pageIds);
      assert.deepEqual(next.entries.map(({ seq }) => seq), [2]);
      assert.equal(next.hasMore, true);
      const last = diagnostics.queryNetwork({ ...filter, since: next.cursor }, pageIds);
      assert.deepEqual(last.entries.map(({ seq, truncated }) => [seq, truncated]), [[3, true]]);
      assert.equal(last.hasMore, false);
    }
  }
});
