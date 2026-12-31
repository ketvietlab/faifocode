// SPDX-License-Identifier: MPL-2.0

// Geometry pass over two private v1 projections and their authoritative pairs.
// A movement is attributed to a property only when that property was measured
// to change. Everything else stays a residual of unknown cause.

const TOLERANCE = 1;
// Computed gaps and insets below this are serialization noise, not a change.
const MEASURED = 0.05;
const identityFields = ["canonicalId", "testId", "domId"];
const gapDisplays = new Set(["flex", "inline-flex", "grid", "inline-grid"]);
const axes = {
  x: { size: "width", cross: "y", crossSize: "height", start: "left", end: "right", gap: "columnGap" },
  y: { size: "height", cross: "x", crossSize: "width", start: "top", end: "bottom", gap: "rowGap" },
};

const near = (left, right) => Math.abs(left - right) <= TOLERANCE;
const changed = (value) => Math.abs(value) > TOLERANCE;
const round = (value) => Math.round(value * 100) / 100 || 0;
const layoutOnly = (record) => record.layout !== null && !record.semantic && record.component === null &&
  record.variant === null && identityFields.every((field) => record[field] === null);

function sideOf(projection) {
  const byId = new Map(projection.records.map((record) => [record.id, record]));
  const roots = projection.records.filter(({ layout, parentId }) => layout && parentId === null);
  // A scoped read is relative to its own root. Whole-page reads share the viewport.
  const scoped = projection.coverage.raster === "contextOnly" && roots.length > 0;
  const origin = {
    x: scoped ? Math.min(...roots.map(({ layout }) => layout.box.x)) : 0,
    y: scoped ? Math.min(...roots.map(({ layout }) => layout.box.y)) : 0,
  };
  const box = ({ layout }) => ({ ...layout.box, x: layout.box.x - origin.x, y: layout.box.y - origin.y });
  return { records: projection.records, byId, box, pairs: new Map() };
}

// Keys of the authoritative content inside each record, in reference IDs.
function carriedContent(side, keyOf) {
  const cache = new Map();
  const visit = (record) => {
    if (!cache.has(record.id)) {
      cache.set(record.id, record.children.flatMap((id) => {
        const child = side.byId.get(id);
        const key = keyOf(child);
        return [...(key === undefined ? [] : [key]), ...visit(child)];
      }));
    }
    return cache.get(record.id);
  };
  const wrappers = side.records.filter((record) => layoutOnly(record) && !side.pairs.has(record.id));
  return Map.groupBy(wrappers.filter((record) => visit(record).length > 0),
    (record) => visit(record).toSorted((a, b) => a - b).join());
}

// Anonymous boxes have no identity. Two of them correspond only when each is
// the sole anonymous box around the same matched content.
function pairWrappers(reference, candidate) {
  const referenceKeys = new Map([...reference.pairs.keys()].map((id) => [id, id]));
  const candidateKeys = new Map([...reference.pairs].map(([from, to]) => [to, from]));
  const left = carriedContent(reference, ({ id }) => referenceKeys.get(id));
  const right = carriedContent(candidate, ({ id }) => candidateKeys.get(id));
  for (const [content, records] of left) {
    const other = right.get(content);
    if (records.length !== 1 || other?.length !== 1) continue;
    reference.pairs.set(records[0].id, other[0].id);
    candidate.pairs.set(other[0].id, records[0].id);
  }
}

// Nearest paired layout ancestor. undefined means the chain cannot be resolved.
function pairedParent(side, record) {
  let id = record.parentId;
  while (id !== null && !side.pairs.has(id)) {
    const parent = side.byId.get(id);
    if (!layoutOnly(parent)) return undefined;
    id = parent.parentId;
  }
  return id === null ? null : side.byId.get(id);
}

const inset = ({ layout }, edge) => layout.padding[edge] + layout.border[edge];
const sameFlow = (from, to) => from.layout.writingMode === "horizontal-tb" &&
  to.layout.writingMode === "horizontal-tb" && from.layout.direction === to.layout.direction;
const supportsInset = (from, to, axis) => sameFlow(from, to) && (axis === "y" || from.layout.direction === "ltr");

function insetMeasurements(from, to, axis) {
  return ["padding", "border"].flatMap((property) => [axes[axis].start, axes[axis].end]
    .filter((edge) => Math.abs(to.layout[property][edge] - from.layout[property][edge]) > MEASURED)
    .map((edge) => ({ property: `${property}.${edge}`, expected: from.layout[property][edge], actual: to.layout[property][edge] })));
}

