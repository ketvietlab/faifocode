import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";

import { outputRefusal, pathContains } from "../scripts/output-guard.mjs";

test("a directory contains itself and what is under it", () => {
  assert.equal(pathContains("/work", "/work", path.posix), true);
  assert.equal(pathContains("/work", "/work/build/out", path.posix), true);
  assert.equal(pathContains("/work", "/work/..notes", path.posix), true);
});

test("a directory does not contain its parent or a sibling", () => {
  assert.equal(pathContains("/work/build", "/work", path.posix), false);
  assert.equal(pathContains("/work/build", "/work/source", path.posix), false);
});

test("a Windows directory contains nothing on another drive", () => {
  assert.equal(pathContains("D:\\a\\build\\out", "C:\\Users\\dev", path.win32), false);
  assert.equal(pathContains("C:\\Users", "C:\\Users\\dev", path.win32), true);
});

const protectedDirs = { repository: "C:\\dev\\repo", home: "C:\\Users\\dev", others: ["C:\\Temp"] };

// Windows paths on any host: `junctions` maps a junction to where it leads.
function windows(junctions = {}, missing = []) {
  const realpath = (file) => {
    if (missing.includes(file)) throw Object.assign(new Error("missing"), { code: "ENOENT" });
    for (const [link, target] of Object.entries(junctions)) {
      if (file === link || file.startsWith(`${link}\\`)) return path.win32.join(target, file.slice(link.length));
    }
    return file;
  };
  return { flavour: path.win32, realpath };
}

test("an output on another drive is accepted", () => {
  assert.equal(outputRefusal("D:\\a\\build\\runtime", protectedDirs, windows()), null);
  const missing = "D:\\a\\build\\new";
  assert.equal(outputRefusal(missing, protectedDirs, windows({}, [missing])), null);
});

test("a junction from another drive to a parent of the repository is refused", () => {
  assert.match(
    outputRefusal("D:\\link", protectedDirs, windows({ "D:\\link": "C:\\dev" })),
    /contains the repository/,
  );
});

test("a junction above the output is followed", () => {
  const junctions = windows({ "D:\\c": "C:\\" });
  assert.match(outputRefusal("D:\\c\\dev", protectedDirs, junctions), /contains the repository/);
  assert.match(outputRefusal("D:\\c\\Users", protectedDirs, junctions), /contains the home directory/);
  assert.match(outputRefusal("D:\\c\\Temp", protectedDirs, junctions), /Refusing/);
  assert.match(outputRefusal("D:\\c", protectedDirs, junctions), /Refusing/);
});

test("a repository reached through a junction is protected where it really is", () => {
  const protectedByLink = { ...protectedDirs, repository: "D:\\work\\repo" };
  assert.match(
    outputRefusal("C:\\dev", protectedByLink, windows({ "D:\\work": "C:\\dev" })),
    /contains the repository/,
  );
});

test("an output that cannot be resolved is not replaced", () => {
  const realpath = () => {
    throw Object.assign(new Error("denied"), { code: "EPERM" });
  };
  assert.throws(() => outputRefusal("D:\\a", protectedDirs, { flavour: path.win32, realpath }), /denied/);
});

// The host's own links: a junction on Windows, a symbolic link elsewhere.
test("a real link to a parent of the repository is refused", (t) => {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "faifocode-output-guard-"));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));
  const parent = path.join(root, "work");
  const repository = path.join(parent, "repo");
  const home = path.join(root, "home");
  const elsewhere = path.join(root, "elsewhere");
  for (const dir of [repository, home, path.join(elsewhere, "runtime")]) fs.mkdirSync(dir, { recursive: true });
  fs.symlinkSync(parent, path.join(elsewhere, "parent"), "junction");
  fs.symlinkSync(root, path.join(elsewhere, "root"), "junction");
  const dirs = { repository, home };

  assert.match(outputRefusal(path.join(elsewhere, "parent"), dirs), /contains the repository/);
  assert.match(outputRefusal(path.join(elsewhere, "root", "work"), dirs), /contains the repository/);
  assert.equal(outputRefusal(path.join(elsewhere, "runtime"), dirs), null);
  assert.equal(outputRefusal(path.join(elsewhere, "not-yet-there"), dirs), null);
});
