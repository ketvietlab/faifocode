import assert from "node:assert/strict";
import fs from "node:fs/promises";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { connect } from "../.claude/skills/faifocode-browser/scripts/browser-rpc.mjs";
import { MATRIX } from "./fixtures/design-parity/expected.mjs";
import { cellUrl, pair, readReport, sessionOptions } from "./fixtures/design-parity/replay.mjs";
import { startParityFixture } from "./fixtures/design-parity/site.mjs";

// Keeps the agent skill's bundled client and its documented flow working.
test("the agent skill client drives a login flow and a scoped comparison", async (t) => {
  const server = http.createServer((request, response) => {
    response.writeHead(200, { "content-type": "text/html; charset=utf-8" });
    if (request.url.startsWith("/welcome")) {
      response.end("<main><h1>Welcome</h1></main>");
      return;
    }
    const width = request.url === "/candidate" ? 240 : 200;
    response.end(`<body style="margin:0;display:flex">
      <aside style="width:${width}px;height:600px;background:#eee"><nav><a href="/">Home</a></nav></aside>
      <main style="flex:1;padding:16px">
        <form action="/welcome">
          <label for="email">Email</label><input id="email" name="email">
          <button>Sign in</button>
        </form>
      </main>
    </body>`);
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  const origin = `http://127.0.0.1:${server.address().port}`;
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-skill-"));
  const browser = await connect({ allowedOrigins: [origin], artifactsDir });
  let ownedSession;
  t.after(async () => {
    try {
      if (ownedSession) {
        assert.equal((await browser.call("browser.session.close", { sessionId: ownedSession })).outcome, "closed");
      }
    } finally {
      await browser.close();
      server.close();
      await fs.rm(artifactsDir, { recursive: true, force: true });
    }
  });

  await assert.rejects(
    browser.call("browser.observe", {}),
    (error) => error.code === "INVALID_PARAMS" && error.rpcCode === -32602,
  );

  const { sessionId } = await browser.call("browser.session.create", {
    viewport: { width: 800, height: 600 },
    allowedOrigins: [origin],
  });
  ownedSession = sessionId;
  const { pageId } = await browser.call("browser.open", { sessionId, url: `${origin}/reference` });
  let snapshot = await browser.call("browser.observe", { sessionId, pageId, rootSelector: "main", maxNodes: 80 });
  const email = snapshot.nodes.find((node) => node.role === "textbox" && node.name === "Email");
  await browser.call("browser.act", {
    sessionId,
    pageId,
    expectedSnapshotId: snapshot.snapshotId,
    action: { type: "fill", target: { nodeRef: email.ref }, value: "agent@example.test" },
  });
  snapshot = await browser.call("browser.observe", { sessionId, pageId, rootSelector: "main", maxNodes: 80 });
  const submit = snapshot.nodes.find((node) => node.role === "button" && node.name === "Sign in");
  await browser.call("browser.act", {
    sessionId,
    pageId,
    expectedSnapshotId: snapshot.snapshotId,
    action: { type: "click", target: { nodeRef: submit.ref } },
  });
  await browser.call("browser.wait", { sessionId, pageId, condition: { type: "text", text: "Welcome" } });

  const [reference, candidate] = await Promise.all(
    ["reference", "candidate"].map(async (name) => {
      const page = await browser.call("browser.open", { sessionId, url: `${origin}/${name}` });
      return browser.call("browser.observe", {
        sessionId,
        pageId: page.pageId,
        rootSelector: "main",
        includeScreenshot: true,
      });
    }),
  );
  const comparison = await browser.call("visual.compare", {
    reference: { snapshotId: reference.snapshotId, captureId: reference.captureId },
    candidate: { snapshotId: candidate.snapshotId, captureId: candidate.captureId },
    policy: {
      rasterRegions: {
        reference: { x: 200, y: 0, width: 500, height: 600 },
        candidate: { x: 240, y: 0, width: 500, height: 600 },
      },
    },
  });
  assert.equal(comparison.findings.some((finding) => finding.kind === "missing-element"), false);
  assert.equal(comparison.raster.width, 500);
});

test("replays the skill's paired parity recipe and fresh legacy fallback", async () => {
  const skill = await fs.readFile(new URL("../.claude/skills/faifocode-browser/SKILL.md", import.meta.url), "utf8");
  const recipe = skill.split("### Design parity across required states\n")[1].split("\n## ")[0];
  const examples = [...recipe.matchAll(/```json\n([\s\S]*?)\n```/g)].map((match) => JSON.parse(match[1]));
  assert.equal(examples.length, 2);
  const [observe, comparison] = examples;
  const { sessionId: sessionPlaceholder, pageId: pagePlaceholder, parity, ...legacyOptions } = observe;
  assert.deepEqual([sessionPlaceholder, pagePlaceholder, parity], ["<session>", "<page>", true]);
  const originFixture = await startParityFixture();
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "parity-guide-"));
  let browser;
  let sessionId;
  const files = [];
  try {
    browser = await connect({ allowedOrigins: [originFixture.origin], artifactsDir, env: {
      FAIFOCODE_BROWSER_ENGINE: "playwright", FAIFOCODE_BROWSER_DOWNLOAD: "0", FAIFOCODE_BROWSER_WINDOW: "0",
      FAIFOCODE_BROWSER_STATE_DIR: path.join(artifactsDir, "state"),
    } });
    assert.equal((await browser.call("browser.capabilities")).designParity.version, 1);
    const cell = { ...MATRIX[0], fixture: "gap" };
    ({ sessionId } = await browser.call("browser.session.create", sessionOptions(cell, originFixture.origin)));
    const pages = [];
    for (const side of ["reference", "candidate"]) {
      const { pageId } = await browser.call("browser.open", { sessionId, url: cellUrl(originFixture.origin, cell, side) });
      assert.equal((await browser.call("browser.wait", { sessionId, pageId, condition: { type: "settled" } })).outcome,
        "satisfied");
      pages.push(pageId);
    }
    const read = async (pageId, options) => {
      const observation = await browser.call("browser.observe", { ...options, sessionId, pageId });
      files.push(observation.capturePath);
      return observation;
    };
    const reference = await read(pages[0], observe);
    const candidate = await read(pages[1], observe);
    const report = await readReport((request) => browser.call("visual.compare", request),
      { ...comparison, reference: pair(reference), candidate: pair(candidate) });
    assert.equal(report.header.disposition, "mismatch");
    assert.equal(report.header.rasterMode, "contextOnly");
    assert.ok(report.pages > 1);
    const group = report.records.find(({ kind }) => kind === "group");
    assert.ok(report.records.some(({ kind, groupId, property }) =>
      kind === "measurement" && groupId === group.id && property === "rowGap"));

    const legacyReference = await read(pages[0], legacyOptions);
    const legacyCandidate = await read(pages[1], legacyOptions);
    const legacy = await browser.call("visual.compare", { reference: pair(legacyReference),
      candidate: pair(legacyCandidate), image: false });
    assert.equal(legacy.status, "failed");
    assert.equal(legacy.mode, undefined);
  } finally {
    try {
      if (sessionId) {
        assert.equal((await browser.call("browser.session.close", { sessionId })).outcome, "closed", `Session ${sessionId}`);
        for (const file of files) await assert.rejects(fs.access(file), { code: "ENOENT" });
      }
    } finally {
      try { await browser?.close(); } finally {
        await originFixture.close();
        await fs.rm(artifactsDir, { recursive: true, force: true });
      }
    }
  }
});
