// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import test from "node:test";
import { parseParams } from "../src/protocol.mjs";
import { setup } from "./fixtures/semantic-view.mjs";

const code = (expected) => (error) => error.code === expected;
// A form that becomes ready, then a dialog, on demand so no check races a timer.
const form = `<main><form aria-label="Profile">
    <input aria-label="Title" value="Draft"><input type="checkbox" aria-label="Public">
    <button type="button" disabled>Save</button></form>
  <table aria-label="Members"><tr><td>Alex</td></tr><tr><td>Blair</td></tr></table>
  <p role="status">Loading</p></main>
  <script>
    window.ready = () => {
      document.querySelector('button').disabled = false;
      document.querySelector('[role=status]').textContent = 'Ready';
      document.body.insertAdjacentHTML('beforeend', '<dialog open aria-label="Saved"><button>Close</button></dialog>');
    };
  </script>`;

const save = { role: "button", name: "Save" };
const enabled = { type: "state", target: save, state: "enabled" };
const rows = { role: "row", in: "table" };
const dialog = { type: "element", target: { role: "dialog", name: "Saved" } };

async function open(t, markup = form) {
  const fixture = await setup(t, markup);
  const page = await fixture.open();
  const wait = (condition, timeoutMs) => fixture.call("wait", { pageId: page.pageId, condition, ...(timeoutMs && { timeoutMs }) });
  const now = (condition) => wait({ ...condition, immediate: true });
  return { fixture, ...page, wait, now };
}

test("immediate checks answer pass, fail or unknown with expected and observed", async (t) => {
  const { record, observe, now } = await open(t);
  const view = await observe({ mode: "tree" });
  const disabled = await now(enabled);
  assert.equal(disabled.outcome, "not_satisfied");
  assert.deepEqual(disabled.check, { status: "fail", observed: "disabled", expected: 'button "Save" enabled' });
  assert.equal((await now({ ...enabled, state: "disabled" })).outcome, "satisfied");
  assert.equal((await now({ type: "count", target: rows, equals: 2 })).outcome, "satisfied");
  assert.equal((await now({ type: "count", target: rows, equals: 3 })).check.observed, "2 matches");
  assert.equal((await now({ type: "count", target: rows, min: 1, max: 2 })).outcome, "satisfied");
  assert.equal((await now({ type: "state", target: { role: "checkbox", name: "Public" }, state: "unchecked" })).outcome, "satisfied");
  assert.equal((await now(dialog)).outcome, "not_satisfied");
  assert.equal((await now({ ...dialog, present: false })).outcome, "satisfied");
  const title = { role: "textbox", name: "Title" };
  assert.equal((await now({ type: "change", target: title, from: "Draft" })).outcome, "not_satisfied");
  assert.equal((await now({ type: "change", target: title, from: "Old" })).outcome, "satisfied");

  // Never a pass without complete evidence.
  const unknown = async (condition, reason) => {
    const result = await now(condition);
    assert.deepEqual([result.outcome, result.check.status, result.check.reason], ["unknown", "unknown", reason]);
  };
  await unknown({ type: "state", target: { role: "row" }, state: "selected" }, "ambiguous");
  await unknown({ ...enabled, state: "expanded" }, "stateNotExposed");
  await unknown({ type: "count", target: { role: "row", in: "#missing" }, equals: 0 }, "scopeMissing");
  await record.page.locator("table").evaluate((table) => table.setAttribute("aria-rowcount", "40"));
  await unknown({ type: "count", target: rows, equals: 2 }, "unrenderedItems");
  await unknown({ type: "element", target: { ...rows, name: "Casey" }, present: false }, "unrenderedItems");
  assert.equal((await now({ type: "count", target: rows, min: 2 })).outcome, "satisfied");
  await record.page.locator("main").evaluate((main) => main.setAttribute("aria-busy", "true"));
  await unknown(enabled, "busy");
  await unknown({ ...dialog, present: false }, "busy");
  // Checks read only, so the earlier snapshot still holds.
  assert.equal(record.lastSnapshotId, view.snapshotId);
});

