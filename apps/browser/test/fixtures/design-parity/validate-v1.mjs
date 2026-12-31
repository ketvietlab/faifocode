// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";

export const V1_LIMITS = Object.freeze({ visited: 4096, records: 1000, bytes: 1024 * 1024, publicRefs: 150 });
const REASONS = new Set([
  "traversalLimit", "depthLimit", "recordLimit", "byteLimit", "unsupported",
  "missingRequired", "fontPending", "mutation", "geometryChanged", "deadline",
]);
const UNSTABLE = new Set(["fontPending", "mutation", "geometryChanged", "deadline"]);

function object(value, at) {
  assert.ok(value !== null && typeof value === "object" && Object.getPrototypeOf(value) === Object.prototype,
    `${at} must be a plain object`);
}

function fields(value, keys, at) {
  object(value, at);
  assert.ok(Object.keys(value).length === keys.length && keys.every((key) => Object.hasOwn(value, key)),
    `${at} must have exactly ${keys.join(", ")}`);
}

function text(value, at) {
  assert.equal(typeof value, "string", `${at} must be a string`);
}

function optionalText(value, at) {
  if (value === null) return;
  text(value, at);
  assert.ok(value.length > 0, `${at} must not be empty`);
}

function number(value, at, min = -Infinity) {
  assert.ok(Number.isFinite(value) && value >= min, `${at} must be a finite number >= ${min}`);
}

function integer(value, at, min, max = Number.MAX_SAFE_INTEGER) {
  assert.ok(Number.isSafeInteger(value) && value >= min && value <= max,
    `${at} must be an integer in [${min}, ${max}]`);
}

function flag(value, at) {
  assert.equal(typeof value, "boolean", `${at} must be a boolean`);
}

function edges(value, at) {
  const sides = ["top", "right", "bottom", "left"];
  fields(value, sides, at);
  for (const side of sides) number(value[side], `${at}.${side}`, 0);
}

function semantic(value, at) {
  fields(value, ["role", "name", "text", "tag", "clipped", "styles", "publicRef"], at);
  for (const key of ["role", "name", "text", "tag"]) text(value[key], `${at}.${key}`);
  flag(value.clipped, `${at}.clipped`);
  optionalText(value.publicRef, `${at}.publicRef`);
  object(value.styles, `${at}.styles`);
  for (const [key, style] of Object.entries(value.styles)) text(style, `${at}.styles.${key}`);
}

function layout(value, at) {
  const labels = ["display", "direction", "writingMode", "justifyContent", "alignItems", "overflowX", "overflowY"];
  fields(value, ["box", "offset", "padding", "border", ...labels,
    "rowGap", "columnGap", "scrollWidth", "scrollHeight", "clipped"], at);
  fields(value.box, ["x", "y", "width", "height"], `${at}.box`);
  for (const axis of ["x", "y"]) number(value.box[axis], `${at}.box.${axis}`);
  for (const size of ["width", "height"]) number(value.box[size], `${at}.box.${size}`, 0);
  if (value.offset !== null) {
    fields(value.offset, ["x", "y"], `${at}.offset`);
    number(value.offset.x, `${at}.offset.x`);
    number(value.offset.y, `${at}.offset.y`);
  }
  edges(value.padding, `${at}.padding`);
  edges(value.border, `${at}.border`);
  for (const key of labels) text(value[key], `${at}.${key}`);
  for (const key of ["rowGap", "columnGap"]) {
    if (value[key] !== null) number(value[key], `${at}.${key}`, 0);
  }
  for (const key of ["scrollWidth", "scrollHeight"]) number(value[key], `${at}.${key}`, 0);
  flag(value.clipped, `${at}.clipped`);
}

function record(value, at) {
  const identifiers = ["canonicalId", "testId", "domId", "component", "variant"];
  fields(value, ["id", "parentId", "children", "componentParentId", ...identifiers, "semantic", "layout"], at);
  integer(value.id, `${at}.id`, 1);
  for (const key of ["parentId", "componentParentId"]) {
    if (value[key] !== null) integer(value[key], `${at}.${key}`, 1);
  }
  assert.ok(Array.isArray(value.children), `${at}.children must be an array`);
  for (const child of value.children) integer(child, `${at}.children[]`, 1);
  assert.equal(new Set(value.children).size, value.children.length, `${at}.children contains duplicate IDs`);
  for (const key of identifiers) optionalText(value[key], `${at}.${key}`);
  if (value.semantic !== null) semantic(value.semantic, `${at}.semantic`);
  if (value.layout !== null) layout(value.layout, `${at}.layout`);
}

