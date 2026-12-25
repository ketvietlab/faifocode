// SPDX-License-Identifier: MPL-2.0
// Who can reach a file on Windows. Node reports made-up mode bits there, so the owner and the
// access list are read by SID through Windows PowerShell, which also hashes the file it read them
// from. Whatever cannot be read is refused.
import { execFile } from "node:child_process";
import { createHash } from "node:crypto";
import path from "node:path";
import { promisify } from "node:util";
import { BrowserApiError } from "./errors.mjs";

const SYSTEM = "S-1-5-18";
const ADMINISTRATORS = "S-1-5-32-544";
const OWNER_RIGHTS = "S-1-3-4";
const CREATOR_OWNER = "S-1-3-0";
// A cold Windows PowerShell on a loaded machine has taken over 30 seconds to answer.
export const ACCESS_TIMEOUT_MS = 60_000;
export const MAX_CAPTURE_BYTES = 20_000_000;

// The paths arrive as data in an environment variable, joined by a character no Windows name can
// hold. Single quotes only: Node and powershell.exe then agree on how this argument is quoted.
const SCRIPT = `
$ErrorActionPreference = 'Stop'
$identity = [System.Security.Principal.WindowsIdentity]::GetCurrent()
[Console]::Out.WriteLine('USER ' + $identity.User.Value)
[Console]::Out.WriteLine('OWNER ' + $identity.Owner.Value)
$items = $env:FAIFOCODE_ACL_PATHS.Split([char]'|')
for ($index = 0; $index -lt $items.Length; $index++) {
  $item = $items[$index]
  $attributes = [System.IO.File]::GetAttributes($item)
  if ($index -lt $items.Length - 1) {
    $acl = [System.IO.Directory]::GetAccessControl($item, 'Access,Owner')
  } else {
    # The PNG: its access list and its hash come from one handle, which no writer can share.
    $stream = [System.IO.FileStream]::new($item, 'Open', 'Read', 'Read')
    if ($stream.Length -gt ${MAX_CAPTURE_BYTES}) { throw 'too large' }
    $acl = $stream.GetAccessControl()
    $hash = [System.Security.Cryptography.SHA256]::Create().ComputeHash($stream)
    $content = 'CONTENT ' + $stream.Length + ' ' + [System.BitConverter]::ToString($hash).Replace('-', '')
    $stream.Dispose()
  }
  $sd = [System.Security.AccessControl.RawSecurityDescriptor]::new($acl.GetSecurityDescriptorBinaryForm(), 0)
  $line = 'ITEM ' + [int](($attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0) + ' ' + $sd.Owner.Value
  if ($null -eq $sd.DiscretionaryAcl) { $line += ' NULL' }
  else {
    foreach ($ace in $sd.DiscretionaryAcl) {
      $type = 'U'
      if ($ace -is [System.Security.AccessControl.QualifiedAce]) {
        if ($ace.AceQualifier -eq 'AccessAllowed') { $type = 'A' }
        elseif ($ace.AceQualifier -eq 'AccessDenied') { $type = 'D' }
      }
      if ($type -eq 'U') { $line += ' U' }
      else {
        $inheritOnly = [int]$ace.AceFlags.HasFlag([System.Security.AccessControl.AceFlags]::InheritOnly)
        $line += ' ' + $type + ':' + $ace.SecurityIdentifier.Value + ':' + $inheritOnly
      }
    }
  }
  [Console]::Out.WriteLine($line)
}
[Console]::Out.WriteLine($content)
[Console]::Out.WriteLine('END')
`;

const SID = "S-1(?:-\\d+)+";
const ITEM = new RegExp(`^ITEM ([01]) (${SID})((?: NULL)|(?: (?:U|[AD]:${SID}:[01]))*)$`);

const unchecked = (reason) => new BrowserApiError("INVALID_NATIVE_CAPTURE",
  `Cannot check who can access the native capture, so it is refused: ${reason}`);

async function readReport(paths, { env = process.env, run = promisify(execFile) } = {}) {
  if (!env.SystemRoot) throw unchecked("SystemRoot is not set");
  const home = path.win32.join(env.SystemRoot, "System32", "WindowsPowerShell", "v1.0");
  try {
    const { stdout } = await run(path.win32.join(home, "powershell.exe"),
      ["-NoProfile", "-NonInteractive", "-Command", SCRIPT], {
        env: {
          SystemRoot: env.SystemRoot,
          TEMP: env.TEMP,
          TMP: env.TMP,
          // Only the modules Windows ships, whatever shell started this server.
          PSModulePath: path.win32.join(home, "Modules"),
          FAIFOCODE_ACL_PATHS: paths.join("|"),
        },
        encoding: "utf8",
        timeout: ACCESS_TIMEOUT_MS,
        maxBuffer: 64 * 1024,
        windowsHide: true,
      });
    return stdout;
  } catch (error) {
    // The error of a failed child carries the whole command line: none of it goes to the caller.
    throw unchecked(error.killed ? "Windows PowerShell did not answer in time" : "Windows PowerShell failed");
  }
}

