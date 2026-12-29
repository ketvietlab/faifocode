import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";
import { chromium } from "playwright-core";
import { launchBrowser } from "../src/browser-run.mjs";
import { BrowserService } from "../src/browser-service.mjs";
import { sandboxUnavailable } from "../src/engine.mjs";

const source = fileURLToPath(new URL("../src/", import.meta.url));
const scripts = process.platform === "win32" ? "a script cannot stand in for the browser" : false;

function temporaryRoot(t) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "faifocode-sandbox-"));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));
  return root;
}

// Stands in for the browser: writes down how it was started, says `text` and ends.
function recorder(root, text = "") {
  const executablePath = path.join(root, "browser");
  const record = path.join(root, "record.json");
  fs.writeFileSync(executablePath, `#!${process.execPath}
require("node:fs").writeFileSync(${JSON.stringify(record)}, JSON.stringify({ args: process.argv.slice(2), env: process.env }));
process.stderr.write(${JSON.stringify(text)});
process.exitCode = 1;
`, { mode: 0o755 });
  return { executablePath, started: () => JSON.parse(fs.readFileSync(record, "utf8")) };
}
const sandboxArguments = (args) => args.filter((arg) => /sandbox|no-zygote|single-process/.test(arg.split("=")[0]));

test("Playwright starts the browser without an argument against the sandbox", { skip: scripts }, async (t) => {
  const root = temporaryRoot(t);
  const { executablePath, started } = recorder(root);
  process.env.CHROME_DEVEL_SANDBOX = "/elsewhere";
  t.after(() => delete process.env.CHROME_DEVEL_SANDBOX);
  await assert.rejects(launchBrowser({ executablePath }, { root }));
  const { args, env } = started();
  assert.ok(args.some((arg) => arg.startsWith("--user-data-dir=")), "these are the real arguments");
  assert.ok(args.includes("--force-webrtc-ip-handling-policy=disable_non_proxied_udp"));
  assert.deepEqual(sandboxArguments(args), []);
  assert.equal(env.CHROME_DEVEL_SANDBOX, undefined);

  // The same check finds what Playwright adds by itself.
  await assert.rejects(chromium.launch({ executablePath }));
  assert.deepEqual(sandboxArguments(started().args), ["--no-sandbox"]);
});

test("no caller can pass an option of its own", async (t) => {
  const root = temporaryRoot(t);
  for (const options of [
    { args: ["--no-sandbox"] },
    { chromiumSandbox: false },
    { ignoreDefaultArgs: true },
    { env: {} },
    { channel: "chrome" },
  ]) {
    await assert.rejects(launchBrowser(options, { root }), TypeError);
  }
  assert.deepEqual(fs.readdirSync(root), []);
});

test("launchBrowser is the only place that starts a browser", () => {
  const starts = [];
  for (const name of fs.readdirSync(source).filter((file) => file.endsWith(".mjs"))) {
    const text = fs.readFileSync(path.join(source, name), "utf8");
    for (const [call] of text.matchAll(/\b(chromium\.\w+|launchPersistentContext|launchServer|connectOverCDP)\(/g)) {
      if (call !== "chromium.executablePath(") starts.push(`${name}: ${call}`);
    }
  }
  assert.deepEqual(starts, ["browser-run.mjs: chromium.launch("]);
});

test("a refused sandbox is named as the reason, without advice to turn it off", { skip: scripts }, async (t) => {
  for (const text of [
    "FATAL:zygote_host_impl_linux.cc(129)] No usable sandbox! See the documentation.",
    "The SUID sandbox helper binary was found, but is not configured correctly.",
    "Zygote process exited prematurely with exit code 82 (setuid sandbox: failed to move to new namespaces)",
    "Failed to move to new namespace: PID namespaces supported, but failed: errno = Operation not permitted",
    "Running as root without --no-sandbox is not supported.",
  ]) {
    const root = temporaryRoot(t);
    const { executablePath } = recorder(root, text);
    const service = new BrowserService({
      engine: { preference: "bundled", cacheDir: root, probes: { findBundledBrowser: async () => executablePath } },
    });
    await assert.rejects(service.createSession(), (error) => {
      assert.equal(error.code, "BROWSER_UNAVAILABLE", text);
      assert.equal(error.data.reason, "sandbox", text);
      assert.match(error.message, /Chrome for Testing could not start its sandbox/);
      assert.doesNotMatch(error.message, /no-sandbox|chromiumSandbox|without sandbox/i);
      return true;
    });
    await service.close();
  }
});

test("Edge is used only without Chrome, and a refusal then leads to Chrome", { skip: scripts }, async (t) => {
  const root = temporaryRoot(t);
  const { executablePath } = recorder(root, "FATAL:zygote_host_impl_linux.cc(129)] No usable sandbox!");
  const failure = async (installed) => {
    const service = new BrowserService({
      engine: { preference: "auto", cacheDir: root, probes: { findSystemBrowser: (name) => (installed.includes(name) ? executablePath : null) } },
    });
    t.after(() => service.close());
    return service.createSession().then(() => assert.fail("started"), (error) => error);
  };
  assert.equal((await failure(["chrome", "msedge"])).data.engine, "chrome");
  const error = await failure(["msedge"]);
  assert.deepEqual(error.data, { engine: "msedge", reason: "sandbox" });
  assert.match(error.message, /Microsoft Edge could not start its sandbox/);
  if (process.platform === "linux") assert.match(error.message, /Install Google Chrome/);
});

test("the advice on Linux names a browser that can use its sandbox there", () => {
  for (const name of ["bundled", "msedge", "playwright"]) assert.match(sandboxUnavailable({ name }, "linux").message, /Install Google Chrome/);
  // Without Google Chrome, the agent is told which package to install, never to drop the sandbox.
  const bundled = sandboxUnavailable({ name: "bundled" }, "linux").message;
  assert.match(bundled, /Chrome for Testing could not start its sandbox/);
  assert.match(bundled, /Install Google Chrome from Google's official package/);
  assert.doesNotMatch(bundled, /no-sandbox|chromiumSandbox|without sandbox|disable/i);
  assert.doesNotMatch(sandboxUnavailable({ name: "chrome" }, "linux").message, /Install/);
  assert.doesNotMatch(sandboxUnavailable({ name: "bundled" }, "darwin").message, /Install|namespaces/);
});

test("the pages of a real browser run in the sandbox", { skip: process.platform === "win32" }, async (t) => {
  const service = new BrowserService({ idleCloseMs: 0 });
  t.after(() => service.close());
  await service.createSession();
  await service.browser.newPage();
  const session = await service.browser.newBrowserCDPSession();
  const { processInfo } = await session.send("SystemInfo.getProcessInfo");
  const pages = processInfo.filter(({ type }) => type === "renderer");
  assert.ok(pages.length > 0);
  for (const { id } of processInfo) {
    const command = execFileSync("ps", ["-ww", "-o", "args=", "-p", String(id)], { encoding: "utf8" });
    assert.doesNotMatch(command, /--no-sandbox/);
  }
  for (const { id } of pages) {
    if (process.platform === "linux") {
      assert.match(fs.readFileSync(`/proc/${id}/status`, "utf8"), /^Seccomp:\s*2$/m);
      assert.notEqual(fs.readlinkSync(`/proc/${id}/ns/pid`), fs.readlinkSync("/proc/self/ns/pid"));
    } else {
      assert.match(execFileSync("ps", ["-ww", "-o", "args=", "-p", String(id)], { encoding: "utf8" }), /--seatbelt-client=/);
    }
  }
});
