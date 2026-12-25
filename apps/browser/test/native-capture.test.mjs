// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { readNativeCapture } from "../src/native-capture.mjs";
import { assertWindowsPrivate, judgeAccess, parseAccessReport, restrictCommand } from "../src/windows-access.mjs";

const windows = process.platform === "win32";
const onWindows = { skip: windows ? false : "Windows access lists" };
const refused = (pattern) => (error) => error.code === "INVALID_NATIVE_CAPTURE" && pattern.test(error.message);
const UNCHECKED = /Cannot check who can access/;
const SHARED = /lets another account access it/;
const LINK = /link or other reparse point/;

const ME = "S-1-5-21-1-2-3-1007";
const OTHER = "S-1-5-21-1-2-3-1008";
const SYSTEM = "S-1-5-18";
const ADMINS = "S-1-5-32-544";
const item = (aces, owner = ME, reparse = 0) => `ITEM ${reparse} ${owner}${aces ? ` ${aces}` : ""}`;
const PICTURE = Buffer.from("picture");
const HASH = createHash("sha256").update(PICTURE).digest("hex").toUpperCase();
const CONTENT = `CONTENT ${PICTURE.length} ${HASH}`;
const lines = (...all) => [`USER ${ME}`, `OWNER ${ADMINS}`, ...all, "END", ""].join("\r\n");
const report = (...items) => lines(...items, CONTENT);
const PRIVATE = `A:${ME}:0 A:${SYSTEM}:0 A:${ADMINS}:0`;
const judge = (line, bytes = PICTURE) =>
  judgeAccess(parseAccessReport(report(line), 1), ["C:\\a\\x.png"], bytes);
const fail = (line, pattern) => assert.throws(() => judge(line), (error) => {
  assert.ok(refused(pattern)(error), error.message);
  return true;
});

test("only a complete report of the expected shape is read", () => {
  assert.ok(parseAccessReport(report(item(PRIVATE), item("NULL")), 2));
  assert.ok(parseAccessReport(report(item("")), 1));
  for (const text of [
    "", "END", report(), report(item(PRIVATE), item(PRIVATE)),
    report(item(PRIVATE)).replace("END", ""), `${report(item(PRIVATE))}more`,
    report(item("A:everyone:0")), report(item(`X:${ME}:0`)), report(item(`${PRIVATE} junk`)),
    report(`ITEM 0 ${PRIVATE}`), report(item(PRIVATE, "")),
    lines(item(PRIVATE)), lines(item(PRIVATE), `CONTENT 7 ${HASH.slice(1)}`), lines(item(PRIVATE), "CONTENT"),
  ]) assert.equal(parseAccessReport(text, 1), null, JSON.stringify(text));
});

test("this user, SYSTEM and Administrators are the only accounts that may have access", () => {
  judge(item(PRIVATE));
  judge(item(PRIVATE, ADMINS)); // the default owner of an elevated token
  judge(item(`A:S-1-3-4:0 A:S-1-3-0:1 ${PRIVATE}`));
  judge(item(`D:S-1-1-0:0 ${PRIVATE}`));
  judge(item("")); // an empty list grants nothing
  for (const sid of ["S-1-1-0", "S-1-5-11", "S-1-5-32-545", OTHER]) {
    fail(item(`A:${sid}:0 ${PRIVATE}`), SHARED);
    fail(item(`A:${sid}:1 ${PRIVATE}`), SHARED);
  }
  fail(item(`A:S-1-3-0:0 ${PRIVATE}`), SHARED);
  fail(item("NULL"), /no access list/);
  fail(item(PRIVATE, OTHER), /belongs to S-1-5-21-1-2-3-1008/);
  fail(item(PRIVATE, SYSTEM), SHARED);
  fail(item(PRIVATE, ME, 1), LINK);
  fail(item(`U ${PRIVATE}`), UNCHECKED);
});

test("an access list counts only for the bytes the caller read", () => {
  judge(item(PRIVATE));
  for (const bytes of [Buffer.from("picturE"), Buffer.from("pictur"), Buffer.alloc(0)]) {
    assert.throws(() => judge(item(PRIVATE), bytes), refused(/changed while it was being checked/));
  }
});

