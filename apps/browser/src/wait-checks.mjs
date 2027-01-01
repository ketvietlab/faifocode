// SPDX-License-Identifier: MPL-2.0
import { setTimeout as sleep } from "node:timers/promises";
import { toApiError } from "./errors.mjs";
import { SECRET_INPUTS, assertValidSelector } from "./observation.mjs";
import { buildRedactor } from "./semantic-view.mjs";

// Typed checks of page state: element, state, count and change. Each answers pass,
// fail or unknown from one read of the page, with short redacted evidence. Only a
// pass is success: a timeout, a stale read and partial evidence never are. The
// caller's strings are locator and comparison data, never code.

export const CHECK_CONDITIONS = new Set(["element", "state", "count", "change"]);

const pollMs = 100;
const maxEvidence = 120;
const maxValue = 500;
const clip = (value) => (value.length > maxEvidence ? `${value.slice(0, maxEvidence)}…` : value);
const verdict = (status, observed, reason) => ({ status, observed, ...(reason && { reason }) });

// Runs in the page over the scope roots: is anything there still loading or unrendered?
function readScope(roots) {
  const rows = "tr, [role='row']";
  return {
    roots: roots.length,
    busy: document.readyState === "loading" || roots.some((root) => root.closest("[aria-busy='true']") || root.querySelector("[aria-busy='true']")),
    virtual: roots.some((root) => [root.closest("[aria-rowcount]"), ...root.querySelectorAll("[aria-rowcount]")]
      .some((table) => table && Number(table.getAttribute("aria-rowcount")) > table.querySelectorAll(rows).length)),
  };
}

// Runs in the page over the visible matches, so they are read at one moment.
function readMatches(elements, secretSelector) {
  return elements.map((element) => {
    const aria = (name) => element.getAttribute(name);
    const flag = (name) => (aria(name) === "true" ? true : aria(name) === "false" ? false : null);
    const native = element.matches("input[type='checkbox' i], input[type='radio' i]");
    let text = null;
    if (!element.matches(secretSelector)) {
      text = element.matches("select")
        ? [...element.selectedOptions].map((option) => option.textContent).join(" ")
        : element.matches("input, textarea") ? element.value : element.innerText ?? element.textContent ?? "";
      text = text.replace(/\s+/g, " ").trim();
    }
    return {
      disabled: element.matches(":disabled") || Boolean(element.closest("[aria-disabled='true']")),
      checked: native ? (element.indeterminate ? "mixed" : element.checked) : aria("aria-checked") === "mixed" ? "mixed" : flag("aria-checked"),
      expanded: element.matches("summary") && element.parentElement?.matches("details") ? element.parentElement.open : flag("aria-expanded"),
      selected: element.matches("option") ? element.selected : flag("aria-selected"),
      pressed: aria("aria-pressed") === "mixed" ? "mixed" : flag("aria-pressed"),
      busy: Boolean(element.closest("[aria-busy='true']")),
      setSize: Number(aria("aria-setsize")) || 0,
      text,
    };
  });
}

// The state a condition names, as [property, wanted value].
const STATES = {
  enabled: ["disabled", false], disabled: ["disabled", true], checked: ["checked", true], unchecked: ["checked", false],
  expanded: ["expanded", true], collapsed: ["expanded", false], selected: ["selected", true], pressed: ["pressed", true],
};

const describeTarget = ({ role, name, in: scope }) =>
  `${role}${name === undefined ? "" : ` "${name}"`}${scope === undefined ? "" : ` in ${scope}`}`;

function expectation(condition) {
  const target = describeTarget(condition.target);
  switch (condition.type) {
    case "element": return `${target} ${condition.present === false ? "absent" : "present"}`;
    case "state": return `${target} ${condition.state}`;
    case "count": {
      const { equals, min, max } = condition;
      const bounds = equals !== undefined ? `exactly ${equals}` :
        [min !== undefined && `at least ${min}`, max !== undefined && `at most ${max}`].filter(Boolean).join(" and ");
      return `${bounds} of ${target}`;
    }
    default: return `${target} changed from "${condition.from}"`;
  }
}

