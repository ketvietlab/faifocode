import { execFile } from "node:child_process";
import fs from "node:fs/promises";
import path from "node:path";
import { promisify } from "node:util";

export async function displayAvailable() {
  if (process.platform === "linux") return Boolean(process.env.DISPLAY || process.env.WAYLAND_DISPLAY);
  if (process.platform === "darwin") {
    const consoleDevice = await fs.stat("/dev/console").catch(() => null);
    // The login screen owns the console as root until a desktop session signs in.
    if (consoleDevice?.uid === 0) return false;
  }
  if (process.platform === "win32") {
    // Chrome can create a window in a Windows service session, where the user cannot see it.
    const powershell = path.join(process.env.SystemRoot ?? "C:\\Windows", "System32", "WindowsPowerShell", "v1.0", "powershell.exe");
    const result = await promisify(execFile)(powershell, [
      "-NoProfile", "-NonInteractive", "-Command", "(Get-Process -Id $PID).SessionId",
    ], { timeout: 5_000, windowsHide: true }).catch(() => null);
    if (result?.stdout.trim() === "0") return false;
  }
  // The real launch still has to prove it can create a window.
  return true;
}

// Playwright 1.63 has no public option to create its Chromium pages in the background.
// Use its in-process browser's CDP connection so the same rule covers both public newPage
// calls and temporary pages Playwright opens to save or restore storage. Site popups do
// not go through this command. This adapter is per browser, never shared with headless runs.
export class BrowserWindow {
  constructor(browser) {
    const cdp = browser._connection?.toImpl?.(browser)?._session;
    if (typeof cdp?.send !== "function") throw new Error("Playwright cannot open Chrome tabs in the background");
    const send = cdp.send.bind(cdp);
    cdp.send = (method, params, ...rest) => {
      const background = method === "Target.createTarget" && params?.browserContextId;
      return send(method, background ? { ...params, background: true } : params, ...rest);
    };
  }

  async bounds(page) {
    const cdp = await page.context().newCDPSession(page);
    try {
      const { bounds } = await cdp.send("Browser.getWindowForTarget");
      return bounds;
    } finally {
      await cdp.detach().catch(() => {});
    }
  }
}
