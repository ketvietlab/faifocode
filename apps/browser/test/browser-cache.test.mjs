import assert from "node:assert/strict";
import { execFile, spawn } from "node:child_process";
import { createHash } from "node:crypto";
import { once } from "node:events";
import fs from "node:fs";
import http from "node:http";
import { createRequire } from "node:module";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { promisify } from "node:util";
import { crc32 } from "node:zlib";
import { inspectBrowser, installBrowser, isInUse, pinnedPlatform } from "../src/browser-cache.mjs";
import { runInstaller } from "../src/engine.mjs";
import { hashTree } from "../src/file-tree.mjs";

const require = createRequire(import.meta.url);
const { registry: { registry }, utils } = require("playwright-core/lib/coreBundle");
const windows = process.platform === "win32";
const FOLDER = "chrome-test";

// A small archive with the kinds of entries a browser has. Stored, not compressed.
function zip(entries) {
  const files = [];
  const directory = [];
  let offset = 0;
  for (const { name, mode, data = "" } of entries) {
    const bytes = Buffer.from(data);
    const fields = Buffer.alloc(26);
    fields.writeUInt16LE(20, 0);
    fields.writeUInt32LE(crc32(bytes), 10);
    fields.writeUInt32LE(bytes.length, 14);
    fields.writeUInt32LE(bytes.length, 18);
    fields.writeUInt16LE(Buffer.byteLength(name), 22);
    const local = Buffer.concat([Buffer.from("PK\x03\x04"), fields, Buffer.from(name), bytes]);
    const tail = Buffer.alloc(14);
    tail.writeUInt32LE((mode << 16) >>> 0, 6);
    tail.writeUInt32LE(offset, 10);
    // Made on Unix, so that the mode counts.
    directory.push(Buffer.concat([Buffer.from("PK\x01\x02"), Buffer.from([20, 3]), fields, tail, Buffer.from(name)]));
    files.push(local);
    offset += local.length;
  }
  const central = Buffer.concat(directory);
  const end = Buffer.alloc(22);
  end.write("PK\x05\x06", "latin1");
  end.writeUInt16LE(entries.length, 8);
  end.writeUInt16LE(entries.length, 10);
  end.writeUInt32LE(central.length, 12);
  end.writeUInt32LE(offset, 16);
  return Buffer.concat([...files, central, end]);
}

const ARCHIVE = zip([
  { name: `${FOLDER}/`, mode: 0o40755 },
  { name: `${FOLDER}/browser`, mode: 0o100755, data: "#!/bin/sh\n" },
  { name: `${FOLDER}/lib/`, mode: 0o40755 },
  { name: `${FOLDER}/lib/resources.pak`, mode: 0o100644, data: "resources" },
  ...(windows ? [] : [{ name: `${FOLDER}/current`, mode: 0o120755, data: "lib" }]),
]);

const requests = (server) => server.requests;
async function serve(respond) {
  const server = http.createServer((request, response) => {
    server.requests += 1;
    respond(response, server.requests);
  });
  server.requests = 0;
  server.listen(0, "127.0.0.1");
  await once(server, "listening");
  server.url = `http://127.0.0.1:${server.address().port}`;
  return server;
}
const sendArchive = (response) => response.end(ARCHIVE);

// A cache of its own, a server, and the pins of ARCHIVE.
async function setup(t, respond = sendArchive) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "faifocode-browser-cache-"));
  const server = await serve(respond);
  t.after(() => {
    server.closeAllConnections();
    server.close();
    fs.rmSync(root, { recursive: true, force: true });
  });
  const reference = path.join(root, "reference");
  fs.writeFileSync(path.join(root, "reference.zip"), ARCHIVE);
  await utils.extractZip(path.join(root, "reference.zip"), { dir: reference });
  const platform = windows ? "win64" : "test";
  const build = {
    platform,
    folder: FOLDER,
    size: ARCHIVE.length,
    sha256: createHash("sha256").update(ARCHIVE).digest("hex"),
    tree: hashTree(path.join(reference, FOLDER), { executableBits: !windows }),
  };
  const cacheDir = path.join(root, "cache");
  const directory = path.join(cacheDir, "chromium-1");
  const unpacked = [];
  const helpers = { ...utils, extractZip: (...args) => { unpacked.push(args); return utils.extractZip(...args); } };
  const install = (changes = {}) =>
    installBrowser({ cacheDir, directory, build: { ...build, ...changes }, urls: [`${server.url}/browser.zip`] }, helpers);
  return { root, cacheDir, directory, build, server, unpacked, install, inside: (...names) => path.join(directory, FOLDER, ...names) };
}

