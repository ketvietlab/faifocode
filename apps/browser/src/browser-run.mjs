// What one browser launch leaves on disk, and how it goes away.
//
// Chrome removes its own temporary folders when it exits by itself, and Playwright removes the
// profile. Neither happens when both are killed, so every launch gets a folder of its own with
// a record of who made it, and the next start of a server finishes what a killed one left:
//   <temp>/faifocode-browser-run-XXXXXX/
//     owner.json                            this server's PID, then Chrome's socket folder
//     playwright_chromiumdev_profile-*      the temporary profile
//     playwright-artifacts-*
// A server can be killed before it wrote down Chrome's PID. So a run also counts as used while any
// process was started with its folder, as every Chrome is with its profile.
// Nothing is recognised by a name alone: folders without this record, such as the ones the
// user's own Chrome or another project's Playwright made, are never touched.
import { execFile } from "node:child_process";
import fs from "node:fs/promises";
import { readlinkSync } from "node:fs";
import os from "node:os";
import path from "node:path";
import { promisify } from "node:util";
import { BrowserApiError } from "./errors.mjs";
import { BrowserWindow } from "./browser-window.mjs";
import { loadPart } from "./load-part.mjs";

const PREFIX = "faifocode-browser-run-";
const OWNER = "owner.json";
const PROFILE = "playwright_chromiumdev_profile-";
const FINISH_MS = 60_000;
// Read once: a launch points TMPDIR at its own folder for a moment.
const TEMP = os.tmpdir();
const TEMP_VARIABLES = process.platform === "win32" ? ["TEMP", "TMP"] : ["TMPDIR"];

// Chrome uses the last --disable-features it is given, so adding one repeats Playwright's own.
// test/browser-run.test.mjs compares this list with the installed Playwright.
export const PLAYWRIGHT_DISABLED_FEATURES = [
  "AvoidUnnecessaryBeforeUnloadCheckSync",
  "DestroyProfileOnBrowserClose",
  "DialMediaRouteProvider",
  "GlobalMediaControls",
  "HttpsUpgrades",
  "LensOverlay",
  "MediaRouter",
  "PaintHolding",
  "ThirdPartyStoragePartitioning",
  "BlockOriginHeaderModificationOnRedirect",
  "Translate",
  "AutoDeElevate",
  "OptimizationHints",
  "msForceBrowserSignIn",
  "msEdgeUpdateLaunchServicesPreferredVersion",
];

// On macOS Chrome clones its whole app bundle for each run, to survive an update of the app on
// disk. A killed Chrome leaves the clone, and nothing ties a clone to the run that made it.
// These browsers live for minutes, so they run without one.
const PLATFORM_ARGS =
  process.platform === "darwin"
    ? [`--disable-features=${[...PLAYWRIGHT_DISABLED_FEATURES, "MacAppCodeSignClone"].join(",")}`]
    : [];

const pidNamespace = (() => {
  try {
    return readlinkSync("/proc/self/ns/pid");
  } catch {
    return null;
  }
})();

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// A PID used again by another process only delays the removal to a later start.
function isAlive(pid) {
  if (!Number.isSafeInteger(pid) || pid <= 0) return false;
  try {
    process.kill(pid, 0);
    return true;
  } catch (error) {
    return error.code !== "ESRCH";
  }
}

// What every process was started with, each as one text. Throws when it cannot be read.
async function commandLines() {
  if (process.platform === "linux") {
    const pids = (await fs.readdir("/proc")).filter((name) => /^\d+$/.test(name));
    // One that ended meanwhile has none.
    return Promise.all(pids.map((pid) => fs.readFile(`/proc/${pid}/cmdline`, "utf8").catch(() => "")));
  }
  const { stdout } = await promisify(execFile)("/bin/ps", ["-A", "-ww", "-o", "args="], { maxBuffer: 2 ** 28 });
  return stdout.split("\n");
}

// By the folder's own name, which is random: its path can be written in more than one way.
async function isNamedByProcess(run) {
  if (process.platform === "win32") return false; // There the profile's files are held.
  const name = path.basename(run);
  return (await commandLines()).some((line) => line.includes(name));
}

const readLink = (file) => fs.readlink(file).catch(() => null);

async function isOwnDirectory(directory) {
  const stat = await fs.lstat(directory).catch(() => null);
  return Boolean(stat?.isDirectory() && (!process.getuid || stat.uid === process.getuid()));
}

