import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import fs from "node:fs/promises";
import http from "node:http";
import net from "node:net";
import { once } from "node:events";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";
import { BrowserService } from "../src/browser-service.mjs";
import { LIMITS } from "../src/protocol.mjs";

const fixtureRoot = path.join(path.dirname(fileURLToPath(import.meta.url)), "fixtures");

// %TEMP% can carry rules for other accounts, which the service rightly refuses.
function makePrivateOnWindows(directory) {
  if (process.platform !== "win32") return;
  const run = (name, args) => execFileSync(path.join(process.env.SystemRoot, "System32", name), args, { encoding: "utf8" });
  const [sid] = /S-1-[\d-]+/.exec(run("whoami.exe", ["/user", "/fo", "csv", "/nh"]));
  run("icacls.exe", [directory, "/inheritance:r", "/grant:r", `*${sid}:(OI)(CI)F`]);
}

async function startFixtureServer() {
  const server = http.createServer(async (request, response) => {
    if (request.url === "/login" && request.method === "POST") {
      const chunks = [];
      for await (const chunk of request) chunks.push(chunk);
      const credentials = JSON.parse(Buffer.concat(chunks).toString("utf8"));
      if (credentials.login !== "agent" || credentials.password !== "secret") {
        response.writeHead(401, { "content-type": "text/plain; charset=utf-8" });
        response.end("denied");
        return;
      }
      response.writeHead(200, {
        "content-type": "application/json; charset=utf-8",
        "set-cookie": "fixture_session=accepted; Path=/; HttpOnly; SameSite=Lax",
      });
      response.end(JSON.stringify({ token: "must-not-be-returned" }));
      return;
    }
    if (request.url === "/form") {
      response.writeHead(200, { "content-type": "text/html; charset=utf-8" });
      response.end(`<main><form onsubmit="event.preventDefault();done.textContent='Welcome ' + email.value">
        <label>Email <input id="email"></label><label>Password <input id="password" type="password"></label>
        <button>Sign in</button></form><p id="done"></p><a href="/reference">Leave</a></main>`);
      return;
    }
    if (request.url === "/protected") {
      if (!request.headers.cookie?.includes("fixture_session=accepted")) {
        response.writeHead(401, { "content-type": "text/plain; charset=utf-8" });
        response.end("sign in first");
        return;
      }
      response.writeHead(200, { "content-type": "text/html; charset=utf-8" });
      response.end('<main><h1 id="authenticated">Authenticated</h1></main>');
      return;
    }
    if (request.url === "/many") {
      const label = "Long action label ".repeat(20);
      const rows = Array.from({ length: 600 }, (_, index) => `<button id="b${index}">${label}${index}</button>`);
      response.writeHead(200, { "content-type": "text/html; charset=utf-8" });
      response.end(`<main>${rows.join("")}</main>`);
      return;
    }
    if (request.url === "/popup-opener") {
      response.writeHead(200, { "content-type": "text/html; charset=utf-8" });
      response.end(`<!doctype html><button onclick="window.open('/reference')">Open popup</button>`);
      return;
    }
    const name = request.url === "/candidate" ? "candidate.html" : "reference.html";
    response.writeHead(200, { "content-type": "text/html; charset=utf-8" });
    response.end(await fs.readFile(path.join(fixtureRoot, name)));
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  const address = server.address();
  return {
    server,
    origin: `http://127.0.0.1:${address.port}`,
    close: () => new Promise((resolve, reject) => server.close((error) => error ? reject(error) : resolve())),
  };
}

test("observes, acts, fences stale nodes, and compares structured render output", async (t) => {
  const fixture = await startFixtureServer();
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-test-"));
  const nativeCaptureRoot = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-native-test-"));
  makePrivateOnWindows(nativeCaptureRoot);
  const service = new BrowserService({ artifactsDir, nativeCaptureRoot });
  t.after(async () => {
    await service.close();
    await fixture.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
    await fs.rm(nativeCaptureRoot, { recursive: true, force: true });
  });

  const session = await service.createSession({
    viewport: { width: 800, height: 600 },
    deviceScaleFactor: 1,
    theme: "light",
    allowedOrigins: [fixture.origin],
    evidenceContext: { fixtureId: "workspace-light" },
  });
  const referencePage = await service.open({ sessionId: session.sessionId, url: `${fixture.origin}/reference` });
  const candidatePage = await service.open({ sessionId: session.sessionId, url: `${fixture.origin}/candidate` });

  const reference = await service.observe({
    sessionId: session.sessionId,
    pageId: referencePage.pageId,
    includeScreenshot: true,
    label: "reference",
  });
  const candidate = await service.observe({
    sessionId: session.sessionId,
    pageId: candidatePage.pageId,
    includeScreenshot: true,
    label: "candidate",
  });

  assert.ok(reference.ariaSnapshot.includes('button "Start"'));
  // Replies are summaries by default; the stored snapshots keep the computed styles that the
  // fontWeight finding below depends on.
  assert.equal(reference.detail, "summary");
  assert.ok(reference.nodes.every((node) => !("styles" in node) && !("clipped" in node)));
  assert.equal(reference.nodes.find((node) => node.stableId === "sidebar").bounds.width, 216);
  const scopedReference = await service.observe({
    sessionId: session.sessionId,
    pageId: referencePage.pageId,
    rootSelector: "#content",
  });
  assert.equal(scopedReference.rootSelector, "#content");
  assert.equal(scopedReference.nodes.some((node) => node.stableId === "sidebar"), false);
  const start = candidate.nodes.find((node) => node.stableId === "start");
  assert.ok(start);

  const comparison = await service.compare({
    reference: { snapshotId: reference.snapshotId, captureId: reference.captureId },
    candidate: { snapshotId: candidate.snapshotId, captureId: candidate.captureId },
    policy: { geometryTolerance: 1, maxPixelMismatchRatio: 0.05 },
  });
  assert.equal(comparison.status, "failed");
  assert.ok(comparison.findings.some((finding) => finding.kind === "geometry"));
  assert.ok(comparison.findings.some((finding) => finding.kind === "style" && finding.property === "fontWeight"));
  assert.ok(comparison.raster.mismatchRatio > 0);

  const withoutSidebarPixels = await service.compare({
    reference: { snapshotId: reference.snapshotId, captureId: reference.captureId },
    candidate: { snapshotId: candidate.snapshotId, captureId: candidate.captureId },
    policy: { ignoredRegions: [{ x: 0, y: 0, width: 216, height: 600 }] },
  });
  assert.equal(withoutSidebarPixels.raster.ignoredPixels, 216 * 600);
  assert.equal(withoutSidebarPixels.raster.comparedPixels, (800 - 216) * 600);

  const identical = await service.compare({
    reference: { snapshotId: reference.snapshotId, captureId: reference.captureId },
    candidate: { snapshotId: reference.snapshotId, captureId: reference.captureId },
  });
  assert.equal(identical.status, "passed");
  assert.equal(identical.raster.mismatchRatio, 0);

  const nativePath = path.join(nativeCaptureRoot, "desktop.png");
  await fs.copyFile(service.captures.get(reference.captureId).path, nativePath);
  const native = await service.dispatch("visual.compare.native", {
    reference: { snapshotId: reference.snapshotId, captureId: reference.captureId },
    candidate: { path: nativePath, viewport: { width: 800, height: 600 },
      deviceScaleFactor: 1, theme: "light" },
    policy: { maxPixelMismatchRatio: 0.05 },
  });
  assert.equal(native.status, "passed");
  assert.equal(native.mode, "raster-only");
  assert.equal(native.raster.mismatchRatio, 0);
  await assert.rejects(service.dispatch("visual.compare.native", {
    reference: { snapshotId: reference.snapshotId, captureId: reference.captureId },
    candidate: { path: service.captures.get(reference.captureId).path,
      viewport: { width: 800, height: 600 }, deviceScaleFactor: 1, theme: "light" },
  }), { code: "INVALID_NATIVE_CAPTURE" });

  await service.act({
    sessionId: session.sessionId,
    pageId: candidatePage.pageId,
    expectedSnapshotId: candidate.snapshotId,
    action: { type: "click", target: { nodeRef: start.ref } },
  });
  await assert.rejects(
    service.act({
      sessionId: session.sessionId,
      pageId: candidatePage.pageId,
      expectedSnapshotId: candidate.snapshotId,
      action: { type: "click", target: { nodeRef: start.ref } },
    }),
    (error) => error.code === "STALE_SNAPSHOT",
  );
  const afterAction = await service.observe({
    sessionId: session.sessionId,
    pageId: candidatePage.pageId,
  });
  assert.equal(afterAction.nodes.find((node) => node.stableId === "status").text, "Working");
});

test("summary observations stay within the byte budget and full detail returns everything", async (t) => {
  const fixture = await startFixtureServer();
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-test-"));
  const service = new BrowserService({ artifactsDir });
  t.after(async () => {
    await service.close();
    await fixture.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  const session = await service.createSession({ allowedOrigins: [fixture.origin] });
  const page = await service.open({ sessionId: session.sessionId, url: `${fixture.origin}/many` });
  const target = { sessionId: session.sessionId, pageId: page.pageId };

  const summary = await service.observe({ ...target, maxNodes: 1000 });
  assert.equal(summary.detail, "summary");
  assert.equal(summary.truncated, true);
  assert.ok(Buffer.byteLength(JSON.stringify(summary)) <= 32_000);
  assert.ok(summary.nodes.length > 0);
  assert.ok(summary.nodes.every((node) => !("styles" in node) && node.text.length <= 161));

  // A ref from a summary still addresses its node.
  const node = summary.nodes.find((candidate) => candidate.role === "button");
  const acted = await service.act({
    ...target,
    expectedSnapshotId: summary.snapshotId,
    action: { type: "hover", target: { nodeRef: node.ref } },
  });
  assert.ok(acted);
  // The result names the node it reached, as the snapshot did.
  assert.deepEqual(acted.target, { role: node.role, name: node.name.slice(0, 120) });

  const full = await service.observe({ ...target, maxNodes: 1000, detail: "full" });
  assert.equal(full.detail, undefined);
  assert.ok(full.nodes.length > summary.nodes.length);
  assert.ok(full.nodes.every((node) => node.styles && typeof node.clipped === "boolean"));
  assert.ok(Buffer.byteLength(JSON.stringify(full)) > 32_000);
});

test("denies origins outside the session policy before launching a page", async (t) => {
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-policy-"));
  const service = new BrowserService({ artifactsDir, allowedOrigins: ["https://example.test"] });
  t.after(async () => {
    await service.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  const session = await service.createSession({ allowedOrigins: ["https://example.test"] });
  await assert.rejects(
    service.open({ sessionId: session.sessionId, url: "https://not-allowed.test/" }),
    (error) => error.code === "NAVIGATION_DENIED",
  );
});

test("session requests establish browser cookies without exposing response secrets", async (t) => {
  const fixture = await startFixtureServer();
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-auth-"));
  const service = new BrowserService({ artifactsDir });
  t.after(async () => {
    await service.close();
    await fixture.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });

  const session = await service.createSession({ allowedOrigins: [fixture.origin] });
  const login = await service.request({
    sessionId: session.sessionId,
    url: `${fixture.origin}/login`,
    method: "POST",
    headers: { "content-type": "application/json" },
    json: { login: "agent", password: "secret" },
  });
  assert.deepEqual(
    Object.keys(login).sort(),
    ["contentType", "ok", "outcome", "redirected", "sessionId", "status", "url"],
  );
  assert.equal(login.status, 200);

  const page = await service.open({ sessionId: session.sessionId, url: `${fixture.origin}/protected` });
  const observation = await service.observe({ sessionId: session.sessionId, pageId: page.pageId });
  assert.equal(observation.nodes.find((node) => node.stableId === "authenticated").text, "Authenticated");
});

test("concurrent sessions reserve slots while starting", async (t) => {
  const fixture = await startFixtureServer();
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-limits-"));
  const service = new BrowserService({ artifactsDir });
  t.after(async () => {
    await service.close();
    await fixture.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  const options = { allowedOrigins: [fixture.origin] };

  // Sessions still starting count, so concurrent creates cannot overshoot the cap.
  const created = await Promise.allSettled(
    Array.from({ length: LIMITS.maxSessions + 1 }, () => service.createSession(options)),
  );
  const sessions = created.filter((result) => result.status === "fulfilled").map((result) => result.value);
  assert.equal(sessions.length, LIMITS.maxSessions);
  assert.equal(created.filter((result) => result.status === "rejected").length, 1);
  const { reason } = created.find((result) => result.status === "rejected");
  assert.equal(reason.code, "LIMIT_REACHED");
  assert.equal(reason.data.limit, LIMITS.maxSessions);
  await service.closeSession({ sessionId: sessions.pop().sessionId });
  await service.createSession(options);
});

test("concurrent opens and popups share the page limit across sessions", async (t) => {
  const fixture = await startFixtureServer();
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-page-limit-"));
  const service = new BrowserService({ artifactsDir });
  t.after(async () => {
    await service.close();
    await fixture.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  const options = { allowedOrigins: [fixture.origin] };
  const sessions = await Promise.all([service.createSession(options), service.createSession(options)]);
  const [{ sessionId }, other] = sessions;
  const open = (id, pathname = "/reference") => service.dispatch("browser.open", { sessionId: id, url: fixture.origin + pathname });
  const opener = await open(sessionId, "/popup-opener");
  const leftSession = service.sessions.get(sessionId);
  const openerHandle = leftSession.pages.get(opener.pageId).page;
  const contexts = [leftSession.context, service.sessions.get(other.sessionId).context];
  const clickPopup = async () => {
    const appeared = once(openerHandle, "popup");
    await service.dispatch("browser.act", {
      sessionId, pageId: opener.pageId, action: { type: "click", target: { role: "button", name: "Open popup" } },
    });
    const [popup] = await appeared;
    return popup;
  };

  const popup = await clickPopup();
  assert.equal(popup.isClosed(), false);
  const popupRecord = (await service.pages({ sessionId })).pages.find((page) => page.openerPageId === opener.pageId);
  assert.ok(popupRecord, "an admitted popup has its own page ID");

  // Keep the last explicit open pending inside newPage() so a popup races that reservation.
  const pending = Promise.withResolvers();
  const resume = Promise.withResolvers();
  let engineOpens = 0;
  for (const engineContext of contexts) {
    const newPage = engineContext.newPage.bind(engineContext);
    engineContext.newPage = async () => {
      engineOpens += 1;
      if (engineOpens === LIMITS.maxPages - 2) {
        pending.resolve();
        await resume.promise;
      }
      return newPage();
    };
  }
  const opens = Array.from({ length: LIMITS.maxPages }, (_, index) => {
    const owner = index === LIMITS.maxPages - 3 ? sessionId : sessions[index % 2].sessionId;
    return open(owner);
  });
  const settled = Promise.allSettled(opens);
  try {
    await pending.promise;
    assert.equal(engineOpens, LIMITS.maxPages - 2, "pending opens reserve worker-wide slots");
    const rejectedPopup = await clickPopup();
    if (!rejectedPopup.isClosed()) await rejectedPopup.waitForEvent("close", { timeout: 5_000 });
  } finally {
    resume.resolve();
    await settled;
  }

  const opened = await settled;
  const pages = opened.filter((result) => result.status === "fulfilled").map((result) => result.value);
  assert.equal(pages.length, LIMITS.maxPages - 2);
  assert.equal(engineOpens, LIMITS.maxPages - 2);
  assert.ok(contexts.every((engineContext) => engineContext.pages().length > 0));
  assert.equal(contexts.reduce((count, engineContext) => count + engineContext.pages().length, 0), LIMITS.maxPages);
  for (const result of opened.filter((entry) => entry.status === "rejected")) {
    assert.equal(result.reason.code, "LIMIT_REACHED");
  }

  await assert.rejects(
    open(other.sessionId),
    (error) => {
      assert.equal(error.code, "LIMIT_REACHED");
      assert.equal(error.data.limit, LIMITS.maxPages);
      assert.match(error.message, /browser_act.*navigate.*browser_close_page/);
      const expectedPages = [opener, { sessionId, pageId: popupRecord.pageId }, ...pages];
      const keys = (entries) => entries.map((entry) => `${entry.sessionId}/${entry.pageId}`).sort();
      assert.deepEqual(keys(error.data.openPages), keys(expectedPages));
      return true;
    },
  );

  const observation = await service.dispatch("browser.observe", { sessionId, pageId: opener.pageId });
  assert.ok(observation.nodes.some((node) => node.role === "button" && node.name === "Open popup"));
  await service.closePage({ sessionId, pageId: popupRecord.pageId });
  await open(other.sessionId);
});

test("navigate visits 25 addresses while keeping one page", async (t) => {
  const fixture = await startFixtureServer();
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-navigate-"));
  const service = new BrowserService({ artifactsDir });
  t.after(async () => {
    await service.close();
    await fixture.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  const { sessionId } = await service.createSession({ allowedOrigins: [fixture.origin] });
  const { pageId } = await service.open({ sessionId, url: fixture.origin });
  for (let index = 1; index <= 25; index += 1) {
    const url = `${fixture.origin}/fixture-${index}`;
    const { outcome } = await service.dispatch("browser.act", {
      sessionId, pageId, action: { type: "navigate", url },
    });
    assert.equal(outcome, "applied");
    const { pages } = await service.dispatch("browser.pages", { sessionId });
    assert.equal(pages.length, 1);
    assert.equal(pages[0].pageId, pageId);
    assert.equal(pages[0].url, url);
  }
});

test("opens with a snapshot and runs a form's actions in one call", async (t) => {
  const fixture = await startFixtureServer();
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-batch-test-"));
  const service = new BrowserService({ artifactsDir });
  t.after(async () => {
    await service.close();
    await fixture.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  const { sessionId } = await service.dispatch("browser.session.create", {});
  const opened = await service.dispatch("browser.open", { sessionId, url: `${fixture.origin}/form`, observe: true });
  const { pageId } = opened;
  const find = (snapshot, role, name) => ({ nodeRef: snapshot.nodes.find((node) => node.role === role && node.name === name).ref });
  let snapshot = opened.observation;
  const email = find(snapshot, "textbox", "Email");
  const act = (params) => service.dispatch("browser.act", { sessionId, pageId, expectedSnapshotId: snapshot.snapshotId, ...params });

  await assert.rejects(act({}), { code: "INVALID_ARGUMENT" });
  // One bad ref or page action refuses the whole batch before anything runs.
  await assert.rejects(
    act({ actions: [{ type: "fill", target: email, value: "x" }, { type: "click", target: { nodeRef: "snapshot-0:n0" } }] }),
    { code: "NODE_NOT_FOUND" },
  );
  await assert.rejects(act({ actions: [{ type: "reload" }] }), { code: "INVALID_ARGUMENT" });

  const signedIn = await act({
    actions: [
      { type: "fill", target: email, value: "a@example.test" },
      { type: "fill", target: find(snapshot, "textbox", "Password"), value: "test-only" },
      { type: "click", target: find(snapshot, "button", "Sign in") },
    ],
    then: { type: "text", text: "Welcome a@example.test" },
    observe: true,
  });
  assert.equal(signedIn.outcome, "applied");
  assert.deepEqual(signedIn.steps.map((step) => step.outcome), ["applied", "applied", "applied"]);
  assert.equal(signedIn.steps[2].target.name, "Sign in");
  assert.equal(signedIn.then.outcome, "satisfied");
  assert.equal(signedIn.requiresObservation, false);
  await assert.rejects(act({ action: { type: "click", target: find(snapshot, "button", "Sign in") } }), { code: "STALE_SNAPSHOT" });

  // A new document stops the batch; the steps left are reported, not run.
  snapshot = signedIn.observation;
  const left = await act({
    actions: [
      { type: "click", target: find(snapshot, "link", "Leave") },
      { type: "click", target: find(snapshot, "button", "Sign in"), timeoutMs: 1000 },
    ],
    then: { type: "text", text: "never shown" },
  });
  assert.equal(left.outcome, "stopped");
  assert.equal(left.steps[0].outcome, "applied");
  assert.notEqual(left.steps[1].outcome, "applied");
  assert.equal(left.then, undefined);
});

test("an address no server answers at is named with the cause; a server's 502 is not", async (t) => {
  const listen = async (server) => {
    server.listen(0, "127.0.0.1");
    await once(server, "listening");
    return server.address().port;
  };
  const closed = net.createServer();
  const refused = `127.0.0.1:${await listen(closed)}`;
  await new Promise((resolve) => closed.close(resolve));
  const gateway = http.createServer((request, response) => {
    if (request.url === "/moved") return void response.writeHead(302, { location: `http://${refused}/` }).end();
    response.writeHead(502).end();
  });
  const origin = `http://127.0.0.1:${await listen(gateway)}`;
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-unreachable-"));
  const service = new BrowserService({ artifactsDir });
  t.after(async () => {
    await service.close();
    gateway.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  const { sessionId } = await service.createSession({ allowedOrigins: [origin, `http://${refused}`, `https://${refused}`] });
  for (const url of [`http://${refused}/`, `https://${refused}/`, `${origin}/moved`]) {
    await assert.rejects(service.open({ sessionId, url }), (error) => {
      assert.equal(error.code, "NAVIGATION_FAILED", url);
      assert.match(error.message, /No server answered at https?:\/\/127\.0\.0\.1:\d+ \(connection refused\)/, url);
      return true;
    });
  }
  await assert.rejects(service.open({ sessionId, url: `${origin}/` }), (error) => {
    assert.equal(error.code, "NAVIGATION_FAILED");
    assert.doesNotMatch(error.message, /No server answered/);
    return true;
  });
});