const insetDelta = (from, to, edge) => supportsInset(from, to, edge === "left" || edge === "right" ? "x" : "y")
  ? inset(to, edge) - inset(from, edge) : 0;

const relative = (side, child, parent, axis) =>
  side.box(child)[axis] - side.box(parent)[axis] - inset(parent, axes[axis].start);

// A measured gap explains a stack only if every child is matched in order,
// equally sized, stacked on one line and displaced by its index times the delta.
function gapModel(reference, candidate, from, to, axis) {
  const { cross, crossSize, size, gap } = axes[axis];
  const delta = (to.layout[gap] ?? 0) - (from.layout[gap] ?? 0);
  if (Math.abs(delta) <= MEASURED || !sameFlow(from, to) || from.layout.display !== to.layout.display ||
      !gapDisplays.has(from.layout.display) || from.layout.justifyContent !== to.layout.justifyContent ||
      from.layout.alignItems !== to.layout.alignItems || from.children.length < 2 ||
      from.children.length !== to.children.length ||
      from.children.some((id, index) => reference.pairs.get(id) !== to.children[index])) return null;
  const before = from.children.map((id) => reference.byId.get(id));
  const after = to.children.map((id) => candidate.byId.get(id));
  const stacked = (side, children) => children.every((child, index) => {
    const box = side.box(child);
    const first = side.box(children[0]);
    const previous = index ? side.box(children[index - 1]) : null;
    return near(box[size], first[size]) && near(box[crossSize], first[crossSize]) && near(box[cross], first[cross]) &&
      (!previous || box[axis] >= previous[axis] + previous[size] - TOLERANCE);
  });
  const consistent = before.every((child, index) =>
    near(reference.box(child)[size], candidate.box(after[index])[size]) &&
    near(relative(candidate, after[index], to, axis) - relative(reference, child, from, axis), index * delta));
  if (!stacked(reference, before) || !stacked(candidate, after) || !consistent) return null;
  return { delta, extent: (before.length - 1) * delta, order: new Map(from.children.map((id, index) => [id, index])),
    measurement: { property: gap, expected: from.layout[gap] ?? 0, actual: to.layout[gap] ?? 0 } };
}

function geometryNodes(reference, candidate) {
  const nodes = new Map();
  for (const record of reference.records) {
    const id = reference.pairs.get(record.id);
    const to = id === undefined ? undefined : candidate.byId.get(id);
    if (!record.layout || !to?.layout) continue;
    const before = reference.box(record);
    const after = candidate.box(to);
    const delta = Object.fromEntries(["x", "y", "width", "height"].map((key) => [key, after[key] - before[key]]));
    nodes.set(record.id, { from: record, to, delta, children: [] });
  }
  for (const node of nodes.values()) {
    const parent = pairedParent(reference, node.from);
    const other = pairedParent(candidate, node.to);
    const corresponds = parent !== undefined && other !== undefined &&
      (parent === null ? other === null : other !== null && reference.pairs.get(parent.id) === other.id);
    node.parent = corresponds && parent ? nodes.get(parent.id) ?? null : null;
    // Only two resolved parents that differ prove a reparented box.
    const unresolved = parent === undefined || other === undefined || Boolean(corresponds && parent && !node.parent);
    node.detached = unresolved ? "unresolved-parent" : corresponds ? null : "wrong-parent";
    node.parent?.children.push(node);
  }
  return nodes;
}

const causeOf = (basis, owner, amount, measurements) =>
  ({ key: `${basis}:${owner.from.id}`, basis, owner, amount, measurements });

// Causes of position changes, accumulated from the layout root downwards.
function explainPositions(nodes, gaps, moved) {
  const visit = (node) => {
    if (node.causes) return;
    const { parent } = node;
    if (parent) visit(parent);
    node.causes = { x: [], y: [] };
    node.shift = {};
    node.reordered = moved.has(node.from.id) || Boolean(parent?.reordered);
    // A box carried along by an ancestor keeps that ancestor's parent problem.
    node.parentIssue = node.detached ?? parent?.parentIssue ?? null;
    for (const axis of Object.keys(axes)) {
      if (node.detached) continue;
      let own = node.delta[axis] - (parent?.delta[axis] ?? 0);
      const inherited = parent ? [...parent.causes[axis], ...(parent.shift[axis] ? [parent.shift[axis]] : [])] : [];
      node.causes[axis].push(...inherited);
      if (parent) {
        const amount = insetDelta(parent.from, parent.to, axes[axis].start);
        own -= amount;
        if (changed(amount)) {
          node.causes[axis].push(causeOf("inset", parent, amount, insetMeasurements(parent.from, parent.to, axis)));
        }
        const gap = gaps.get(parent.from.id)?.[axis];
        const index = node.from.parentId === parent.from.id ? gap?.order.get(node.from.id) : undefined;
        if (index !== undefined) {
          const expected = index * gap.delta;
          own -= expected;
          if (changed(expected)) node.causes[axis].push(causeOf("gap", parent, expected, [gap.measurement]));
        }
      }
      if (changed(own) && !node.reordered) node.shift[axis] = causeOf("parent-shift", node, own, []);
    }
  };
  for (const node of nodes.values()) visit(node);
}

