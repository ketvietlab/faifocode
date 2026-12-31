// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import test from "node:test";
import { parityPage } from "../src/parity-report.mjs";

test("parity report budgets count escaped and multibyte UTF-8 including the envelope and cursor", () => {
  const header = { version: 1, evidence: { reference: { snapshotId: 'ref-"\\' }, candidate: { snapshotId: "snapshot-火" } } };
  const records = Array.from({ length: 6 }, (_, id) => ({ id, value: 'Ứng dụng 🔥 "\\\n'.repeat(20) }));
  const report = { header, records };
  const cursorAt = (index) => `report.${String(index).padStart(8, "0")}.signature`;
  const exactFirst = Buffer.byteLength(JSON.stringify({ ...header, records: records.slice(0, 1), nextCursor: cursorAt(1) }));
  assert.throws(() => parityPage(report, 0, exactFirst - 1, cursorAt), { code: "PARITY_BUDGET_TOO_SMALL" });
  assert.equal(parityPage(report, 0, exactFirst, cursorAt).nextCursor, cursorAt(1));

  let offset = 0;
  const collected = [];
  for (let number = 0; number < records.length; number++) {
    const page = parityPage(report, offset, 1024, cursorAt);
    assert.ok(Buffer.byteLength(JSON.stringify(page)) <= 1024);
    collected.push(...page.records);
    if (page.nextCursor === null) break;
    offset = Number(page.nextCursor.split(".")[1]);
    assert.equal(offset, collected.length);
  }
  assert.deepEqual(collected, records);
  const last = { ...header, records: records.slice(-1), nextCursor: null };
  assert.deepEqual(parityPage(report, records.length - 1, Buffer.byteLength(JSON.stringify(last)), cursorAt), last);
  const short = { ...header, records: [{ id: 1 }, { id: 2 }], nextCursor: null };
  assert.deepEqual(parityPage({ header, records: short.records }, 0, Buffer.byteLength(JSON.stringify(short)), cursorAt), short);
});