// Chrome's lock in a profile: its PID, and the folder that holds its socket. The cookie is a
// random number Chrome writes in both places, which proves that the folder is this profile's.
async function chromeOf(run) {
  for (const name of await fs.readdir(run).catch(() => [])) {
    if (!name.startsWith(PROFILE)) continue;
    const profile = path.join(run, name);
    const lock = await readLink(path.join(profile, "SingletonLock"));
    const socket = await readLink(path.join(profile, "SingletonSocket"));
    const cookie = await readLink(path.join(profile, "SingletonCookie"));
    return {
      chromePid: Number(/-(\d+)$/.exec(lock ?? "")?.[1]) || null,
      socketDir: socket && path.isAbsolute(socket) ? path.dirname(socket) : null,
      cookie,
    };
  }
  return null;
}

// The headless shell keeps no lock in its profile; it says its PID itself.
async function pidFrom(browser) {
  const session = await browser.newBrowserCDPSession();
  try {
    const { processInfo } = await session.send("SystemInfo.getProcessInfo");
    return processInfo.find(({ type }) => type === "browser")?.id ?? null;
  } finally {
    await session.detach();
  }
}

async function removeSocketDir({ socketDir, cookie }) {
  if (!socketDir || !cookie || !(await isOwnDirectory(socketDir))) return;
  const names = await fs.readdir(socketDir);
  if (!names.every((name) => name.startsWith("Singleton"))) return;
  if ((await readLink(path.join(socketDir, "SingletonCookie"))) !== cookie) return;
  await fs.rm(socketDir, { recursive: true, force: true });
}

async function writeOwner(run, owner) {
  const file = path.join(run, OWNER);
  await fs.writeFile(`${file}.new`, JSON.stringify(owner), { mode: 0o600 });
  await fs.rename(`${file}.new`, file);
}

// Removes a run whose server and browser are both gone; false while either may still use it.
async function removeRun(run, { ours = false } = {}) {
  if (!(await isOwnDirectory(run))) return false;
  let owner;
  try {
    owner = JSON.parse(await fs.readFile(path.join(run, OWNER), "utf8"));
  } catch {
    return false; // Another server is just making it, or it is not ours.
  }
  if (!ours && (owner.pidNamespace !== pidNamespace || isAlive(owner.pid))) return false;
  const chrome = (await chromeOf(run)) ?? owner;
  if (isAlive(chrome.chromePid) || isAlive(owner.chromePid)) return false;
  // Our own Chrome whose PID is known needs no search; it is looked for many times as it exits.
  if (!(ours && (chrome.chromePid || owner.chromePid)) && (await isNamedByProcess(run))) return false;
  const names = await fs.readdir(run);
  if (process.platform === "win32") {
    // Windows has no PID in the lock, but a running Chrome does not let go of this file.
    for (const name of names) {
      if (name.startsWith(PROFILE)) await fs.rm(path.join(run, name, "lockfile"), { force: true });
    }
  }
  await removeSocketDir(chrome.cookie ? chrome : owner);
  // The record goes last: a removal that stops halfway is finished by the next start.
  for (const name of names) {
    if (name !== OWNER) await fs.rm(path.join(run, name), { recursive: true, force: true, maxRetries: 3 });
  }
  await fs.rm(run, { recursive: true, force: true, maxRetries: 3 });
  return true;
}

/** Removes what killed servers left in `root`. Returns the folders it removed. */
export async function removeStaleRuns({ root = TEMP } = {}) {
  const removed = [];
  for (const name of await fs.readdir(root).catch(() => [])) {
    if (!name.startsWith(PREFIX)) continue;
    const run = path.join(root, name);
    if (await removeRun(run).catch(() => false)) removed.push(run);
  }
  return removed;
}

// Playwright takes its temporary folder from the environment while it launches. Launches go one
// after another, so that none sees or restores the folder of another.
let launches = Promise.resolve();
function withTempDir(directory, operation) {
  const launch = launches.then(async () => {
    const saved = TEMP_VARIABLES.map((name) => process.env[name]);
    for (const name of TEMP_VARIABLES) process.env[name] = directory;
    try {
      return await operation();
    } finally {
      TEMP_VARIABLES.forEach((name, index) => {
        if (saved[index] === undefined) delete process.env[name];
        else process.env[name] = saved[index];
      });
    }
  });
  launches = launch.catch(() => {});
  return launch;
}

