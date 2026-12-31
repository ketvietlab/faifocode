// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { parseArgs } from "node:util";
import { PNG } from "pngjs";
import { sourceDigest } from "./source-digest.mjs";
import { loadTokenizer, summarize } from "./semantic-baseline/accounting.mjs";
import { hierarchyReport } from "./semantic-baseline/hierarchy.mjs";
import { openClient } from "./semantic-baseline/mcp-client.mjs";
import { productionHierarchyReport } from "./semantic-baseline/production-hierarchy.mjs";
import { semanticDynamic, semanticTable } from "./semantic-baseline/semantic-workflows.mjs";
import { coverage, dynamic, table } from "./semantic-baseline/workflows.mjs";
import { SEED, VIEWPORT, startSite } from "../test/fixtures/semantic-baseline/site.mjs";

const appRoot = fileURLToPath(new URL("..", import.meta.url));
const { values } = parseArgs({ options: {
  "chromium-version": { type: "string" },
  engine: { type: "string", default: "playwright" },
  scratch: { type: "string" },
  trials: { type: "string", default: "10" },
  workflow: { type: "string", multiple: true },
  variant: { type: "string", default: "legacy" },
  "tokenizer-prefix": { type: "string" },
} });
const chromiumVersion = values["chromium-version"];
assert.match(chromiumVersion ?? "", /^\d+\.\d+\.\d+\.\d+$/, "--chromium-version must be an exact browser version");
assert.ok(values.scratch, "--scratch must name an existing scratch directory");
const trials = Number(values.trials);
assert.ok(Number.isInteger(trials) && trials > 0);
const tokenizer = loadTokenizer(values["tokenizer-prefix"]);
assert.ok(["legacy", "semantic"].includes(values.variant), "--variant must be legacy or semantic");
const semantic = values.variant === "semantic";
const tableWorkflow = semantic ? semanticTable : table;
const workflows = [
  { name: "table-scoped", inlineImages: true, run: tableWorkflow },
  { name: "table-overflow", inlineImages: true, run: (call, settings) => tableWorkflow(call, settings, { overflow: true }) },
  { name: "app-20-steps", inlineImages: true, run: semantic ? semanticDynamic : dynamic },
  { name: "coverage-images", inlineImages: true, run: coverage },
  { name: "coverage-no-images", inlineImages: false, run: coverage },
];
const countsByKind = (items) => {
  const counts = new Map();
  for (const item of items) counts.set(item, (counts.get(item) ?? 0) + 1);
  return Object.fromEntries([...counts].sort(([left], [right]) => left.localeCompare(right)));
};
const selected = values.workflow ? workflows.filter(({ name }) => values.workflow.includes(name)) : workflows;
for (const name of values.workflow ?? []) assert.ok(selected.some((workflow) => workflow.name === name), `Unknown workflow: ${name}`);

async function nativeFixture(root) {
  const uid = process.getuid?.() ?? "user";
  const captures = path.join(root, `faifocode-browser-native-${uid}`);
  await fs.mkdir(captures, { mode: 0o700 });
  const file = path.join(captures, "fixture.png");
  const image = new PNG({ ...VIEWPORT });
  for (let alpha = 3; alpha < image.data.length; alpha += 4) image.data[alpha] = 255;
  await fs.writeFile(file, PNG.sync.write(image), { mode: 0o600 });
  return file;
}

async function runTrial(client, fixture, settings) {
  const metrics = [];
  const sessions = new Set();
  const call = async (name, args, options) => {
    const { data, imageCount } = await client.call(name, args, metrics, options);
    if (name === "browser_create_session") sessions.add(data.sessionId);
    if (name === "browser_close_session" && data.outcome === "closed") sessions.delete(args.sessionId);
    if (options?.imageCount !== undefined) assert.equal(imageCount, options.imageCount, name);
    return data;
  };
  try {
    await fixture(call, settings);
    assert.equal(sessions.size, 0);
  } finally {
    // An assertion failure can happen while a context is open. Always attempt each dedicated close.
    const errors = [];
    for (const sessionId of sessions) {
      try {
        assert.equal((await call("browser_close_session", { sessionId })).outcome, "closed");
      } catch (error) {
        errors.push(error);
      }
    }
    if (errors.length) {
      throw new AggregateError(errors, `Unable to close sessions: ${[...sessions].join(", ")}`);
    }
  }
  return metrics;
}

