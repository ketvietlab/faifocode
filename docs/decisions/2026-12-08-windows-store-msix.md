# The Pro desktop reaches Windows users through the Microsoft Store as an MSIX

Status: accepted.

## Problem

The Windows build is a ZIP of unsigned executables. Users have to unzip it somewhere, Windows
SmartScreen warns on every new version, and nothing updates it. Signing every `.exe` and `.dll`
with an Authenticode certificate of our own, plus an installer and an updater, is work and
cost we do not have yet. The FaifoCode product is registered in the Microsoft Store.

## Decisions

1. **The Store package is an MSIX of the same install tree as the ZIP.** The `msix` target
   (`packaging/windows/Msix.cmake`) installs the `Runtime` component, adds
   `AppxManifest.xml` and the logos, and packs it with `makeappx`. Nothing in the program
   changes for the package: it runs as a full-trust desktop application
   (`runFullTrust`).
2. **The Store signs and updates it.** We upload an unsigned package; the Store signs it with
   the identity it assigned to the product and delivers updates. The identity (name,
   publisher, publisher display name) is public in every package and is committed as cache
   defaults; it grants nothing without the Partner Center account.
3. **Writes are not virtualized.** By default a packaged app's writes to `AppData` and to
   `HKCU` go to a private per-package copy, and so do the writes of every process it starts.
   FaifoCode starts agents, terminals, package managers and the daemon, which must share the
   user's real configuration with the same tools run outside the app. The manifest turns off
   file system and registry write virtualization (`unvirtualizedResources`, Windows 10 2004
   and later), which the Store accepts with a justification.
4. **`faifoctl` comes with it** as an execution alias, so the command line works from any
   terminal after the Store install.

## Consequences

- The ZIP is not published: without a signing certificate Windows ships through the Store only
  (decided 2026-12-24). The `package` target still builds it for testing.
- Each Store submission needs a new project version (the fourth part stays `0`).
- The package carries the logos at every Windows scale and at the taskbar's target sizes, with
  a `resources.pri` (added 2026-12-23).
- FaifoCode downloads, signs and installs nothing itself on Windows. The Store package checks,
  downloads and installs through the Store's own API (below); the ZIP says to replace it by
  hand.

## Updates without cutting agents off (added 2026-12-24)

Windows cannot replace a package while one of its processes runs: it closes them, and an agent's
turn, a background job or a terminal would end with them. FaifoEngine keeps running with no
window, so an install could also never happen.

1. **The manifest defers.** `uap17:UpdateWhileInUse` is `defer`: from Windows 11 24H2 an update
   waits while a process of the package runs. Earlier Windows ignores it and closes them.
2. **FaifoCode picks the time.** The Store package reports a new version in the sidebar and in
   Settings → Updates, downloads it in the background when the user allows it, and installs on
   "Restart now". While an agent turn, a background job, a terminal or a paired device's session
   runs, or another FaifoCode window is open, it says what it waits for and installs nothing.
3. **The engine holds before an install.** `daemon.stop_for_update` looks and holds in one step:
   a held engine starts no turn, job or scheduled run, delivers no queued message, takes no
   command from a phone or paired device and stops asking the hosted service for work. A failed
   install releases the hold, and so does losing the connection that asked for it.
4. **A helper reopens.** A hidden `powershell.exe` from `System32`, started outside the package
   and given only validated values on its command line, waits for the process to exit, then
   opens FaifoCode (or runs `faifoctl daemon start`). Before 24H2 it first waits for the new
   version, at most three minutes; from 24H2 it only waits until no process of the package is
   left, and opening it registers what the Store staged. Nothing is installed before the helper
   says it watches.
5. **An engine with no window steps aside** once a downloaded version is waiting and it has been
   quiet for five minutes: no client of this computer's owner, nothing running or queued, no
   scheduled run within five minutes and no remote request within five. It tries once a day.
6. **One failure message.** The Store reports only that an install did not complete, so every
   failure, including `0x80073D02` (a process still runs), keeps FaifoCode and the engine
   running and offers the Store's page. It is not retried on its own.

Measured with a sideloaded test package on Windows Server 2022, Server 2025 and Windows 11 24H2:
the deferral, the closing of processes, the deferred registration and that the helper survives
and reopens. The shipped helper code, packaged with a small program, reopens the new version on
Server 2022 and 2025 when the install is under way while that program runs, and the old one when
no install comes. **Not tested: the real Store path** (`StoreContext` finding, downloading and
installing a published update), which needs a published package.

From 24H2 this relies on the Store having staged the update before it answers that the install
completed. An install that arrives after FaifoCode has exited finds it reopened within seconds
and is refused (measured with a plain sideloaded install: `0x80073D02`); the old version then
runs and offers the update again.

Limits: before Windows 11 24H2 an update the Store starts by itself (not one FaifoCode asks for)
still closes a running FaifoCode. The app, not the helper, asks before closing documents, so
such an update closes unsaved ones.