// Width follows a parent's content box. Only an inset change starts that chain.
function fillCause(node) {
  const { parent } = node;
  if (!parent || node.detached) return null;
  const insets = insetDelta(parent.from, parent.to, "left") + insetDelta(parent.from, parent.to, "right");
  const content = parent.delta.width - insets;
  if (!changed(content) || !near(node.delta.width, content)) return null;
  if (changed(insets)) {
    return changed(parent.delta.width) ? null
      : causeOf("inset", parent, content, insetMeasurements(parent.from, parent.to, "x"));
  }
  const inherited = fillCause(parent);
  return inherited && { ...inherited, amount: content };
}

// A container's own measured inset or gap change, or the single child extent
// that accounts for its size change.
function extentCauses(node, gaps, axis) {
  const { size, start, end, gap } = axes[axis];
  if (!changed(node.delta[size])) return [];
  const insets = insetDelta(node.from, node.to, start) + insetDelta(node.from, node.to, end);
  const stack = gaps.get(node.from.id)?.[axis];
  const spacing = stack?.extent ?? 0;
  if (near(node.delta[size], insets + spacing)) {
    return [
      ...(changed(insets) ? [causeOf("inset", node, insets, insetMeasurements(node.from, node.to, axis))] : []),
      ...(changed(spacing) ? [causeOf("gap", node, spacing, [{ ...stack.measurement, property: gap }])] : []),
    ];
  }
  if (changed(insets)) return [];
  const grown = node.children.filter((child) => changed(child.delta[size]));
  if (grown.length !== 1 || !near(grown[0].delta[size], node.delta[size])) return [];
  return extentCauses(grown[0], gaps, axis);
}

function geometryFindings(nodes) {
  const mirrored = (node) => {
    const stack = [...node.children];
    while (stack.length) {
      const child = stack.pop();
      if (child.from.semantic && child.to.semantic &&
          Object.keys(node.delta).every((key) => near(child.delta[key], node.delta[key]))) return true;
      stack.push(...child.children);
    }
    return false;
  };
  // An anonymous box does not repeat a change its semantic content already reports.
  return [...nodes.values()].filter((node) => Object.values(node.delta).some(changed) &&
    ((node.from.semantic && node.to.semantic) || !mirrored(node)));
}

function attribute(node, gaps) {
  const parts = [];
  for (const axis of Object.keys(axes)) {
    const { size } = axes[axis];
    if (changed(node.delta[axis])) parts.push({ field: axis, causes: node.causes[axis] });
    if (!changed(node.delta[size])) continue;
    let causes = extentCauses(node, gaps, axis);
    const fill = !causes.length && axis === "x" ? fillCause(node) : null;
    if (fill) causes = [fill];
    parts.push({ field: size, causes });
  }
  return parts.map(({ field, causes }) => {
    const value = node.delta[field];
    if (causes.length !== 1) {
      return { field, value, rest: value, candidates: causes, reason: causes.length ? "competing-causes" : null };
    }
    const [cause] = causes;
    const rest = value - cause.amount;
    return { field, value, rest: changed(rest) ? rest : 0, cause, explained: changed(rest) ? cause.amount : value };
  });
}

function measurementsOf(causes) {
  return [...new Map(causes.flatMap(({ measurements }) => measurements)
    .map((measurement) => [measurement.property, measurement])).values()];
}

