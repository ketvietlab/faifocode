import assert from "node:assert/strict";
import path from "node:path";
import test from "node:test";

import { pathContains } from "../scripts/path-contains.mjs";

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