test("an install leaves only the checked browser, and is not downloaded twice", async (t) => {
  const { cacheDir, directory, build, server, install, inside } = await setup(t);
  assert.equal(inspectBrowser(directory, build), "missing");
  await install();
  assert.equal(inspectBrowser(directory, build), "ready");
  assert.equal(fs.readFileSync(inside("lib", "resources.pak"), "utf8"), "resources");
  assert.deepEqual(fs.readdirSync(cacheDir), ["chromium-1"]);
  assert.deepEqual(fs.readdirSync(directory).sort(), ["INSTALLATION_COMPLETE", FOLDER]);
  if (!windows) assert.equal(fs.statSync(cacheDir).mode & 0o777, 0o700);
  await install();
  assert.equal(requests(server), 1);
});

test("an archive with another hash or size is never unpacked", async (t) => {
  const { cacheDir, server, unpacked, install, build } = await setup(t);
  await assert.rejects(install({ sha256: "0".repeat(64) }), { reason: "checksum" });
  assert.equal(requests(server), 3);
  await assert.rejects(install({ size: build.size + 1 }), { reason: "checksum" });
  await assert.rejects(install({ size: build.size - 1 }), { reason: "checksum" });
  assert.deepEqual(unpacked, []);
  assert.deepEqual(fs.readdirSync(cacheDir), []);
});

test("an archive that unpacks to other files is not used", async (t) => {
  const { cacheDir, install } = await setup(t);
  await assert.rejects(install({ tree: "0".repeat(64) }), { reason: "checksum" });
  assert.deepEqual(fs.readdirSync(cacheDir), []);
});

test("a changed cache is refused in spite of its marker, and replaced", async (t) => {
  const { root, directory, build, server, install, inside } = await setup(t);
  const outside = path.join(root, "reference", FOLDER, "lib");
  const changes = {
    "another content": () => fs.writeFileSync(inside("browser"), "#!/bin/sh\n#"),
    "one file more": () => fs.writeFileSync(inside("lib", "more.pak"), ""),
    "one directory more": () => fs.mkdirSync(inside("more")),
    "one file less": () => fs.rmSync(inside("lib", "resources.pak")),
    "a file under another name": () => fs.renameSync(inside("browser"), inside("browser2")),
    ...(!windows && {
      "a file that may be run": () => fs.chmodSync(inside("lib", "resources.pak"), 0o755),
      "a browser that may not be run": () => fs.chmodSync(inside("browser"), 0o644),
      "another link target": () => { fs.rmSync(inside("current")); fs.symlinkSync("browser", inside("current")); },
      "a link that leaves the folder": () => { fs.rmSync(inside("current")); fs.symlinkSync(outside, inside("current")); },
      "a link for a file with the same content": () => {
        fs.rmSync(inside("lib", "resources.pak"));
        fs.symlinkSync(path.join(outside, "resources.pak"), inside("lib", "resources.pak"));
      },
      "a link for the whole folder": () => {
        fs.rmSync(inside(), { recursive: true });
        fs.symlinkSync(path.join(root, "reference", FOLDER), inside());
      },
    }),
  };
  await install();
  const saved = path.join(root, "saved");
  fs.cpSync(directory, saved, { recursive: true, verbatimSymlinks: true });
  for (const [name, change] of Object.entries(changes)) {
    change();
    assert.ok(fs.existsSync(path.join(directory, "INSTALLATION_COMPLETE")), name);
    assert.equal(inspectBrowser(directory, build), "mismatch", name);
    fs.rmSync(directory, { recursive: true });
    fs.cpSync(saved, directory, { recursive: true, verbatimSymlinks: true });
    assert.equal(inspectBrowser(directory, build), "ready", name);
  }
  // Every mismatch is handled alike; the last one is the one that differs most on disk.
  Object.values(changes).at(-1)();
  await install();
  assert.equal(inspectBrowser(directory, build), "ready");
  assert.equal(requests(server), 2);
  assert.ok(fs.existsSync(path.join(outside, "resources.pak")), "what a link points to is left alone");
});

