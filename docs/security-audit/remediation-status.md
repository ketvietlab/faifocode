# Security audit remediation status

Checked on 2026-12-24 against `integration` at
[`5a9a3ef80d36`](https://github.com/ketvietlab/faifocode/commit/5a9a3ef80d367c02ce3654e155a594930314bbb6).
Every code link below points at that commit. The check read source, tests and
pull request metadata; it ran no build, test, browser or package.

This register gives the current state of the findings in the
[public-surfaces report](public-surfaces.md) and the
[daemon/agent report](daemon-agent.md). Those reports and the
[disposition plan](release-disposition.md) are historical and describe
`7c12c773372b1d63eae867b7a6f8dcfefb6cdbbb`. The `T-` task numbers in them belong
to a finished effort and are not a current work queue.

- **Fixed**: a change that addresses the finding is merged, and its code is
  present at the commit above. Limits that remain are listed.
- **Open**: the finding's condition still holds, in full or in part.

A finding is not closed because a search finds no matching text. "Fixed" covers
source only; it does not accept an installed package or approve a release.

## Status

| Finding | Status | Evidence |
| --- | --- | --- |
| PS-01 Atlas renderer consent | Fixed | [#711](https://github.com/ketvietlab/faifocode/pull/711), [#731](https://github.com/ketvietlab/faifocode/pull/731) |
| PS-02 Publication history | Open | No remediation merged |
| PS-03 Git helper during automatic status | Open, partly reduced | [`GitService.cpp`](https://github.com/ketvietlab/faifocode/blob/5a9a3ef80d367c02ce3654e155a594930314bbb6/core/src/git/GitService.cpp#L225-L228) |
| PS-04 Browser download integrity | Open | [`engine-installer.mjs`](https://github.com/ketvietlab/faifocode/blob/5a9a3ef80d367c02ce3654e155a594930314bbb6/apps/browser/src/engine-installer.mjs#L13-L15) |
| PS-05 Binary inventory and notices | Open, partly reduced | [#710](https://github.com/ketvietlab/faifocode/pull/710) |
| PS-06 Chromium process sandbox | Open | [`browser-service.mjs`](https://github.com/ketvietlab/faifocode/blob/5a9a3ef80d367c02ce3654e155a594930314bbb6/apps/browser/src/browser-service.mjs#L179-L193) |
| DA-01 Callback after sign-out | Fixed | [#709](https://github.com/ketvietlab/faifocode/pull/709) |
| DA-02 Sender-key cache | Fixed | [#713](https://github.com/ketvietlab/faifocode/pull/713) |
| DA-03 OS credential store | Fixed | [#717](https://github.com/ketvietlab/faifocode/pull/717), [#756](https://github.com/ketvietlab/faifocode/pull/756) |

## Open findings: what is missing

### PS-02

The audited commit is still an ancestor of `integration`, and
[public-tree hygiene](../public-tree-hygiene.md) states that no history was
rewritten. The hygiene test checks tracked files only, not history or commit
messages.

Missing: the exact list of refs to publish, a scan of their history and messages,
a private decision on each match, and a history strategy chosen by the repository
owners. This register authorizes no history rewrite, ref deletion or force-push.

### PS-03

`GitService::refresh()` still runs `git status` without overriding
`core.fsmonitor`, and neither its arguments nor its environment sets the override
elsewhere. Other readers do turn it off: the terminal's
[`GitLocation.cpp`](https://github.com/ketvietlab/faifocode/blob/5a9a3ef80d367c02ce3654e155a594930314bbb6/core/src/git/GitLocation.cpp#L31-L37)
and the daemon's
[`ReadOnlyWorkspaceFiles.cpp`](https://github.com/ketvietlab/faifocode/blob/5a9a3ef80d367c02ce3654e155a594930314bbb6/apps/daemon/src/workspace/ReadOnlyWorkspaceFiles.cpp#L242-L250).
They do not cover the reported path.

Missing: the override on automatic queries in `GitService`, a review of the other
helper surfaces the report names, and a marker test through `GitService`.

### PS-04

Each supported download has a pinned size and SHA-256, checked before it is unpacked,
and a pinned hash of its files, checked before every use of the cache. Offline tests
cover substituted archives and changed caches.

Remaining limits: Google publishes no SHA-256 for these archives, so the pins are
trusted from review onwards. A program of the same user can change a file between the
check and the start.

### PS-05

#710 merged on 2026-12-07. It adds inventories of final package contents, a review
gate, and source and notice access in About. The two packages reviewed with it, the
[deb](artifacts/t10-deb-arm64-0.1.52/README.md) and the
[AppImage](artifacts/t10-appimage-arm64-0.1.52/README.md), both fail that gate.
See the [evidence record](artifact-inventory-evidence.md) and the
[known licensing gaps](../licensing.md#known-gaps).

Each package now also carries an SBOM made from the files it really holds, with Qt and
the statically linked and embedded components, and a release path stops when that SBOM is
missing, names an unknown component, differs from the installed npm packages or lacks a
license text
([release process](../release-process.md#component-sbom)). `Qt-Third-Party-Notices.txt`
is generated on macOS and Linux too, no longer only on Windows; on Linux it includes
Chromium. The versions in the SBOM
and in the source tree are checked against public vulnerability databases
([testing](../testing.md#dependency-scan)).

Missing: the texts of standard licenses that Qt's notices only name, a review of the
Chromium list, source and relink materials, a passing review gate on a fresh package for each
platform, a run of the SBOM on a Windows package, and a licensing review.

### PS-06

The only launch path sets `chromiumSandbox: true` and takes no options from callers. A
refused sandbox is an error, not a reason to start without one. A test reads the
arguments that Playwright generates, and another the sandbox of a running browser.

Checked with a running browser: macOS 27.3.1 (Chrome 159, Chrome for Testing 153),
Ubuntu 24.04.5 (Chrome 158, Edge 158, Chrome for Testing 153) and Windows 10 build 19045
(Chrome 159, Edge 159, Chrome for Testing 153). Edge on macOS is not checked.

Remaining limit: Ubuntu 24.04 and later refuse the sandbox to the downloaded browser;
see [the browser's README](../../apps/browser/README.md#sandbox).

## Fixed findings: remaining limits

- **PS-01**: the desktop asks before each renderer launch and
  [rechecks the contract](https://github.com/ketvietlab/faifocode/blob/5a9a3ef80d367c02ce3654e155a594930314bbb6/modules/atlas/src/atlas/ManagedAtlasViewers.cpp#L169-L179)
  just before starting it. The daemon's viewer
  [never requests a renderer](https://github.com/ketvietlab/faifocode/blob/5a9a3ef80d367c02ce3654e155a594930314bbb6/apps/daemon/src/atlas/AtlasLiveRuntime.cpp#L58-L61).
  Tests use a fake CLI. An approved renderer still runs with the user's access.
- **DA-01**: replies are checked against the
  [current account and enrollment](https://github.com/ketvietlab/faifocode/blob/5a9a3ef80d367c02ce3654e155a594930314bbb6/apps/daemon/src/cloud/CloudControlTrust.cpp#L20-L42),
  and adoption is limited to a restored legacy enrollment. Tests use a synthetic
  transport.
- **DA-02**: account and pairing changes clear the cache, and a cache hit
  [rechecks the pin](https://github.com/ketvietlab/faifocode/blob/5a9a3ef80d367c02ce3654e155a594930314bbb6/apps/daemon/src/cloud/CloudControlTrust.cpp#L99-L107).
  Since [#1008](https://github.com/ketvietlab/faifocode/pull/1008), signing in again
  to the same workspace without signing out keeps paired devices on purpose.
  Signing out still removes them.
- **DA-03**: credentials use Keychain on macOS, Secret Service on Linux and DPAPI on
  Windows, with no plaintext fallback. See
  [ADR 0130](../decisions/0130-os-credential-storage.md) and the
  [Windows notes](../daemon-architecture.md#windows-daemon-in-progress). This check
  found no record in the docs of testing access prompts after a signed upgrade,
  headless Linux with a real Secret Service, or recovery from a conflicting backup.

## Release and disclosure

Source publication and binary release keep their own gates in
[licensing](../licensing.md#release-gates) and the
[release process](../release-process.md). Report new vulnerabilities through the
[security policy](../../SECURITY.md), not in this register.
