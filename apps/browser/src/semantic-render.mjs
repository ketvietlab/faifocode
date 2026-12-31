import { randomUUID } from "node:crypto";
import { BrowserApiError } from "./errors.mjs";
import { jsonBytes } from "./reply-size.mjs";

const groupRoles = new Set(["group", "region", "dialog", "alertdialog", "form", "navigation", "table", "grid", "treegrid"]);
const quote = (text) => JSON.stringify(text).replace(/[<>[\]\u007f-\u009f\u2028\u2029\u202a-\u202e\u2066-\u2069]/g,
  (character) => `\\u${character.charCodeAt(0).toString(16).padStart(4, "0")}`);
const maxLineLabel = 160;

export function line(node, { depth, indent, ref, folded, maxLabel = maxLineLabel }) {
  const edge = node.parentId === null ? `${node.id}` : `${node.id}<${node.parentId}`;
  const abbreviation = (value) => {
    const characters = [...value];
    return characters.length > maxLabel ? `${characters.slice(0, maxLabel).join("")}…` : value;
  };
  const name = abbreviation(node.name);
  const label = abbreviation(node.label);
  const abbreviated = node.abbreviated || name !== node.name || label !== node.label;
  return {
    text: `${indent ? "  ".repeat(depth) : ""}${edge}${ref ? ` [${ref}]` : ""} ${node.role}` +
      `${name && maxLabel ? ` ${quote(name)}` : ""}${label && maxLabel ? ` label=${quote(label)}` : ""}` +
      `${node.states.length ? ` ${node.states.join(" ")}` : ""}${folded ? " folded" : ""}` +
      `${abbreviated ? " abbreviated" : ""}`,
    abbreviated,
  };
}

function project(nodes, { mode, depth }) {
  const required = new Set();
  if (mode === "interactive") {
    for (let index = nodes.length - 1; index >= 0; index--) {
      const node = nodes[index];
      if (!node.actionable && !required.has(node.id)) continue;
      required.add(node.id);
      required.add(node.parentId);
    }
  }
  const entries = [];
  const byId = new Map();
  for (const node of nodes) {
    if (mode === "interactive" && !required.has(node.id)) continue;
    const parent = byId.get(node.parentId);
    const level = parent ? parent.depth + 1 : 0;
    const hidden = parent?.hidden || parent?.folded || level > depth;
    if (hidden && parent && !parent.hidden && !parent.folded) parent.folded = "depth";
    const groupBoundary = mode === "outline" && (node.name || node.label) && groupRoles.has(node.role);
    const entry = { node, hidden, depth: level, parent, folded: groupBoundary ? "outline" : null };
    byId.set(node.id, entry);
    if (!hidden) entries.push(entry);
    else if (parent?.folded === "outline") parent.hasFold = true;
  }
  for (const entry of entries) {
    if (entry.folded === "outline" && !entry.hasFold) entry.folded = null;
  }
  return entries;
}

export function baselineContentLimit(nodes, depth) {
  const levels = new Map([[null, -1]]);
  for (const { id, parentId, abbreviated, label, name } of nodes) {
    const level = levels.get(parentId) + 1;
    if (level > depth) return "depth";
    if (abbreviated || [...label].length > maxLineLabel || [...name].length > maxLineLabel) return "abbreviated";
    levels.set(id, level);
  }
  return null;
}

const viewHeader = (mode, version) => ({ mode, version, status: "complete", reasons: [], text: "", nodeCount: 0 });
const nodeRef = (node, snapshotId, index) => node.actionable ? `${snapshotId}:n${index + 1}` : null;

// A delta already fits the response budget. Compare it with the entire
// fresh tree, including escaping and refs, before applying pagination limits.
// Changes calls this only for a known complete, unabridged scope.
export function completeTreeBytes(nodes, { version, snapshotId, ...options }) {
  const entries = project(nodes, options);
  const text = entries.map((entry, index) =>
    line(entry.node, { ...entry, indent: options.indent, ref: nodeRef(entry.node, snapshotId, index) }).text,
  ).join("\n");
  return jsonBytes({ ...viewHeader(options.mode, version), text, nodeCount: entries.length, baseReady: true });
}

export function renderSemanticView(nodes, {
  version, snapshotId, offset, overflow, contentLimited, maxNodes, baseline, reset, ...options
}) {
  const entries = project(nodes, options);
  const cursor = `cursor-${randomUUID()}`;
  const reasons = new Set(entries.flatMap(({ folded }) => folded ? [folded] : []));
  if (overflow) reasons.add("scopeNodeLimit");
  if (contentLimited) reasons.add("scopeContentLimit");
  const context = [];
  for (let ancestor = entries[offset]?.parent; ancestor; ancestor = ancestor.parent) {
    // Context carries only worker-owned structure, never page labels or refs.
    context.unshift(`${options.indent ? "  ".repeat(ancestor.depth) : ""}${ancestor.node.id}` +
      `${ancestor.node.parentId === null ? "" : `<${ancestor.node.parentId}`} ${ancestor.node.role}`);
  }
  const lines = [];
  const targets = [];
  const keys = [];
  const view = viewHeader(options.mode, version);
  if (context.length) view.context = context.join("\n");
  const page = (count, resource) => {
    const more = offset + count < entries.length;
    const limits = [...reasons];
    if (more) limits.push(resource);
    const status = limits.length ? "truncated" : "complete";
    const result = { ...view, status, reasons: limits,
      text: lines.join("\n"), nodeCount: count };
    if (reset) Object.assign(result, reset, { status: "reset", treeStatus: status, snapshotId });
    if (baseline) {
      const baseReason = limits.includes("abbreviated") ? "abbreviated" : baseline.reason ?? (more ? "continuation" : null);
      result.baseReady = baseReason === null;
      if (baseReason !== null) result.baseReason = baseReason;
    }
    if (more && !overflow && !contentLimited) result.nextCursor = cursor;
    return result;
  };
  let result = page(0, "maxBytes");
  const fits = (value) => jsonBytes(value) <= options.maxBytes;
  for (const [index, entry] of entries.slice(offset, offset + maxNodes).entries()) {
    const { node } = entry;
    const ref = nodeRef(node, snapshotId, index);
    let accepted;
    for (const maxLabel of index === 0 ? [maxLineLabel, 40, 0] : [maxLineLabel]) {
      const rendered = line(node, { ...entry, indent: options.indent, ref, maxLabel });
      lines.push(rendered.text);
      const hadAbbreviation = reasons.has("abbreviated");
      if (rendered.abbreviated) reasons.add("abbreviated");
      const candidate = page(index + 1, index + 1 === maxNodes ? "maxNodes" : "maxBytes");
      if (fits(candidate)) {
        accepted = candidate;
        break;
      }
      lines.pop();
      if (!hadAbbreviation) reasons.delete("abbreviated");
    }
    if (!accepted) break;
    result = accepted;
    keys.push(node.id);
    if (ref) targets.push({ id: node.id, ref });
  }
  if ((entries.length > offset && !lines.length) || !fits(result)) {
    throw new BrowserApiError("VIEW_BUDGET_TOO_SMALL", "The view cannot fit its next node and ancestor context. Select a narrower scope or increase maxBytes.");
  }
  return { view: result, targets, keys, nextOffset: offset + lines.length };
}
