// Wire nodes contain only the redacted fields a client can reconstruct.
export function baselineNodes(nodes) {
  return nodes.map(({ id, parentId, role, name, label, states, actionable }) => ({
    id: String(id), parentId: parentId === null ? null : String(parentId), role,
    ...(name && { name }), ...(label && { label }), ...(states.length && { states }),
    ...(actionable && { actionable }),
  }));
}

const equal = (left, right) => JSON.stringify(left) === JSON.stringify(right);
const fields = ({ id, parentId, ...rest }) => rest;

function addChild(groups, parent, id) {
  if (!groups.has(parent)) groups.set(parent, []);
  groups.get(parent).push(id);
}

function index(nodes) {
  const byId = new Map();
  const groups = new Map();
  for (const node of nodes) {
    if (byId.has(node.id) || (node.parentId !== null && !byId.has(node.parentId))) return null;
    byId.set(node.id, node);
    addChild(groups, node.parentId, node.id);
  }
  return { byId, groups };
}

// Keep a longest in-order set of surviving siblings. Inserting or deleting
// a sibling then requires no move, and moving a branch leaves its children alone.
function stationary(siblings, oldPositions) {
  const tails = [];
  const previous = new Map();
  for (const id of siblings) {
    const position = oldPositions.get(id);
    if (position === undefined) continue;
    let low = 0;
    let high = tails.length;
    while (low < high) {
      const middle = Math.floor((low + high) / 2);
      if (oldPositions.get(tails[middle]) < position) low = middle + 1;
      else high = middle;
    }
    previous.set(id, tails[low - 1]);
    tails[low] = id;
  }
  const kept = new Set();
  for (let id = tails.at(-1); id !== undefined; id = previous.get(id)) kept.add(id);
  return kept;
}

export function diffSemanticTrees(before, after) {
  const old = index(before);
  const next = index(after);
  if (!old || !next) return null;
  const positions = new Map();
  const kept = new Set();
  for (const [parentId, siblings] of next.groups) {
    const oldPositions = new Map((old.groups.get(parentId) ?? []).map((id, position) => [id, position]));
    for (const id of stationary(siblings, oldPositions)) kept.add(id);
    siblings.forEach((id, position) => positions.set(id, siblings[position + 1] ?? null));
  }
  const delta = { remove: [], insert: [], move: [], update: [] };
  for (const node of [...before].reverse()) {
    if (!next.byId.has(node.id)) delta.remove.push(node.id);
  }
  for (const node of after) {
    const { id, parentId } = node;
    const preceding = old.byId.get(id);
    const beforeId = positions.get(id);
    if (!preceding) {
      delta.insert.push({ ...node, before: beforeId });
    } else {
      if (!kept.has(id)) delta.move.push({ id, parentId, before: beforeId });
      if (!equal(fields(preceding), fields(node))) delta.update.push({ id, fields: fields(node) });
    }
  }
  return equal(replaySemanticDelta(before, delta), after) ? delta : null;
}

// Position anchors describe the final sibling list. Detach changed positions,
// then thread their predecessors around the surviving sibling order. Validate
// the assembled tree before returning anything to the caller.
export function replaySemanticDelta(previous, delta) {
  const base = index(previous);
  if (!base) return null;
  const { byId, groups } = base;
  const removed = new Set();
  const placed = new Set();
  const updated = new Set();
  const anchors = new Map();
  const place = (node, before) => {
    if (removed.has(node.id) || placed.has(node.id)) return false;
    if (!anchors.has(node.parentId)) anchors.set(node.parentId, new Map());
    const siblings = anchors.get(node.parentId);
    if (siblings.has(before)) return false;
    siblings.set(before, node.id);
    placed.add(node.id);
    byId.set(node.id, node);
    return true;
  };
  for (const id of delta.remove) {
    if (!byId.delete(id)) return null;
    removed.add(id);
  }
  for (const { before, ...node } of delta.insert) {
    if (byId.has(node.id) || !place(node, before)) return null;
  }
  for (const { id, parentId, before } of delta.move) {
    if (!base.byId.has(id) || !place({ ...byId.get(id), parentId }, before)) return null;
  }
  for (const { id, fields: replacement } of delta.update) {
    const node = byId.get(id);
    if (!node || updated.has(id) || Object.hasOwn(replacement, "id") || Object.hasOwn(replacement, "parentId")) return null;
    byId.set(id, { id, parentId: node.parentId, ...replacement });
    updated.add(id);
  }
  const final = new Map();
  for (const parent of new Set([...groups.keys(), ...anchors.keys()])) {
    const original = (groups.get(parent) ?? []).filter((id) => !removed.has(id) && !placed.has(id));
    const pending = anchors.get(parent) ?? new Map();
    const order = [];
    for (const ending of [...original, null]) {
      const chain = [];
      for (let anchor = ending; pending.has(anchor);) {
        const id = pending.get(anchor);
        pending.delete(anchor);
        chain.push(id);
        anchor = id;
      }
      order.push(...chain.reverse());
      if (ending !== null) order.push(ending);
    }
    if (pending.size || (parent !== null && !byId.has(parent) && order.length)) return null;
    final.set(parent, order);
  }
  const result = [];
  const stack = [...(final.get(null) ?? [])].reverse();
  while (stack.length) {
    const id = stack.pop();
    result.push(byId.get(id));
    for (const child of (final.get(id) ?? []).toReversed()) stack.push(child);
  }
  return result.length === byId.size ? result : null;
}
