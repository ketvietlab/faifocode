// SPDX-License-Identifier: MPL-2.0
// The one way a file from outside the browser becomes evidence: a PNG that the native app left
// in a directory only this user can reach.
import { constants } from "node:fs";
import fs from "node:fs/promises";
import path from "node:path";
import { assertApi } from "./errors.mjs";
import { assertWindowsPrivate, MAX_CAPTURE_BYTES } from "./windows-access.mjs";

const MAX_BYTES = BigInt(MAX_CAPTURE_BYTES);
const OUTSIDE = "Native capture must be a PNG inside the private capture directory";
const CHANGED = "Native capture changed while it was being checked";

// Windows has no user ids here; assertWindowsPrivate reads the real owner.
const ownedByUser = (stat) => process.getuid?.() === undefined || stat.uid === BigInt(process.getuid());
// Full file ids do not fit in a Number, so every stat here is a bigint one.
const exactStat = (file) => fs.lstat(file, { bigint: true }).catch(() => null);
const sameFile = (left, right) => Boolean(left && right && left.dev === right.dev && left.ino === right.ino);
// Mode bits guard the directory elsewhere; on Windows the access lists do, file by file.
const platformCheck = process.platform === "win32" ? assertWindowsPrivate : async () => {};

/** The path of `file` below `base`, or "" when it is not below it. */
function below(base, file) {
  const relative = path.relative(base, file);
  const outside = relative === ".." || relative.startsWith(`..${path.sep}`) || path.isAbsolute(relative);
  return outside ? "" : relative;
}

// realpath takes a junction out of a path before anything looks at it, so on Windows the path is
// first walked as the caller gave it, from the capture directory down to the PNG. A junction above
// the directory is not the caller's choice and is left alone.
async function walkGivenPath(bases, candidatePath) {
  const target = path.resolve(candidatePath);
  const base = bases.find((each) => below(each, target));
  assertApi(base, "INVALID_NATIVE_CAPTURE", OUTSIDE);
  let item = base;
  for (const part of below(base, target).split(path.sep)) {
    item = path.join(item, part);
    assertApi(!(await exactStat(item))?.isSymbolicLink(), "INVALID_NATIVE_CAPTURE",
      `Native capture directory and PNG must not be a link or other reparse point: ${item}`);
  }
  return below(base, target);
}

/** The bytes of a native-app PNG, read from the same file that passed the checks. */
export async function readNativeCapture(root, candidatePath,
  { checkAccess = platformCheck, checkLinks = process.platform === "win32" } = {}) {
  const rootStat = await exactStat(root);
  assertApi(rootStat?.isDirectory() && !rootStat.isSymbolicLink() && ownedByUser(rootStat) &&
    (process.platform === "win32" || (rootStat.mode & 0o077n) === 0n),
  "INVALID_NATIVE_CAPTURE", "Native capture directory must be private and owned by this user");
  const rootPath = await fs.realpath(root);
  const given = checkLinks ? await walkGivenPath([path.resolve(root), rootPath], candidatePath) : "";
  const filePath = await fs.realpath(candidatePath).catch(() => "");
  // What was walked and what the system resolves must be the same place.
  assertApi(filePath.startsWith(`${rootPath}${path.sep}`) && filePath.endsWith(".png") &&
    (!given || path.relative(path.join(rootPath, given), filePath) === ""),
  "INVALID_NATIVE_CAPTURE", OUTSIDE);
  const fileStat = await exactStat(candidatePath);
  assertApi(fileStat?.isFile() && !fileStat.isSymbolicLink() && fileStat.size <= MAX_BYTES && ownedByUser(fileStat),
    "INVALID_NATIVE_CAPTURE", "Native capture must be a regular, user-owned PNG under 20 MB");

  // Not following a link or waiting on a pipe that took the file's place; Windows has neither flag.
  const flags = constants.O_RDONLY | (constants.O_NOFOLLOW ?? 0) | (constants.O_NONBLOCK ?? 0);
  const handle = await fs.open(filePath, flags).catch(() => null);
  assertApi(handle, "INVALID_NATIVE_CAPTURE", "Native capture cannot be opened");
  try {
    const opened = await handle.stat({ bigint: true });
    assertApi(opened.isFile() && opened.size <= MAX_BYTES, "INVALID_NATIVE_CAPTURE", CHANGED);
    const buffer = Buffer.alloc(Number(opened.size));
    let length = 0;
    while (length < buffer.length) {
      const { bytesRead } = await handle.read(buffer, length, buffer.length - length, length);
      if (!bytesRead) break;
      length += bytesRead;
    }
    const bytes = buffer.subarray(0, length);
    // The root, every folder below it that leads to the file, and the file: Windows lets a full
    // path pass a parent's access list by.
    const parts = path.relative(rootPath, filePath).split(path.sep);
    await checkAccess([rootPath, ...parts.map((_, index) => path.join(rootPath, ...parts.slice(0, index + 1)))], bytes);
    // The checks went by path and the bytes came from the handle: both must still be one file.
    // Windows also has PowerShell's hash of the file it checked, compared with these bytes.
    assertApi(sameFile(opened, await exactStat(filePath)) && sameFile(rootStat, await exactStat(root)),
      "INVALID_NATIVE_CAPTURE", CHANGED);
    return bytes;
  } finally {
    await handle.close();
  }
}
