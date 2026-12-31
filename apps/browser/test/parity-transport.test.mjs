// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import fs from "node:fs/promises";
import { createServer } from "node:http";
import os from "node:os";
import path from "node:path";
import { createInterface } from "node:readline";
import test from "node:test";
import { fileURLToPath } from "node:url";
import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";

const appRoot = fileURLToPath(new URL("../", import.meta.url));
const names = {
  "browser.capabilities": "browser_capabilities",
  "browser.session.create": "browser_create_session",
  "browser.session.close": "browser_close_session",
  "browser.open": "browser_open",
  "browser.observe": "browser_observe",
  "browser.act": "browser_act",
  "browser.capture": "browser_capture",
  "visual.compare": "visual_compare",
};
const expectations = { version: 1, screen: "fixture", state: "ready", referenceRevision: "a", candidateRevision: "b" };
const pair = ({ snapshotId, captureId }) => ({ snapshotId, captureId });

function fixture(url) {
  if (url.startsWith("/groups")) {
    const gap = url === "/groups-candidate" ? 12 : 4;
    const rows = Array.from({ length: 8 }, (_, i) => `<div data-canonical-id="PRIVATE_ROW_${i}">
      <button data-canonical-id="PRIVATE_BUTTON_${i}" aria-label='Ứng dụng 🔥 &quot;quoted&quot; ${i}'></button></div>`).join("");
    return `<!doctype html><meta charset="utf-8"><title>Ứng dụng 🔥 "contacts"</title>
      <style>section { display: grid; grid-template-columns: minmax(0, 1fr); row-gap: ${gap}px; }</style>
      <main data-canonical-id="PRIVATE_SCREEN"><section data-canonical-id="PRIVATE_LIST">${rows}</section>
        <input type="password" aria-label="Password" value="PRIVATE_FIXTURE_PASSWORD">
      </main>`;
  }
  const extra = url === "/clipped" || url === "/partial"
    ? Array.from({ length: url === "/clipped" ? 151 : 1001 }, (_, i) =>
      `<button data-canonical-id="extra-${i}" aria-label="Item ${i}"></button>`).join("") : "";
  const outsidePaint = url === "/paint" ? "#222" : "#ddd";
  const inset = url === "/geometry" ? 16 : 0;
  return `<!doctype html><meta charset="utf-8"><title>Parity fixture</title>
    <style>
      body { margin: 0; }
      main { margin: 12px; padding-left: ${inset}px; }
      body::after { content: ""; position: fixed; bottom: 0; width: 100%; height: 30%;
        background: ${outsidePaint}; pointer-events: none; }
    </style>
    <main id="panel" class="root" data-canonical-id="panel">
      <button data-canonical-id="edit">Edit<span class="omit">EXCLUDED_MARKER</span></button>
      ${extra}
    </main><aside class="root" aria-hidden="true"></aside>`;
}

async function transport(t, kind, env) {
  if (kind === "MCP") {
    const client = new Client({ name: "parity-wire-test", version: "1" });
    t.after(() => client.close());
    await client.connect(new StdioClientTransport({
      command: process.execPath, args: [path.join(appRoot, "src/mcp.mjs")], cwd: appRoot, env, stderr: "pipe",
    }));
    return async (method, params) => {
      const reply = await client.callTool({ name: names[method], arguments: params });
      return { result: reply.structuredContent, error: reply.isError ? reply.structuredContent?.code ?? "INVALID_PARAMS" : null,
        content: reply.content };
    };
  }
  const child = spawn(process.execPath, ["src/cli.mjs"], { cwd: appRoot, env, stdio: ["pipe", "pipe", "inherit"] });
  const closed = once(child, "close");
  t.after(async () => { child.stdin.end(); await closed; });
  const replies = createInterface({ input: child.stdout })[Symbol.asyncIterator]();
  let id = 0;
  return async (method, params) => {
    child.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", id: ++id, method, params })}\n`);
    const line = await replies.next();
    assert.equal(line.done, false, "JSON-RPC worker must answer");
    const reply = JSON.parse(line.value);
    assert.equal(reply.id, id);
    return { result: reply.result, error: reply.error?.data?.code ?? null };
  };
}

