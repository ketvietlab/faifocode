import assert from "node:assert/strict";
import { once } from "node:events";
import fs from "node:fs/promises";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { setTimeout as sleep } from "node:timers/promises";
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
        <button onclick="alert('dismiss this')">Dialog</button>`);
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

test("a worker without a display reports its headless fallback", async (t) => {
  if (await displayAvailable()) return t.skip("requires Linux without a display or a Windows service session");
  const { service, url } = await fixture(t);
  const { sessionId, window } = await service.createSession();
  assert.deepEqual(window, { mode: "headless", fallback_reason: "no-display" });
  const { pageId } = await service.open({ sessionId, url });
  assert.equal((await service.observe({ sessionId, pageId })).nodes[0].name, "Popup");
});

test("window sessions can save and restore site storage through background helper pages", async (t) => {
  const { service, url } = await fixture(t);
  const { sessionId, window } = await service.createSession();
  if (window?.mode !== "window") return t.skip(window?.fallback_reason ?? "no Chrome window");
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
  if (left.window?.mode !== "window") return t.skip(left.window?.fallback_reason ?? "no Chrome window");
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

test("a minimized window does not return a stale capture or restore itself", async (t) => {
  if (process.platform !== "darwin") return t.skip("requires the macOS window manager");
  const { service, url } = await fixture(t);
  const { sessionId, window } = await service.createSession();
  if (window?.mode !== "window") return t.skip(window?.fallback_reason ?? "no Chrome window");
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
