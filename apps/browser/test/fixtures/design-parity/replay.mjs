// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { fixturePath } from "./site.mjs";

export const pair = ({ snapshotId, captureId }) => ({ snapshotId, captureId });

export function cellKey(cell, environment = cell) {
  const { screen, fixture, referenceRevision, candidateRevision, state } = cell;
  const { viewport: { width, height }, theme, locale, deviceScaleFactor, reducedMotion } = environment;
  return [screen, fixture, referenceRevision, candidateRevision, state, `${width}x${height}`,
    theme, locale, deviceScaleFactor, reducedMotion].join("/");
}

export function sessionOptions(cell, origin) {
  const { viewport, theme, locale, deviceScaleFactor, reducedMotion } = cell;
  return { viewport, theme, locale, deviceScaleFactor, reducedMotion, allowedOrigins: [origin] };
}

export function cellUrl(origin, cell, side) {
  return origin + fixturePath(cell.fixture, side, cell.state);
}

export function contract({ screen, referenceRevision, candidateRevision, state }, rules) {
  return { version: 1, screen, referenceRevision, candidateRevision, state, ...(rules && { rules }) };
}

export async function readReport(compare, request) {
  let page = await compare(request);
  let header;
  const records = [];
  const seen = new Set();
  for (;;) {
    assert.ok(Buffer.byteLength(JSON.stringify(page)) <= request.maxBytes);
    const { records: part, nextCursor, ...current } = page;
    header ??= current;
    assert.deepEqual(current, header);
    records.push(...part);
    if (nextCursor === null) return { header, records, pages: seen.size + 1 };
    assert.ok(part.length && !seen.has(nextCursor), "Report continuation must advance");
    seen.add(nextCursor);
    page = await compare({ ...request, parity: { ...request.parity, cursor: nextCursor } });
  }
}

const priority = ["mismatch", "unverified", "uncertain", "rule-difference", "extension", "expected", "match"];

export function reconcile(manifest, results) {
  const required = new Map(manifest.map((cell) => [cell.key, cell]));
  assert.equal(required.size, manifest.length, "Duplicate manifest cell");
  const observed = new Map();
  for (const result of results) {
    const cell = required.get(result.key);
    assert.ok(cell?.capture && !observed.has(result.key), "Unexpected or duplicate result key");
    assert.equal(cellKey(cell, result.environment), result.key, "Mismatched cell environment");
    assert.deepEqual(result.environment, result.candidateEnvironment, "Mismatched pair environment");
    assert.ok(priority.includes(result.disposition), "Unknown disposition");
    observed.set(result.key, result);
  }
  const cells = manifest.map(({ key }) => observed.get(key) ?? { key, skipped: true, disposition: "unverified" });
  return { cells, disposition: priority.find((disposition) => cells.some((cell) => cell.disposition === disposition)) };
}