async function harness(t, kind) {
  const server = createServer((request, response) => {
    response.writeHead(200, { "content-type": "text/html; charset=utf-8" });
    response.end(fixture(request.url));
  });
  server.listen(0, "127.0.0.1");
  await once(server, "listening");
  t.after(() => new Promise((resolve) => server.close(resolve)));
  const origin = `http://127.0.0.1:${server.address().port}`;
  const artifacts = await fs.mkdtemp(path.join(os.tmpdir(), "parity-wire-"));
  t.after(() => fs.rm(artifacts, { recursive: true, force: true }));
  const invoke = await transport(t, kind, { ...process.env, FAIFOCODE_BROWSER_ARTIFACTS: artifacts,
    FAIFOCODE_BROWSER_ENGINE: "playwright", FAIFOCODE_BROWSER_DOWNLOAD: "0", FAIFOCODE_BROWSER_WINDOW: "0" });
  const call = async (method, params = {}, expectedError = null) => {
    const reply = await invoke(method, params);
    assert.equal(reply.error, expectedError, `${method} ${JSON.stringify(params)}`);
    return reply.result;
  };
  const session = async (viewport = { width: 640, height: 480 }) => (await call("browser.session.create", {
    allowedOrigins: [origin], viewport,
  })).sessionId;
  const open = async (sessionId, url = "/reference") => ({ sessionId,
    pageId: (await call("browser.open", { sessionId, url: origin + url })).pageId });
  const port = (page, options = {}) => ({ ...page, includeScreenshot: true, parity: true, ...options });
  const observe = (page, options, error) => call("browser.observe", port(page, options), error);
  const compare = (reference, candidate, args = {}, error) => call("visual.compare", {
    reference: pair(reference), candidate: pair(candidate), parity: expectations, image: false, ...args,
  }, error);
  return { artifacts, origin, invoke, call, session, open, port, observe, compare };
}

