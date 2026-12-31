// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { EDITS, REFERENCE } from "../../test/fixtures/semantic-baseline/hierarchy.mjs";
import { measureText, utf8 } from "./accounting.mjs";

export const ENCODINGS = ["indentation", "numbered-path", "explicit-parent"];
export const PAGE_BYTES = 4096;
const idPattern = "[a-zA-Z0-9]+";
const indentLine = new RegExp(`^( *)(${idPattern}) (.+)$`, "u");
const pathLine = new RegExp(`^(\\d+(?:\\.\\d+)*) (${idPattern}) (.+)$`, "u");
const parentLine = new RegExp(`^(${idPattern})<(${idPattern}|-) (.+)$`, "u");

export function render(edges, encoding, write = JSON.stringify) {
  const nodes = new Map();
  const childCount = new Map();
  for (const [parent, id, ...description] of edges) {
    const ancestor = nodes.get(parent);
    assert.ok(parent === null || ancestor, `Parent must precede ${id}`);
    const depth = ancestor ? ancestor.depth + 1 : 0;
    const ordinal = (childCount.get(parent) ?? 0) + 1;
    childCount.set(parent, ordinal);
    const path = ancestor ? `${ancestor.path}.${ordinal}` : String(ordinal);
    const metadata = write(description);
    const prefix = {
      indentation: `${"  ".repeat(depth)}${id}`,
      "numbered-path": `${path} ${id}`,
      "explicit-parent": `${id}<${parent ?? "-"}`,
    }[encoding];
    nodes.set(id, { id, parent, depth, path, line: `${prefix} ${metadata}` });
  }
  return [...nodes.values()];
}

export function paginate(rows, breaks, encoding) {
  const indices = new Map(rows.map(({ id }, index) => [id, index]));
  assert.equal(new Set(breaks).size, breaks.length);
  const starts = [0, ...breaks.map((id) => indices.get(id))];
  assert.ok(starts.every((index, offset) => Number.isInteger(index) && (offset === 0 || index > starts[offset - 1])));
  return starts.map((start, pageIndex) => {
    const end = starts[pageIndex + 1] ?? rows.length;
    const lines = rows.slice(start, end).map((row) => row.line);
    const context = [];
    if (encoding === "indentation") {
      let parent = rows[start].parent;
      while (parent !== null) {
        const ancestor = rows[indices.get(parent)];
        context.unshift(ancestor.line);
        parent = ancestor.parent;
      }
    }
    const text = [...context, ...lines].join("\n") + "\n";
    assert.ok(utf8(text) <= PAGE_BYTES, `Page ${pageIndex + 1} exceeds the common byte ceiling`);
    return { context, lines, text };
  });
}

export function decode(pages, encoding, { strip = false, parse = JSON.parse } = {}) {
  const nodes = new Map();
  const paths = new Map();
  const ordered = [];
  let duplicates = 0;
  for (const page of pages) {
    const ancestors = [];
    function read(source) {
      const line = strip ? source.trimStart() : source;
      if (encoding === "indentation") {
        const [, padding, id, payload] = indentLine.exec(line);
        const depth = padding.length / 2;
        const parent = depth === 0 ? null : ancestors[depth - 1];
        ancestors[depth] = id;
        ancestors.length = depth + 1;
        return [parent, id, ...parse(payload)];
      }
      if (encoding === "numbered-path") {
        const [, path, id, payload] = pathLine.exec(line);
        const dot = path.lastIndexOf(".");
        const parentPath = dot === -1 ? "" : path.slice(0, dot);
        paths.set(path, id);
        return [parentPath ? paths.get(parentPath) : null, id, ...parse(payload)];
      }
      const [, id, parent, payload] = parentLine.exec(line);
      return [parent === "-" ? null : parent, id, ...parse(payload)];
    }
    for (const line of page.context) read(line);
    for (const line of page.lines) {
      const row = read(line);
      if (nodes.has(row[1])) {
        duplicates++;
        continue;
      }
      nodes.set(row[1], row);
      ordered.push(row);
    }
  }
  return { nodes, ordered, duplicates };
}

export function compareEdges(decoded, expected) {
  const expectedIds = new Set(expected.map((edge) => edge[1]));
  const missing = expected.filter((edge) => !decoded.nodes.has(edge[1])).length;
  const unexpected = decoded.ordered.filter((edge) => !expectedIds.has(edge[1])).length;
  const incorrect = expected.filter((edge) => decoded.nodes.has(edge[1])
    && JSON.stringify(edge) !== JSON.stringify(decoded.nodes.get(edge[1]))).length;
  const expectedCommon = expected.filter((edge) => decoded.nodes.has(edge[1])).map((edge) => edge[1]);
  const actualCommon = decoded.ordered.filter((edge) => expectedIds.has(edge[1])).map((edge) => edge[1]);
  const outOfOrder = expectedCommon.filter((id, index) => actualCommon[index] !== id).length;
  return { missing, unexpected, incorrect, duplicates: decoded.duplicates, outOfOrder };
}

