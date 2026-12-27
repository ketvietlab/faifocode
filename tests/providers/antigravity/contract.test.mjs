// ADR 0015 step 3 for Antigravity, which publishes no protocol schema: the minimum and every
// tested version have a record of what the real CLI offered without an account
// (offline-contract.py), and FaifoEngine runs no command a record lacks.
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, "../../..");
const read = (file) => fs.readFileSync(path.join(root, file), "utf8");
const manifest = JSON.parse(
  read("apps/daemon/src/providers/compat/provider-compatibility.json")).providers.antigravity;
const versions = [...new Set([manifest.minimum, ...manifest.tested])];
const record = (version) =>
  JSON.parse(read(`tests/providers/antigravity/versions/${version}.json`));

test("each recorded version speaks what FaifoEngine needs", () => {
  for (const version of versions) {
    const entry = record(version);
    assert.equal(entry.provider, "antigravity");
    assert.equal(entry.version, version);
    assert.equal(entry.initialize.protocolVersion, 1, version);
    assert.equal(entry.initialize.loadSession, true, version);
    assert.equal(entry.initialize.image, true, version);
    // Without a sign-in no session opens, and nothing tries to leave the machine.
    assert.equal(entry.session_created, false, version);
    assert.equal(entry.session_error_code, -32000, version);
    assert.equal(entry.proxy_requests, 0, version);
  }
});

test("every command FaifoEngine runs is in each record", () => {
  const source = read("apps/daemon/src/providers/AntigravityAdapter.cpp");
  const passed = [...source.matchAll(/setArguments\(\{QStringLiteral\("([a-z]+)"\)/g)]
    .map(([, command]) => command);
  assert.ok(passed.includes("acp"));
  for (const version of versions) {
    const entry = record(version);
    assert.deepEqual(passed.filter((command) => !entry.help_commands.includes(command)), []);
  }
});
