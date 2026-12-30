import { launchBrowser } from "./browser-run.mjs";
import { displayAvailable } from "./browser-window.mjs";
import { enginePreference, sandboxUnavailable, selectEngine } from "./engine.mjs";
import { BrowserApiError } from "./errors.mjs";

async function launchEngine(engine, headed) {
  try {
    // Playwright supplies a fresh profile for every launch, including native windows.
    const launched = await launchBrowser({ executablePath: engine.executablePath ?? undefined, headed });
    return { ...launched, engine };
  } catch (error) {
    if (error?.data?.reason === "sandbox") throw sandboxUnavailable(engine);
    if (engine.name === "playwright" && /Executable doesn't exist/.test(String(error?.message))) {
      throw new BrowserApiError("BROWSER_UNAVAILABLE", "Playwright Chromium is not installed; run `npm run install:browser` or use FAIFOCODE_BROWSER_ENGINE=auto");
    }
    throw error;
  }
}

export async function launchSelectedBrowser(engineOptions, windowRequested) {
  const preference = enginePreference({ FAIFOCODE_BROWSER_ENGINE: engineOptions.preference });
  const select = (preference) => selectEngine({ ...engineOptions, preference, probes: engineOptions.probes ?? undefined });
  const engine = await select(preference);
  if (!windowRequested) return launchEngine(engine, false);

  let fallbackReason;
  if (!(await displayAvailable())) fallbackReason = "no-display";
  else if (!engine.executablePath) fallbackReason = "no-window-engine";
  else {
    // Auto may try the remaining engines. An explicit engine controls both modes.
    const order = ["chrome", "msedge", "bundled"];
    const remaining = preference === "auto" ? order.slice(order.indexOf(engine.name) + 1) : [];
    for (const name of [engine.name, ...remaining]) {
      const candidate = name === engine.name ? engine : await select(name).catch(() => null);
      if (!candidate) continue;
      const launched = await launchEngine(candidate, true).catch(() => null);
      if (launched) return { ...launched, mode: { mode: "window" } };
    }
    fallbackReason = "window-launch-failed";
  }
  const launched = await launchEngine(engine, false);
  return { ...launched, mode: { mode: "headless", fallback_reason: fallbackReason } };
}
