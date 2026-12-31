// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { baselineNodes, diffSemanticTrees, replaySemanticDelta } from "../../src/semantic-delta.mjs";
import { line, renderSemanticView } from "../../src/semantic-render.mjs";
import { EDITS, REFERENCE } from "../../test/fixtures/semantic-baseline/hierarchy.mjs";
import { measureText } from "./accounting.mjs";
import { compareEdges, hierarchyReport, PAGE_BYTES, select } from "./hierarchy.mjs";
import { readTree } from "./semantic-workflows.mjs";

const snapshotId = "snapshot-7";

function numericFixtures() {
  const ids = new Map();
  for (const { edges } of [...REFERENCE, ...EDITS]) {
    for (const [, id] of edges) if (!ids.has(id)) ids.set(id, String(ids.size + 1));
  }
  const remap = (id) => id === null ? null : ids.get(id);
  const remapEdges = (edges, breaks = []) => {
    const starts = new Set(breaks);
    let position = 0;
    return edges.map(([parent, id, role, name, states, ref]) => {
      if (starts.has(id)) position = 0;
      position++;
      const assigned = breaks.length ? `${snapshotId}:n${position}` : ref;
      return [remap(parent), remap(id), role, name, states, ...(ref ? [assigned] : [])];
    });
  };
  const reference = REFERENCE.map(({ name, edges, breaks, target }) => ({
    name, edges: remapEdges(edges, breaks), breaks: breaks.map(remap),
    target: { ...target, id: remap(target.id), parent: remap(target.parent) },
  }));
  const editCases = EDITS.map((edit) => ({
    ...edit, id: remap(edit.id), parent: remap(edit.parent), edges: remapEdges(edit.edges),
  }));
  const editBase = remapEdges(REFERENCE.find(({ name }) => name === "table-250").edges);
  return { reference, editCases, editBase };
}

const node = ([parentId, id, role, name, states, ref]) => ({
  parentId, id, role, name, label: "", states, actionable: Boolean(ref), ref,
});
const description = ({ role, name, states, ref }) => [role, name ?? "", states ?? [], ...(ref ? [ref] : [])];
const edge = (entry) => [entry.parentId, entry.id, ...description(entry)];
const write = ([role, name, states, ref]) =>
  line(node([null, "1", role, name, states, ref]), { ref }).text.slice(2);
const parse = (body) => description(readTree(`1 ${body}`)[0]);

function productPages(nodes, breaks, indent) {
  const indices = new Map(nodes.map(({ id }, index) => [id, index]));
  const starts = [0, ...breaks.map((id) => indices.get(id))];
  return starts.map((offset, index) => {
    const end = starts[index + 1] ?? nodes.length;
    const { view, nextOffset } = renderSemanticView(nodes, {
      version: "view-1", snapshotId, mode: "tree", depth: 32, indent,
      offset, maxNodes: end - offset, maxBytes: PAGE_BYTES,
    });
    assert.equal(nextOffset, end, "Production view must fit the common page breaks");
    assert.equal(Boolean(view.nextCursor), end < nodes.length);
    assert.ok(Buffer.byteLength(JSON.stringify(view)) <= PAGE_BYTES);
    return view;
  });
}

function decodePages(pages, strip) {
  const ordered = [];
  const nodes = new Map();
  let duplicates = 0;
  for (const { context, text } of pages) {
    const entries = readTree(strip ? text.split("\n").map((row) => row.trimStart()).join("\n") : text,
      { strip: false });
    const ancestors = [];
    for (let id = entries[0].parentId; id !== null;) {
      const entry = nodes.get(id);
      assert.ok(entry, "An ancestor must precede its subtree");
      ancestors.unshift(entry);
      id = entry[0];
    }
    assert.deepEqual(readTree(context).map(({ id, parentId, role }) => [parentId, id, role]),
      ancestors.map((entry) => entry.slice(0, 3)));
    for (const entry of entries.map(edge)) {
      if (nodes.has(entry[1])) duplicates++;
      else {
        nodes.set(entry[1], entry);
        ordered.push(entry);
      }
    }
  }
  return { nodes, ordered, duplicates };
}

