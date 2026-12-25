import assert from "node:assert/strict";
import path from "node:path";
import test from "node:test";
import { BrowserService } from "../src/browser-service.mjs";
import { defaultBrowserCacheDir, enginePreference, probeEngine, selectEngine, systemBrowserCandidates } from "../src/engine.mjs";

function fakeProbes({ chrome = null, msedge = null, cached = null, install = null } = {}) {
  const calls = [];
  return {
    calls,
    findSystemBrowser: (channel) => {
      calls.push(`system:${channel}`);
      return { chrome, msedge }[channel];
    },
    findBundledBrowser: async (dir) => {
      calls.push(`probe:${dir}`);
      return cached;
    },
    installBundledBrowser: async (dir) => {
      calls.push(`install:${dir}`);
      if (install instanceof Error) throw install;
      return install;
    },
  };
}

test("auto prefers system Chrome, then Edge, without touching the cache", async () => {
  let probes = fakeProbes({ chrome: "/c", msedge: "/e" });
  assert.deepEqual(await selectEngine({ cacheDir: "/cache", probes }), { name: "chrome", source: "system", executablePath: "/c" });
  assert.deepEqual(probes.calls, ["system:chrome"]);

  probes = fakeProbes({ msedge: "/e" });
  assert.deepEqual(await selectEngine({ cacheDir: "/cache", probes }), { name: "msedge", source: "system", executablePath: "/e" });
  assert.deepEqual(probes.calls, ["system:chrome", "system:msedge"]);
});

test("auto falls back to cached, then downloaded Chrome for Testing", async () => {
  let probes = fakeProbes({ cached: "/cache/cft" });
  assert.deepEqual(await selectEngine({ cacheDir: "/cache", probes }), { name: "bundled", source: "faifocode-cache", executablePath: "/cache/cft" });
  assert.ok(!probes.calls.some((call) => call.startsWith("install")));

  probes = fakeProbes({ install: "/cache/new" });
  assert.deepEqual(await selectEngine({ cacheDir: "/cache", probes }), { name: "bundled", source: "downloaded", executablePath: "/cache/new" });
  assert.deepEqual(probes.calls.at(-1), "install:/cache");
});

test("offline or disabled downloads fail with BROWSER_UNAVAILABLE", async () => {
  await assert.rejects(selectEngine({ cacheDir: "/cache", probes: fakeProbes({ install: new Error("getaddrinfo ENOTFOUND") }) }), (error) => {
    assert.equal(error.code, "BROWSER_UNAVAILABLE");
    assert.match(error.message, /Neither Google Chrome nor Microsoft Edge/);
    assert.match(error.message, /ENOTFOUND/);
    return true;
  });
  const probes = fakeProbes();
  await assert.rejects(selectEngine({ cacheDir: "/cache", allowDownload: false, probes }), { code: "BROWSER_UNAVAILABLE" });
  assert.ok(!probes.calls.some((call) => call.startsWith("install")));
});

test("explicit engine preferences do not fall back", async () => {
  const probes = fakeProbes({ chrome: "/c", cached: "/cache/cft" });
  await assert.rejects(selectEngine({ preference: "msedge", probes }), { code: "BROWSER_UNAVAILABLE" });
  assert.equal((await selectEngine({ preference: "bundled", cacheDir: "/cache", probes })).name, "bundled");
  assert.equal((await selectEngine({ preference: "chrome", probes })).executablePath, "/c");
  assert.deepEqual(await selectEngine({ preference: "playwright", probes }), { name: "playwright", source: "playwright-cache", executablePath: null });
  assert.equal(enginePreference({ FAIFOCODE_BROWSER_ENGINE: " MSEdge " }), "msedge");
  assert.equal(enginePreference({}), "auto");
  assert.throws(() => enginePreference({ FAIFOCODE_BROWSER_ENGINE: "firefox" }), { code: "BROWSER_UNAVAILABLE" });
});

