import assert from "node:assert/strict";
import fs from "node:fs/promises";
import http from "node:http";
import net from "node:net";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { setTimeout as sleep } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";
import { PNG } from "pngjs";
import { BrowserService } from "../src/browser-service.mjs";
import { CURSOR_WORLD } from "../src/agent-cursor.mjs";
import { cleanTitle, takeBrowserTabEnv } from "../src/browser-tab.mjs";
import { encodeMessage, frameReader } from "../src/daemon-link.mjs";
import { MAX_IMAGE_BYTES, jpegSize } from "../src/screencast.mjs";

const appRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const TOKEN = "browser-token-that-must-not-show-4f1c9a";
const TIMING = { firstDelayMs: 40, maxDelayMs: 640, steadyMs: 2_000, helloMs: 2_000, closeMs: 500 };

async function until(condition, message, timeoutMs = 8_000) {
  const end = Date.now() + timeoutMs;
  for (;;) {
    const value = await condition();
    if (value) return value;
    if (Date.now() >= end) assert.fail(typeof message === "function" ? message() : message);
    await sleep(10);
  }
}

// The daemon's side of the channel.
async function startDaemon(t, { refuse = false } = {}) {
  const directory = await fs.mkdtemp(path.join(os.tmpdir(), "fbt-"));
  const socketPath = process.platform === "win32"
    ? `\\\\.\\pipe\\faifocode-browser-tab-test-${process.pid}-${path.basename(directory)}`
    : path.join(directory, "d.sock");
  const daemon = { socketPath, messages: [], connections: [], sockets: new Set(), refuse };
  const server = net.createServer((socket) => {
    daemon.connections.push(Date.now());
    daemon.sockets.add(socket);
    socket.on("error", () => {});
    socket.on("close", () => daemon.sockets.delete(socket));
    socket.on("data", frameReader((message) => {
      daemon.messages.push(message);
      if (message.message_type === "daemon.hello") {
        const ok = !daemon.refuse && message.payload.browser_token === TOKEN;
        socket.write(encodeMessage("daemon.hello.result", { ok, browser: ok }));
        if (!ok) socket.end();
        else daemon.socket = socket;
      }
    }, () => socket.destroy()));
  });
  daemon.listen = () => new Promise((resolve) => server.listen(socketPath, resolve));
  daemon.stop = () => new Promise((resolve) => {
    for (const socket of daemon.sockets) socket.destroy();
    daemon.socket = null;
    server.close(() => resolve());
  });
  daemon.send = (name, payload) => daemon.socket.write(encodeMessage(`browser_tab.worker.${name}`, payload));
  daemon.of = (name) => daemon.messages
    .filter((message) => message.message_type === `browser_tab.worker.${name}`)
    .map((message) => message.payload);
  daemon.state = () => daemon.of("state").at(-1);
  t.after(async () => {
    if (server.listening) await daemon.stop();
    await fs.rm(directory, { recursive: true, force: true });
  });
  await daemon.listen();
  return daemon;
}

const noise = (width, height, animate) => `<!doctype html><title>Noise</title><body style="margin:0">
<canvas id="c" width="${width}" height="${height}"></canvas><script>
  const context = c.getContext("2d"), image = context.createImageData(${width}, ${height});
  const draw = () => {
    for (let i = 0; i < image.data.length; i += 4) {
      image.data[i] = Math.random() * 256; image.data[i + 1] = Math.random() * 256;
      image.data[i + 2] = Math.random() * 256; image.data[i + 3] = 255;
    }
    context.putImageData(image, 0, 0);
  };
  draw();
  ${animate ? "window.timer = setInterval(draw, 40);" : ""}
</script>`;

const PAGES = {
  "/strict": `<!doctype html><title>Strict</title><button>Outside</button>
    <dialog><button>Inside</button><label>Password <input type="password"></label>
    <label>Confirmed <input type="checkbox"></label></dialog>`,
  "/": `<!doctype html><title>Home</title><main>
    <button onclick="window.open('/popup')">Popup</button>
    <button id="far" style="position:absolute;top:2000px;left:40px">Far</button>
    <input aria-label="Name"><select aria-label="Colour"><option>red</option><option>blue</option></select>
    </main>`,
  "/popup": "<!doctype html><title>Popup</title><p>popup</p>",
  "/next": "<!doctype html><title>Next\u202e\u0007 page</title><p>next</p>",
  "/still": `<!doctype html><title>Still</title><body style="margin:0"><div id="box" style="width:100px;height:100px;background:#c00"></div>`,
  "/noise": noise(1600, 1200, false),
  "/moving-noise": noise(1600, 1200, true),
};

