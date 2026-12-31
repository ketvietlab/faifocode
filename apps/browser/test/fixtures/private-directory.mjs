import { execFileSync } from "node:child_process";
import path from "node:path";

// %TEMP% can carry rules for other accounts, which the service rightly refuses.
export function makePrivateOnWindows(directory) {
  if (process.platform !== "win32") return;
  const run = (name, args) => execFileSync(path.join(process.env.SystemRoot, "System32", name), args, { encoding: "utf8" });
  const [sid] = /S-1-[\d-]+/.exec(run("whoami.exe", ["/user", "/fo", "csv", "/nh"]));
  run("icacls.exe", [directory, "/inheritance:r", "/grant:r", `*${sid}:(OI)(CI)F`]);
}
