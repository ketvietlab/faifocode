// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";
import { rollup } from "../scripts/semantic-baseline/accounting.mjs";
import { openClient } from "../scripts/semantic-baseline/mcp-client.mjs";
import { MATRIX } from "./fixtures/design-parity/expected.mjs";
import { cellUrl, contract, pair, readReport, sessionOptions } from "./fixtures/design-parity/replay.mjs";
import { startParityFixture } from "./fixtures/design-parity/site.mjs";

const appRoot = fileURLToPath(new URL("../", import.meta.url));
const modes = ["summary", "full", "parity"];
const trials = 10;
const suites = { desktop: MATRIX[0], mobile: MATRIX[4] };
const cases = ["gap", "overflow"];
const distribution = (values) => {
  const sorted = values.toSorted((left, right) => left - right);
  const middle = sorted.length / 2;
  return { median: (sorted[middle - 1] + sorted[middle]) / 2, p95: sorted[Math.ceil(sorted.length * 0.95) - 1] };
};

test("measure ten paired desktop and mobile suites over MCP", { skip: process.env.FAIFOCODE_PARITY_BENCHMARK !== "1" },
  async (t) => {
    const artifacts = await fs.mkdtemp(path.join(os.tmpdir(), "parity-benchmark-"));
    const fixture = await startParityFixture();
    t.after(async () => {
      try { await fixture.close(); } finally { await fs.rm(artifacts, { recursive: true, force: true }); }
    });
    const client = await openClient({ appRoot, tokenizer: null, env: { ...process.env,
      FAIFOCODE_BROWSER_ALLOWED_ORIGINS: fixture.origin, FAIFOCODE_BROWSER_ARTIFACTS: artifacts,
      FAIFOCODE_BROWSER_STATE_DIR: path.join(artifacts, "state"), FAIFOCODE_BROWSER_ENGINE: "playwright",
      FAIFOCODE_BROWSER_DOWNLOAD: "0", FAIFOCODE_BROWSER_WINDOW: "0" } });
    t.after(() => client.close());
    const call = async (name, args = {}, metrics = []) => (await client.call(name, args, metrics)).data;
    assert.equal((await call("browser_capabilities")).designParity.version, 1);

    async function runSuite(base, mode) {
      const { sessionId, environment } = await call("browser_create_session", sessionOptions(base, fixture.origin));
      const metrics = [];
      const comparison = [];
      const files = [];
      let findings = 0;
      try {
        for (const name of cases) {
          const cell = { ...base, fixture: name };
          const pages = [];
          for (const side of ["reference", "candidate"]) {
            const { pageId } = await call("browser_open", { sessionId, url: cellUrl(fixture.origin, cell, side) });
            const address = { sessionId, pageId };
            assert.equal((await call("browser_wait", { ...address, condition: { type: "settled" } })).outcome,
              "satisfied");
            pages.push(address);
          }
          const observe = async (address) => {
            const options = mode === "parity" ? { parity: true } : { detail: mode };
            const read = await call("browser_observe", { ...address, includeScreenshot: true, ...options }, metrics);
            assert.deepEqual(read.environment, environment);
            files.push(read.capturePath);
            return pair(read);
          };
          const reference = await observe(pages[0]);
          const candidate = await observe(pages[1]);
          const compare = async (args) => call("visual_compare", args, comparison);
          const evidence = { reference, candidate, image: false };
          const shouldFail = name === "gap" || base.viewport.width < 480;
          if (mode === "parity") {
            const report = await readReport(compare, { ...evidence, parity: contract(cell), maxBytes: 2048 });
            assert.equal(report.header.disposition, shouldFail ? "mismatch" : "match");
            findings += report.records.filter(({ kind }) => kind === "raw-finding").length;
          } else {
            const report = await compare({ ...evidence, detail: mode });
            assert.equal(report.status, shouldFail ? "failed" : "passed");
            findings += report.findingsTotal;
            files.push(report.raster.diffPath);
          }
          for (const page of pages) assert.equal((await call("browser_close_page", page)).outcome, "closed");
        }
      } finally {
        assert.equal((await call("browser_close_session", { sessionId })).outcome, "closed", `Session ${sessionId}`);
        for (const file of files) await assert.rejects(fs.access(file), { code: "ENOENT" });
      }
      const { responseBytes, textBytes, structuredBytes, pngBytes, rpcMs } = rollup([...metrics, ...comparison]);
      return { responseBytes, textBytes, structuredBytes, pngBytes, rpcMs, findings,
        comparePages: comparison.length, compareBytes: rollup(comparison).structuredBytes };
    }

    // Warm the browser outside the samples, then rotate the order to reduce warm-cache bias.
    await runSuite(suites.desktop, "parity");
    for (const [suite, environment] of Object.entries(suites)) {
      const samples = Object.fromEntries(modes.map((mode) => [mode, []]));
      for (let trial = 0; trial < trials; trial++) {
        for (let offset = 0; offset < modes.length; offset++) {
          const mode = modes[(trial + offset) % modes.length];
          samples[mode].push(await runSuite(environment, mode));
        }
      }
      const results = Object.fromEntries(modes.map((mode) => [mode, Object.fromEntries(
        Object.keys(samples[mode][0]).map((field) => [field, distribution(samples[mode].map((sample) => sample[field]))]),
      )]));
      const addedMs = Object.fromEntries(["summary", "full"].map((mode) => [mode,
        distribution(samples.parity.map((sample, index) => sample.rpcMs - samples[mode][index].rpcMs))]));
      t.diagnostic(JSON.stringify({ suite, trials, cases, results, addedMs }));
    }
  });
