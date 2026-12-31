// SPDX-License-Identifier: MPL-2.0

const identityFields = ["canonicalId", "testId", "domId"];
const parentFields = ["parentId", "componentParentId"];

const declared = (record) => record.component !== null || record.variant !== null;
const keyed = (record) => identityFields.some((field) => record[field] !== null);
const layoutOnly = (record) => record.layout !== null && !record.semantic && !declared(record) && !keyed(record);
const group = (records, keyOf) => Map.groupBy(records, keyOf);

function index(records) {
  return {
    records,
    byId: new Map(records.map((record) => [record.id, record])),
    keys: Object.fromEntries(identityFields.map((field) => [
      field, group(records.filter((record) => record[field] !== null), (record) => record[field]),
    ])),
    matches: new Map(),
  };
}

function supportingKey(record, basis) {
  if (basis === "role-name") {
    return record.semantic?.name ? [record.semantic.role, record.semantic.name] : null;
  }
  if (record.semantic || declared(record)) {
    return [record.component, record.semantic?.role, record.semantic?.tag];
  }
  return record.layout ? [record.layout.display] : null;
}

function effectiveParent(side, record, field) {
  let id = record[field];
  // Anonymous unmatched layout intermediaries are for the geometry pass.
  // Declared ancestry is always significant, including boxless boundaries.
  while (field === "parentId" && id !== null && !side.matches.has(id) && layoutOnly(side.byId.get(id))) {
    id = side.byId.get(id).parentId;
  }
  return id;
}

function parentScope(side, record, translate) {
  const parents = parentFields.map((field) => effectiveParent(side, record, field));
  if (parents.some((id) => id !== null && !side.matches.has(id))) return null;
  return translate ? parents.map((id) => id === null ? null : side.matches.get(id).candidateId) : parents;
}

function supportingGroups(side, translate, basis) {
  return group(side.records.filter((record) => !(keyed(record) && side.matches.has(record.id))), (record) => {
    const scope = parentScope(side, record, translate);
    const anchor = supportingKey(record, basis);
    return scope && anchor ? JSON.stringify([scope, anchor]) : null;
  });
}

function matchAlternateKeys(reference, candidate, pair) {
  const proposals = [];
  for (const [field, basis] of [["testId", "test-id"], ["domId", "dom-id"]]) {
    for (const [key, records] of reference.keys[field]) {
      const other = candidate.keys[field].get(key);
      if (records.length !== 1 || other?.length !== 1) continue;
      const [from] = records;
      const [to] = other;
      if (!reference.matches.has(from.id) && !candidate.matches.has(to.id)) proposals.push({ from, to, basis });
    }
  }
  const byReference = group(proposals, ({ from }) => from.id);
  const byCandidate = group(proposals, ({ to }) => to.id);
  for (const { from, to, basis } of proposals) {
    if (reference.matches.has(from.id)) continue;
    if (byReference.get(from.id).some((proposal) => proposal.to !== to) ||
        byCandidate.get(to.id).some((proposal) => proposal.from !== from)) continue;
    if (identityFields.some((field) => from[field] !== null && to[field] !== null && from[field] !== to[field])) continue;
    pair(from, to, basis);
  }
}

function parentFinding(reference, candidate, from, to) {
  let unknown = false;
  for (const field of parentFields) {
    const left = effectiveParent(reference, from, field);
    const right = effectiveParent(candidate, to, field);
    const leftPair = reference.matches.get(left);
    const rightPair = candidate.matches.get(right);
    if ((left !== null && !leftPair) || (right !== null && !rightPair)) {
      unknown = true;
    } else if ((leftPair?.candidateId ?? null) !== right) {
      return "wrong-parent";
    }
  }
  return unknown ? "unresolved-parent" : null;
}

function addOrderInversions(from, to, reference, moved) {
  const ranks = new Map(to.map((id, rank) => [id, rank]));
  const shared = from.map((id) => reference.matches.get(id))
    .filter((pair) => pair && ranks.has(pair.candidateId));
  // Every endpoint of an inversion is moved. Index shifts from extra or
  // missing siblings do not count, and neither does a move to another parent.
  let maximum = -Infinity;
  for (const pair of shared) {
    const rank = ranks.get(pair.candidateId);
    if (rank < maximum) moved.add(pair.referenceId);
    maximum = Math.max(maximum, rank);
  }
  let minimum = Infinity;
  for (const pair of shared.reverse()) {
    const rank = ranks.get(pair.candidateId);
    if (rank > minimum) moved.add(pair.referenceId);
    minimum = Math.min(minimum, rank);
  }
}

