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

- The ZIP remains for machines without the Store; its signing requirement is unchanged.
- Each Store submission needs a new project version (the fourth part stays `0`).
- The package carries the logos at every Windows scale and at the taskbar's target sizes, with
  a `resources.pri` (added 2026-12-23).
- FaifoCode has no updater of its own on Windows: Settings → Updates of the Store package opens
  the Store's updates page, and that of the ZIP says to replace it by hand (added 2026-12-23).
