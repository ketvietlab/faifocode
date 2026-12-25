// Child process used by engine.mjs. Playwright fixes its browser registry
// directory from PLAYWRIGHT_BROWSERS_PATH when it loads, so the FaifoCode cache is
// handled in a separate process instead of mutating the server's environment.
//   --probe    check the Chrome for Testing in the cache; downloads and deletes nothing
//   --install  download it when it is not there or does not match the pinned build
//   --where    print {"executable","directory"} (tests; no side effects)
//
// Prints one line of JSON: {"executable"} (null when there is none), or {"reason","message"}
// and exit code 1. browser-cache.mjs does the work and says what is checked.
import fs from "node:fs";
import { createRequire } from "node:module";
import { InstallError, inspectBrowser, installBrowser, pinnedPlatform, writeMarker } from "./browser-cache.mjs";

const require = createRequire(import.meta.url);
const mode = process.argv[2];
const cacheDir = process.env.PLAYWRIGHT_BROWSERS_PATH;
if (!cacheDir || !["--probe", "--install", "--where"].includes(mode)) {
  process.stderr.write("usage: PLAYWRIGHT_BROWSERS_PATH=<dir> engine-installer.mjs --probe|--install|--where\n");
  process.exit(2);
}

const { registry: { registry }, utils } = require("playwright-core/lib/coreBundle");
const pins = JSON.parse(fs.readFileSync(new URL("./chrome-for-testing.json", import.meta.url), "utf8"));
const answer = (value) => process.stdout.write(`${JSON.stringify(value)}\n`);

try {
  const browser = registry.findExecutable("chromium");
  const { directory } = browser;
  const executable = browser.executablePath() ?? null;
  const platform = pinnedPlatform();
  if (mode === "--where") {
    answer({ executable, directory });
  } else {
    const pin = pins.platforms[platform];
    if (!pin || !executable || !browser.downloadURLs?.length || pins.revision !== browser.revision) {
      throw new InstallError("unsupported", "FaifoCode has no Chrome for Testing for this system");
    }
    const build = { ...pin, platform };
    if (mode === "--install") {
      const log = (message) => process.stderr.write(`${message}\n`);
      await installBrowser({ cacheDir, directory, build, urls: browser.downloadURLs, log }, utils);
      answer({ executable });
    } else {
      const state = inspectBrowser(directory, build);
      if (state === "mismatch") {
        throw new InstallError("mismatch", `The browser in ${directory} does not match the pinned build`);
      }
      if (state === "ready") writeMarker(directory);
      answer({ executable: state === "ready" ? executable : null });
    }
  }
} catch (error) {
  answer({ reason: error?.reason ?? "failed", message: String(error?.message ?? error).split("\n")[0] });
  process.exitCode = 1;
}