function orderedSiblings(side) {
  const layout = new Map();
  const boxedComponents = [];
  const walk = (record, id) => {
    if (!layout.has(id)) layout.set(id, []);
    layout.get(id).push(record);
    if (declared(record)) boxedComponents.push(record);
    const parent = !side.matches.has(record.id) && layoutOnly(record) ? id : record.id;
    for (const child of record.children) walk(side.byId.get(child), parent);
  };
  for (const record of side.records) {
    if (record.layout && record.parentId === null) walk(record, null);
  }
  // Boxless components have projection order but no layout edges. Compare
  // them with each other, since v1 has no common ordering edge for both.
  const boxlessComponents = side.records.filter((record) => record.layout === null && declared(record));
  const componentParent = (record) => record.componentParentId;
  return {
    layout,
    boxed: group(boxedComponents, componentParent),
    boxless: group(boxlessComponents, componentParent),
  };
}

function orderChanges(reference, candidate) {
  const moved = new Set();
  const leftGroups = orderedSiblings(reference);
  const rightGroups = orderedSiblings(candidate);
  for (const [kind, left] of Object.entries(leftGroups)) {
    const right = rightGroups[kind];
    for (const [id, siblings] of left) {
      const pair = reference.matches.get(id);
      if (id !== null && !pair) continue;
      addOrderInversions(siblings.map((record) => record.id),
        (right.get(pair?.candidateId ?? null) ?? []).map((record) => record.id), reference, moved);
    }
  }
  return moved;
}

function unmatched(side, other, translate) {
  const scopeOf = (owner, record, useOtherIds) => {
    const scope = parentScope(owner, record, useOtherIds);
    return scope === null ? null : JSON.stringify(scope);
  };
  const remaining = (scoped) => scoped.records.filter((record) => !scoped.matches.has(record.id));
  const byScope = group(remaining(other), (record) => scopeOf(other, record, !translate));
  return remaining(side).map((record) => {
    const scope = scopeOf(side, record, translate);
    const competingKey = identityFields.some((field) => {
      const key = record[field];
      const sameSide = side.keys[field].get(key) ?? [];
      const otherSide = other.keys[field].get(key) ?? [];
      return sameSide.length > 1 || otherSide.some((item) => !other.matches.has(item.id));
    });
    const anchors = ["role-name", "structure"].flatMap((basis) => {
      const key = supportingKey(record, basis);
      return key ? [[basis, JSON.stringify(key)]] : [];
    });
    const hasIdentity = keyed(record);
    const plausible = (byScope.get(scope) ?? []).some((item) => {
      // Shared structure alone cannot link two distinctly identified controls.
      const bothKeyed = hasIdentity && keyed(item);
      return anchors.some(([basis, key]) => (basis === "role-name" || !bothKeyed) &&
        JSON.stringify(supportingKey(item, basis)) === key);
    });
    const reason = competingKey ? "competing-key"
      : scope === null ? "unresolved-parent"
      : plausible ? "plausible-replacement"
      : layoutOnly(record) ? "layout-only"
      : "presence";
    return { id: record.id, reason };
  });
}

// The input is the private Projection v1 produced by the collector.
// Output uses only side-local IDs and basis labels. Order never supplies identity.
export function matchParityRecords(referenceProjection, candidateProjection) {
  const reference = index(referenceProjection.records);
  const candidate = index(candidateProjection.records);
  const pair = (from, to, basis) => {
    const match = { referenceId: from.id, candidateId: to.id, basis };
    reference.matches.set(from.id, match);
    candidate.matches.set(to.id, match);
  };
  for (const [key, records] of reference.keys.canonicalId) {
    const other = candidate.keys.canonicalId.get(key);
    if (records.length === 1 && other?.length === 1) pair(records[0], other[0], "canonical-id");
  }
  matchAlternateKeys(reference, candidate, pair);
  let previousCount;
  do {
    previousCount = reference.matches.size;
    for (const basis of ["role-name", "structure"]) {
      const fromGroups = supportingGroups(reference, true, basis);
      const toGroups = supportingGroups(candidate, false, basis);
      for (const [key, records] of fromGroups) {
        const other = toGroups.get(key);
        if (key === null || records.length !== 1 || other?.length !== 1) continue;
        const [from] = records;
        const [to] = other;
        if (keyed(from) || keyed(to) || reference.matches.has(from.id) || candidate.matches.has(to.id)) continue;
        pair(from, to, basis);
      }
    }
  } while (reference.matches.size !== previousCount);

  const moved = orderChanges(reference, candidate);
  const pairs = [];
  const observations = [];
  for (const from of reference.records) {
    const match = reference.matches.get(from.id);
    if (!match) continue;
    const to = candidate.byId.get(match.candidateId);
    pairs.push(match);
    const parent = parentFinding(reference, candidate, from, to);
    if (parent) observations.push({ ...match, aspect: parent });
    if (moved.has(from.id)) observations.push({ ...match, aspect: "order" });
    if (from.component !== to.component) observations.push({ ...match, aspect: "component" });
    if (from.variant !== to.variant) observations.push({ ...match, aspect: "variant" });
  }
  return {
    pairs,
    observations,
    unmatched: {
      reference: unmatched(reference, candidate, true),
      candidate: unmatched(candidate, reference, false),
    },
  };
}