test("bounded waits pass when the slow form and dialog are ready and time out otherwise", async (t) => {
  const { record, wait } = await open(t);
  const late = await wait(enabled, 300);
  assert.equal(late.outcome, "timed_out");
  assert.equal(late.check.status, "fail");
  const waiting = [wait(enabled, 10_000), wait(dialog, 10_000),
    wait({ type: "change", target: { role: "status" }, from: "Loading" }, 10_000),
    wait({ type: "count", target: { role: "button" }, equals: 2 }, 10_000)];
  await record.page.evaluate(() => setTimeout(window.ready, 200));
  for (const result of await Promise.all(waiting)) assert.equal(result.outcome, "satisfied");
  await record.page.locator("main").evaluate((main) => main.setAttribute("aria-busy", "true"));
  const busy = await wait(enabled, 300);
  assert.deepEqual([busy.outcome, busy.check.status], ["timed_out", "unknown"]);
});

test("no check passes while the scope is busy or the document is loading", async (t) => {
  const { record, now } = await open(t);
  const title = { role: "textbox", name: "Title" };
  const passing = [
    { type: "element", target: save },
    { type: "state", target: save, state: "disabled" },
    { type: "change", target: title, from: "Old" },
    { type: "count", target: rows, min: 1 },
  ];
  const answers = async () => Promise.all(passing.map(async (condition) => (await now(condition)).check.reason ?? "pass"));
  const all = (value) => passing.map(() => value);
  assert.deepEqual(await answers(), all("pass"));
  await record.page.locator("main").evaluate((main) => main.setAttribute("aria-busy", "true"));
  assert.deepEqual(await answers(), all("busy"));
  // A busy child of the scope counts too. The count is scoped to the table, so
  // only a busy node in there reaches it.
  await record.page.evaluate(() => {
    document.querySelector("main").removeAttribute("aria-busy");
    document.querySelector("[role=status]").setAttribute("aria-busy", "true");
  });
  assert.deepEqual(await answers(), ["busy", "busy", "busy", "pass"]);
  await record.page.locator("td").first().evaluate((cell) => cell.setAttribute("aria-busy", "true"));
  assert.deepEqual(await answers(), all("busy"));
  await record.page.evaluate(() => {
    for (const element of document.querySelectorAll("[aria-busy]")) element.removeAttribute("aria-busy");
    Object.defineProperty(document, "readyState", { configurable: true, get: () => "loading" });
  });
  assert.deepEqual(await answers(), all("busy"));
});

test("a wait that never read the page echoes none of the caller's strings", async (t) => {
  const { record, wait } = await open(t);
  const locator = record.page.locator.bind(record.page);
  record.page.locator = (selector) => {
    const found = locator(selector);
    found.evaluateAll = () => Promise.reject(new Error("Execution context was destroyed"));
    return found;
  };
  const result = await wait({ type: "element", target: { role: "button", name: "hunter2-marker" } }, 200);
  assert.deepEqual([result.outcome, result.check.status, result.check.expected], ["timed_out", "unknown", "[redacted]"]);
});

test("Stop ends a waiting check", async (t) => {
  const { fixture, wait } = await open(t);
  const pending = assert.rejects(wait(enabled, 30_000), code("TURN_STOPPED"));
  await new Promise((resolve) => setTimeout(resolve, 200));
  fixture.service.turn.setState("stopped");
  await pending;
});

test("act.then reports the check, and caller strings stay data", async (t) => {
  const { record, observe, act } = await open(t);
  const view = await observe({ mode: "tree" });
  const acted = await act({ expectedSnapshotId: view.snapshotId,
    action: { type: "scroll" }, then: { ...enabled, immediate: true } });
  assert.equal(acted.outcome, "applied");
  assert.equal(acted.then.outcome, "not_satisfied");
  assert.equal(acted.then.check.observed, "disabled");
  await record.page.evaluate(() => setTimeout(window.ready, 200));
  assert.equal((await act({ action: { type: "scroll" }, then: dialog })).then.outcome, "satisfied");
  const hostile = await act({ action: { type: "scroll" },
    then: { type: "element", target: { role: "button", name: "\"); window.ran = true; (\"" }, immediate: true } });
  assert.equal(hostile.then.outcome, "not_satisfied");
  await assert.rejects(act({ action: { type: "scroll" },
    then: { type: "element", target: { role: "button", in: "body >> xpath=//button" } } }), code("INVALID_PARAMS"));
  assert.equal(await record.page.evaluate(() => window.ran), undefined);
  for (const condition of [{ type: "count", target: rows }, { type: "count", target: rows, equals: 1, min: 1 },
    { type: "element", target: { role: "a b" } }, { type: "element", target: save, script: "1" }]) {
    assert.throws(() => parseParams("browser.wait", { sessionId: "s", pageId: "p", condition }), code("INVALID_PARAMS"));
  }
});
