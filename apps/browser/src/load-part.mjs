import { BrowserApiError } from "./errors.mjs";
import { redactText } from "./redaction.mjs";

/**
 * Loads a part of the server that only a browser session needs. Every conversation starts a server
 * and most never open a browser, so what is large stays out of memory until then: Playwright
 * (some 75 MB) and node:http, which the origin proxy uses (some 13 MB).
 * Node loads a module once, however many callers wait for it.
 */
export async function loadPart(name, load) {
  try {
    return await load();
  } catch (error) {
    const reason = redactText(String(error?.message ?? error).split("\n")[0], 200);
    throw new BrowserApiError("BROWSER_UNAVAILABLE", `The browser server could not load ${name}: ${reason}`, { reason: "load" });
  }
}