/** The script's answer about `count` paths, or null when it is anything else. */
export function parseAccessReport(text, count) {
  const lines = String(text).split(/\r?\n/).filter(Boolean);
  if (lines.length !== count + 4 || lines.at(-1) !== "END") return null;
  const user = new RegExp(`^USER (${SID})$`).exec(lines[0])?.[1];
  const defaultOwner = new RegExp(`^OWNER (${SID})$`).exec(lines[1])?.[1];
  const content = /^CONTENT (\d+) ([0-9A-F]{64})$/.exec(lines.at(-2));
  const items = lines.slice(2, -2).map((line) => {
    const match = ITEM.exec(line);
    if (!match) return null;
    const [, reparse, owner, list] = match;
    const aces = list === " NULL" ? null : list.split(" ").filter(Boolean).map((entry) => {
      if (entry === "U") return { type: "unknown" };
      const [type, sid, inheritOnly] = entry.split(":");
      return { type: type === "A" ? "allow" : "deny", sid, inheritOnly: inheritOnly === "1" };
    });
    return { reparse: reparse === "1", owner, aces };
  });
  return user && defaultOwner && content && items.every(Boolean)
    ? { user, defaultOwner, items, content: { length: Number(content[1]), sha256: content[2].toLowerCase() } }
    : null;
}

// PowerShell takes a single-quoted string literally; it also reads the typographic quotes as one.
const quote = (value) => `'${value.replace(/['\u2018\u2019\u201a\u201b]/g, "$&$&")}'`;

/** The PowerShell command that leaves only this user on the item. */
export function restrictCommand(item, { directory, user, others }) {
  const grant = `*${user}:${directory ? "(OI)(CI)" : ""}F`;
  const remove = others.map((sid) => ` /remove:g ${quote(`*${sid}`)}`).join("");
  return `icacls ${quote(item)} /inheritance:r /grant:r ${quote(grant)}${remove}`;
}

/**
 * Throws unless every item belongs to this user and grants nothing to anyone but this user,
 * SYSTEM and Administrators: what mode 0700 means where root exists. The last path is the file,
 * the ones before it are folders. `bytes` are what the caller read from the file: an answer about
 * other content, put at the path while PowerShell looked, counts for nothing.
 */
export function judgeAccess(report, paths, bytes) {
  if (report.content.length !== bytes.length ||
      report.content.sha256 !== createHash("sha256").update(bytes).digest("hex")) {
    throw new BrowserApiError("INVALID_NATIVE_CAPTURE", "Native capture changed while it was being checked");
  }
  const trusted = new Set([report.user, SYSTEM, ADMINISTRATORS, OWNER_RIGHTS]);
  report.items.forEach(({ reparse, owner, aces }, index) => {
    const item = paths[index];
    const refuse = (message) => { throw new BrowserApiError("INVALID_NATIVE_CAPTURE", message); };
    if (reparse) refuse(`Native capture directory and PNG must not be a link or other reparse point: ${item}`);
    if (aces?.some((ace) => ace.type === "unknown")) throw unchecked(`${item} has an access rule of an unknown kind`);
    if (owner !== report.user && owner !== report.defaultOwner) {
      refuse(`Native capture directory or file lets another account access it: ${item} belongs to ${owner}. ` +
        "Create it again as this user");
    }
    // A creator-owner rule only takes effect on what gets created inside, for its own creator.
    const others = [...new Set((aces ?? [])
      .filter((ace) => ace.type === "allow" && !trusted.has(ace.sid) &&
        !(ace.sid === CREATOR_OWNER && ace.inheritOnly))
      .map((ace) => ace.sid))];
    if (!aces || others.length) {
      refuse(`Native capture directory or file lets another account access it: ${item} ` +
        `(${aces ? others.join(", ") : "it has no access list"}). Make it private in PowerShell, then compare again: ` +
        restrictCommand(item, { directory: index < paths.length - 1, user: report.user, others }));
    }
  });
}

export async function assertWindowsPrivate(paths, bytes, options) {
  const report = parseAccessReport(await readReport(paths, options), paths.length);
  if (!report) throw unchecked("Windows PowerShell gave an unexpected answer");
  judgeAccess(report, paths, bytes);
}