const pageText = ({ context, text }) => [context, text].filter(Boolean).join("\n") + "\n";

function productTree({ edges, breaks, target }, tokenizer) {
  const nodes = edges.map(node);
  const pages = productPages(nodes, breaks, false);
  const decoded = decodePages(pages, false);
  const stripped = decodePages(pages, true);
  const paged = measureText(pages.map(pageText), tokenizer);
  const indented = measureText(productPages(nodes, breaks, true).map(pageText), tokenizer);
  const unpaged = measureText([nodes.map((entry) => line(entry, { ref: entry.ref }).text).join("\n") + "\n"], tokenizer);
  const result = {
    unpaged, paged, indented, indentBytes: indented.bytes - paged.bytes,
    continuationCalls: pages.length - 1,
    repeatedAncestorLines: pages.reduce((count, { context }) => count + (context?.split("\n").length ?? 0), 0),
    edges: compareEdges(decoded, edges), strippedEdges: compareEdges(stripped, edges),
    target: select(decoded, target), strippedTarget: select(stripped, target),
  };
  assert.ok(Object.values(result.edges).every((count) => count === 0));
  assert.deepEqual(result.edges, result.strippedEdges);
  assert.deepEqual(result.target, { correct: 1, wrong: 0, unresolved: 0 });
  assert.deepEqual(result.target, result.strippedTarget);
  return result;
}

const renderedLines = (edges) => new Map(edges.map(node).map((entry) => [entry.id, line(entry, { ref: entry.ref }).text]));

function productEdits(table, editBase, editCases, tokenizer) {
  let before = baselineNodes(editBase.map(node));
  let previousLines = renderedLines(editBase);
  return Object.fromEntries(editCases.map((edit) => {
    const after = baselineNodes(edit.edges.map(node));
    const patch = diffSemanticTrees(before, after);
    assert.ok(patch);
    const replayed = replaySemanticDelta(before, patch);
    const reconstructionFailures = Number(JSON.stringify(replayed) !== JSON.stringify(after));
    const matches = replayed.filter(({ parentId, role, name }) =>
      parentId === table.target.parent && role === table.target.role && name === table.target.name);
    const selected = { correct: Number(matches.length === 1 && matches[0].id === edit.id),
      wrong: Number(matches.length === 1 && matches[0].id !== edit.id), unresolved: Number(matches.length !== 1) };
    assert.equal(reconstructionFailures, 0);
    assert.equal(selected.correct, 1);
    assert.equal(patch.insert.length, edit.added);
    assert.equal(patch.remove.length, edit.removed);
    const touched = new Set([...patch.remove, ...[...patch.insert, ...patch.move, ...patch.update].map(({ id }) => id)]);
    const nextLines = renderedLines(edit.edges);
    const result = {
      addedIds: patch.insert.length, removedIds: patch.remove.length, retainedIdentityChanges: 0,
      changedIds: touched.size,
      rewrittenLines: [...nextLines].filter(([id, rendered]) => previousLines.get(id) !== rendered).length,
      placements: patch.insert.length + patch.move.length,
      delta: measureText([JSON.stringify(patch)], tokenizer), reconstructionFailures, resets: 0,
      target: selected,
    };
    before = after;
    previousLines = nextLines;
    return [edit.name, result];
  }));
}

export function productionHierarchyReport(tokenizer) {
  const { reference, editCases, editBase } = numericFixtures();
  const controls = hierarchyReport(tokenizer, { reference, editCases, editBase, write, parse });
  const trees = Object.fromEntries(reference.map((fixture) => [fixture.name, productTree(fixture, tokenizer)]));
  const table = reference.find(({ name }) => name === "table-250");
  const edits = productEdits(table, editBase, editCases, tokenizer);
  return { ...controls, results: { ...controls.results, production: { trees, edits } } };
}
