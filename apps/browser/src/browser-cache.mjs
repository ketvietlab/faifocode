// The Chrome for Testing that FaifoCode downloads: fetched, checked and kept.
//
// chrome-for-testing.json pins the size and SHA-256 of every archive, and one SHA-256 of the
// files it unpacks to. An archive is checked before it is unpacked. The unpacked files are
// checked each time before they are used, so neither the INSTALLATION_COMPLETE marker nor the
// place they came from has to be trusted.
//
//   <cache>/chromium-<revision>/          the browser, only ever moved here complete
//   <cache>/.faifocode-install-XXXXXX/    a download at work, or what a killed one left
//   <cache>/__dirlock                     Playwright's install lock
//
// FaifoCode versions before the pins share this folder. They use a browser that has the marker,
// and delete one without it; hence the marker is still written.
import { execFile } from "node:child_process";
import { createHash } from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { promisify } from "node:util";
import { hashTree } from "./file-tree.mjs";

const STAGING = ".faifocode-install-";
const MARKER = "INSTALLATION_COMPLETE";
const ATTEMPTS = 3;
const SOCKET_TIMEOUT_MS = 30_000;

/** `reason` says what went wrong: engine.mjs turns it into the message a person reads. */
export class InstallError extends Error {
  constructor(reason, message, options) {
    super(message, options);
    this.name = "InstallError";
    this.reason = reason;
  }
}

/** The key of this computer in chrome-for-testing.json; undefined when there is no build for it. */
export function pinnedPlatform({ platform = process.platform, arch = process.arch } = {}) {
  return {
    "darwin-arm64": "mac-arm64",
    "darwin-x64": "mac-x64",
    "linux-x64": "linux64",
    "linux-arm64": "linux-arm64",
    "win32-x64": "win64",
  }[`${platform}-${arch}`];
}

export const treeOptions = (platform) => ({ executableBits: platform !== "win64" });

/**
 * "missing", "ready" or "mismatch" for the browser in `directory`. `build` is
 * { platform, folder, tree }: the folder inside the archive and the hash of its files.
 */
export function inspectBrowser(directory, build) {
  const root = path.join(directory, build.folder);
  if (!fs.lstatSync(directory, { throwIfNoEntry: false })) return "missing";
  try {
    if (!fs.lstatSync(directory).isDirectory()) return "mismatch";
    if (hashTree(root, treeOptions(build.platform)) !== build.tree) return "mismatch";
  } catch {
    return "mismatch"; // Incomplete, unreadable, or something that is never in an archive.
  }
  return "ready";
}

/** Keeps FaifoCode versions before the pins from deleting this browser while it runs. */
export function writeMarker(directory) {
  try {
    fs.writeFileSync(path.join(directory, MARKER), "", { flag: "wx" });
  } catch {
    // It is there already, or an older FaifoCode is just replacing the folder.
  }
}

const isInside = (file, directory) => file === directory || file.startsWith(directory + path.sep);

// Windows lets a folder be moved while a program runs from it, but not that program be written to.
function hasLockedFile(directory) {
  if (!fs.statSync(directory).isDirectory()) return false; // A file in its place is just replaced.
  for (const entry of fs.readdirSync(directory, { recursive: true, withFileTypes: true })) {
    if (!entry.isFile()) continue;
    try {
      fs.closeSync(fs.openSync(path.join(entry.parentPath, entry.name), "r+"));
    } catch (error) {
      if (error.code === "EBUSY") return true;
      throw error;
    }
  }
  return false;
}

/** Whether a process runs a program from `directory`. Throws when that cannot be found out. */
export async function isInUse(directory) {
  if (!fs.existsSync(directory)) return false;
  if (process.platform === "win32") return hasLockedFile(directory);
  const real = fs.realpathSync(directory);
  const programs = [];
  if (process.platform === "linux") {
    for (const pid of fs.readdirSync("/proc")) {
      if (!/^\d+$/.test(pid)) continue;
      try {
        programs.push(fs.readlinkSync(`/proc/${pid}/exe`));
      } catch {
        // It ended, or it belongs to someone else, who cannot read this folder.
      }
    }
  } else {
    const { stdout } = await promisify(execFile)(
      "/usr/sbin/lsof",
      ["-nP", "-w", "-u", String(process.getuid()), "-a", "-d", "txt", "-Fn"],
      { maxBuffer: 2 ** 28 },
    ).catch((error) => ({ stdout: error.stdout ?? "" })); // It also fails for a process that just ended.
    for (const line of stdout.split("\n")) if (line.startsWith("n")) programs.push(line.slice(1));
  }
  // At least this very process must show up, or the list says nothing.
  if (!programs.includes(fs.realpathSync(process.execPath))) throw new Error("The running programs could not be listed");
  return programs.some((program) => isInside(program, real));
}

const inUseError = (directory) =>
  new InstallError("in-use", `A browser is still running from ${directory}`);

