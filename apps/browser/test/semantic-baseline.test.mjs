// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import test from "node:test";
import { PNG } from "pngjs";
import { measureCall, measureText, summarize, wireBytes } from "../scripts/semantic-baseline/accounting.mjs";
import { decode, ENCODINGS, hierarchyReport, makePatch, paginate, render } from "../scripts/semantic-baseline/hierarchy.mjs";
import { productionHierarchyReport } from "../scripts/semantic-baseline/production-hierarchy.mjs";
import { EDITS, REFERENCE } from "./fixtures/semantic-baseline/hierarchy.mjs";

test("counts UTF-8 inputs, text blocks, structured content and PNGs independently", () => {
  const png = PNG.sync.write(new PNG({ width: 2, height: 3 }));
  const data = png.toString("base64");
  const args = { q: "é🧪" };
  const payload = { value: "é🧪" };
  const content = [
    { type: "text", text: "é" },
    { type: "text", text: '{"value":"é🧪"}' },
    { type: "image", data, mimeType: "image/png" },
    { type: "text", text: "🧪" },
  ];
  const result = { content, structuredContent: payload };
  const inputs = [];
  const counter = { count: (value) => { inputs.push(value); return 1; } };
  const { metrics } = measureCall(args, result, { requestBytes: 2, responseBytes: 3, rpcMs: 6 }, counter);
  assert.deepEqual(inputs, ["é", '{"value":"é🧪"}', "🧪", '{"value":"é🧪"}', '{"q":"é🧪"}']);
  assert.equal(metrics.argumentBytes, 14);
  assert.equal(metrics.textBytes, 24);
  assert.equal(metrics.structuredBytes, 18);
  assert.equal(metrics.textTokens, 3);
  assert.equal(metrics.structuredTokens, 1);
  assert.equal(metrics.imageCount, 1);
  assert.equal(metrics.pngBytes, png.length);
  assert.equal(metrics.base64Bytes, data.length);
  assert.equal(metrics.pixels, 6);
  assert.equal(wireBytes({ x: "é🧪" }), 15);
  assert.deepEqual(measureText(["é", "🧪"], null), { bytes: 6, tokens: null });
  assert.throws(() => measureCall(args, { ...result, structuredContent: {} }, {}, null));
});

test("accounts for structured and plain errors, continuations and schemas once per workflow", () => {
  const plain = { content: [{ type: "text", text: "bad input" }], isError: true };
  const error = { code: "STALE_SNAPSHOT" };
  const structured = { content: [{ type: "text", text: JSON.stringify(error) }], structuredContent: error, isError: true };
  const wire = { requestBytes: 17, responseBytes: 40, rpcMs: 1 };
  const first = measureCall({}, plain, wire, null).metrics;
  const second = measureCall({}, structured, wire, null).metrics;
  assert.equal(first.structuredBytes, 0);
  const totals = summarize([[
    { ...first, name: "browser_observe", recoveries: 1 },
    { ...second, name: "browser_observe", continuations: 1, resets: 1 },
  ]], [{ name: "browser_observe", inputSchemaBytes: 20, inputSchemaTokens: null }]);
  assert.deepEqual(totals.totals.textOnlyBytes, { median: 58, p95: 58 });
  assert.deepEqual(totals.totals.dualBytes, { median: 83, p95: 83 });
  assert.equal(totals.totals.wireBytes.median, 114);
  assert.equal(totals.totals.dualTokens, null);
  assert.equal(totals.totals.errors.median, 2);
  assert.equal(totals.totals.continuations.median, 1);
  assert.equal(totals.totals.recoveries.median, 1);
  assert.equal(totals.totals.resets.median, 1);
});

