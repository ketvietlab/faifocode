// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { replaySemanticDelta } from "../../src/semantic-delta.mjs";
import { EXPECTED_ITEMS, ORDER_KEY, ORDER_VALUE, SAVED_ORDER } from "../../test/fixtures/semantic-baseline/site.mjs";
import { finishPage, session, tail } from "./workflows.mjs";

const line = /^(\d+)(?:<(\d+))? (?:\[([^\]]+)\] )?([a-z]+)(?: ("(?:[^"\\]|\\.)*"))?(?: label=("(?:[^"\\]|\\.)*"))?(.*)$/u;

export function readTree(text = "", { strip = true } = {}) {
  return text.split("\n").filter(Boolean).map((row) => {
    const match = line.exec(strip ? row.trimStart() : row);
    assert.ok(match, "Invalid semantic line");
    const [, id, parentId, ref, role, name, label, state] = match;
    const states = state.trim().split(" ").filter(Boolean);
    return { id, parentId: parentId ?? null, role, ...(name && { name: JSON.parse(name) }),
      ...(label && { label: JSON.parse(label) }), ...(states.length && { states }),
      ...(ref && { actionable: true, ref }) };
  });
}

const scoped = (options = {}) => ({ ...options, view: { mode: "tree", depth: 8 } });
const click = (target) => ({ type: "click", target });

async function requireView(call, mode) {
  const { observation } = await call("browser_capabilities", {});
  assert.ok(observation?.views?.includes(mode), `Worker does not advertise ${mode}`);
}

function atNode(observation, role, name) {
  const matches = readTree(observation.view.text).filter((node) => node.role === role && node.name === name);
  assert.equal(matches.length, 1, `Expected one ${role} named ${name}`);
  assert.ok(matches[0].ref);
  return { nodeRef: matches[0].ref };
}

export async function semanticTable(call, settings, { overflow = false } = {}) {
  await requireView(call, "tree");
  const context = await session(call, settings);
  const opened = await call("browser_open", {
    ...context, url: `${settings.origin}/orders`, observe: scoped(overflow ? {} : tail),
  });
  const page = { ...context, pageId: opened.pageId };
  const edit = `Edit ${ORDER_KEY}`;
  let observation = opened.observation;
  if (overflow) {
    assert.equal(observation.view.status, "truncated");
    assert.ok(!readTree(observation.view.text).some(({ name }) => name === edit));
    observation = await call("browser_observe", { ...page, ...scoped(tail) }, { recovery: true });
  }
  assert.equal(observation.view.status, "complete");
  const dialog = await call("browser_act", {
    ...page, expectedSnapshotId: observation.snapshotId, action: click(atNode(observation, "button", edit)),
    observe: scoped({ rootSelector: "dialog" }),
  });
  assert.equal(dialog.outcome, "applied");
  const saved = await call("browser_act", {
    ...page, expectedSnapshotId: dialog.observation.snapshotId,
    actions: [
      { type: "fill", target: atNode(dialog.observation, "textbox", "New note"), value: ORDER_VALUE },
      click(atNode(dialog.observation, "button", "Save order")),
    ],
    then: { type: "text", text: SAVED_ORDER, exact: true },
    observe: scoped({ rootSelector: "#edit-status" }),
  });
  assert.deepEqual(saved.steps.map(({ outcome }) => outcome), ["applied", "applied"]);
  assert.equal(saved.then.outcome, "satisfied");
  assert.ok(readTree(saved.observation.view.text).some(({ name, label }) => [name, label].includes(SAVED_ORDER)));
  const verified = await call("browser_inspect", {
    ...page, selector: `[data-key=${ORDER_KEY}] [data-note]`, fields: ["text"], compact: true,
  });
  assert.equal(verified.elements[0].text, ORDER_VALUE);
  await finishPage(call, page);
}

export async function semanticDynamic(call, settings) {
  await requireView(call, "changes");
  const context = await session(call, settings);
  const opened = await call("browser_open", {
    ...context, url: `${settings.origin}/board`, observe: scoped({ rootSelector: "#board" }),
  });
  const page = { ...context, pageId: opened.pageId };
  const readBaseline = (view) => {
    assert.equal(view.baseReady, true);
    return readTree(view.text).map(({ ref, ...node }) => node);
  };
  const verify = (model, step) => {
    assert.ok(model.some(({ name }) => name === `Step ${step}`));
    assert.deepEqual(model.filter(({ name }) => name?.startsWith("Item ")).map(({ name }) => name.slice(5)),
      EXPECTED_ITEMS[step].split(" "));
  };
  let { view } = opened.observation;
  let model = readBaseline(view);
  verify(model, 0);
  for (let step = 1; step <= 20; step++) {
    const changed = await call("browser_act", {
      ...page,
      action: click({ role: "button", name: "Next change", in: "#board" }),
      observe: { view: { mode: "changes", baseVersion: view.version } },
    });
    assert.equal(changed.outcome, "applied");
    assert.equal(changed.navigation, step % 4 === 0 ? "same-document" : "none");
    view = changed.observation.view;
    if (view.status === "reset") {
      model = readBaseline(view);
    } else {
      assert.equal(view.status, "delta", `Step ${step} changes the heading`);
      model = replaySemanticDelta(model, view.delta);
      assert.ok(model, `Could not apply step ${step}`);
    }
    verify(model, step);
  }
  await finishPage(call, page);
}