function coverage(value, retained) {
  fields(value, ["visited", "retained", "complete", "stable", "reasons", "aria", "raster", "summaryTruncated"], "coverage");
  integer(value.retained, "coverage.retained", 0, V1_LIMITS.records);
  assert.equal(value.retained, retained, "coverage.retained must equal records.length");
  integer(value.visited, "coverage.visited", retained, V1_LIMITS.visited);
  for (const key of ["complete", "stable", "summaryTruncated"]) flag(value[key], `coverage.${key}`);
  assert.ok(Array.isArray(value.reasons), "coverage.reasons must be an array");
  for (const reason of value.reasons) assert.ok(REASONS.has(reason), "unknown coverage reason");
  assert.equal(new Set(value.reasons).size, value.reasons.length, "duplicate coverage reasons");
  assert.ok(["full", "excluded", "missing"].includes(value.aria), "invalid coverage.aria");
  assert.ok(["contextOnly", "viewport"].includes(value.raster), "invalid coverage.raster");
  assert.equal(value.stable, !value.reasons.some((reason) => UNSTABLE.has(reason)), "coverage.stable contradicts reasons");
  assert.equal(value.complete, value.stable && value.reasons.length === 0 && value.aria !== "missing",
    "coverage.complete contradicts reasons or missing ARIA");
  if (value.aria === "missing") assert.ok(value.reasons.length > 0, "missing ARIA requires a coverage reason");
}

function checkEdges(records, byId) {
  for (const item of records) {
    const at = `record ${item.id}`;
    if (item.layout === null) {
      assert.ok(item.parentId === null && item.children.length === 0, `${at} has a boxless layout edge`);
    } else {
      assert.equal(item.layout.offset === null, item.parentId === null, `${at} has an invalid parent offset`);
    }
    if (item.parentId !== null) {
      assert.ok(byId.get(item.parentId)?.children.includes(item.id), `${at} lacks a reciprocal layout parent`);
    }
    for (const id of item.children) {
      const child = byId.get(id);
      assert.ok(child?.layout && child.parentId === item.id, `${at} has an invalid layout child ${id}`);
    }
    if (item.componentParentId !== null) {
      const parent = byId.get(item.componentParentId);
      assert.ok(parent && (parent.component !== null || parent.variant !== null), `${at} lacks a declared component parent`);
    }
  }
}

function acyclic(byId, parentField) {
  const checked = new Set();
  for (const item of byId.values()) {
    const chain = new Set();
    for (let id = item.id; id !== null && !checked.has(id); id = byId.get(id)[parentField]) {
      assert.ok(!chain.has(id), `${parentField} cycle at ${id}`);
      chain.add(id);
    }
    for (const id of chain) checked.add(id);
  }
}

// Contract assertions for B's collector and C's matcher tests. Ambiguous author IDs
// are valid input. Only snapshot-local IDs and public refs must be unique.
export function assertProjectionV1(value, { ariaText } = {}) {
  fields(value, ["version", "records", "coverage"], "projection");
  assert.equal(value.version, 1, "projection.version must be 1");
  assert.ok(Array.isArray(value.records) && value.records.length <= V1_LIMITS.records, "invalid records count");
  coverage(value.coverage, value.records.length);
  const byId = new Map();
  const publicRefs = new Set();
  for (const [index, item] of value.records.entries()) {
    record(item, `records[${index}]`);
    assert.ok(!byId.has(item.id), `duplicate local ID ${item.id}`);
    byId.set(item.id, item);
    const ref = item.semantic?.publicRef;
    if (ref != null) {
      assert.ok(!publicRefs.has(ref), `duplicate public ref ${ref}`);
      publicRefs.add(ref);
    }
  }
  assert.ok(publicRefs.size <= V1_LIMITS.publicRefs, "too many public refs");
  checkEdges(value.records, byId);
  acyclic(byId, "parentId");
  acyclic(byId, "componentParentId");
  if (ariaText !== undefined) {
    text(ariaText, "ariaText");
    assert.equal(value.coverage.aria, "full", "ariaText requires full ARIA coverage");
  }
  const bytes = Buffer.byteLength(JSON.stringify(value)) +
    (ariaText === undefined ? 0 : Buffer.byteLength(JSON.stringify(ariaText)));
  assert.ok(bytes <= V1_LIMITS.bytes, "projection exceeds the v1 byte limit");
}