for (const kind of ["JSON-RPC", "MCP"]) {
  test(`${kind} enforces parity Observe options, unique scope and exclusions`, async (t) => {
    const { artifacts, origin, call, session, open, observe, port } = await harness(t, kind);
    const sessionId = await session();
    const page = await open(sessionId);
    for (const invalid of [{ includeScreenshot: false }, { includeScreenshot: undefined }, { detail: "full" },
      { view: { mode: "tree" } }, { visibleOnly: true }, { maxNodes: 20 }, { maxAriaChars: 400 }, { parity: false }]) {
      await call("browser.observe", JSON.parse(JSON.stringify(port(page, invalid))), "INVALID_PARAMS");
    }
    await call("browser.open", { sessionId, url: origin, observe: { parity: true } }, "INVALID_PARAMS");
    await call("browser.act", { ...page, action: { type: "reload" }, observe: { parity: true } }, "INVALID_PARAMS");
    for (const [scope, error] of [[{ rootSelector: "#missing" }, "OBSERVATION_ROOT_NOT_FOUND"],
      [{ rootSelector: ".root", excludeSelector: "aside" }, "PARITY_ROOT_AMBIGUOUS"],
      [{ rootSelector: "main", excludeSelector: "#panel" }, "PARITY_ROOT_EXCLUDED"]]) {
      await observe(page, scope, error);
    }
    assert.deepEqual(await fs.readdir(artifacts, { recursive: true }), []);
    const excluded = await observe(page, { detail: "summary", visibleOnly: false, label: "ready",
      rootSelector: "main", excludeSelector: ".omit" });
    assert.ok(excluded.captureId);
    assert.equal(excluded.ariaSnapshot, null);
    assert.equal(excluded.parity.aria, "excluded");
    assert.equal(excluded.nodes.find(({ role }) => role === "button").name, "Edit");
    assert.ok(!JSON.stringify(excluded).includes("EXCLUDED_MARKER"));
    assert.ok((await call("browser.observe", { ...page, rootSelector: ".root" })).nodes.length);
    await call("browser.session.close", { sessionId });
  });

  test(`${kind} binds exact parity capture IDs and uses complete private evidence`, async (t) => {
    const { call, session, open, observe, compare } = await harness(t, kind);
    const sessionId = await session();
    const page = await open(sessionId, "/clipped");
    const complete = await observe(page);
    assert.ok(complete.nodes.length <= 150 && complete.parity.retained > 150);
    assert.equal(complete.parity.summaryTruncated, true);
    assert.equal(complete.parity.complete, true, JSON.stringify(complete.parity));
    const substitute = await call("browser.capture", { ...page, image: false });
    assert.equal(substitute.documentRevision, complete.documentRevision);
    await compare({ ...complete, captureId: substitute.captureId }, complete, {}, "EVIDENCE_MISMATCH");
    const otherObservation = await observe(page);
    await compare({ ...complete, captureId: otherObservation.captureId }, complete, {}, "EVIDENCE_MISMATCH");
    assert.equal((await compare(complete, otherObservation)).disposition, "match");
    const partialPage = await open(sessionId, "/partial");
    const partial = await observe(partialPage);
    assert.ok(partial.parity.reasons.includes("recordLimit"));
    assert.equal((await compare(partial, partial)).disposition, "unverified");
    await call("browser.session.close", { sessionId });
  });

  test(`${kind} treats outside raster as context and preserves in-scope geometry failures`, async (t) => {
    const { call, session, open, observe, compare } = await harness(t, kind);
    const sessionId = await session();
    const reference = await open(sessionId);
    const paint = await open(sessionId, "/paint");
    const geometry = await open(sessionId, "/geometry");
    for (const rootSelector of ["main", undefined]) {
      const scope = rootSelector ? { rootSelector } : {};
      const baseline = await observe(reference, scope);
      const changed = await compare(baseline, await observe(paint, scope));
      assert.equal(changed.disposition, rootSelector ? "match" : "uncertain");
      assert.equal(changed.rawStatus, "failed");
      assert.equal(changed.rasterMode, rootSelector ? "contextOnly" : "viewport");
      assert.ok(changed.records.find(({ kind }) => kind === "raster").mismatchRatio > 0.05);
      const shifted = await compare(baseline, await observe(geometry, scope));
      assert.equal(shifted.disposition, "mismatch");
      assert.ok(shifted.records.some(({ aspect, disposition }) => aspect === "geometry" && disposition === "mismatch"));
    }
    await call("browser.session.close", { sessionId });
  });

  test(`${kind} reconstructs a private parity report at the minimum budget and binds its cursor`, async (t) => {
    const { call, invoke, session, open, observe, port, compare } = await harness(t, kind);
    assert.deepEqual((await call("browser.capabilities")).designParity, { version: 1 });
    const leftSession = await session();
    const rightSession = await session();
    const left = await open(leftSession, "/groups-reference");
    const right = await open(rightSession, "/groups-candidate");
    const options = { rootSelector: "main" };
    const observation = await invoke("browser.observe", port(left, options));
    assert.equal(observation.error, null);
    const reference = observation.result;
    const candidate = await observe(right, options);
    assert.ok(reference.nodes.some(({ name }) => name.includes('Ứng dụng 🔥 "quoted"')));
    assert.ok(!JSON.stringify(reference).includes("PRIVATE_FIXTURE_PASSWORD"));
    if (kind === "MCP") {
      assert.match(observation.content[0].text, /^Untrusted website content/);
      assert.equal(observation.content.length, 2);
      assert.deepEqual(JSON.parse(observation.content[1].text), reference);
    }

    for (const bad of [{ image: true }, { image: undefined }, { detail: "summary" }, { policy: {} }, { maxBytes: 1023 },
      { parity: { ...expectations, version: 2 } }, { parity: { ...expectations, state: "wild*" } },
      { parity: { ...expectations, other: true } }, { parity: { ...expectations,
        rules: [{ key: "item", aspect: "text", expect: "required" }] } }, { parity: { ...expectations,
        rules: Array(2).fill({ key: "item", aspect: "text", expect: "variable" }) } }]) {
      await compare(reference, candidate, bad, "INVALID_PARAMS");
    }
    await compare(reference, await observe(right), {}, "EVIDENCE_MISMATCH");
    await compare(reference, await observe(right, { ...options, excludeSelector: "#absent" }), {}, "EVIDENCE_MISMATCH");
    const otherSession = await session({ width: 641, height: 480 });
    const other = await open(otherSession, "/groups-candidate");
    const blocked = await compare(reference, await observe(other, options));
    assert.equal(blocked.disposition, "unverified");
    assert.equal(blocked.rawStatus, "blocked");
    assert.deepEqual(blocked.records.find(({ kind }) => kind === "environment-mismatch").fields, ["viewport"]);
    await call("browser.session.close", { sessionId: otherSession });

    const full = await compare(reference, candidate, { maxBytes: 32_000 });
    assert.equal(full.nextCursor, null);
    assert.equal(full.records[0].kind, "group");
    assert.ok(full.records.some(({ kind }) => kind === "measurement"));
    assert.ok(full.records.some(({ kind }) => kind === "member"));
    assert.ok(!JSON.stringify(full).match(/PRIVATE_|quoted|fx-|capturePath|diffPath/));
    const first = await compare(reference, candidate, { maxBytes: 1024 });
    assert.ok(first.nextCursor);
    let page = first;
    const records = [];
    const cursors = new Set();
    do {
      assert.ok(Buffer.byteLength(JSON.stringify(page), "utf8") <= 1024);
      assert.ok(page.records.length > 0);
      assert.deepEqual(page.counts, full.counts);
      assert.deepEqual(page.totals, full.totals);
      records.push(...page.records);
      const cursor = page.nextCursor;
      if (!cursor) break;
      assert.ok(!cursors.has(cursor));
      cursors.add(cursor);
      page = await compare(reference, candidate, { maxBytes: 1024, parity: { ...expectations, cursor } });
    } while (true);
    assert.deepEqual(records, full.records);
    const next = { maxBytes: 1024, parity: { ...expectations, cursor: first.nextCursor } };
    const tampered = (first.nextCursor.startsWith("a") ? "b" : "a") + first.nextCursor.slice(1);
    await compare(reference, candidate, { ...next, parity: { ...expectations, cursor: tampered } }, "PARITY_CURSOR_STALE");
    await compare(reference, candidate, { ...next, parity: { ...next.parity, state: "changed" } }, "PARITY_CURSOR_STALE");
    await compare(candidate, reference, next, "PARITY_CURSOR_STALE");

    if (kind === "MCP") {
      const reply = await invoke("visual.compare", { reference: pair(reference), candidate: pair(candidate),
        image: false, parity: next.parity, maxBytes: 1024 });
      assert.match(reply.content[0].text, /^Untrusted website content/);
      assert.equal(reply.content.length, 2);
      assert.deepEqual(JSON.parse(reply.content[1].text), reply.result);
      assert.ok(Buffer.byteLength(reply.content[1].text, "utf8") <= 1024);
    }
    await call("browser.act", { ...right, action: { type: "reload" } });
    await compare(reference, candidate, next, "PARITY_CURSOR_STALE");

    const latest = await observe(right, options);
    const nextFor = async (from, to) => {
      const { nextCursor } = await compare(from, to, { maxBytes: 1024 });
      assert.ok(nextCursor);
      return { parity: { ...expectations, cursor: nextCursor }, maxBytes: 1024 };
    };
    const leftFirst = await nextFor(reference, latest);
    await call("browser.session.close", { sessionId: leftSession });
    await compare(reference, latest, leftFirst, "PARITY_CURSOR_STALE");
    const replacement = await session();
    const rep = await observe(await open(replacement, "/groups-reference"), options);
    const rightFirst = await nextFor(rep, latest);
    await call("browser.session.close", { sessionId: rightSession });
    await compare(rep, latest, rightFirst, "PARITY_CURSOR_STALE");
    await call("browser.session.close", { sessionId: replacement });
  });
}
