// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { EXPECTED_ITEMS, ORDER_KEY, ORDER_VALUE, SAVED_ORDER, VIEWPORT } from "../../test/fixtures/semantic-baseline/site.mjs";

export const tail = { rootSelector: "#orders tr[data-band=tail]" };
const target = (role, name, scope) => ({ role, name, ...(scope && { in: scope }) });
const click = (name, scope) => ({ type: "click", target: target("button", name, scope) });
const atNode = (observation, role, name) => {
  const matches = observation.nodes.filter((node) => node.role === role && node.name === name);
  assert.equal(matches.length, 1, `Expected one ${role} named ${name}`);
  return { nodeRef: matches[0].ref };
};

export async function session(call, { origin, chromiumVersion }, options = {}) {
  const { sessionId, environment } = await call("browser_create_session", {
    viewport: VIEWPORT, theme: "light", locale: "vi-VN", reducedMotion: "reduce",
    deviceScaleFactor: 1, allowedOrigins: [origin], ...options,
  });
  assert.equal(environment.browserVersion, chromiumVersion, "Chrome version differs from the benchmark pin");
  return { sessionId };
}

export async function finishPage(call, page) {
  assert.equal((await call("browser_close_page", page)).outcome, "closed");
  assert.equal((await call("browser_close_session", { sessionId: page.sessionId })).outcome, "closed");
}

export async function table(call, settings, { overflow = false } = {}) {
  const context = await session(call, settings);
  const opened = await call("browser_open", {
    ...context, url: `${settings.origin}/orders`, observe: overflow || tail,
  });
  const page = { ...context, pageId: opened.pageId };
  const edit = `Edit ${ORDER_KEY}`;
  let observation = opened.observation;
  if (overflow) {
    assert.equal(observation.truncated, true);
    assert.ok(!observation.nodes.some((node) => node.name === edit));
    observation = await call("browser_observe", { ...page, ...tail }, { recovery: true });
  }
  const dialog = await call("browser_act", {
    ...page, expectedSnapshotId: observation.snapshotId,
    action: { type: "click", target: atNode(observation, "button", edit) },
    observe: { rootSelector: "dialog" },
  });
  assert.equal(dialog.outcome, "applied");
  const saved = await call("browser_act", {
    ...page, expectedSnapshotId: dialog.observation.snapshotId,
    actions: [
      { type: "fill", target: atNode(dialog.observation, "textbox", "New note"), value: ORDER_VALUE },
      { type: "click", target: atNode(dialog.observation, "button", "Save order") },
    ],
    then: { type: "text", text: SAVED_ORDER, exact: true },
    observe: { rootSelector: "#edit-status" },
  });
  assert.deepEqual(saved.steps.map((step) => step.outcome), ["applied", "applied"]);
  assert.equal(saved.then.outcome, "satisfied");
  assert.ok(saved.observation.nodes.some((node) => node.text === SAVED_ORDER));
  const verified = await call("browser_inspect", {
    ...page, selector: `[data-key=${ORDER_KEY}] [data-note]`, fields: ["text"],
  });
  assert.equal(verified.elements[0].text, ORDER_VALUE);
  await finishPage(call, page);
}

export async function dynamic(call, settings) {
  const context = await session(call, settings);
  const observe = { rootSelector: "#board" };
  const opened = await call("browser_open", { ...context, url: `${settings.origin}/board`, observe });
  const page = { ...context, pageId: opened.pageId };
  const verify = (observation, step) => {
    assert.equal(observation.truncated, false);
    assert.ok(observation.nodes.some((node) => node.name === `Step ${step}`));
    const items = observation.nodes.filter((node) => node.role === "button" && node.name.startsWith("Item "));
    assert.deepEqual(items.map((node) => node.name.slice(5)), EXPECTED_ITEMS[step].split(" "));
  };
  let previous = opened.observation;
  verify(previous, 0);
  for (let step = 1; step <= 20; step++) {
    const updated = await call("browser_act", {
      ...page, expectedSnapshotId: previous.snapshotId,
      action: { type: "click", target: atNode(previous, "button", "Next change") },
      observe,
    });
    assert.equal(updated.outcome, "applied");
    assert.equal(updated.navigation, step % 4 === 0 ? "same-document" : "none");
    verify(updated.observation, step);
    previous = updated.observation;
  }
  await finishPage(call, page);
}

async function checkPages(call, name, page, filters) {
  let cursor;
  let count = 0;
  for (let index = 0; index < 10; index++) {
    const current = await call(name, { ...page, ...filters, since: cursor, limit: 1 }, { continuation: index > 0 });
    count += current.entries?.length ?? current.groups.reduce((sum, group) => sum + group.count, 0);
    assert.ok(cursor === undefined || current.cursor > cursor);
    if (!current.hasMore) {
      assert.equal(count, 3);
      return;
    }
    cursor = current.cursor;
  }
  assert.fail(`Continuation did not end: ${name}`);
}