test("only an access problem suggests a command, one that takes any path literally", () => {
  assert.throws(() => judge(item(`A:${OTHER}:0 ${PRIVATE}`)), (error) => error.message.endsWith(
    `icacls 'C:\\a\\x.png' /inheritance:r /grant:r '*${ME}:F' /remove:g '*${OTHER}'`));
  for (const line of [item(PRIVATE, OTHER), item(PRIVATE, ME, 1), item("U")]) {
    assert.throws(() => judge(line), (error) => !error.message.includes("icacls"));
  }
  assert.equal(restrictCommand("C:\\a 'b' \u2019c [1] ảnh $x", { directory: true, user: ME, others: [] }),
    `icacls 'C:\\a ''b'' \u2019\u2019c [1] ảnh $x' /inheritance:r /grant:r '*${ME}:(OI)(CI)F'`);
});

test("a PowerShell that fails, hangs or answers something else refuses the capture", async () => {
  const env = { SystemRoot: "C:\\Windows" };
  const check = (run) => assertWindowsPrivate(["C:\\a"], PICTURE, { env, run });
  let seen;
  await check(async (file, args, options) => {
    seen = { file, args, options };
    return { stdout: report(item(PRIVATE)) };
  });
  assert.equal(seen.file, "C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe");
  assert.equal(seen.options.env.FAIFOCODE_ACL_PATHS, "C:\\a");
  assert.equal(seen.options.timeout, 60_000);
  assert.ok(seen.options.maxBuffer <= 64 * 1024);
  assert.ok(!seen.args.join(" ").includes("C:\\a"), "a path never becomes part of the script");
  for (const [run, pattern] of [
    [async () => { throw Object.assign(new Error("Command failed: secret"), { killed: true }); }, /did not answer in time/],
    [async () => { throw Object.assign(new Error("Command failed: secret"), { code: 1 }); }, /PowerShell failed/],
    [async () => ({ stdout: "WARNING: something" }), /unexpected answer/],
  ]) {
    await assert.rejects(check(run), (error) => refused(UNCHECKED)(error) && pattern.test(error.message) &&
      !/secret|icacls/.test(error.message));
  }
  await assert.rejects(assertWindowsPrivate(["C:\\a"], PICTURE, { env: {} }), refused(UNCHECKED));
});

async function captureRoot(t, prefix = "faifocode-native-") {
  const root = await fs.mkdtemp(path.join(os.tmpdir(), prefix));
  t.after(() => fs.rm(root, { recursive: true, force: true }));
  return root;
}

test("the bytes come from the file that was checked, with every folder leading to it", async (t) => {
  const root = await captureRoot(t);
  const file = path.join(root, "sub", "a.png");
  await fs.mkdir(path.dirname(file));
  await fs.writeFile(file, "picture", { mode: 0o600 });
  let checked;
  let hashed;
  const bytes = await readNativeCapture(root, file, {
    checkAccess: async (paths, read) => { checked = paths; hashed = read; },
  });
  assert.equal(String(bytes), "picture");
  assert.equal(hashed, bytes, "the access check gets the very bytes that are returned");
  const real = await fs.realpath(root);
  assert.deepEqual(checked, [real, path.join(real, "sub"), path.join(real, "sub", "a.png")]);

  await assert.rejects(readNativeCapture(root, file, {
    checkAccess: async () => {
      // Windows lets an open file be renamed away, not renamed over.
      await fs.rename(file, `${file}.old`);
      await fs.writeFile(file, "another");
    },
  }), refused(/changed while it was being checked/));
  await assert.rejects(readNativeCapture(root, file, {
    checkAccess: async () => { throw new Error("no access check, no bytes"); },
  }), /no access check/);
});

