import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { once } from "node:events";
import fs from "node:fs/promises";
import { createRequire } from "node:module";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";
import { PLAYWRIGHT_DISABLED_FEATURES, removeStaleRuns } from "../src/browser-run.mjs";
import { BrowserService } from "../src/browser-service.mjs";

const appRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const RUN = "faifocode-browser-run-";
const unix = process.platform !== "win32";

const exists = (file) => fs.lstat(file).then(() => true, () => false);
const isAlive = (pid) => {
  try {
    process.kill(pid, 0);
    return true;
  } catch {
    return false;
  }
};
async function until(condition, what, timeoutMs = 60_000) {
  for (const end = Date.now() + timeoutMs; Date.now() < end;) {
    if (await condition()) return;
    await new Promise((resolve) => setTimeout(resolve, 50));
  }
  assert.fail(`timed out: ${what}`);
}
async function runsIn(root, pid) {
  const runs = [];
  for (const name of await fs.readdir(root)) {
    if (!name.startsWith(RUN)) continue;
    const owner = await fs.readFile(path.join(root, name, "owner.json"), "utf8").then(JSON.parse, () => null);
    if (owner?.pid === pid) runs.push({ run: path.join(root, name), owner });
  }
  return runs;
}
async function codeSignClones() {
  if (process.platform !== "darwin") return [];
  const user = execFileSync("getconf", ["DARWIN_USER_DIR"], { encoding: "utf8" }).trim();
  const root = path.join(path.dirname(user), "X");
  const clones = [];
  for (const name of await fs.readdir(root).catch(() => [])) {
    if (!name.endsWith(".code_sign_clone")) continue;
    for (const clone of await fs.readdir(path.join(root, name))) clones.push(path.join(name, clone));
  }
  return clones;
}

async function temporaryRoot(t) {
  const root = await fs.mkdtemp(path.join(os.tmpdir(), "fbr-test-"));
  t.after(async () => {
    // A failed test must not leave a Chrome, or remove the records that name its socket folder.
    const started = [...servers];
    servers.clear();
    for (const pid of started) {
      const runs = await runsIn(root, pid);
      for (const each of [pid, ...runs.map(({ owner }) => owner.chromePid)]) {
        if (each && isAlive(each)) process.kill(each, "SIGKILL");
        await until(() => !each || !isAlive(each), "the test's processes end");
      }
    }
    await removeStaleRuns({ root });
    await fs.rm(root, { recursive: true, force: true, maxRetries: 5 });
  });
  return root;
}
const servers = new Set();
async function startServer(root) {
  // Not the MCP client: it kills a server that needs longer than a few seconds to close.
  const server = spawn(process.execPath, [path.join(appRoot, "src/mcp.mjs")], {
    cwd: appRoot,
    env: { ...process.env, TMPDIR: root, TEMP: root, TMP: root, FAIFOCODE_BROWSER_ARTIFACTS: path.join(root, "artifacts") },
    stdio: ["pipe", "pipe", "ignore"],
  });
  servers.add(server.pid);
  let output = "";
  server.stdout.on("data", (data) => { output += data; });
  const call = async (id, method, params) => {
    server.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", id, method, params })}\n`);
    const answer = () => output.split("\n").slice(0, -1).map((line) => JSON.parse(line)).find((line) => line.id === id);
    await until(answer, `${method} is answered`);
    return answer().result;
  };
  await call(1, "initialize", {
    protocolVersion: "2025-06-18",
    capabilities: {},
    clientInfo: { name: "browser-run-test", version: "0.1.0" },
  });
  server.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", method: "notifications/initialized" })}\n`);
  return { call, pid: server.pid, endInput: () => server.stdin.end() };
}
async function startServerWithBrowser(root) {
  const server = await startServer(root);
  const reply = await server.call(2, "tools/call", { name: "browser_create_session", arguments: {} });
  assert.ok(!reply.isError, reply.content[0].text);
  const [run] = await runsIn(root, server.pid);
  assert.ok(run, "the browser runs in a folder with a record");
  if (unix) {
    assert.ok(isAlive(run.owner.chromePid));
    // Playwright's headless shell has no socket.
    if (process.env.FAIFOCODE_BROWSER_ENGINE === "playwright") assert.equal(run.owner.socketDir, null);
    else assert.ok(await exists(path.join(run.owner.socketDir, "SingletonSocket")));
  }
  return { ...server, ...run };
}
const hasSocketDir = async ({ socketDir }) => socketDir !== null && await exists(socketDir);
const leftIn = async (root) => (await fs.readdir(root)).filter((name) => name !== "artifacts");

test("the feature list still is Playwright's own", async () => {
  const bundle = createRequire(import.meta.url).resolve("playwright-core/lib/coreBundle");
  const [, list] = /\n\s*disabledFeatures = \[\n([\s\S]*?)\n\s*\]\.filter/.exec(await fs.readFile(bundle, "utf8"));
  const features = list.split("\n").map((line) => line.trim()).filter((line) => !line.startsWith("//"));
  assert.deepEqual(features.map((line) => JSON.parse(line.replace(/,$/, ""))), PLAYWRIGHT_DISABLED_FEATURES);
});

