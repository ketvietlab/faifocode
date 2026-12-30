import assert from "node:assert/strict";
import { execFile } from "node:child_process";
import { once } from "node:events";
import fs from "node:fs/promises";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { setTimeout as sleep } from "node:timers/promises";
import { promisify } from "node:util";
import { BrowserService } from "../src/browser-service.mjs";
import { displayAvailable } from "../src/browser-window.mjs";

async function fixture(t) {
  const site = http.createServer((request, response) => {
    if (request.url === "/popup") {
      response.setHeader("content-type", "text/html");
      response.end("<h1>Popup page</h1>");
    } else {
      response.setHeader("content-type", "text/html");
      response.end(`<!doctype html><button onclick="window.open('/popup')">Popup</button>
        <button onclick="alert('dismiss this')">Dialog</button>
        <button>Keep focus</button><label>Name <input></label>`);
    }
  });
  site.listen(0, "127.0.0.1");
  await once(site, "listening");
  const stateDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-window-state-"));
  const service = new BrowserService({ stateDir, windowRequested: true, idleCloseMs: 10 });
  t.after(async () => {
    await service.close();
    site.closeAllConnections();
    await new Promise((resolve) => site.close(resolve));
    await fs.rm(stateDir, { recursive: true, force: true });
  });
  return { service, url: `http://127.0.0.1:${site.address().port}` };
}

function requireWindow(t, window) {
  if (["no-display", "no-window-engine"].includes(window?.fallback_reason)) {
    t.skip(window.fallback_reason);
    return false;
  }
  assert.deepEqual(window, { mode: "window" });
  return true;
}

test("a worker without a display reports its headless fallback", async (t) => {
  if (await displayAvailable()) return t.skip("requires a login without a desktop");
  const { service, url } = await fixture(t);
  const { sessionId, window } = await service.createSession();
  assert.deepEqual(window, { mode: "headless", fallback_reason: "no-display" });
  const { pageId } = await service.open({ sessionId, url });
  assert.equal((await service.observe({ sessionId, pageId })).nodes[0].name, "Popup");
});

test("a failed window launch reports its fallback and the headless page still works", async (t) => {
  if (process.platform !== "linux") return t.skip("requires a Linux X11 launch");
  const { service, url } = await fixture(t);
  if (service.safePreference() === "playwright") return t.skip("requires a full Chrome or Edge executable");
  const saved = { DISPLAY: process.env.DISPLAY, WAYLAND_DISPLAY: process.env.WAYLAND_DISPLAY };
  // Let the worker attempt a window, with a display value that cannot name an X server.
  process.env.DISPLAY = ":invalid";
  delete process.env.WAYLAND_DISPLAY;
  try {
    const { sessionId, window } = await service.createSession();
    assert.deepEqual(window, { mode: "headless", fallback_reason: "window-launch-failed" });
    const { pageId } = await service.open({ sessionId, url });
    assert.equal((await service.observe({ sessionId, pageId })).nodes[0].name, "Popup");
  } finally {
    for (const [name, value] of Object.entries(saved)) {
      if (value === undefined) delete process.env[name];
      else process.env[name] = value;
    }
  }
});

test("window sessions can save and restore site storage through background helper pages", async (t) => {
  const { service, url } = await fixture(t);
  const { sessionId, window } = await service.createSession();
  if (!requireWindow(t, window)) return;
  const first = await service.open({ sessionId, url });
  const page = service.sessions.get(sessionId).pages.get(first.pageId).page;
  await page.evaluate(() => localStorage.setItem("fixture", "remembered"));
  // With no visible page left at that origin, Playwright opens its own storage page.
  await service.closePage(first);
  await service.saveLogin({ sessionId, name: "window.fixture" });
  const restored = await service.createSession({ login: "window.fixture" });
  assert.equal(restored.window.mode, "window");
  const second = await service.open({ sessionId: restored.sessionId, url });
  const restoredPage = service.sessions.get(restored.sessionId).pages.get(second.pageId).page;
  assert.equal(await restoredPage.evaluate(() => localStorage.getItem("fixture")), "remembered");
});

