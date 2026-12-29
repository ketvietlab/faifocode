import assert from "node:assert/strict";
import fs from "node:fs/promises";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { setTimeout as sleep } from "node:timers/promises";
import { BrowserService } from "../src/browser-service.mjs";

const PAGE = `<!doctype html><title>Stop</title><main>
<button id="go" disabled>Go</button>
<button id="slow">Slow</button>
<input id="field" aria-label="Field">
<script>
  window.events = [];
  const busy = () => { const end = performance.now() + 400; while (performance.now() < end); };
  for (const type of ["mousedown", "mouseup", "click"]) {
    go.addEventListener(type, () => events.push("go " + type));
    slow.addEventListener(type, () => { events.push("slow " + type); if (type === "mousedown") busy(); });
  }
  for (const type of ["keydown", "keyup"]) {
    field.addEventListener(type, (event) => {
      events.push(type + " " + event.key);
      if (type === "keydown" && event.key === "a") busy();
    });
  }
</script></main>`;

async function setUp(t) {
  const held = new Set();
  const server = http.createServer((request, response) => {
    // Never answered: a navigation that only Stop or its timeout ends.
    if (request.url === "/never") return held.add(response);
    response.writeHead(200, { "content-type": "text/html; charset=utf-8" });
    response.end(PAGE);
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  const origin = `http://127.0.0.1:${server.address().port}`;
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-browser-stop-"));
  const service = new BrowserService({ artifactsDir });
  t.after(async () => {
    await service.close();
    server.closeAllConnections();
    server.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  const call = (method, params) => service.dispatch(method, params);
  const { sessionId } = await call("browser.session.create", {});
  const { pageId } = await call("browser.open", { sessionId, url: origin });
  const ids = { sessionId, pageId };
  const page = service.sessions.get(sessionId).pages.get(pageId).page;
  const events = () => page.evaluate(() => window.events);
  const reset = () => page.evaluate(() => { window.events.length = 0; go.disabled = true; });
  // The ref of the node with this name, from a new snapshot.
  const refs = async (...names) => {
    const snapshot = await call("browser.observe", ids);
    return {
      expectedSnapshotId: snapshot.snapshotId,
      targets: names.map((name) => ({ nodeRef: snapshot.nodes.find((node) => node.name === name).ref })),
    };
  };
  return { service, origin, call, ids, page, events, reset, refs };
}

const stopped = { code: "TURN_STOPPED" };

test("a click that waits for its button never presses it after Stop, in 50 runs", async (t) => {
  const { service, call, ids, page, events, reset, refs } = await setUp(t);
  for (let run = 0; run < 50; run += 1) {
    await reset();
    const { expectedSnapshotId, targets: [target] } = await refs("Go");
    const click = call("browser.act", { ...ids, expectedSnapshotId, action: { type: "click", target } });
    click.catch(() => {});
    // Stop lands at different points of the call, from before it reaches the page to deep in its wait.
    await sleep((run % 10) * 15);
    const at = performance.now();
    service.turn.setState("stopped");
    await assert.rejects(click, stopped);
    assert.ok(performance.now() - at < 1000, `run ${run} answered late`);
    await page.evaluate(() => { go.disabled = false; });
    await sleep(100);
    assert.deepEqual(await events(), [], `run ${run} pressed after Stop`);
    service.turn.setState("running");
  }
  const { expectedSnapshotId, targets: [target] } = await refs("Go");
  await call("browser.act", { ...ids, expectedSnapshotId, action: { type: "click", target } });
  assert.deepEqual(await events(), ["go mousedown", "go mouseup", "go click"]);
});

test("a press that has begun gets its release", async (t) => {
  const { service, call, ids, events, reset, refs } = await setUp(t);
  for (const [name, action, expected] of [
    ["Slow", { type: "click" }, ["slow mousedown", "slow mouseup"]],
    ["Field", { type: "press", key: "a" }, ["keydown a", "keyup a"]],
    ["Field", { type: "press", key: "Shift+a" }, ["keydown Shift", "keyup Shift"]],
  ]) {
    await reset();
    const { expectedSnapshotId, targets: [target] } = await refs(name);
    const act = call("browser.act", { ...ids, expectedSnapshotId, action: { ...action, target } });
    act.catch(() => {});
    // The handler of the press keeps the page busy, so Stop arrives between down and up.
    await sleep(150);
    service.turn.setState("stopped");
    await assert.rejects(act, stopped);
    await sleep(700);
    const seen = await events();
    for (const event of expected) assert.ok(seen.includes(event), `${action.key ?? name}: no ${event} in ${seen}`);
    service.turn.setState("running");
  }
});

test("a batch stops at the step in progress, and the page works again in the next turn", async (t) => {
  const { service, call, ids, page, events, reset, refs } = await setUp(t);
  await reset();
  const { expectedSnapshotId, targets: [field, go] } = await refs("Field", "Go");
  const batch = call("browser.act", {
    ...ids,
    expectedSnapshotId,
    actions: [
      { type: "fill", target: field, value: "first" },
      { type: "click", target: go },
      { type: "fill", target: field, value: "never" },
    ],
  });
  batch.catch(() => {});
  await sleep(300);
  service.turn.setState("stopped");
  await assert.rejects(batch, stopped);
  await page.evaluate(() => { go.disabled = false; });
  await sleep(200);
  assert.equal(await page.inputValue("#field"), "first");
  assert.deepEqual(await events(), []);

  await assert.rejects(call("browser.observe", ids), stopped);
  await assert.rejects(call("browser.open", { sessionId: ids.sessionId, url: page.url() }), stopped);
  await assert.rejects(call("browser.session.create", {}), stopped);

  service.turn.setState("running");
  assert.equal((await call("browser.pages", { sessionId: ids.sessionId })).pages.length, 1);
  assert.ok((await call("browser.observe", ids)).snapshotId);
});

test("navigation and waits answer at once, and closing still works while stopped", async (t) => {
  const { service, origin, call, ids, page } = await setUp(t);
  const never = `${origin}/never`;
  for (const [method, params] of [
    ["browser.wait", { ...ids, condition: { type: "text", text: "never shown" } }],
    ["browser.wait", { ...ids, condition: { type: "url", equals: never } }],
    ["browser.open", { sessionId: ids.sessionId, url: never }],
    ["browser.act", { ...ids, action: { type: "navigate", url: never } }],
  ]) {
    const pending = call(method, params);
    pending.catch(() => {});
    await sleep(200);
    const at = performance.now();
    service.turn.setState("stopped");
    await assert.rejects(pending, stopped);
    assert.ok(performance.now() - at < 1000, `${method} answered late`);
    service.turn.setState("running");
    // The queue of the page is free once the operation has ended.
    assert.ok((await call("browser.observe", ids)).snapshotId);
  }
  assert.ok(!page.isClosed());
  assert.equal((await call("browser.pages", { sessionId: ids.sessionId })).pages.length, 1);

  service.turn.setState("stopped");
  await call("browser.page.close", ids);
  await call("browser.session.close", { sessionId: ids.sessionId });
});