test("a file in place of the browser folder is replaced, on Windows too", async (t) => {
  const { directory, build, install } = await setup(t);
  await install();
  fs.rmSync(directory, { recursive: true });
  fs.writeFileSync(directory, "not a folder");
  // The Windows check for a running browser reads the folder, so take that path everywhere.
  const platform = Object.getOwnPropertyDescriptor(process, "platform");
  Object.defineProperty(process, "platform", { ...platform, value: "win32" });
  try {
    assert.equal(await isInUse(directory), false);
  } finally {
    Object.defineProperty(process, "platform", platform);
  }
  await install();
  assert.equal(inspectBrowser(directory, build), "ready");
});

test("a tree with a link that leaves it cannot be pinned", { skip: windows }, async (t) => {
  const { root } = await setup(t);
  const tree = path.join(root, "tree");
  fs.mkdirSync(path.join(tree, "a", "b"), { recursive: true });
  for (const target of [os.tmpdir(), "../reference", "missing", "deep/../../../reference"]) {
    fs.symlinkSync("a/b", path.join(tree, "deep"));
    fs.symlinkSync(target, path.join(tree, "link"));
    assert.throws(() => hashTree(tree), target);
    fs.rmSync(path.join(tree, "link"));
    fs.rmSync(path.join(tree, "deep"));
  }
});

test("an interrupted download starts again and leaves nothing behind", async (t) => {
  const { cacheDir, directory, build, server, install } = await setup(t, (response, count) => {
    if (count > 1) return sendArchive(response);
    response.writeHead(200, { "content-length": ARCHIVE.length });
    response.write(ARCHIVE.subarray(0, 50), () => response.destroy());
  });
  // What a killed install left, and a browser that an older FaifoCode had not finished.
  fs.mkdirSync(path.join(cacheDir, ".faifocode-install-killed"), { recursive: true });
  fs.writeFileSync(path.join(cacheDir, ".faifocode-install-killed", "browser.zip"), "PK");
  fs.mkdirSync(path.join(directory, FOLDER), { recursive: true });
  fs.writeFileSync(path.join(directory, FOLDER, "browser"), "#!/b");
  await install();
  assert.equal(requests(server), 2);
  assert.equal(inspectBrowser(directory, build), "ready");
  assert.deepEqual(fs.readdirSync(cacheDir), ["chromium-1"]);
});

test("a server that keeps failing ends in an error and an empty cache", async (t) => {
  const { cacheDir, server, install } = await setup(t, (response) => response.writeHead(503).end());
  await assert.rejects(install(), /503/);
  assert.equal(requests(server), 3);
  assert.deepEqual(fs.readdirSync(cacheDir), []);
});

test("installs at the same time download once", async (t) => {
  const { directory, build, server, install } = await setup(t);
  await Promise.all([install(), install()]);
  assert.equal(requests(server), 1);
  assert.equal(inspectBrowser(directory, build), "ready");
});