async function images(call, page, settings) {
  const observation = await call("browser_observe", { ...page, rootSelector: "#demo-form" });
  const shot = await call("browser_capture", { ...page, image: settings.inlineImages }, {
    imageCount: Number(settings.inlineImages),
  });
  const evidence = { snapshotId: observation.snapshotId, captureId: shot.captureId };
  const delivery = settings.semantic ? { image: settings.inlineImages } : {};
  const compared = await call("visual_compare", { reference: evidence, candidate: evidence, ...delivery }, {
    imageCount: Number(settings.inlineImages),
  });
  assert.equal(compared.raster.mismatchRatio, 0);
  const native = await call("visual_compare_native", {
    reference: evidence, candidate: {
      path: settings.nativePng, viewport: VIEWPORT, deviceScaleFactor: 1, theme: "light",
    }, ...delivery,
  }, { imageCount: Number(settings.inlineImages) });
  assert.equal(native.mode, "raster-only");
  assert.equal(native.status, "failed");
}

export async function coverage(call, settings) {
  const context = await session(call, settings);
  const { origin } = settings;
  const capabilities = await call("browser_capabilities", {});
  assert.equal(capabilities.protocolVersion, "browser.v0");
  const loginName = "fixture.reader";
  const request = await call("browser_session_request", { ...context, url: `${origin}/sign-in` });
  assert.equal(request.status, 200);
  assert.ok(!JSON.stringify(request).includes("baseline_fixture"));
  assert.ok(!JSON.stringify(request).includes("synthetic response body"));
  assert.equal((await call("browser_save_login", { ...context, name: loginName })).outcome, "saved");
  const logins = await call("browser_logins", {});
  assert.deepEqual(logins.logins.map((login) => login.name), [loginName]);
  assert.equal((await call("browser_forget_login", { name: loginName })).outcome, "forgotten");

  const form = await call("browser_open", { ...context, url: `${origin}/form` });
  const page = { ...context, pageId: form.pageId };
  assert.deepEqual((await call("browser_pages", context)).pages.map((entry) => entry.pageId), [page.pageId]);
  const act = (action, options) => call("browser_act", { ...page, action }, options);
  const wait = async (condition) => {
    assert.equal((await call("browser_wait", { ...page, condition })).outcome, "satisfied");
  };

  // Known role and cell targets can act directly. No node ref or prior snapshot is required.
  const batch = await call("browser_act", {
    ...page,
    actions: [
      { type: "fill", target: target("textbox", "Order name"), value: "Bình" },
      { type: "check", target: target("checkbox", "Ready") },
      { type: "select", target: target("combobox", "Priority"), value: "High" },
      { type: "fill", target: { cell: { row: "Apple", column: "Quantity" }, in: "#fixture-cell" }, value: "7" },
      { type: "type", text: "2" },
      { type: "press", key: "Tab" },
      { type: "hover", target: target("button", "Submit order") },
      click("Submit order"),
    ],
  });
  assert.deepEqual(batch.steps.map((step) => step.outcome), Array(8).fill("applied"));
  assert.equal(batch.observation, undefined);
  const quantity = await call("browser_inspect", {
    ...page, selector: "[aria-label='Quantity value']", fields: ["value"],
  });
  assert.equal(quantity.elements[0].value, "72");
  await wait({ type: "text", text: "Form applied", exact: true });
  await images(call, page, settings);
  await act({ ...click("Synthetic absent button"), timeoutMs: 100 }, { error: "TARGET_NOT_FOUND" });

  await act({ type: "navigate", url: `${origin}/virtual` });
  await wait({ type: "url", equals: `${origin}/virtual` });
  await act(click("Next range"));
  await wait({ type: "text", text: "Virtual item 13", exact: true });
  await act({ type: "scroll", deltaY: 320 });
  await act({ type: "history", direction: "back" });
  await wait({ type: "load", state: "load" });
  await act({ type: "reload" });
  await act({ type: "navigate", url: `${origin}/logs` });
  await wait({ type: "settled" });
  await wait({ type: "text", text: "Requests complete", exact: true });

  assert.ok((await call("browser_logs", page)).entries.length > 3);
  await checkPages(call, "browser_logs", page, {
    levels: ["warning"], ...(settings.semantic && { detail: "summary", maxBytes: 1024 }),
  });
  assert.ok((await call("browser_network", page)).entries.length >= 3);
  await checkPages(call, "browser_network", page, { urlContains: "/data/", methods: ["GET"] });
  await finishPage(call, page);
  assert.deepEqual((await call("browser_close_all_sessions", {})).sessionIds, []);
}