async function runWorkflow(workflow, origin, root, nativePng) {
  const local = path.join(root, workflow.name);
  const env = {
    TMPDIR: root, TEMP: root, TMP: root,
    FAIFOCODE_BROWSER_STATE_DIR: path.join(local, "state"),
    FAIFOCODE_BROWSER_ARTIFACTS: path.join(local, "artifacts"),
    FAIFOCODE_BROWSER_ENGINE: values.engine,
    FAIFOCODE_BROWSER_DOWNLOAD: "0",
    FAIFOCODE_BROWSER_WINDOW: "0",
    FAIFOCODE_BROWSER_ALLOWED_ORIGINS: origin,
    FAIFOCODE_BROWSER_MAX_IMAGE_PIXELS: workflow.inlineImages || semantic ? "4000000" : "1",
    PLAYWRIGHT_BROWSERS_PATH: process.env.PLAYWRIGHT_BROWSERS_PATH,
    FAIFOCODE_BROWSER_CACHE: process.env.FAIFOCODE_BROWSER_CACHE,
  };
  const client = await openClient({ appRoot, env, tokenizer });
  try {
    const settings = { origin, chromiumVersion, nativePng, inlineImages: workflow.inlineImages, semantic };
    process.stderr.write(`Warming up ${workflow.name}\n`);
    await runTrial(client, workflow.run, settings);
    const results = [];
    for (let index = 0; index < trials; index++) {
      results.push(await runTrial(client, workflow.run, settings));
    }
    process.stderr.write(`Completed ${trials} trials for ${workflow.name}\n`);
    return { schemas: client.schemas, discovery: client.discoveryWire, results };
  } finally {
    await client.close();
  }
}

const hierarchy = semantic ? productionHierarchyReport(tokenizer) : hierarchyReport(tokenizer);
const root = await fs.mkdtemp(path.join(await fs.realpath(values.scratch), "semantic-baseline-"));
let server;
try {
  server = await startSite();
  const nativePng = await nativeFixture(root);
  let schemas;
  const measuredCalls = [];
  const results = {};
  for (const workflow of selected) {
    const sample = await runWorkflow(workflow, server.origin, root, nativePng);
    if (schemas) assert.deepEqual(sample.schemas, schemas);
    schemas = sample.schemas;
    measuredCalls.push(...sample.results.flat());
    const resetReasons = countsByKind(sample.results.flat().map(({ resetReason }) => resetReason).filter(Boolean));
    results[workflow.name] = { discovery: sample.discovery, resetReasons, ...summarize(sample.results, schemas) };
  }
  const measuredTools = new Set(Object.values(results).flatMap((result) => Object.keys(result.byTool)));
  if (!values.workflow) {
    assert.equal(schemas.length, 20);
    assert.deepEqual([...measuredTools].sort(), schemas.map(({ name }) => name));
  }
  const actionCalls = countsByKind(measuredCalls.flatMap((row) => row.actionTypes));
  const waitCalls = {
    standalone: countsByKind(measuredCalls.filter((row) => row.waitSite === "standalone").map((row) => row.waitType)),
    nested: countsByKind(measuredCalls.filter((row) => row.waitSite === "nested" && row.waitType).map((row) => row.waitType)),
  };
  if (!values.workflow) {
    assert.deepEqual(Object.keys(actionCalls),
      ["check", "click", "fill", "history", "hover", "navigate", "press", "reload", "scroll", "select", "type"]);
    assert.deepEqual(Object.keys(waitCalls.standalone), ["load", "settled", "text", "url"]);
    assert.ok(waitCalls.nested.text > 0);
  }
  const report = {
    environment: {
      os: process.platform, release: os.release(), arch: process.arch, node: process.version,
      engine: values.engine, chromiumVersion, workerSourceDigest: sourceDigest(appRoot),
      viewport: VIEWPORT, scale: 1, theme: "light", locale: "vi-VN", fixtureSeed: SEED,
    },
    variant: values.variant, tokenizer: tokenizer?.info ?? null, schemas, actionCalls, waitCalls, workflows: results, hierarchy,
  };
  process.stdout.write(JSON.stringify(report, null, 2) + "\n");
} finally {
  try {
    await server?.close();
  } finally {
    await fs.rm(root, { recursive: true, force: true });
  }
}