test("a changed browser that still runs is neither used nor deleted", async (t) => {
  const { cacheDir, directory, build, server, install, inside } = await setup(t);
  await install();
  // Any program will do; an older FaifoCode may have started it.
  const program = inside(windows ? "running.exe" : "running");
  fs.copyFileSync(process.execPath, program);
  const running = spawn(program, ["-e", "console.log('ready'); setTimeout(() => {}, 60000)"], { stdio: ["ignore", "pipe", "inherit"] });
  t.after(() => running.kill());
  await once(running.stdout, "data");
  const before = requests(server);
  await assert.rejects(install(), { reason: "in-use" });
  assert.ok(fs.existsSync(program));
  assert.equal(running.exitCode ?? running.signalCode, null);
  assert.equal(requests(server), before, "refused before the download");
  assert.deepEqual(fs.readdirSync(cacheDir), ["chromium-1"]);
  running.kill();
  await once(running, "exit");
  await install();
  assert.equal(inspectBrowser(directory, build), "ready");
  assert.ok(!fs.existsSync(program));
});

test("a checked browser gets the marker that older versions look for", async (t) => {
  const { directory, server, install } = await setup(t);
  await install();
  fs.rmSync(path.join(directory, "INSTALLATION_COMPLETE"));
  await install();
  assert.equal(requests(server), 1);
  assert.ok(fs.existsSync(path.join(directory, "INSTALLATION_COMPLETE")));
});

test("the pins are those of the installed Playwright", () => {
  const pins = JSON.parse(fs.readFileSync(new URL("../src/chrome-for-testing.json", import.meta.url), "utf8"));
  const browser = registry.findExecutable("chromium");
  const hint = "run node scripts/update-browser-pins.mjs";
  assert.equal(pins.revision, browser.revision, hint);
  assert.equal(pins.browserVersion, browser.browserVersion, hint);
  assert.deepEqual(Object.keys(pins.platforms).sort(), ["linux-arm64", "linux64", "mac-arm64", "mac-x64", "win64"]);
  for (const [name, pin] of Object.entries(pins.platforms)) {
    assert.match(pin.sha256, /^[0-9a-f]{64}$/, name);
    assert.match(pin.tree, /^[0-9a-f]{64}$/, name);
    assert.ok(Number.isSafeInteger(pin.size) && pin.size > 0, name);
  }
  if (!browser.downloadURLs?.length) return; // Playwright has no build for this system.
  const platform = pinnedPlatform();
  const { folder } = pins.platforms[platform];
  for (const url of browser.downloadURLs) {
    assert.equal(new URL(url).pathname, `/builds/cft/${pins.browserVersion}/${platform}/${folder}.zip`);
  }
});

test("the environment can neither replace the download nor vouch for a cache", async (t) => {
  const { root, server } = await setup(t);
  const cache = path.join(root, "real");
  const where = await runInstaller("--where", cache, 30_000, {});
  // The strongest case: the variables that runInstaller drops reach the installer.
  const installer = new URL("../src/engine-installer.mjs", import.meta.url);
  const env = {
    PATH: process.env.PATH,
    PLAYWRIGHT_BROWSERS_PATH: cache,
    PLAYWRIGHT_DOWNLOAD_HOST: server.url,
    PLAYWRIGHT_CHROMIUM_DOWNLOAD_HOST: server.url,
  };
  const run = (mode) =>
    promisify(execFile)(process.execPath, [installer.pathname.replace(/^\/([A-Z]:)/, "$1"), mode], { env }).then(
      ({ stdout }) => JSON.parse(stdout),
      ({ stdout }) => JSON.parse(stdout),
    );
  assert.equal((await run("--install")).reason, "checksum");
  assert.equal(requests(server), 3);
  assert.deepEqual(fs.readdirSync(cache), []);

  fs.mkdirSync(path.dirname(where.executable), { recursive: true });
  fs.writeFileSync(where.executable, "#!/bin/sh\n", { mode: 0o755 });
  fs.writeFileSync(path.join(where.directory, "INSTALLATION_COMPLETE"), "");
  assert.equal((await run("--probe")).reason, "mismatch");
  assert.equal((await run("--install")).reason, "checksum");
});