test("cache and system paths follow the platform conventions", () => {
  // Another platform can be asked for, but the separators are those of the host.
  assert.equal(
    defaultBrowserCacheDir({ platform: "darwin", env: {}, homedir: "/Users/u" }),
    path.normalize("/Users/u/Library/Application Support/Ketsuite/FaifoCode/browser-runtime/chrome"),
  );
  assert.equal(
    defaultBrowserCacheDir({ platform: "linux", env: { XDG_DATA_HOME: "/x" }, homedir: "/h" }),
    path.normalize("/x/Ketsuite/FaifoCode/browser-runtime/chrome"),
  );
  assert.deepEqual(systemBrowserCandidates("chrome", { platform: "darwin", homedir: "/Users/u" }), [
    "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
    "/Users/u/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
  ].map((file) => path.normalize(file)));
  assert.deepEqual(systemBrowserCandidates("firefox"), []);
});

test("an unavailable engine surfaces as BROWSER_UNAVAILABLE from session.create", async () => {
  const service = new BrowserService({
    engine: { preference: "auto", cacheDir: "/cache", allowDownload: false, probes: fakeProbes() },
  });
  try {
    assert.equal(service.capabilities().engine.preference, "auto");
    assert.equal(service.capabilities().engine.name, null);
    await assert.rejects(service.dispatch("browser.session.create", {}), { code: "BROWSER_UNAVAILABLE" });
  } finally {
    await service.close();
  }
});

test("installer child env drops download host overrides and Node preloads", async () => {
  const { installerEnv } = await import("../src/engine.mjs");
  const env = installerEnv("/cache", {
    PATH: "/usr/bin",
    HTTPS_PROXY: "http://proxy:3128",
    NODE_OPTIONS: "--require /tmp/evil.js",
    NODE_TLS_REJECT_UNAUTHORIZED: "0",
    PLAYWRIGHT_DOWNLOAD_HOST: "https://evil.example",
    PLAYWRIGHT_CHROMIUM_DOWNLOAD_HOST: "https://evil.example",
    playwright_download_host: "https://evil.example",
    npm_config_playwright_download_host: "https://evil.example",
    npm_package_config_playwright_download_host: "https://evil.example",
    PLAYWRIGHT_BROWSERS_PATH: "/elsewhere",
  });
  assert.deepEqual(env, { PATH: "/usr/bin", HTTPS_PROXY: "http://proxy:3128", PLAYWRIGHT_BROWSERS_PATH: "/cache" });
});

test("each way a download fails has its own message", async () => {
  const failed = (reason) => Object.assign(new Error("detail"), { reason });
  const select = (probes, options = {}) => selectEngine({ preference: "bundled", cacheDir: "/cache", probes, ...options });
  for (const [reason, message] of [
    ["checksum", /does not match the build FaifoCode trusts, so it was deleted/],
    ["in-use", /a browser is still running from it. Quit every FaifoCode/],
    ["unsupported", /no Chrome for Testing for this system/],
    ["failed", /could not be downloaded into \/cache \(offline\?\): detail/],
  ]) {
    await assert.rejects(select(fakeProbes({ install: failed(reason) })), (error) => {
      assert.equal(error.code, "BROWSER_UNAVAILABLE");
      assert.equal(error.data.reason, reason);
      assert.match(error.message, message);
      return true;
    });
  }

  // A cache that does not match is replaced, or named as the reason when it may not be.
  const changed = (install) => ({ ...fakeProbes({ install }), findBundledBrowser: async () => { throw failed("mismatch"); } });
  assert.equal((await select(changed("/new"))).source, "downloaded");
  await assert.rejects(select(changed("/new"), { allowDownload: false }), (error) => {
    assert.equal(error.data.reason, "mismatch");
    assert.match(error.message, /does not match the build FaifoCode trusts and downloads are disabled/);
    return true;
  });
});

