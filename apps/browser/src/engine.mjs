// Browser engine selection. FaifoCode never downloads a browser when a usable one
// is installed: it prefers the system Google Chrome, then Microsoft Edge, and
// only then a FaifoCode-managed Chrome for Testing, downloaded on first need and
// checked against pinned hashes before every use (browser-cache.mjs). Every engine is launched with a fresh
// temporary profile by Playwright; the user's personal profile is never used.
import { execFile } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { BrowserApiError } from "./errors.mjs";

export const ENGINE_PREFERENCES = ["auto", "chrome", "msedge", "bundled", "playwright"];
const SOURCE = path.dirname(fileURLToPath(import.meta.url));
const INSTALLER = path.join(SOURCE, "engine-installer.mjs");
// package-runtime.mjs writes this file; a source checkout has none.
const PACKAGED = fs.existsSync(path.join(SOURCE, "..", "runtime.json"));

// Mirrors productDataDirectory() (core/ProductData.h) + browser-runtime/chrome, which the
// desktop and daemon pass as FAIFOCODE_BROWSER_CACHE.
export function defaultBrowserCacheDir({ platform = process.platform, env = process.env, homedir = os.homedir() } = {}) {
  let base;
  if (platform === "darwin") base = path.join(homedir, "Library", "Application Support");
  else if (platform === "win32") base = env.LOCALAPPDATA || path.join(homedir, "AppData", "Local");
  else base = env.XDG_DATA_HOME || path.join(homedir, ".local", "share");
  return path.join(base, "Ketsuite", "FaifoCode", "browser-runtime", "chrome");
}

export function systemBrowserCandidates(channel, { platform = process.platform, env = process.env, homedir = os.homedir() } = {}) {
  const mac = { chrome: "Google Chrome", msedge: "Microsoft Edge" }[channel];
  if (!mac) return [];
  if (platform === "darwin") {
    const bundle = `${mac}.app/Contents/MacOS/${mac}`;
    return [path.join("/Applications", bundle), path.join(homedir, "Applications", bundle)];
  }
  if (platform === "win32") {
    const relative = channel === "chrome" ? "Google\\Chrome\\Application\\chrome.exe" : "Microsoft\\Edge\\Application\\msedge.exe";
    return [env.LOCALAPPDATA, env.PROGRAMFILES, env["PROGRAMFILES(X86)"]].filter(Boolean).map((root) => path.win32.join(root, relative));
  }
  return channel === "chrome" ? ["/opt/google/chrome/chrome"] : ["/opt/microsoft/msedge/msedge"];
}

const isExecutable = (file) => {
  try {
    fs.accessSync(file, fs.constants.X_OK);
    return fs.statSync(file).isFile();
  } catch {
    return false;
  }
};

// Environment for the installer child. The pinned hashes decide what may run; this keeps the
// environment from changing the code that checks them. Every PLAYWRIGHT_* variable (download host
// mirrors, PLAYWRIGHT_PROXY_BYPASS_FOR_TESTING, …), NODE_OPTIONS (--require/--import
// preloads) and TLS-weakening Node variables are dropped. HTTPS_PROXY and friends are
// kept: a proxy still has to present the CDN's certificate, and corporate networks need it.
const UNSAFE_INSTALLER_ENV = /^((npm_(package_)?config_)?PLAYWRIGHT_.*|NODE_OPTIONS|NODE_TLS_REJECT_UNAUTHORIZED|NODE_PATH|NODE_REPL_EXTERNAL_MODULE|NODE_V8_COVERAGE)$/i;
export function installerEnv(cacheDir, env = process.env) {
  const result = {};
  for (const [name, value] of Object.entries(env)) if (!UNSAFE_INSTALLER_ENV.test(name)) result[name] = value;
  result.PLAYWRIGHT_BROWSERS_PATH = cacheDir;
  return result;
}

// Resolves to the browser's path, or null when none is there. A failure has the installer's `reason`.
export function runInstaller(mode, cacheDir, timeoutMs, env = process.env) {
  return new Promise((resolve, reject) => {
    execFile(
      process.execPath,
      [INSTALLER, mode],
      { env: installerEnv(cacheDir, env), timeout: timeoutMs, maxBuffer: 1024 * 1024 },
      (error, stdout, stderr) => {
        let answer = null;
        try {
          answer = JSON.parse(stdout);
        } catch {
          // It was stopped before it could answer.
        }
        if (!error && answer) {
          resolve(mode === "--where" ? answer : answer.executable);
          return;
        }
        const detail = answer?.message ?? (error?.killed ? "it took too long" : String(stderr || error?.message).trim().split("\n").at(-1));
        reject(Object.assign(new Error(detail), { reason: answer?.reason ?? "failed" }));
      },
    );
  });
}

export function systemProbes() {
  return {
    findSystemBrowser: (channel) => systemBrowserCandidates(channel).find(isExecutable) ?? null,
    // Chrome for Testing already present in the FaifoCode cache, without downloading. It reads
    // all of it, which takes a slow disk a while.
    findBundledBrowser: (cacheDir) => runInstaller("--probe", cacheDir, 60_000),
    installBundledBrowser: (cacheDir) => runInstaller("--install", cacheDir, 15 * 60_000),
  };
}

export function enginePreference(env = process.env) {
  const value = String(env.FAIFOCODE_BROWSER_ENGINE || "auto").trim().toLowerCase();
  if (!ENGINE_PREFERENCES.includes(value)) {
    throw new BrowserApiError(
      "BROWSER_UNAVAILABLE",
      `FAIFOCODE_BROWSER_ENGINE must be one of ${ENGINE_PREFERENCES.join(", ")}; got "${value.slice(0, 40)}"`,
    );
  }
  return value;
}

