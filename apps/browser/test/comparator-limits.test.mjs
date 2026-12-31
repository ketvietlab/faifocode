import assert from "node:assert/strict";
import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { PNG } from "pngjs";
import zlib from "node:zlib";
import { compareRaster } from "../src/comparator.mjs";
import { comparisonReport } from "../src/comparison-report.mjs";

test("bounded comparison reports preserve totals even when policy and artifact paths do not fit", () => {
  const report = {
    status: "failed",
    policy: { ignoredRegions: Array.from({ length: 64 }, () => ({ x: 1, y: 1, width: 1, height: 1 })) },
    summary: { errors: 2, warnings: 1, byKind: { text: 2, "extra-element": 1 } },
    findingsTotal: 3,
    findingsTruncated: false,
    matchedCount: 2,
    findings: [{ actual: '🔥"\n'.repeat(300) }, { actual: "second" }, { actual: "third" }],
    matching: [{ referenceNode: "ref-1", candidateNode: "ref-2" }, { referenceNode: "ref-3", candidateNode: "ref-4" }],
    raster: { diffId: "diff-1", diffPath: "/".repeat(1000), mismatchRatio: 0.5 },
  };
  const maxBytes = 1024;
  const bounded = comparisonReport(report, { detail: "full", maxBytes });
  assert.ok(Buffer.byteLength(JSON.stringify(bounded)) <= maxBytes);
  assert.deepEqual(bounded.summary, report.summary);
  assert.equal(bounded.findingsTotal, 3);
  assert.equal(bounded.matchedCount, 2);
  assert.equal(bounded.policyTruncated, true);
  assert.equal(bounded.raster.diffPathTruncated, true);
  assert.equal(bounded.raster.diffId, "diff-1");
  assert.deepEqual(bounded.findings, []);
  assert.equal(bounded.findingsTruncated, true);
  assert.deepEqual(bounded.matching, report.matching);
  assert.equal(bounded.matchingTruncated, false);
  assert.equal(comparisonReport(report, {}), report);
  assert.equal(report.findingsTruncated, false);
  assert.ok(report.raster.diffPath);
});

// A valid PNG signature and IHDR chunk claiming the given size, with no image data:
// enough for the header check, which must refuse it before pngjs allocates anything.
function headerOnlyPng(width, height) {
  const bytes = Buffer.alloc(33);
  Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]).copy(bytes, 0);
  bytes.writeUInt32BE(13, 8);
  bytes.write("IHDR", 12, "latin1");
  bytes.writeUInt32BE(width, 16);
  bytes.writeUInt32BE(height, 20);
  bytes[24] = 8;
  bytes[25] = 6;
  return bytes;
}

// A CRC-valid PNG from explicit chunks, so pngjs would accept what the guard must refuse.
function chunk(type, data) {
  const head = Buffer.alloc(8);
  head.writeUInt32BE(data.length, 0);
  head.write(type, 4, "latin1");
  const crc = Buffer.alloc(4);
  crc.writeUInt32BE(zlib.crc32(Buffer.concat([head.subarray(4), data])), 0);
  return Buffer.concat([head, data, crc]);
}
function ihdr(width, height, interlace = 0) {
  const data = Buffer.alloc(13);
  data.writeUInt32BE(width, 0);
  data.writeUInt32BE(height, 4);
  data[8] = 8; // bit depth
  data[9] = 6; // RGBA
  data[12] = interlace;
  return chunk("IHDR", data);
}
const pngOf = (...chunks) =>
  Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]), ...chunks]);
const idat = (width, height) =>
  chunk("IDAT", zlib.deflateSync(Buffer.alloc((width * 4 + 1) * height)));

test("raster comparison refuses oversized or non-PNG input before decoding", async (t) => {
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-raster-limits-"));
  t.after(() => fs.rm(dir, { recursive: true, force: true }));
  const small = new PNG({ width: 4, height: 4 });
  const reference = path.join(dir, "reference.png");
  await fs.writeFile(reference, PNG.sync.write(small));
  const capture = (file) => ({ path: file, environment: { deviceScaleFactor: 1 } });
  const compareWith = async (bytes) => {
    const candidate = path.join(dir, `candidate-${Math.random()}.png`);
    await fs.writeFile(candidate, bytes);
    return compareRaster(capture(reference), capture(candidate), path.join(dir, "diff.png"), {});
  };

  await assert.rejects(compareWith(headerOnlyPng(40_000, 40_000)), (error) => {
    assert.equal(error.code, "RASTER_TOO_LARGE");
    assert.deepEqual(error.data, { width: 40_000, height: 40_000 });
    return true;
  });
  await assert.rejects(compareWith(headerOnlyPng(12_289, 12_288)), { code: "RASTER_TOO_LARGE" });
  await assert.rejects(compareWith(Buffer.from("not a png at all, just text")), { code: "INVALID_RASTER" });
  // pngjs adopts a later IHDR's size: the first one must be the only one.
  await assert.rejects(
    compareWith(pngOf(ihdr(1, 1), ihdr(2, 2), idat(2, 2), chunk("IEND", Buffer.alloc(0)))),
    { code: "INVALID_RASTER", message: "Candidate raster has more than one IHDR" },
  );
  // pngjs inflates interlaced data without an output limit.
  await assert.rejects(
    compareWith(pngOf(ihdr(1, 1, 1), idat(1, 1), chunk("IEND", Buffer.alloc(0)))),
    { code: "INVALID_RASTER", message: "Candidate raster is interlaced" },
  );
  await assert.rejects(compareWith(pngOf(chunk("tEXt", Buffer.from("a")), ihdr(1, 1))), {
    code: "INVALID_RASTER",
    message: "Candidate raster does not start with IHDR",
  });
  await assert.rejects(compareWith(pngOf(ihdr(1, 1)).subarray(0, 20)), { code: "INVALID_RASTER" });
  // A well-formed non-interlaced image of the same size still compares.
  const crafted = await compareWith(pngOf(ihdr(4, 4), idat(4, 4), chunk("IEND", Buffer.alloc(0))));
  assert.equal(crafted.mismatchRatio, 0);
  const same = await compareWith(PNG.sync.write(small));
  assert.equal(same.mismatchRatio, 0);
});