test("Playwright's own browser, which nothing checks, is refused by a packaged runtime", async () => {
  const probes = fakeProbes({ chrome: "/c" });
  assert.equal((await selectEngine({ preference: "playwright", probes, packaged: false })).name, "playwright");
  await assert.rejects(selectEngine({ preference: "playwright", probes, packaged: true }), { code: "BROWSER_UNAVAILABLE", message: /source checkout/ });
  const env = { FAIFOCODE_BROWSER_ENGINE: "playwright" };
  const probe = (packaged) => probeEngine({ env, probes, packaged, playwrightExecutable: process.execPath });
  assert.equal((await probe(false)).available, true);
  assert.equal((await probe(true)).available, false);
});

test("visual.compare blocks captures from different browser engines", async () => {
  const fsp = await import("node:fs/promises");
  const os = await import("node:os");
  const path = await import("node:path");
  const { compareSnapshots } = await import("../src/comparator.mjs");
  const environment = { viewport: { width: 10, height: 10 }, deviceScaleFactor: 1, theme: "light", locale: "en-US", reducedMotion: "reduce", browserVersion: "140.0" };
  const snapshot = { nodes: [] };
  const dir = await fsp.mkdtemp(path.join(os.tmpdir(), "faifocode-engine-compare-"));
  try {
    const result = await compareSnapshots({
      referenceSnapshot: snapshot,
      candidateSnapshot: snapshot,
      referenceCapture: { environment: { ...environment, browserEngine: "chrome" } },
      candidateCapture: { environment: { ...environment, browserEngine: "bundled" } },
      diffPath: path.join(dir, "diff.png"),
    });
    assert.equal(result.status, "blocked");
    assert.deepEqual(result.environmentMismatch, ["browserEngine"]);
  } finally {
    await fsp.rm(dir, { recursive: true, force: true });
  }
});

test("package-runtime refuses dangerous --out directories", async () => {
  const { execFileSync } = await import("node:child_process");
  const os = await import("node:os");
  const path = await import("node:path");
  const { fileURLToPath } = await import("node:url");
  const appDir = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
  const check = (out) => {
    try {
      execFileSync(process.execPath, [path.join(appDir, "scripts", "package-runtime.mjs"), "--out", out], {
        env: { PATH: process.env.PATH, HOME: os.homedir(), TMPDIR: os.tmpdir(), FAIFOCODE_PACKAGE_RUNTIME_CHECK_OUT_ONLY: "1" },
        stdio: "pipe",
      });
      return 0;
    } catch (error) {
      return error.status;
    }
  };
  for (const out of [" ", "/", os.homedir(), path.dirname(os.homedir()), path.resolve(appDir, "..", ".."), appDir, os.tmpdir()]) {
    assert.equal(check(out), 3, out);
  }
  assert.equal(check(path.join(os.tmpdir(), "faifocode-stage-check", "faifocode-browser")), 0);
});


test("Settings probe follows engine selection and never installs a browser", async () => {
  for (const available of [{ chrome: "/chrome" }, { msedge: "/edge" }, { cached: "/cached" }]) {
    const probes = fakeProbes(available);
    const result = await probeEngine({ env: {}, probes });
    assert.equal(result.available, true);
    assert.equal(result.downloadRequired, false);
    assert.ok(!probes.calls.some((call) => call.startsWith("install:")));
  }
  const probes = fakeProbes();
  assert.deepEqual((await probeEngine({ env: {}, probes })).downloadRequired, true);
  assert.equal((await probeEngine({ env: { FAIFOCODE_BROWSER_DOWNLOAD: "0" }, probes })).available, false);
  assert.equal((await probeEngine({ env: { FAIFOCODE_BROWSER_ENGINE: "chrome" }, probes })).available, false);
  assert.equal((await probeEngine({ env: { FAIFOCODE_BROWSER_ENGINE: "playwright" }, probes })).available, false);
  assert.equal((await probeEngine({ env: { FAIFOCODE_BROWSER_ENGINE: "invalid" }, probes })).available, false);
  assert.ok(!probes.calls.some((call) => call.startsWith("install:")));
});
