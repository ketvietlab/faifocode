// ADR 0015 step 3 for Cursor and Antigravity, which publish no protocol schema: the newest
// tested version, and Antigravity's minimum, have a record of what the real CLI offered without
// an account (acp-offline-contract.py), and FaifoEngine launches them with nothing it lacks.
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, "../..");
const read = (file) => fs.readFileSync(path.join(root, file), "utf8");
const json = (file) => JSON.parse(read(file));
const manifest = json("apps/daemon/src/providers/compat/provider-compatibility.json").providers;
const record = (provider, version) => json(`tests/providers/${provider}/versions/${version}.json`);
const newest = (provider) => manifest[provider].tested.at(-1);
// Cursor's minimum predates the recorder; it stays covered by its dialect (ADR 0015).
const named = {
  cursor: [newest("cursor")],
  antigravity: [...new Set([manifest.antigravity.minimum, ...manifest.antigravity.tested])],
};

for (const [provider, versions] of Object.entries(named)) {
  test(`${provider}: each recorded version speaks what FaifoEngine needs`, () => {
    for (const version of versions) {
      const entry = record(provider, version);
      assert.equal(entry.provider, provider);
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
}

test("cursor: every flag FaifoEngine launches it with is in the record", () => {
  const source = read("apps/daemon/src/providers/CursorAdapter.cpp");
  const launch = source.slice(source.indexOf("pinnedSpawnModel(model)"),
    source.indexOf("CursorAdapter::versionInvocation"));
  const passed = [...launch.matchAll(/"(--[a-z][a-z-]+)"/g)].map(([, flag]) => flag);
  assert.ok(passed.includes("--trust"));
  const entry = record("cursor", newest("cursor"));
  assert.deepEqual(passed.filter((flag) => !entry.help_flags.includes(flag)), []);
});

test("antigravity: every command FaifoEngine runs is in each record", () => {
  const source = read("apps/daemon/src/providers/AntigravityAdapter.cpp");
  const passed = [...source.matchAll(/setArguments\(\{QStringLiteral\("([a-z]+)"\)/g)]
    .map(([, command]) => command);
  assert.ok(passed.includes("acp"));
  for (const version of named.antigravity) {
    const entry = record("antigravity", version);
    assert.deepEqual(passed.filter((command) => !entry.help_commands.includes(command)), []);
  }
});

test("the measured download entries name tested versions and are switched off", () => {
  const { agents } = json("tests/providers/agent-tool-entries.json");
  for (const provider of ["cursor", "antigravity"]) {
    const agent = agents[provider];
    assert.ok(manifest[provider].tested.includes(agent.version), provider);
    assert.deepEqual(agent.enabled_on, [], provider);
    assert.equal(Object.keys(agent.platforms).length, 6, provider);
    for (const [platform, entry] of Object.entries(agent.platforms)) {
      const at = `${provider} ${platform}`;
      assert.match(entry.url, /^https:\/\//, at);
      assert.match(entry.sha512, /^[0-9a-f]{128}$/, at);
      assert.match(entry.executable_sha256, /^[0-9a-f]{64}$/, at);
      assert.equal(entry.signers.length > 0, !platform.startsWith("linux"), at);
    }
  }
});