export function select(decoded, target) {
  const matches = decoded.ordered.filter(([parent, , role, name]) =>
    parent === target.parent && role === target.role && name === target.name);
  return {
    correct: Number(matches.length === 1 && matches[0][1] === target.id),
    wrong: Number(matches.length === 1 && matches[0][1] !== target.id),
    unresolved: Number(matches.length !== 1),
  };
}

// IDs are unique, so the longest common subsequence is the longest increasing
// sequence of prior positions in the new order. Keep the lowest tail position
// for each length and link its predecessors to recover the IDs to leave in place.
function retainedOrder(prior, next) {
  const tails = [];
  for (const { id } of next) {
    const position = prior.get(id)?.position;
    if (position === undefined) continue;
    let start = 0;
    let end = tails.length;
    while (start < end) {
      const middle = Math.floor((start + end) / 2);
      if (tails[middle].position < position) start = middle + 1;
      else end = middle;
    }
    tails[start] = { id, position, predecessor: tails[start - 1] };
  }
  const retained = new Set();
  for (let tail = tails.at(-1); tail; tail = tail.predecessor) retained.add(tail.id);
  return retained;
}

// The same ordered patch format is used for each encoding. Place new or moved
// IDs after their final predecessor and upsert any changed rendered lines.
export function makePatch(previous, next) {
  const prior = new Map(previous.map(({ id, line }, position) => [id, { line, position }]));
  const after = new Set(next.map(({ id }) => id));
  const drop = previous.filter(({ id }) => !after.has(id)).map(({ id }) => id);
  const retained = retainedOrder(prior, next);
  const place = [];
  const write = [];
  next.forEach(({ id, line }, index) => {
    if (!retained.has(id)) place.push([id, next[index - 1]?.id ?? null]);
    if (prior.get(id)?.line !== line) write.push([id, line]);
  });
  return { drop, place, write };
}

export function applyPatch(previous, { drop, place, write }) {
  const removed = new Set(drop);
  const kept = previous.filter(({ id }) => !removed.has(id));
  const lines = new Map(kept.map(({ id, line }) => [id, line]));
  const order = kept.map(({ id }) => id);
  for (const [id, after] of place) {
    const oldIndex = order.indexOf(id);
    if (oldIndex !== -1) order.splice(oldIndex, 1);
    const predecessor = after === null ? -1 : order.indexOf(after);
    assert.ok(after === null || predecessor !== -1);
    order.splice(predecessor + 1, 0, id);
  }
  for (const [id, line] of write) lines.set(id, line);
  assert.equal(lines.size, order.length);
  return order.map((id) => {
    assert.ok(lines.has(id));
    return { id, line: lines.get(id) };
  });
}

export function hierarchyReport(tokenizer, { reference = REFERENCE, editCases = EDITS, editBase, write, parse } = {}) {
  const results = {};
  for (const encoding of ENCODINGS) {
    const trees = {};
    for (const { name, edges, breaks, target } of reference) {
      const rows = render(edges, encoding, write);
      const pages = paginate(rows, breaks, encoding);
      const decoded = decode(pages, encoding, { parse });
      const stripped = decode(pages, encoding, { parse, strip: true });
      trees[name] = {
        unpaged: measureText([rows.map((row) => row.line).join("\n") + "\n"], tokenizer),
        paged: measureText(pages.map((page) => page.text), tokenizer),
        continuationCalls: pages.length - 1,
        repeatedAncestorLines: pages.reduce((count, page) => count + page.context.length, 0),
        edges: compareEdges(decoded, edges), target: select(decoded, target),
        strippedEdges: compareEdges(stripped, edges), strippedTarget: select(stripped, target),
      };
    }
    const table = reference.find(({ name }) => name === "table-250");
    let previous = render(editBase ?? table.edges, encoding, write).map(({ id, line }) => ({ id, line }));
    const edits = {};
    for (const edit of editCases) {
      const next = render(edit.edges, encoding, write).map(({ id, line }) => ({ id, line }));
      const patch = makePatch(previous, next);
      const replayed = applyPatch(previous, patch);
      const replayedTree = decode([{ context: [], lines: replayed.map((row) => row.line) }], encoding, { parse });
      const edges = compareEdges(replayedTree, edit.edges);
      const selection = select(replayedTree, { ...table.target, id: edit.id });
      const failure = Number(Object.values(edges).some(Boolean) || selection.correct !== 1);
      const priorIds = new Set(previous.map(({ id }) => id));
      const added = patch.write.filter(([id]) => !priorIds.has(id)).length;
      assert.equal(added, edit.added);
      assert.equal(patch.drop.length, edit.removed);
      assert.equal(replayedTree.nodes.get(table.target.parent)[0], edit.parent);
      edits[edit.name] = {
        addedIds: added, removedIds: patch.drop.length,
        retainedIdentityChanges: 0,
        changedIds: new Set([...patch.drop, ...patch.place.map(([id]) => id), ...patch.write.map(([id]) => id)]).size,
        rewrittenLines: patch.write.length, placements: patch.place.length,
        delta: measureText([JSON.stringify(patch)], tokenizer),
        reconstructionFailures: failure, resets: failure, edges, target: selection,
      };
      previous = replayed;
    }
    results[encoding] = { trees, edits };
  }
  return { pageByteCeiling: PAGE_BYTES, results };
}