test("links in place of the root, a folder or the file are refused", async (t) => {
  const root = await captureRoot(t);
  const outside = await captureRoot(t, "faifocode-outside-");
  await fs.writeFile(path.join(outside, "a.png"), "outside");
  const checkAccess = async () => assert.fail("refused before any access check");
  const link = `${root}-link`;
  // A junction on Windows, which needs no privilege; a symbolic link elsewhere.
  await fs.symlink(root, link, "junction");
  t.after(() => fs.rm(link, { force: true, recursive: false }).catch(() => fs.rmdir(link)));
  await fs.writeFile(path.join(root, "a.png"), "inside", { mode: 0o600 });
  await assert.rejects(readNativeCapture(link, path.join(link, "a.png"), { checkAccess }),
    refused(/directory must be private/));
  await fs.symlink(outside, path.join(root, "sub"), "junction");
  await assert.rejects(readNativeCapture(root, path.join(root, "sub", "a.png"), { checkAccess }),
    refused(windows ? LINK : /inside the private capture directory/));
  try {
    await fs.symlink(path.join(root, "a.png"), path.join(root, "b.png"), "file");
  } catch (error) {
    if (error.code !== "EPERM") throw error;
    t.diagnostic("this account cannot create a file link");
    return;
  }
  await assert.rejects(readNativeCapture(root, path.join(root, "b.png"), { checkAccess }),
    refused(windows ? LINK : /regular, user-owned PNG/));
});

async function junction(t, target, link) {
  await fs.symlink(target, link, "junction");
  t.after(() => fs.rm(link, { force: true }).catch(() => fs.rmdir(link).catch(() => {})));
  return link;
}
// The access lists have tests of their own: these are about the path that was given.
const readGiven = (root, file) => readNativeCapture(root, file, { checkAccess: async () => {}, checkLinks: true });

test("a junction between the directory and the PNG is refused wherever it points", async (t) => {
  const root = await captureRoot(t);
  const outside = await captureRoot(t, "faifocode-outside-");
  const sub = path.join(root, "sub");
  await fs.mkdir(path.join(sub, "deep"), { recursive: true });
  await fs.writeFile(path.join(sub, "deep", "a.png"), "inside", { mode: 0o600 });
  await fs.mkdir(path.join(outside, "deep"));
  await fs.writeFile(path.join(outside, "deep", "a.png"), "outside", { mode: 0o600 });
  const inside = await junction(t, sub, path.join(root, "alias"));
  const self = await junction(t, root, path.join(root, "self"));
  const away = await junction(t, outside, path.join(root, "away"));
  for (const file of [
    path.join(inside, "deep", "a.png"), path.join(self, "sub", "deep", "a.png"), path.join(away, "deep", "a.png"),
  ]) {
    await assert.rejects(readGiven(root, file), refused(LINK));
    if (windows) await assert.rejects(readNativeCapture(root, file), refused(LINK));
  }
  // The other systems keep accepting a path that resolves to a file inside the directory.
  if (!windows) {
    assert.equal(String(await readNativeCapture(root, path.join(inside, "deep", "a.png"),
      { checkAccess: async () => {} })), "inside");
  }
  // Leading in from outside is not a path below the directory.
  const back = await junction(t, sub, path.join(outside, "back"));
  await assert.rejects(readGiven(root, path.join(back, "deep", "a.png")), refused(/inside the private capture directory/));
  assert.equal(String(await readGiven(root, path.join(sub, "deep", "a.png"))), "inside");
});

test("a junction above the capture directory is not held against it", async (t) => {
  const base = await captureRoot(t);
  const outside = await captureRoot(t, "faifocode-outside-");
  await fs.mkdir(path.join(base, "cap"), { mode: 0o700 });
  await fs.writeFile(path.join(base, "cap", "a.png"), "moved", { mode: 0o600 });
  const moved = await junction(t, base, path.join(outside, "up"));
  const root = path.join(moved, "cap");
  assert.equal(String(await readGiven(root, path.join(root, "a.png"))), "moved");
  assert.equal(String(await readGiven(root, path.join(await fs.realpath(root), "a.png"))), "moved");
});

const system32 = (name) => path.join(process.env.SystemRoot, "System32", name);
const powershell = (command) => execFileSync(system32("WindowsPowerShell\\v1.0\\powershell.exe"),
  ["-NoProfile", "-NonInteractive", "-Command", command], { encoding: "utf8" });
