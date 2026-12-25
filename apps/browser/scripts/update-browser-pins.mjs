#!/usr/bin/env node
// Writes src/chrome-for-testing.json for the Chrome for Testing that the installed
// playwright-core uses. Run it in the change that updates playwright-core.
//   node scripts/update-browser-pins.mjs           download every build and write the pins
//   node scripts/update-browser-pins.mjs --check   download again and compare with the pins
//
// Google publishes no SHA-256 for these archives. Each one is compared with the MD5 that its
// Chrome for Testing storage reports. Playwright's address serves the same storage, so this
// finds a damaged download, not a second opinion: the pins are trusted from review onwards.
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import fs from "node:fs";
import { createRequire } from "node:module";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { treeOptions } from "../src/browser-cache.mjs";
import { hashTree } from "../src/file-tree.mjs";

const require = createRequire(import.meta.url);
const { utils } = require("playwright-core/lib/coreBundle");
const { browsers } = JSON.parse(fs.readFileSync(path.join(path.dirname(require.resolve("playwright-core/package.json")), "browsers.json"), "utf8"));
const file = fileURLToPath(new URL("../src/chrome-for-testing.json", import.meta.url));
const { revision, browserVersion } = browsers.find(({ name }) => name === "chromium");

async function pin(platform, directory) {
  const folder = `chrome-${platform}`;
  const name = `${browserVersion}/${platform}/${folder}.zip`;
  const google = await fetch(`https://storage.googleapis.com/chrome-for-testing-public/${name}`, { method: "HEAD" });
  assert.ok(google.ok, `${name}: Google answered ${google.status}`);
  const md5 = /md5=([^,\s]+)/.exec(google.headers.get("x-goog-hash"))?.[1];
  assert.ok(md5, `${name}: Google reports no MD5`);
  const response = await fetch(`https://cdn.playwright.dev/builds/cft/${name}`);
  assert.ok(response.ok, `${name}: the download answered ${response.status}`);
  const bytes = Buffer.from(await response.arrayBuffer());
  assert.equal(createHash("md5").update(bytes).digest("base64"), md5, `${name}: another MD5 than Google reports`);
  const archive = path.join(directory, `${platform}.zip`);
  const unpacked = path.join(directory, platform);
  fs.writeFileSync(archive, bytes);
  await utils.extractZip(archive, { dir: unpacked });
  assert.deepEqual(fs.readdirSync(unpacked), [folder], `${name}: unexpected files beside ${folder}`);
  const tree = hashTree(path.join(unpacked, folder), treeOptions(platform));
  process.stderr.write(`${name}: ${bytes.length} bytes\n`);
  return { folder, size: bytes.length, sha256: createHash("sha256").update(bytes).digest("hex"), tree };
}

const directory = fs.mkdtempSync(path.join(os.tmpdir(), "faifocode-browser-pins-"));
try {
  const names = ["mac-arm64", "mac-x64", "linux64", "linux-arm64", "win64"];
  const pins = await Promise.all(names.map(async (platform) => [platform, await pin(platform, directory)]));
  const text = `${JSON.stringify({ revision, browserVersion, platforms: Object.fromEntries(pins) }, null, 2)}\n`;
  if (process.argv.includes("--check")) assert.equal(fs.readFileSync(file, "utf8"), text, "The pins do not match the downloads");
  else fs.writeFileSync(file, text);
} finally {
  fs.rmSync(directory, { recursive: true, force: true });
}