test("window sessions preserve the viewport, origin, popups, dialogs and closure", async (t) => {
  const { service, url } = await fixture(t);
  const viewport = { width: 731, height: 463 };
  const [left, right] = await Promise.all([service.createSession({ viewport }), service.createSession()]);
  if (!requireWindow(t, left.window)) return;
  assert.deepEqual(right.window, left.window);
  const [first, second] = await Promise.all([
    service.open({ sessionId: left.sessionId, url }), service.open({ sessionId: right.sessionId, url }),
  ]);
  const session = service.sessions.get(left.sessionId);
  const page = session.pages.get(first.pageId).page;
  const rightPage = service.sessions.get(right.sessionId).pages.get(second.pageId).page;
  assert.notEqual(page.context(), rightPage.context());
  assert.deepEqual(await page.evaluate(() => ({ width: innerWidth, height: innerHeight })), viewport);
  await assert.rejects(service.open({ sessionId: left.sessionId, url: "https://example.invalid/" }), { code: "NAVIGATION_DENIED" });
  await page.getByRole("button", { name: "Dialog" }).click();
  assert.equal(session.pages.get(first.pageId).dialogsDismissed, 1);
  const popup = once(page, "popup");
  await page.getByRole("button", { name: "Popup" }).click();
  const [newPage] = await popup;
  assert.equal((await service.pages({ sessionId: left.sessionId })).pages.length, 2);
  const cdp = await page.context().newCDPSession(page);
  await cdp.send("Page.close");
  await assert.rejects(service.observe(first), { code: "PAGE_CLOSED" });
  await newPage.close();
  await sleep(200);
  assert.equal(service.sessions.has(left.sessionId), false);
  await service.browser.close();
  await assert.rejects(service.observe(second), { code: "BROWSER_DISCONNECTED" });
  await Promise.all(service.runningBrowsers);
  assert.equal(service.sessions.size, 0);
});

test("window sessions keep the foreground app through opening, acting and saved state", async (t) => {
  if (process.platform !== "darwin") return t.skip("requires the macOS foreground app query");
  const { service, url } = await fixture(t);
  const { window, sessionId } = await service.createSession();
  if (!requireWindow(t, window)) return;

  const cdp = await service.browser.newBrowserCDPSession();
  const { processInfo } = await cdp.send("SystemInfo.getProcessInfo");
  await cdp.detach();
  const browserPid = processInfo.find(({ type }) => type === "browser").id;
  const check = async (operation) => {
    const { stdout } = await promisify(execFile)("/usr/bin/osascript", ["-l", "JavaScript", "-e",
      'ObjC.import("AppKit"); $.NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier',
    ], { timeout: 5_000 });
    const foregroundPid = Number(stdout.trim());
    assert.ok(foregroundPid > 0, "macOS must report a foreground app");
    assert.notEqual(foregroundPid, browserPid, `${operation} activated Chrome`);
  };

  await check("creating a session");
  const ids = await service.open({ sessionId, url });
  await check("opening a page");
  await service.act({ ...ids, action: { type: "fill", target: { role: "textbox", name: "Name" }, value: "Example" } });
  await check("filling a field");
  await service.act({ ...ids, action: { type: "click", target: { role: "button", name: "Keep focus" } } });
  await check("clicking a button");
  await service.capture(ids);
  await check("capturing the page");

  const { page } = service.sessions.get(sessionId).pages.get(ids.pageId);
  await page.evaluate(() => localStorage.setItem("fixture", "remembered"));
  await service.closePage(ids);
  await service.saveLogin({ sessionId, name: "focus.fixture" });
  await check("saving site storage");
  await service.createSession({ login: "focus.fixture" });
  await check("restoring site storage");
});

test("a minimized window does not return a stale capture or restore itself", async (t) => {
  if (process.platform !== "darwin") return t.skip("requires the macOS window manager");
  const { service, url } = await fixture(t);
  const { sessionId, window } = await service.createSession();
  if (!requireWindow(t, window)) return;
  const { pageId } = await service.open({ sessionId, url });
  const session = service.sessions.get(sessionId);
  const page = session.pages.get(pageId).page;
  const cdp = await session.context.newCDPSession(page);
  const { windowId } = await cdp.send("Browser.getWindowForTarget");
  const changeWindow = async (windowState) => {
    await cdp.send("Browser.setWindowBounds", { windowId, bounds: { windowState } });
    // The macOS window animation can outlast the CDP command acknowledgment.
    const end = Date.now() + 4_000;
    while (Date.now() < end) {
      if ((await session.window.bounds(page)).windowState === windowState) return;
      await sleep(50);
    }
    assert.fail(`the Chrome window did not become ${windowState}`);
  };
  const previous = await service.capture({ sessionId, pageId });
  await changeWindow("minimized");
  const start = performance.now();
  await assert.rejects(service.capture({ sessionId, pageId }), { code: "WINDOW_MINIMIZED" });
  assert.ok(performance.now() - start < 3_000, "the capture must fail before the screenshot timeout");
  assert.equal((await session.window.bounds(page)).windowState, "minimized");
  await changeWindow("normal");
  assert.notEqual((await service.capture({ sessionId, pageId })).captureId, previous.captureId);
});