// Everything a browser is started with, apart from its path. The sandbox is always on: without
// this option Playwright turns it off.
const launchOptions = (headed) => ({
  headless: !headed,
  ...(headed && { timeout: 15_000 }),
  chromiumSandbox: true,
  // The servers close the browser on these signals themselves. A second close from
  // Playwright kills it, and a killed Chrome leaves its temporary folders behind.
  handleSIGINT: false,
  handleSIGTERM: false,
  handleSIGHUP: false,
  // WebRTC UDP would bypass the per-session origin proxy.
  args: [...PLATFORM_ARGS, "--force-webrtc-ip-handling-policy=disable_non_proxied_udp"],
  // This variable names another program as Chrome's sandbox helper on Linux.
  env: Object.fromEntries(Object.entries(process.env).filter(([name]) => name.toUpperCase() !== "CHROME_DEVEL_SANDBOX")),
});

// What Chrome, or Playwright in its place, says when the system refuses the sandbox.
const SANDBOX_FAILURE =
  /Chromium sandboxing failed|No usable sandbox|SUID sandbox helper|setuid sandbox: |Failed to move to new namespace|Running as root without --no-sandbox/;

const BLANK_PAGE_MS = 30_000;

// A browser whose sandbox fails can start all the same and lose every page: macOS does that.
async function openBlankPage(browser, window) {
  let timer;
  const timeout = new Promise((_, reject) => {
    timer = setTimeout(() => reject(new Error("The first page did not open in time")), BLANK_PAGE_MS);
  });
  try {
    const page = browser.newPage();
    page.catch(() => {}); // It can still fail after the timeout.
    const opened = await Promise.race([page, timeout]);
    try {
      await window?.bounds(opened);
    } finally {
      await opened.close();
    }
  } finally {
    clearTimeout(timer);
  }
}

/**
 * Launches a browser in a folder of its own, with its sandbox on, and opens a page to see that it
 * works. `finished` resolves once the browser has ended and its folder is gone, or could not be
 * removed yet and is left to the next start. A headed launch requires a full browser executable.
 * Without `executablePath` a headless launch uses Playwright's own browser. Callers cannot turn
 * the sandbox off.
 */
export async function launchBrowser({ executablePath, headed = false, ...others } = {}, { root = TEMP } = {}) {
  if (Object.keys(others).length) throw new TypeError(`launchBrowser does not take ${Object.keys(others).join(", ")}`);
  if (headed && !executablePath) throw new TypeError("A window requires a full Chrome or Edge executable");
  // Before a launch points TMPDIR at its own folder, which goes away with the browser.
  const { chromium } = await loadPart("Playwright", () => import("playwright-core"));
  const run = await fs.mkdtemp(path.join(root, PREFIX));
  const owner = { version: 1, pid: process.pid, pidNamespace };
  const finish = async () => {
    // Chrome exits after it has closed the connection, on a busy machine many seconds later.
    for (const end = Date.now() + FINISH_MS; Date.now() < end;) {
      if (await removeRun(run, { ours: true }).catch(() => false)) return;
      await sleep(100);
    }
  };
  let browser;
  try {
    await writeOwner(run, owner);
    browser = await withTempDir(run, () => chromium.launch({ ...launchOptions(headed), executablePath }));
    const ended = new Promise((resolve) => {
      if (browser.isConnected()) browser.once("disconnected", resolve);
      else resolve();
    });
    const chrome = await chromeOf(run);
    if (chrome && !chrome.chromePid && process.platform !== "win32") {
      chrome.chromePid = await pidFrom(browser).catch(() => null);
    }
    // Playwright removes the profile of a crashed Chrome, and with it the only link to its socket.
    if (chrome) await writeOwner(run, { ...owner, ...chrome }).catch(() => {});
    const window = headed ? new BrowserWindow(browser) : null;
    await openBlankPage(browser, window).catch((error) => {
      throw new BrowserApiError("BROWSER_UNAVAILABLE", "The browser started but could not open a page", {
        reason: /crash/i.test(error.message) ? "sandbox" : "no-page",
      });
    });
    return { browser, window, finished: ended.then(finish) };
  } catch (error) {
    await browser?.close().catch(() => {});
    await finish();
    // Playwright's own text suggests to turn the sandbox off.
    if (SANDBOX_FAILURE.test(error?.message)) {
      throw new BrowserApiError("BROWSER_UNAVAILABLE", "The browser could not start its sandbox", { reason: "sandbox" });
    }
    throw error;
  }
}