async function startSite(t) {
  const server = http.createServer((request, response) => {
    const headers = { "content-type": "text/html; charset=utf-8" };
    if (request.url === "/strict") headers["Content-Security-Policy"] = "default-src 'none'";
    response.writeHead(PAGES[request.url] ? 200 : 404, headers);
    response.end(PAGES[request.url] ?? "missing");
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  t.after(() => {
    server.closeAllConnections();
    server.close();
  });
  return `http://127.0.0.1:${server.address().port}`;
}

async function setUp(t, { daemon, viewport, url = "/", open = true, windowRequested, provider } = {}) {
  const origin = await startSite(t);
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-tab-"));
  const service = new BrowserService({
    artifactsDir,
    windowRequested,
    provider,
    tab: daemon && { socketPath: daemon.socketPath, token: TOKEN, timing: TIMING },
  });
  t.after(async () => {
    await service.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  const call = (method, params) => service.dispatch(method, params);
  const session = await call("browser.session.create", viewport ? { viewport } : {});
  const { sessionId } = session;
  const world = { service, origin, call, sessionId, window: session.window };
  if (!open) return world;
  const opened = await call("browser.open", { sessionId, url: `${origin}${url}` });
  world.pageId = opened.pageId;
  world.ids = { sessionId, pageId: opened.pageId };
  world.page = service.sessions.get(sessionId).pages.get(opened.pageId).page;
  world.act = async (name, action) => {
    const snapshot = await call("browser.observe", world.ids);
    const nodeRef = snapshot.nodes.find((node) => node.name === name).ref;
    return call("browser.act", {
      ...world.ids, expectedSnapshotId: snapshot.snapshotId, action: { ...action, target: { nodeRef } },
    });
  };
  return world;
}

test("the daemon's variables are taken out of the environment, and both are needed", () => {
  const env = { FAIFOCODE_BROWSER_TAB_SOCKET: "/s", FAIFOCODE_BROWSER_TAB_TOKEN: "t", OTHER: "1" };
  assert.deepEqual(takeBrowserTabEnv(env), { socketPath: "/s", token: "t" });
  assert.deepEqual(env, { OTHER: "1" });
  assert.equal(takeBrowserTabEnv({ FAIFOCODE_BROWSER_TAB_SOCKET: "/s" }), null);
  assert.equal(takeBrowserTabEnv({ FAIFOCODE_BROWSER_TAB_TOKEN: "t" }), null);
});

test("titles lose controls and direction overrides and are bounded", () => {
  assert.equal(cleanTitle("a\u0007b\u202ec\u2066d\ne"), "abcde");
  assert.equal(Array.from(cleanTitle("\u{1f600}".repeat(300))).length, 256);
});

test("without a token there is no connection", async (t) => {
  const daemon = await startDaemon(t);
  const world = await setUp(t);
  await sleep(200);
  assert.equal(daemon.connections.length, 0);
  assert.equal(world.service.tab, null);
});

test("a daemon that is missing fails no call, and gets the full state once it is there", async (t) => {
  const daemon = await startDaemon(t);
  await daemon.stop();
  const world = await setUp(t, { daemon });
  assert.ok((await world.call("browser.observe", world.ids)).snapshotId);
  await daemon.listen();
  const state = await until(() => daemon.state(), "no state after the daemon appeared");
  assert.equal(state.active_page_id, world.pageId);
  assert.deepEqual(state.pages.map((page) => page.page_id), [world.pageId]);
  assert.equal(daemon.messages[0].message_type, "daemon.hello");
  assert.deepEqual(daemon.messages[0].payload, { browser_token: TOKEN });
});

test("a daemon that refuses is asked again later and later", async (t) => {
  const daemon = await startDaemon(t, { refuse: true });
  const world = await setUp(t, { daemon });
  assert.ok((await world.call("browser.observe", world.ids)).snapshotId);
  await until(() => daemon.connections.length >= 5, "not retried");
  const delays = daemon.connections.slice(1).map((at, index) => at - daemon.connections[index]);
  assert.ok(delays[3] > delays[0] * 3, `delays did not grow: ${delays}`);
  assert.equal(daemon.of("state").length, 0);
});

test("a daemon that disappears ends a Stop, and every call still works", async (t) => {
  const daemon = await startDaemon(t);
  const world = await setUp(t, { daemon });
  await until(() => daemon.socket && daemon.state(), "not connected");
  daemon.send("turn", { state: "stopped" });
  await until(() => world.service.turn.stopped, "not stopped");
  await assert.rejects(world.call("browser.observe", world.ids), { code: "TURN_STOPPED" });
  daemon.send("turn", { state: "running" });
  await until(() => !world.service.turn.stopped, "not running");
  daemon.send("turn", { state: "stopped" });
  await until(() => world.service.turn.stopped, "not stopped again");
  const before = daemon.messages.length;
  await daemon.stop();
  await until(() => !world.service.turn.stopped, "a worker without a connection counts as running");
  assert.ok((await world.call("browser.observe", world.ids)).snapshotId);
  await daemon.listen();
  await until(() => daemon.messages.slice(before).some((m) => m.message_type === "browser_tab.worker.state"), "no state");
  assert.equal(daemon.state().pages.length, 1);
});

test("the MCP server connects at its first session and never shows the token", async (t) => {
  const daemon = await startDaemon(t);
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-tab-mcp-"));
  const client = new Client({ name: "browser-tab-test", version: "0.1.0" });
  const transport = new StdioClientTransport({
    command: process.execPath,
    args: [path.join(appRoot, "src/mcp.mjs")],
    cwd: appRoot,
    env: {
      ...process.env,
      FAIFOCODE_BROWSER_ARTIFACTS: artifactsDir,
      FAIFOCODE_BROWSER_TAB_SOCKET: daemon.socketPath,
      FAIFOCODE_BROWSER_TAB_TOKEN: TOKEN,
    },
    stderr: "pipe",
  });
  t.after(async () => {
    await client.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  let stderr = "";
  transport.stderr?.on("data", (chunk) => (stderr += chunk));
  await client.connect(transport);
  await client.listTools();
  await sleep(200);
  assert.equal(daemon.connections.length, 0, "connected before a browser session");
  const origin = await startSite(t);
  const results = [];
  const tool = async (name, args) => {
    results.push(await client.callTool({ name, arguments: args }));
    return results.at(-1).structuredContent;
  };
  const { sessionId } = await tool("browser_create_session", {});
  await tool("browser_open", { sessionId, url: `${origin}/`, observe: true });
  await until(() => daemon.state()?.pages.length === 1, "no page reported");
  await tool("browser_close_all_sessions", {});
  await until(() => daemon.state().closed.at(-1)?.reason === "turn_ended", "not closed with the turn");
  assert.ok(!JSON.stringify(results).includes(TOKEN));
  assert.ok(!stderr.includes(TOKEN));
});

test("pages report popups, navigation, refusal and why they closed", async (t) => {
  const daemon = await startDaemon(t);
  const world = await setUp(t, { daemon });
  const { call, sessionId, pageId, ids, origin, page, service } = world;
  const pages = () => daemon.state()?.pages ?? [];
  const reason = (id) => daemon.state()?.closed.find((entry) => entry.page_id === id)?.reason;

  const first = await until(() => pages()[0]?.title === "Home" && pages()[0], "no titled page");
  assert.deepEqual(first, {
    page_id: pageId, title: "Home", origin, address: `${origin}/`, width: 1440, height: 900, state: "open",
  });

  // A popup gets its own page; the one the agent used stays active.
  await world.act("Popup", { type: "click" });
  await until(() => pages().length === 2, "no popup");
  const popupId = pages()[1].page_id;
  assert.equal(daemon.state().active_page_id, pageId);
  await call("browser.observe", { sessionId, pageId: popupId });
  await until(() => daemon.state().active_page_id === popupId, "popup not active");
  await call("browser.page.close", { sessionId, pageId: popupId });
  await until(() => reason(popupId) === "closed", "popup not closed");
  assert.equal(daemon.state().active_page_id, pageId);

  await call("browser.act", { ...ids, action: { type: "navigate", url: `${origin}/next?token=abc` } });
  await until(() => pages()[0]?.address === `${origin}/next?token=redacted`, "no navigation");
  await page.goto(`${origin}/next`);
  await until(() => pages()[0].title === "Next page", "title not cleaned");

  // The page itself leaves the origin policy.
  await page.evaluate(() => { location.href = "http://example.com/"; });
  await until(() => pages()[0].state === "refused", "not refused");
  daemon.send("watch", { page_id: pageId });
  await sleep(800);
  assert.equal(daemon.of("frame").length, 0, "a picture of a refused page");
  daemon.send("unwatch", { page_id: pageId });

  // An open that fails never shows a page.
  const known = daemon.of("state").flatMap((state) => state.pages.map((entry) => entry.page_id));
  await assert.rejects(call("browser.open", { sessionId, url: "http://127.0.0.1:1/" }));
  await sleep(100);
  const after = daemon.of("state").flatMap((state) => state.pages.map((entry) => entry.page_id));
  assert.deepEqual(new Set(after), new Set(known));

  const second = await call("browser.open", { sessionId, url: `${origin}/popup` });
  const secondPage = service.sessions.get(sessionId).pages.get(second.pageId).page;
  const crashTarget = await secondPage.context().newCDPSession(secondPage);
  const browserTarget = await service.browser.newBrowserCDPSession();
  let chromiumReportedCrash = false;
  let crashError;
  let browserPid;
  crashTarget.once("Inspector.targetCrashed", () => { chromiumReportedCrash = true; });
  if (process.platform === "linux") {
    // A Linux core collector can hold a crashing process in do_exit. SIGKILL exits without a dump.
    const { frameTree } = await crashTarget.send("Page.getFrameTree");
    await service.browser.startTracing(secondPage, { categories: ["disabled-by-default-devtools.timeline"] });
    const { traceEvents } = JSON.parse(await service.browser.stopTracing());
    const frames = traceEvents.find((event) => event.name === "TracingStartedInBrowser")?.args?.data?.frames;
    const rendererPid = frames?.find((frame) => frame.frame === frameTree.frame.id)?.processId;
    const { processInfo } = await browserTarget.send("SystemInfo.getProcessInfo");
    assert.ok(Number.isSafeInteger(rendererPid) && rendererPid > 1 &&
      processInfo.some((entry) => entry.type === "renderer" && entry.id === rendererPid),
      "Chromium did not report a renderer PID for the crash test page");
    browserPid = processInfo.find((entry) => entry.type === "browser")?.id;
    assert.ok(Number.isSafeInteger(browserPid) && browserPid > 1, "Chromium did not report its browser PID");
    process.kill(rendererPid, "SIGKILL");
  } else {
    // The command can reject as the target disappears. Wait for the worker's report either way.
    crashTarget.send("Page.crash").catch((error) => { crashError = error.message; });
  }
  await until(() => reason(second.pageId) === "crashed", () => {
    const chromium = chromiumReportedCrash ? "received" : "missing";
    const worker = reason(second.pageId) ?? "missing";
    const commandError = crashError ? `, Page.crash error: ${crashError}` : "";
    return `No renderer crash reported (Chromium Inspector.targetCrashed: ${chromium}, worker: ${worker}${commandError})`;
  });

  const other = await call("browser.session.create", {});
  const third = await call("browser.open", { sessionId: other.sessionId, url: `${origin}/popup` });
  await call("browser.session.close", { sessionId: other.sessionId });
  await until(() => reason(third.pageId) === "closed", "session close");

  if (browserPid) process.kill(browserPid, "SIGKILL");
  else browserTarget.send("Browser.crash").catch(() => {});
  await until(() => reason(pageId) === "browser_exited", "browser exit");
});

test("shutting down reports the turn's end", async (t) => {
  const daemon = await startDaemon(t);
  const world = await setUp(t, { daemon });
  await until(() => daemon.state()?.pages.length === 1, "no page");
  await world.service.close();
  await until(() => daemon.state().pages.length === 0, "page still open");
  assert.deepEqual(daemon.state().closed, [{ page_id: world.pageId, reason: "turn_ended" }]);
});

test("an activity carries the action and the point, and nothing that was entered", async (t) => {
  const daemon = await startDaemon(t);
  const world = await setUp(t, { daemon, windowRequested: false });
  await until(() => daemon.socket, "not connected");
  const { pageId, page, call, ids } = world;
  const activities = () => daemon.of("activity");
  const next = async (operation) => {
    const count = activities().length;
    await operation();
    return until(() => activities()[count], "no activity");
  };
  const centre = async (selector) => {
    const box = await page.locator(selector).boundingBox();
    return { x: Math.round(box.x + box.width / 2), y: Math.round(box.y + box.height / 2) };
  };

  assert.deepEqual(await next(() => world.act("Name", { type: "fill", value: "secret-value" })),
    { page_id: pageId, action: "type", ...(await centre("input")) });
  assert.deepEqual(await next(() => world.act("Name", { type: "press", key: "q" })),
    { page_id: pageId, action: "press", ...(await centre("input")) });
  assert.equal((await next(() => world.act("Colour", { type: "select", value: "blue" }))).action, "select");
  assert.equal((await next(() => world.act("Name", { type: "hover" }))).action, "hover");
  // Out of view until the click scrolls to it.
  const far = await next(() => world.act("Far", { type: "click" }));
  assert.deepEqual(far, { page_id: pageId, action: "click", ...(await centre("#far")) });
  assert.deepEqual(await next(() => call("browser.act", { ...ids, action: { type: "scroll", deltaY: -100 } })),
    { page_id: pageId, action: "scroll", x: 720, y: 450 });
  assert.deepEqual(await next(() => call("browser.act", { ...ids, action: { type: "reload" } })),
    { page_id: pageId, action: "navigate" });
  const beforeTyping = activities().length;
  await call("browser.act", {
    ...ids, action: { type: "type", target: { role: "textbox", name: "Name" }, text: "typed" },
  });
  assert.equal(await page.locator("input").inputValue(), "typed");
  await world.act("Name", { type: "hover" });
  await until(() => activities().slice(beforeTyping).some((entry) => entry.action === "hover"), "no activity after typing");
  assert.deepEqual(activities().slice(beforeTyping).map((entry) => entry.action), ["hover"]);
  assert.ok(!JSON.stringify(activities()).includes("secret-value"));
});

test("the window cursor stays on top across navigation and CSP and stays out of evidence", async (t) => {
  const daemon = await startDaemon(t);
  const world = await setUp(t, { daemon, windowRequested: true, provider: "claude", viewport: { width: 720, height: 480 } });
  if (["no-display", "no-window-engine"].includes(world.window?.fallback_reason)) return t.skip(world.window.fallback_reason);
  assert.deepEqual(world.window, { mode: "window" });
  const { call, page, pageId, ids, origin } = world;
  const host = "html > [popover=manual][inert]";
  const isDrawn = () => page.locator(`${host}:popover-open`).count();
  const cdp = await page.context().newCDPSession(page);
  const readCursor = async () => {
    const { root } = await cdp.send("DOM.getDocument", { depth: -1, pierce: true });
    const pending = [root];
    while (pending.length) {
      const node = pending.pop();
      for (const shadow of node.shadowRoots ?? []) {
        const labels = shadow.children?.filter((child) => child.nodeName === "SPAN");
        const text = labels?.at(-1)?.children?.[0]?.nodeValue;
        if (text?.startsWith("Claude · ")) return text;
      }
      pending.push(...(node.children ?? []));
    }
    return null;
  };
  await until(() => daemon.state()?.pages.some((entry) => entry.page_id === pageId && entry.windowed), "window state missing");
  let raised = false;
  const bringToFront = page.bringToFront;
  page.bringToFront = async () => { raised = true; };
  daemon.send("show_window", { page_id: pageId });
  await until(() => raised, "show_window did not reach the page");
  page.bringToFront = bringToFront;
  await world.act("Name", { type: "fill", value: "do-not-put-this-in-the-cursor" });
  await until(async () => (await readCursor()) === "Claude · Type", "type cursor missing");
  assert.deepEqual(daemon.of("activity").at(-1), { page_id: pageId, action: "type" });
  await world.act("Name", { type: "hover" });
  await until(async () => (await readCursor()) === "Claude · Hover", "hover cursor missing");
  const beforeTyping = daemon.of("activity").length;
  await call("browser.act", {
    ...ids, action: { type: "type", target: { role: "textbox", name: "Name" }, text: "typed" },
  });
  const typing = await until(() => daemon.of("activity")[beforeTyping], "no window activity for type");
  assert.deepEqual(typing, { page_id: pageId, action: "type" });
  await until(async () => (await readCursor()) === "Claude · Type", "typing cursor missing");
  const { frameTree } = await cdp.send("Page.getFrameTree");
  const { executionContextId } = await cdp.send("Page.createIsolatedWorld", { frameId: frameTree.frame.id, worldName: CURSOR_WORLD });
  assert.equal(await page.evaluate(() => typeof globalThis.faifocodeAgentCursor), "undefined");
  assert.equal((await cdp.send("Runtime.evaluate", {
    contextId: executionContextId, expression: "typeof globalThis.faifocodeAgentCursor", returnByValue: true,
  })).result.value, "object");

  await call("browser.act", { ...ids, action: { type: "navigate", url: `${origin}/strict` } });
  await until(isDrawn, "cursor lost after navigation to strict CSP");
  await page.locator("dialog").evaluate((dialog) => dialog.showModal());
  await world.act("Confirmed", { type: "check" });
  assert.equal(await page.getByRole("checkbox").isChecked(), true);
  await until(async () => (await readCursor()) === "Claude · Click", "click cursor missing in dialog");
  assert.deepEqual(await page.locator(host).evaluate((element) => ({
    shadow: element.shadowRoot, pointerEvents: getComputedStyle(element).pointerEvents,
    top: document.elementFromPoint(element.getBoundingClientRect().x, element.getBoundingClientRect().y)?.tagName,
  })), { shadow: null, pointerEvents: "none", top: "INPUT" });

  const { x, y } = await page.locator(host).evaluate((element) => element.getBoundingClientRect().toJSON());
  const accentPixels = (bytes) => {
    const { data, width } = PNG.sync.read(bytes);
    let total = 0;
    for (let row = y; row < y + 20; row += 1) {
      for (let column = x; column < x + 20; column += 1) {
        const at = (row * width + column) * 4;
        if (data[at] === 0x36 && data[at + 1] === 0x5f && data[at + 2] === 0xd6) total += 1;
      }
    }
    return total;
  };
  const withCursor = await page.screenshot({ type: "png", animations: "disabled", caret: "hide" });
  assert.ok(accentPixels(withCursor) > 10, "cursor should paint over the modal");
  const observed = await call("browser.observe", { ...ids, includeScreenshot: true, detail: "full" });
  const evidence = await fs.readFile(observed.capturePath);
  assert.equal(accentPixels(evidence), 0, "browser evidence must omit the cursor");
  const full = await call("browser.capture", { ...ids, fullPage: true });
  assert.equal(accentPixels(await fs.readFile(full.path)), 0, "full-page evidence must omit the cursor");
  assert.doesNotMatch(JSON.stringify(observed), /Claude · |do-not-put-this-in-the-cursor/);
  assert.equal((await call("browser.inspect", { ...ids, selector: host, fields: ["bounds"] })).matchCount, 0);
  await until(isDrawn, "the cursor was not restored after capture");
});

// The frames of one page, each taken unless `take` is false.
function watcher(daemon, pageId) {
  const frames = () => daemon.of("frame").filter((frame) => frame.page_id === pageId);
  let taken = 0;
  return {
    frames,
    watch: () => daemon.send("watch", { page_id: pageId }),
    unwatch: () => daemon.send("unwatch", { page_id: pageId }),
    next: (frame) => daemon.send("next", { page_id: pageId, frame }),
    takeAll() {
      for (const frame of frames().slice(taken)) daemon.send("next", { page_id: pageId, frame: frame.frame });
      taken = frames().length;
    },
    // Takes frames until none has come for a while.
    async rest(quietMs = 1_200) {
      let count = -1;
      while (count !== frames().length) {
        count = frames().length;
        const end = Date.now() + quietMs;
        while (Date.now() < end) {
          this.takeAll();
          await sleep(10);
        }
      }
      return frames().at(-1);
    },
  };
}

const still = async (page) => {
  const cdp = await page.context().newCDPSession(page);
  const { data } = await cdp.send("Page.captureScreenshot", { format: "jpeg", quality: 80 });
  await cdp.detach();
  return data;
};

test("pictures flow only while watched, one at a time, and end on the final state", async (t) => {
  const daemon = await startDaemon(t);
  const world = await setUp(t, { daemon, url: "/still", viewport: { width: 640, height: 480 } });
  await until(() => daemon.state()?.pages.length === 1, "no page");
  const view = watcher(daemon, world.pageId);
  await sleep(500);
  assert.equal(daemon.of("frame").length, 0, "a picture before any watch");

  view.watch();
  const first = await until(() => view.frames()[0], "no picture for a page at rest");
  assert.deepEqual(
    { frame: first.frame, width: first.width, height: first.height, format: first.format },
    { frame: 1, width: 640, height: 480, format: "jpeg" },
  );
  assert.deepEqual(jpegSize(first.data), { width: 640, height: 480 });
  // Not taken, so no other leaves although the page changes.
  await world.page.evaluate(() => { box.style.background = "#0c0"; });
  await sleep(700);
  assert.equal(view.frames().length, 1);
  const rested = await view.rest();
  assert.equal(rested.data, await still(world.page));

  // A page at rest sends nothing more.
  const count = view.frames().length;
  await sleep(1_000);
  view.takeAll();
  assert.equal(view.frames().length, count);

  await world.page.evaluate(() => new Promise((done) => {
    let step = 0;
    const move = () => {
      box.style.width = `${100 + step * 4}px`;
      if (++step < 90) return requestAnimationFrame(move);
      box.style.background = "#00c";
      done();
    };
    move();
  }));
  const last = await view.rest();
  assert.equal(last.data, await still(world.page));
  const numbers = view.frames().map((frame) => frame.frame);
  assert.deepEqual(numbers, numbers.map((_, index) => index + 1));

  view.unwatch();
  await sleep(200);
  const stopped = view.frames().length;
  await world.page.evaluate(() => { box.style.background = "#000"; });
  await sleep(700);
  assert.equal(view.frames().length, stopped, "a picture after the watch ended");

  view.watch();
  await until(() => view.frames().length > stopped, "no picture for a new watch");
  assert.equal(view.frames().at(-1).frame, stopped + 1);
});

test("no more than 20 pictures a second leave the worker", async (t) => {
  const daemon = await startDaemon(t);
  const world = await setUp(t, { daemon, url: "/still", viewport: { width: 640, height: 480 } });
  await until(() => daemon.state()?.pages.length === 1, "no page");
  await world.page.evaluate(() => {
    let step = 0;
    const move = () => { box.style.width = `${100 + (step++ % 200)}px`; requestAnimationFrame(move); };
    move();
  });
  const view = watcher(daemon, world.pageId);
  view.watch();
  await until(() => view.frames().length > 0, "no picture");
  const before = view.frames().length;
  const end = Date.now() + 2_000;
  while (Date.now() < end) {
    view.takeAll();
    await sleep(2);
  }
  const sent = view.frames().length - before;
  assert.ok(sent <= 41, `${sent} pictures in 2 s`);
  assert.ok(sent >= 10, `only ${sent} pictures in 2 s`);
});

test("an oversized picture is skipped, and the last one is reduced until it fits", async (t) => {
  const daemon = await startDaemon(t);
  const viewport = { width: 1600, height: 1200 };
  const world = await setUp(t, { daemon, url: "/moving-noise", viewport });
  await until(() => daemon.state()?.pages.length === 1, "no page");
  assert.ok(Buffer.byteLength(await still(world.page), "base64") > MAX_IMAGE_BYTES, "the fixture is too small");
  const view = watcher(daemon, world.pageId);
  view.watch();
  // While it moves every picture is too large; the capture at the watch is reduced.
  await sleep(1_000);
  view.takeAll();
  await sleep(500);
  const moving = view.frames().length;
  assert.ok(moving <= 1, `${moving} pictures of a page too large to send`);
  await world.page.evaluate(() => clearInterval(window.timer));
  const last = await view.rest();
  assert.ok(view.frames().length > moving, "the resting page was not sent");
  assert.ok(Buffer.byteLength(last.data, "base64") <= MAX_IMAGE_BYTES);
  for (const frame of view.frames()) {
    assert.ok(Buffer.byteLength(frame.data, "base64") <= MAX_IMAGE_BYTES);
  }
});