// Moves an unusable browser out of the way, unless something runs from it.
async function setAside(directory, target) {
  if (await isInUse(directory)) throw inUseError(directory);
  try {
    fs.renameSync(directory, target);
  } catch (error) {
    if (process.platform === "win32" && ["EPERM", "EACCES", "EBUSY"].includes(error.code)) throw inUseError(directory);
    throw error;
  }
  // One that started just before the move is found at its new place.
  if (await isInUse(target).catch(() => true)) {
    fs.renameSync(target, directory);
    throw inUseError(directory);
  }
}

async function removeStaging(cacheDir) {
  for (const name of fs.readdirSync(cacheDir)) {
    if (!name.startsWith(STAGING)) continue;
    const directory = path.join(cacheDir, name);
    try {
      if (!(await isInUse(directory))) fs.rmSync(directory, { recursive: true, force: true, maxRetries: 3 });
    } catch {
      // Left for the next time.
    }
  }
}

function download(url, file, { size, sha256 }, httpRequest) {
  return new Promise((resolve, reject) => {
    const mismatch = (what) => new InstallError("checksum", `The download has another ${what} than the pinned build`);
    let fail = reject;
    httpRequest({ url, socketTimeout: SOCKET_TIMEOUT_MS }, (response) => {
      if (response.statusCode !== 200) {
        response.resume();
        reject(new Error(`the server answered ${response.statusCode}`));
        return;
      }
      const hash = createHash("sha256");
      const output = fs.createWriteStream(file, { flags: "wx", mode: 0o600 });
      let received = 0;
      let failure = null;
      fail = (error) => {
        failure ??= error; // Closing the connection reports an error of its own.
        response.destroy();
        output.destroy();
      };
      response.on("data", (chunk) => {
        received += chunk.length;
        if (received > size) fail(mismatch("size"));
        else hash.update(chunk);
      });
      response.on("aborted", () => fail(new Error("the connection was closed early")));
      response.on("error", fail);
      output.on("error", fail);
      output.on("finish", () => {
        if (received !== size) failure ??= mismatch("size");
        else if (hash.digest("hex") !== sha256) failure ??= mismatch("SHA-256");
      });
      // Not before: the next attempt creates the same file, and this one may still be opening it.
      output.on("close", () => (failure ? reject(failure) : resolve()));
      response.pipe(output);
    }, (error) => fail(error));
  });
}

/**
 * Leaves the pinned browser in `directory`, a child of `cacheDir`, and downloads it only when
 * it is not there. `build` adds { size, sha256 } of the archive to what inspectBrowser takes;
 * `urls` are tried in turn. The last argument holds Playwright's helpers.
 */
export async function installBrowser({ cacheDir, directory, build, urls, log = () => {} }, { lock, httpRequest, extractZip }) {
  fs.mkdirSync(cacheDir, { recursive: true, mode: 0o700 });
  fs.chmodSync(cacheDir, 0o700);
  let compromised = null;
  const release = await lock(cacheDir, {
    lockfilePath: path.join(cacheDir, "__dirlock"),
    retries: { retries: 20, factor: 1.27579 }, // Ten minutes, as Playwright waits.
    onCompromised: (error) => { compromised = error; },
  });
  try {
    // Another FaifoCode may have finished it while this one waited.
    const state = inspectBrowser(directory, build);
    if (state === "ready") {
      writeMarker(directory);
      return;
    }
    await removeStaging(cacheDir);
    if (state === "mismatch") {
      log(`The browser in ${directory} does not match the pinned build and is replaced`);
      if (await isInUse(directory)) throw inUseError(directory); // Before a long download.
    }
    const staging = fs.mkdtempSync(path.join(cacheDir, STAGING));
    try {
      const archive = path.join(staging, "browser.zip");
      for (let attempt = 1; ; attempt += 1) {
        const url = urls[(attempt - 1) % urls.length];
        try {
          log(`Downloading ${url}`);
          await download(url, archive, build, httpRequest);
          break;
        } catch (error) {
          fs.rmSync(archive, { force: true });
          if (attempt >= ATTEMPTS || error.code === "ENOSPC") throw error;
          log(`Attempt ${attempt} failed: ${error.message}`);
        }
      }
      const fresh = path.join(staging, "browser");
      await extractZip(archive, { dir: fresh });
      fs.rmSync(archive);
      if (inspectBrowser(fresh, build) !== "ready") {
        throw new InstallError("checksum", "The unpacked browser does not match the pinned build");
      }
      writeMarker(fresh);
      if (compromised) throw compromised;
      if (fs.lstatSync(directory, { throwIfNoEntry: false })) await setAside(directory, path.join(staging, "old"));
      fs.renameSync(fresh, directory);
    } finally {
      fs.rmSync(staging, { recursive: true, force: true, maxRetries: 3 });
    }
  } finally {
    await release().catch(() => {});
  }
}