test("three encodings preserve independently specified edges, escaped labels, IDs and page breaks", () => {
  for (const encoding of ENCODINGS) {
    for (const fixture of REFERENCE) {
      const rows = render(fixture.edges, encoding);
      const pages = paginate(rows, fixture.breaks, encoding);
      assert.equal(pages.length, fixture.breaks.length + 1);
      assert.ok(pages.every(({ text }) => Buffer.byteLength(text) <= 4096));
      const pageStarts = [];
      let offset = 0;
      for (const { lines } of pages) {
        pageStarts.push(rows[offset].id);
        offset += lines.length;
      }
      assert.deepEqual(pageStarts, [fixture.edges[0][1], ...fixture.breaks]);
      assert.deepEqual(decode(pages, encoding).ordered, fixture.edges);
    }
  }
  const indentation = render(REFERENCE[1].edges, "indentation");
  assert.match(indentation.at(-1).line, /^ {64}d32 /);
  const table = REFERENCE[2];
  const pages = paginate(render(table.edges, "indentation"), table.breaks, "indentation");
  assert.equal(table.edges.length, 1252);
  assert.deepEqual(pages[1].context.map((line) => line.trim().split(" ")[0]), ["table", "r1"]);
  assert.deepEqual(pages.at(-1).context.map((line) => line.trim().split(" ")[0]), ["table", "r247"]);
});

test("stripping whitespace breaks indentation and all controls replay the same identity changes", () => {
  const { results } = hierarchyReport(null);
  for (const [encoding, { trees, edits }] of Object.entries(results)) {
    for (const tree of Object.values(trees)) {
      assert.deepEqual(tree.target, { correct: 1, wrong: 0, unresolved: 0 });
      assert.equal(tree.strippedTarget.correct, Number(encoding !== "indentation"));
      assert.deepEqual(Object.values(tree.edges), [0, 0, 0, 0, 0]);
    }
    for (const edit of EDITS) {
      assert.equal(edits[edit.name].reconstructionFailures, 0);
      assert.equal(edits[edit.name].resets, 0);
      assert.equal(edits[edit.name].target.correct, 1);
      assert.equal(edits[edit.name].addedIds, edit.added);
      assert.equal(edits[edit.name].removedIds, edit.removed);
    }
  }
  const position = results["numbered-path"].edits["insert-first-row"];
  const parent = results["explicit-parent"].edits["insert-first-row"];
  assert.equal(parent.rewrittenLines, 5);
  assert.ok(position.rewrittenLines > 1200);
  assert.ok(position.delta.bytes > parent.delta.bytes);
});

test("numbered paths preserve multi-digit roots and their children across pages", () => {
  const edges = Array.from({ length: 10 }, (_, index) => [null, `r${index + 1}`, "row", "", []]);
  edges.push(["r10", "button10", "button", "Edit", []], [null, "r11", "row", "", []]);
  const rows = render(edges, "numbered-path");
  assert.match(rows[9].line, /^10 r10 /);
  assert.match(rows[10].line, /^10\.1 button10 /);
  const pages = paginate(rows, ["r10", "button10"], "numbered-path");
  assert.deepEqual(decode(pages, "numbered-path").ordered, edges);
});

test("moving a row emits placements only for the moved branch", () => {
  const movedIds = ["r247", "k247", "n247", "v247", "b247"];
  for (const encoding of ENCODINGS) {
    const before = render(EDITS[0].edges, encoding);
    const after = render(EDITS[1].edges, encoding);
    const patch = makePatch(before, after);
    assert.deepEqual(patch.place.map(([id]) => id), movedIds, encoding);
  }
  const move = hierarchyReport(null).results["explicit-parent"].edits["move-target-row-to-archive"];
  assert.equal(move.placements, 5);
  assert.equal(move.changedIds, 5);
  assert.equal(move.rewrittenLines, 1);
});

test("production parent links use the control page breaks and preserve order without indentation", () => {
  const { results } = productionHierarchyReport(null);
  for (const [name, tree] of Object.entries(results.production.trees)) {
    assert.equal(tree.continuationCalls, results["explicit-parent"].trees[name].continuationCalls);
    assert.deepEqual(tree.strippedTarget, { correct: 1, wrong: 0, unresolved: 0 });
    assert.ok(Object.values(tree.strippedEdges).every((count) => count === 0));
    assert.ok(tree.indentBytes > 0);
    assert.equal(tree.paged.tokens, null);
  }
  const { edits } = results.production;
  assert.equal(edits["insert-first-row"].retainedIdentityChanges, 0);
  assert.equal(edits["move-target-row-to-archive"].placements, 1);
  assert.equal(edits["move-target-row-to-archive"].rewrittenLines, 1);
  assert.equal(edits["replace-identical-button"].removedIds, 1);
});
