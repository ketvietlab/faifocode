// ADR 0015 step 3 for Copilot CLI, which publishes no protocol schema: every version the
// compatibility manifest names has a record of what the real CLI offered offline
// (offline-contract.py), and FaifoEngine launches it with nothing that record lacks.
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, "../../..");
const read = (file) => fs.readFileSync(file, "utf8");
const manifest = JSON.parse(
  read(path.join(root, "apps/daemon/src/providers/compat/provider-compatibility.json")),
);
const policy = manifest.providers.copilot;
const named = [...new Set([policy.minimum, ...policy.tested])];
const record = (version) => JSON.parse(read(path.join(here, "versions", `${version}.json`)));

test("the minimum and every tested Copilot version have an offline record", () => {
  assert.ok(policy.tested.length > 0);
  for (const version of named) {
    const entry = record(version);
    assert.equal(entry.provider, "copilot");
    assert.equal(entry.version, version);
  }
});

test("each recorded version speaks what FaifoEngine needs", () => {
  for (const version of named) {
    const entry = record(version);
    assert.deepEqual(entry.initialize, { protocolVersion: 1, loadSession: true, image: true }, version);
    assert.equal(entry.session_created, true, version);
    assert.equal(entry.launch_mcp_tools_listed, true, version);
    assert.equal(entry.model_endpoint_requests, 0, version);
  }
});

test("every argument FaifoEngine launches Copilot with is known to each recorded version", () => {
  const source = read(path.join(root, "apps/daemon/src/providers/CopilotCli.cpp"));
  const passed = new Set([...source.matchAll(/"(--[a-z][a-z-]+)"/g)].map(([, flag]) => flag));
  assert.ok(passed.has("--acp"));
  for (const version of named) {
    const entry = record(version);
    const known = new Set([...entry.help_flags, ...entry.launch_arguments]);
    assert.deepEqual([...passed].filter((flag) => !known.has(flag)), [], version);
    assert.ok(known.has("--no-auto-update"), version);
  }
});