const unavailable = (message, data) => new BrowserApiError("BROWSER_UNAVAILABLE", message, data);

const PLAYWRIGHT_REFUSED =
  "FAIFOCODE_BROWSER_ENGINE=playwright works only from a source checkout; use auto, chrome, msedge or bundled";

export async function probeEngine({ env = process.env, probes = systemProbes(), playwrightExecutable, packaged = PACKAGED } = {}) {
  try {
    const preference = enginePreference(env);
    if (preference === "playwright") {
      if (packaged) return { available: false, downloadRequired: false, reason: PLAYWRIGHT_REFUSED };
      const available = Boolean(playwrightExecutable && isExecutable(playwrightExecutable));
      return { available, downloadRequired: false, reason: available ? "" : "Playwright Chromium is not installed." };
    }
    const engine = await selectEngine({
      preference,
      cacheDir: env.FAIFOCODE_BROWSER_CACHE || defaultBrowserCacheDir({ env }),
      allowDownload: false,
      probes,
    }).catch((error) => {
      if (error.code === "BROWSER_UNAVAILABLE" && env.FAIFOCODE_BROWSER_DOWNLOAD !== "0" &&
          (preference === "auto" || preference === "bundled")) return null;
      throw error;
    });
    return { available: true, downloadRequired: engine === null, engine };
  } catch (error) {
    return { available: false, downloadRequired: false, reason: String(error.message) };
  }
}

// Returns { name, source, executablePath } where executablePath is null for the
// Playwright-managed default Chromium (development only).
export async function selectEngine({
  preference = "auto",
  cacheDir = defaultBrowserCacheDir(),
  allowDownload = true,
  probes = systemProbes(),
  packaged = PACKAGED,
} = {}) {
  const system = (name) => {
    const executablePath = probes.findSystemBrowser(name);
    return executablePath ? { name, source: "system", executablePath } : null;
  };
  // Nothing checks the files of Playwright's own cache.
  if (preference === "playwright" && packaged) throw unavailable(PLAYWRIGHT_REFUSED, { engine: preference, reason: "unchecked" });
  if (preference === "playwright") return { name: "playwright", source: "playwright-cache", executablePath: null };
  if (preference === "chrome" || preference === "msedge") {
    const found = system(preference);
    if (found) return found;
    throw unavailable(
      `${preference === "chrome" ? "Google Chrome" : "Microsoft Edge"} is not installed (FAIFOCODE_BROWSER_ENGINE=${preference})`,
      { engine: preference },
    );
  }
  if (preference === "auto") {
    const found = system("chrome") ?? system("msedge");
    if (found) return found;
  }
  let mismatch = false;
  const existing = await probes.findBundledBrowser(cacheDir).catch((error) => {
    mismatch = error?.reason === "mismatch";
    return null;
  });
  if (existing) return { name: "bundled", source: "faifocode-cache", executablePath: existing };
  const prefix = preference === "auto" ? "Neither Google Chrome nor Microsoft Edge is installed, and " : "";
  if (!allowDownload) {
    const what = mismatch ? `the Chrome for Testing in ${cacheDir} does not match the build FaifoCode trusts` : `Chrome for Testing is not in ${cacheDir}`;
    throw unavailable(`${prefix}${what} and downloads are disabled (FAIFOCODE_BROWSER_DOWNLOAD=0)`, {
      engine: "bundled",
      reason: mismatch ? "mismatch" : "missing",
    });
  }
  let installed;
  try {
    installed = await probes.installBundledBrowser(cacheDir);
  } catch (error) {
    const reason = error?.reason ?? "failed";
    throw unavailable(`${prefix}${installFailure(reason, cacheDir, String(error?.message ?? error).slice(0, 200))}`, { engine: "bundled", reason });
  }
  if (!installed) throw unavailable(`Chrome for Testing installation in ${cacheDir} did not produce an executable`, { engine: "bundled", reason: "failed" });
  return { name: "bundled", source: "downloaded", executablePath: installed };
}

function installFailure(reason, cacheDir, detail) {
  switch (reason) {
    case "checksum":
      return "the downloaded Chrome for Testing does not match the build FaifoCode trusts, so it was deleted. Install Google Chrome or try again.";
    case "in-use":
      return `the Chrome for Testing in ${cacheDir} does not match the build FaifoCode trusts, and a browser is still running from it. Quit every FaifoCode and try again, or install Google Chrome.`;
    case "unsupported":
      return "there is no Chrome for Testing for this system. Install Google Chrome.";
    default:
      return `Chrome for Testing could not be downloaded into ${cacheDir} (offline?): ${detail}. Install Google Chrome or retry when online.`;
  }
}

const ENGINE_TITLES = { chrome: "Google Chrome", msedge: "Microsoft Edge", bundled: "Chrome for Testing", playwright: "Playwright's Chromium" };

/** The error for a browser whose sandbox the system refuses. It never runs without one. */
export function sandboxUnavailable({ name }, platform = process.platform) {
  let advice = "Start it once by hand to see whether it works outside FaifoCode.";
  if (platform === "linux") {
    // Ubuntu's AppArmor rules let programs in known places create user namespaces. Two rules
    // for Edge can cancel each other, so only Chrome is recommended.
    advice = name === "chrome"
      ? "This system does not let it create user namespaces, as in many containers and for root. An administrator can allow them."
      : "This system does not let it create user namespaces. Install Google Chrome from Google's official package (.deb or .rpm), which Ubuntu lets create them, or ask an administrator to allow them.";
  }
  return unavailable(`${ENGINE_TITLES[name] ?? name} could not start its sandbox, and FaifoCode does not use a browser without one. ${advice}`, {
    engine: name,
    reason: "sandbox",
  });
}