function judge(condition, scope, matches, redact) {
  const count = matches.length;
  const found = `${count} match${count === 1 ? "" : "es"}`;
  if (condition.target.in !== undefined && scope.roots === 0) return verdict("unknown", "scope not found", "scopeMissing");
  // A busy or still loading scope answers nothing yet.
  if (scope.busy || matches.some(({ busy }) => busy)) return verdict("unknown", found, "busy");
  // What is not rendered could still change a count or an absence.
  const partial = scope.virtual || matches.some(({ setSize }) => setSize > count) ? "unrenderedItems" : null;

  if (condition.type === "element") {
    const present = condition.present !== false;
    if (count) return verdict(present ? "pass" : "fail", found);
    if (partial) return verdict("unknown", found, partial);
    return verdict(present ? "fail" : "pass", found);
  }
  if (condition.type === "count") {
    const { equals, min, max } = condition;
    const low = equals ?? min;
    const high = equals ?? max;
    if (high !== undefined && count > high) return verdict("fail", found);
    // A lower bound already reached stays reached.
    if (partial && (high !== undefined || count < low)) return verdict("unknown", found, partial);
    return verdict(low !== undefined && count < low ? "fail" : "pass", found);
  }
  if (count === 0) return verdict(partial ? "unknown" : "fail", found, partial ?? "notFound");
  if (count > 1) return verdict("unknown", found, "ambiguous");
  const [match] = matches;
  if (condition.type === "state") {
    const [property, wanted] = STATES[condition.state];
    const value = match[property];
    if (value === null) return verdict("unknown", "state not exposed", "stateNotExposed");
    const observed = property === "disabled" ? (value ? "disabled" : "enabled") : `${property}=${value}`;
    return verdict(value === wanted ? "pass" : "fail", observed);
  }
  if (match.text === null) return verdict("unknown", "[redacted]", "secretField");
  const text = redact(match.text);
  if (text.length > maxValue) return verdict("unknown", clip(text), "valueTooLong");
  return verdict(text === condition.from ? "fail" : "pass", `"${clip(text)}"`);
}

async function readCheck(page, condition, secretValues, redactBasic) {
  const { role, name, exact, in: within } = condition.target;
  if (within !== undefined) await assertValidSelector(page, within, "in");
  const roots = page.locator(`css=${within ?? "body"}`);
  const container = within === undefined ? page : roots;
  const scope = await roots.evaluateAll(readScope);
  const matches = await container
    .getByRole(role, name === undefined ? {} : { name, exact: exact ?? true })
    .filter({ visible: true })
    .evaluateAll(readMatches, SECRET_INPUTS);
  // Loading that started between the two reads makes the matches partial too.
  const after = await roots.evaluateAll(readScope);
  const { redact } = await buildRedactor(page, secretValues, redactBasic);
  return { ...judge(condition, { ...after, busy: scope.busy || after.busy }, matches, redact), redact };
}

// A read may not outlast the wait, and Stop interrupts it.
async function bounded(read, ms, signal) {
  const timer = new AbortController();
  try {
    return await Promise.race([
      read,
      sleep(ms, null, { signal: AbortSignal.any([signal, timer.signal]) }),
    ]);
  } finally {
    timer.abort();
  }
}

export async function waitForCheck(service, session, record, condition, timeoutMs) {
  const { page } = record;
  const { signal } = service.turn;
  const deadline = Date.now() + timeoutMs;
  let last = { ...verdict("unknown", "not read", "timeout"), redact: () => "[redacted]" };
  for (;;) {
    service.turn.check();
    const revision = record.documentRevision;
    try {
      const read = readCheck(page, condition, service.filledSecrets, session.redactBasic);
      read.catch(() => {});
      const result = await bounded(read, Math.max(1, deadline - Date.now()), signal);
      if (result) {
        last = record.documentRevision === revision ? result :
          { ...verdict("unknown", "the page navigated", "staleRead"), redact: result.redact };
      }
    } catch (error) {
      service.turn.check();
      const apiError = toApiError(error, "WAIT_FAILED", session.redactBasic);
      if (apiError.code === "INVALID_ARGUMENT" || page.isClosed()) throw apiError;
      last = { ...verdict("unknown", "the page could not be read", "staleRead"), redact: last.redact };
    }
    if (last.status === "pass" || condition.immediate || Date.now() >= deadline) break;
    await sleep(Math.min(pollMs, Math.max(1, deadline - Date.now())), null, { signal }).catch(() => service.turn.check());
  }
  service.turn.check();
  service.assertPageAllowed(session, record);
  const { redact, ...check } = last;
  const outcome = check.status === "pass" ? "satisfied" : !condition.immediate ? "timed_out" :
    check.status === "fail" ? "not_satisfied" : "unknown";
  return { outcome, check: { ...check, expected: clip(redact(expectation(condition))) } };
}
