// One SHA-256 for everything below a directory: each entry's path, kind, content or link
// target, and whether its owner may run it. A file more, less or different changes it.
import { createHash } from "node:crypto";
import fs from "node:fs";
import path from "node:path";

const BUFFER = 1 << 20;

function hashFile(file, buffer) {
  const hash = createHash("sha256");
  const descriptor = fs.openSync(file, fs.constants.O_RDONLY | (fs.constants.O_NOFOLLOW ?? 0));
  try {
    for (let read; (read = fs.readSync(descriptor, buffer)) > 0;) hash.update(buffer.subarray(0, read));
  } finally {
    fs.closeSync(descriptor);
  }
  return hash.digest("hex");
}

/**
 * Throws when `root` is not a directory itself, or holds anything but directories, files and
 * links that stay inside it. `executableBits` is false for a Windows build, which has none.
 */
export function hashTree(root, { executableBits = true } = {}) {
  if (!fs.lstatSync(root).isDirectory()) throw new Error("The browser folder is not a directory");
  const realRoot = fs.realpathSync(root);
  const buffer = Buffer.allocUnsafe(BUFFER);
  const lines = [];
  const visit = (directory) => {
    for (const { name } of fs.readdirSync(path.join(root, directory), { withFileTypes: true })) {
      const relative = directory ? `${directory}/${name}` : name;
      const file = path.join(root, relative);
      const stat = fs.lstatSync(file);
      if (stat.isDirectory()) {
        lines.push(JSON.stringify([relative, "directory"]));
        visit(relative);
      } else if (stat.isSymbolicLink()) {
        const target = fs.readlinkSync(file);
        const inside = path.relative(realRoot, fs.realpathSync(file));
        if (path.isAbsolute(target) || path.isAbsolute(inside) || inside.split(path.sep)[0] === "..") {
          throw new Error(`The link ${relative} leaves the browser folder`);
        }
        lines.push(JSON.stringify([relative, "link", target]));
      } else if (stat.isFile()) {
        const executable = executableBits && (stat.mode & 0o100) !== 0;
        lines.push(JSON.stringify([relative, executable ? "executable" : "file", hashFile(file, buffer)]));
      } else {
        throw new Error(`${relative} is neither a file, a directory nor a link`);
      }
    }
  };
  visit("");
  // By code unit, so that the order does not depend on the language of the computer.
  lines.sort((a, b) => (a < b ? -1 : a > b ? 1 : 0));
  return createHash("sha256").update(lines.join("\n")).digest("hex");
}