for (const [name, end] of [
  ["its input ends", (server) => server.endInput()],
  ["it is terminated", (server) => process.kill(server.pid, "SIGTERM")],
  ["it is terminated twice", (server) => {
    process.kill(server.pid, "SIGTERM");
    setTimeout(() => isAlive(server.pid) && process.kill(server.pid, "SIGTERM"), 30);
  }],
]) {
  test(`a server leaves nothing on disk when ${name}`, { skip: !unix && "Windows has no SIGTERM" }, async (t) => {
    const root = await temporaryRoot(t);
    const clones = new Set(await codeSignClones());
    const server = await startServerWithBrowser(root);
    await end(server);
    await until(() => !isAlive(server.pid) && !isAlive(server.owner.chromePid), "the server and Chrome end");
    assert.deepEqual(await leftIn(root), []);
    assert.equal(await hasSocketDir(server.owner), false);
    assert.deepEqual((await codeSignClones()).filter((clone) => !clones.has(clone)), []);
  });
}

test("the next server removes what a killed server and browser left", { skip: !unix && "needs SIGKILL" }, async (t) => {
  const root = await temporaryRoot(t);
  const clones = new Set(await codeSignClones());
  const killed = await startServerWithBrowser(root);
  process.kill(killed.owner.chromePid, "SIGSTOP"); // It must not clean up when its server dies.
  process.kill(killed.pid, "SIGKILL");
  await until(() => !isAlive(killed.pid), "the server ends");

  // The browser is still there: nothing of it is removed.
  assert.deepEqual(await removeStaleRuns({ root }), []);
  assert.ok(await exists(killed.run));

  process.kill(killed.owner.chromePid, "SIGKILL");
  await until(() => !isAlive(killed.owner.chromePid), "Chrome ends");
  assert.equal(await hasSocketDir(killed.owner), killed.owner.socketDir !== null, "a killed Chrome leaves its socket folder");

  await startServer(root);
  await until(async () => (await leftIn(root)).length === 0, "the next server removes the folder");
  assert.equal(await hasSocketDir(killed.owner), false);
  assert.deepEqual((await codeSignClones()).filter((clone) => !clones.has(clone)), []);
});

// The headless shell keeps no lock in its profile, so only its PID in the record or what it was
// started with tells that it runs. A server killed early leaves no PID.
test("a browser whose PID was never recorded keeps its profile", { skip: !unix && "Windows gives no command lines" }, async (t) => {
  const root = await temporaryRoot(t);
  const run = path.join(root, `${RUN}early`);
  const profile = path.join(run, "playwright_chromiumdev_profile-AbCdEf");
  await fs.mkdir(profile, { recursive: true });
  const pidNamespace = await fs.readlink("/proc/self/ns/pid").catch(() => null);
  await fs.writeFile(path.join(run, "owner.json"), JSON.stringify({ version: 1, pid: 2 ** 30, pidNamespace }));
  const browser = spawn(process.execPath, ["-e", "console.log(1); setInterval(() => {}, 1000)", "--", `--user-data-dir=${profile}`], {
    stdio: ["ignore", "pipe", "ignore"],
  });
  t.after(() => browser.kill("SIGKILL"));
  await once(browser.stdout, "data");

  assert.deepEqual(await removeStaleRuns({ root }), []);
  assert.ok(await exists(profile));

  browser.kill("SIGKILL");
  await once(browser, "exit");
  assert.deepEqual(await removeStaleRuns({ root }), [run]);
});

test("folders of others and of running servers are kept", { skip: !unix && "needs symbolic links" }, async (t) => {
  const root = await temporaryRoot(t);
  const gone = 2 ** 30; // Above every PID these systems give.
  const make = async (name, owner) => {
    const directory = path.join(root, name);
    await fs.mkdir(directory);
    if (owner) await fs.writeFile(path.join(directory, "owner.json"), JSON.stringify(owner));
    return directory;
  };
  const pidNamespace = await fs.readlink("/proc/self/ns/pid").catch(() => null);
  const foreign = [
    await make("playwright_chromiumdev_profile-AbCdEf"),
    await make("com.google.Chrome.AbCdEf"),
    await make(`${RUN}norecord`),
    await make(`${RUN}running`, { version: 1, pid: process.pid, pidNamespace }),
    await make(`${RUN}chrome`, { version: 1, pid: gone, pidNamespace, chromePid: process.pid }),
    await make(`${RUN}elsewhere`, { version: 1, pid: gone, pidNamespace: "pid:[1]" }),
  ];
  const target = await make("target", { version: 1, pid: gone, pidNamespace });
  await fs.symlink(target, path.join(root, `${RUN}link`));
  // A record that names the socket folder of another Chrome does not prove it.
  const socketDir = path.join(root, "com.google.Chrome.AbCdEf");
  await fs.symlink("1", path.join(socketDir, "SingletonCookie"));
  const stale = await make(`${RUN}stale`, { version: 1, pid: gone, pidNamespace, socketDir, cookie: "2" });

  assert.deepEqual(await removeStaleRuns({ root }), [stale]);
  for (const directory of [...foreign, target, path.join(root, `${RUN}link`), path.join(socketDir, "SingletonCookie")]) {
    assert.ok(await exists(directory), `${path.basename(directory)} is kept`);
  }
});

test("the browser closes when no session is left and the next session starts another", async (t) => {
  const service = new BrowserService({ idleCloseMs: 300 });
  t.after(() => service.close());
  const first = await service.createSession();
  const second = await service.createSession();
  const browser = service.browser;
  await service.closeSession(first);
  await new Promise((resolve) => setTimeout(resolve, 700));
  assert.ok(browser.isConnected(), "an open session keeps the browser");

  await service.closeSession(second);
  const third = await service.createSession();
  assert.equal(service.browser, browser, "a session soon after the last one uses the same browser");
  await service.closeSession(third);
  await until(() => !browser.isConnected(), "the idle browser closes");
  await until(async () => (await runsIn(os.tmpdir(), process.pid)).length === 0, "its folder goes");

  await service.createSession();
  assert.ok(service.browser?.isConnected());
  assert.notEqual(service.browser, browser);
});
