// SPDX-License-Identifier: MPL-2.0
// The one way a file from outside the browser becomes evidence: a PNG that the native app left
// in a directory only this user can reach.
import { constants } from "node:fs";
import fs from "node:fs/promises";
import path from "node:path";
import { assertApi } from "./errors.mjs";
import { assertWindowsPrivate } from "./windows-access.mjs";

const MAX_BYTES = 20_000_000n;

// Windows has no user ids here; assertWindowsPrivate reads the real owner.
const ownedByUser = (stat) => process.getuid?.() === undefined || stat.uid === BigInt(process.getuid());
// Full file ids do not fit in a Number, so every stat here is a bigint one.
const exactStat = (file) => fs.lstat(file, { bigint: true }).catch(() => null);
const sameFile = (left, right) => Boolean(left && right && left.dev === right.dev && left.ino === right.ino);
// Mode bits guard the directory elsewhere; on Windows the access lists do, file by file.
const platformCheck = process.platform === "win32" ? assertWindowsPrivate : async () => {};

/** The bytes of a native-app PNG, read from the same file that passed the checks. */
export async function readNativeCapture(root, candidatePath, { checkAccess = platformCheck } = {}) {
  const rootStat = await exactStat(root);
  assertApi(rootStat?.isDirectory() && !rootStat.isSymbolicLink() && ownedByUser(rootStat) &&
    (process.platform === "win32" || (rootStat.mode & 0o077n) === 0n),
  "INVALID_NATIVE_CAPTURE", "Native capture directory must be private and owned by this user");
  const rootPath = await fs.realpath(root);
  const filePath = await fs.realpath(candidatePath).catch(() => "");
  assertApi(filePath.startsWith(`${rootPath}${path.sep}`) && filePath.endsWith(".png"),
    "INVALID_NATIVE_CAPTURE", "Native capture must be a PNG inside the private capture directory");
  const fileStat = await exactStat(candidatePath);
  assertApi(fileStat?.isFile() && !fileStat.isSymbolicLink() && fileStat.size <= MAX_BYTES && ownedByUser(fileStat),
    "INVALID_NATIVE_CAPTURE", "Native capture must be a regular, user-owned PNG under 20 MB");

  // Not following a link or waiting on a pipe that took the file's place; Windows has neither flag.
  const flags = constants.O_RDONLY | (constants.O_NOFOLLOW ?? 0) | (constants.O_NONBLOCK ?? 0);
  const handle = await fs.open(filePath, flags).catch(() => null);
  assertApi(handle, "INVALID_NATIVE_CAPTURE", "Native capture cannot be opened");
  try {
    const opened = await handle.stat({ bigint: true });
    // The root, every folder below it that leads to the file, and the file: Windows lets a full
    // path pass a parent's access list by.
    const parts = path.relative(rootPath, filePath).split(path.sep);
    await checkAccess([rootPath, ...parts.map((_, index) => path.join(rootPath, ...parts.slice(0, index + 1)))]);
    // The checks went by path and the bytes come from the handle: both must still be one file.
    assertApi(opened.isFile() && opened.size <= MAX_BYTES && sameFile(opened, await exactStat(filePath)) &&
      sameFile(rootStat, await exactStat(root)),
    "INVALID_NATIVE_CAPTURE", "Native capture changed while it was being checked");
    const bytes = Buffer.alloc(Number(opened.size));
    let length = 0;
    while (length < bytes.length) {
      const { bytesRead } = await handle.read(bytes, length, bytes.length - length, length);
      if (!bytesRead) break;
      length += bytesRead;
    }
    return bytes.subarray(0, length);
  } finally {
    await handle.close();
  }
}