const mySid = () => /"(S-1-[\d-]+)"/.exec(execFileSync(system32("whoami.exe"), ["/user", "/fo", "csv", "/nh"], { encoding: "utf8" }))[1];
const icacls = (...args) => execFileSync(system32("icacls.exe"), args, { stdio: "ignore" });

async function privateCapture(t) {
  // Spaces, a quote, brackets and Vietnamese: every one of them has broken a script before.
  const root = await captureRoot(t, "faifocode chụp 'thử' [1] ");
  const me = mySid();
  icacls(root, "/inheritance:r", "/grant:r", `*${me}:(OI)(CI)F`);
  const file = path.join(root, "màn hình 'a' [2].png");
  await fs.writeFile(file, "picture");
  return { root, file, me };
}

/** Runs the command each refusal names until the capture is accepted. */
async function followRemedy(root, file) {
  for (let step = 0; step < 3; step++) {
    try {
      return await readNativeCapture(root, file);
    } catch (error) {
      assert.ok(refused(SHARED)(error), error.message);
      powershell(error.message.slice(error.message.indexOf("icacls ")));
    }
  }
  return readNativeCapture(root, file);
}

test("a private capture on Windows is read, also where Administrators and SYSTEM have access", onWindows, async (t) => {
  const { root, file } = await privateCapture(t);
  assert.equal(String(await readNativeCapture(root, file)), "picture");
  icacls(root, "/grant", `*${SYSTEM}:(OI)(CI)F`, `*${ADMINS}:(OI)(CI)F`);
  icacls(root, "/deny", "*S-1-5-32-546:(OI)(CI)R");
  assert.equal(String(await readNativeCapture(root, file)), "picture");
});

test("a Windows file swapped in after the bytes were read cannot vouch for them", onWindows, async (t) => {
  const { root, file } = await privateCapture(t);
  icacls(file, "/grant", "*S-1-1-0:R");
  // While the lists are read the path leads to another, private file; afterwards to the first again.
  const checkAccess = async (paths, bytes) => {
    await fs.rename(file, `${file}.shared`);
    try {
      await fs.writeFile(file, "private");
      await assertWindowsPrivate(paths, bytes);
    } finally {
      await fs.rm(file, { force: true });
      await fs.rename(`${file}.shared`, file);
    }
  };
  await assert.rejects(readNativeCapture(root, file, { checkAccess }), refused(/changed while it was being checked/));
});

for (const [name, change] of [
  ["read by Everyone", (root) => icacls(root, "/grant", "*S-1-1-0:(OI)(CI)R")],
  ["written by Users", (root) => icacls(root, "/grant", "*S-1-5-32-545:(OI)(CI)W")],
  ["only inherited by new files for Users", (root) => icacls(root, "/grant", "*S-1-5-32-545:(OI)(CI)(IO)R")],
  ["read by Everyone on the file alone", (root, file) => icacls(file, "/grant", "*S-1-1-0:R")],
]) {
  test(`a Windows capture that can be ${name} is refused until made private`, onWindows, async (t) => {
    const { root, file } = await privateCapture(t);
    change(root, file);
    await assert.rejects(readNativeCapture(root, file), refused(SHARED));
    assert.equal(String(await followRemedy(root, file)), "picture");
  });
}

for (const [name, sddl] of [
  ["no access list", "D:NO_ACCESS_CONTROL"],
  ["a conditional rule for Everyone", "D:P(A;OICI;FA;;;OW)(XA;OICI;FR;;;WD;(Member_of{SID(BA)}))"],
]) {
  test(`a Windows capture directory with ${name} is refused`, onWindows, async (t) => {
    const { root, file, me } = await privateCapture(t);
    const literal = `'${root.replace(/'/g, "''")}'`;
    powershell(`$acl = [System.IO.Directory]::GetAccessControl(${literal}, 'Access'); ` +
      `$acl.SetSecurityDescriptorSddlForm('${sddl}', 'Access'); ` +
      `[System.IO.Directory]::SetAccessControl(${literal}, $acl)`);
    // The change also reaches the PNG; keep it openable, so that the directory is what gets judged.
    icacls(file, "/grant", `*${me}:F`);
    await assert.rejects(readNativeCapture(root, file), refused(SHARED));
  });
}