// Returns geometry findings, their groups and the anonymous records whose
// missing identity does not change the measured composition.
export function analyzeParityGeometry(referenceProjection, candidateProjection, matching) {
  const reference = sideOf(referenceProjection);
  const candidate = sideOf(candidateProjection);
  for (const { referenceId, candidateId } of matching.pairs) {
    reference.pairs.set(referenceId, candidateId);
    candidate.pairs.set(candidateId, referenceId);
  }
  pairWrappers(reference, candidate);
  const coverages = [referenceProjection.coverage, candidateProjection.coverage];
  const stable = coverages.every((coverage) => coverage.stable);
  // Cut evidence may hide the siblings or parents that a cause depends on.
  const complete = stable && coverages.every((coverage) => coverage.complete);
  const nodes = geometryNodes(reference, candidate);
  const moved = new Set(matching.observations.filter(({ aspect }) => aspect === "order").map(({ referenceId }) => referenceId));
  const gaps = new Map();
  if (complete) {
    for (const node of nodes.values()) {
      gaps.set(node.from.id, Object.fromEntries(Object.keys(axes).map((axis) =>
        [axis, gapModel(reference, candidate, node.from, node.to, axis)])));
    }
  }
  explainPositions(nodes, gaps, moved);

  const measured = geometryFindings(nodes).map((node) => ({ node, parts: complete ? attribute(node, gaps)
    : Object.entries(node.delta).filter(([, value]) => changed(value))
      .map(([field, value]) => ({ field, value, rest: value, reason: "incomplete-coverage" })) }));
  // A shared movement is a group only when it correlates at least two findings.
  const shifts = new Map();
  for (const { node, parts } of measured) {
    for (const { cause } of parts) {
      if (cause?.basis === "parent-shift") shifts.set(cause.key, (shifts.get(cause.key) ?? new Set()).add(node));
    }
  }
  for (const { parts } of measured) {
    for (const part of parts) {
      if (part.cause?.basis !== "parent-shift" || shifts.get(part.cause.key).size >= 2) continue;
      part.cause = undefined;
      part.rest = part.value;
    }
  }

  const groups = new Map();
  const findings = measured.map(({ node, parts }) => {
    const explaining = parts.filter(({ cause }) => cause)
      .toSorted((a, b) => Math.abs(b.explained) - Math.abs(a.explained));
    const primary = explaining[0]?.cause;
    for (const { cause } of explaining) {
      if (!groups.has(cause.key)) groups.set(cause.key, { cause, causes: [] });
      groups.get(cause.key).causes.push(cause);
    }
    const values = (entries, value) => Object.fromEntries(entries.map((part) => [part.field, round(value(part))]));
    const rest = parts.filter((part) => part.rest !== 0);
    const reason = node.parentIssue ?? (node.reordered ? "order"
      : parts.find((part) => part.reason)?.reason ?? "unmeasured-cause");
    return {
      referenceId: node.from.id, candidateId: node.to.id, aspect: "geometry",
      disposition: stable ? "mismatch" : "unverified",
      delta: Object.fromEntries(Object.entries(node.delta).map(([key, value]) => [key, round(value)])),
      groupKey: primary?.key ?? null,
      relatedGroupKeys: [...new Set(explaining.map(({ cause }) => cause.key))].filter((key) => key !== primary?.key),
      explained: values(explaining, (part) => part.explained),
      residual: values(rest, (part) => part.rest),
      ...(rest.length && { reason }),
      ...(rest.some((part) => part.candidates?.length) && {
        candidateCauses: [...new Set(rest.flatMap((part) => part.candidates ?? []).map(({ key }) => key))],
      }),
    };
  });

  const equivalent = (side, record) => {
    const { layout } = record;
    if (!layoutOnly(record) || record.children.length === 0 || layout.clipped) return false;
    if (["padding", "border"].some((property) => Object.values(layout[property]).some((value) => value > MEASURED))) return false;
    const boxes = record.children.map((id) => side.byId.get(id).layout.box);
    const { x, y, width, height } = layout.box;
    return near(x, Math.min(...boxes.map((box) => box.x))) && near(y, Math.min(...boxes.map((box) => box.y))) &&
      near(x + width, Math.max(...boxes.map((box) => box.x + box.width))) &&
      near(y + height, Math.max(...boxes.map((box) => box.y + box.height)));
  };
  const informational = (side) => new Set(side.records.filter((record) =>
    layoutOnly(record) && (side.pairs.has(record.id) || equivalent(side, record))).map(({ id }) => id));

  return {
    findings,
    groups: [...groups].map(([key, { cause, causes }]) => ({
      key, basis: cause.basis, referenceId: cause.owner.from.id, candidateId: cause.owner.to.id,
      // A carried movement is measured, but not why its owner moved.
      certain: cause.basis !== "parent-shift",
      measurements: cause.basis === "parent-shift"
        ? Object.keys(axes).filter((axis) => cause.owner.shift[axis])
          .map((axis) => ({ property: `offset.${axis}`, delta: round(cause.owner.shift[axis].amount) }))
        : measurementsOf(causes),
    })),
    informational: { reference: informational(reference), candidate: informational(candidate) },
  };
}
