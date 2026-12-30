# Development workflow

## Initial setup

Requirements are CMake 3.24+, Ninja, a C++20 compiler, and Qt 6.11+ with
Core5Compat, Svg, SvgWidgets, Concurrent, Qml, Quick, QuickControls2, WebView,
Widgets, and Test. Python 3 runs deterministic signing/provider fixture tests.
`dev` builds FaifoCode; `lite-dev` builds FaifoText, the editor in `core/`
alone (ADR 0029):

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

On macOS, a typical Homebrew environment is:

```sh
brew install cmake ninja qt qt5compat sccache
export QT_ROOT="$(brew --prefix qt)"
```

On Linux both editions also need the OpenGL and libxcb development files; the kit and Pro's window
frame call libxcb. On Ubuntu:

```sh
sudo apt-get install ninja-build libgl1-mesa-dev libxcb1-dev libxkbcommon-dev libssl-dev
```

Use `CMakeUserPresets.json` for machine-specific settings. It is ignored and
must not be committed.

For C/C++ Go to Definition, FaifoCode can use an installed `clangd` available on
the app's `PATH`. Configure the desired CMake preset to generate
`compile_commands.json`. The editor looks beside the source and up to the
workspace root, then under `build/` and its immediate subdirectories. To choose a
specific preset when several exist, put a copy or link to its database at the
workspace root. Each linked Git worktree uses its own database.

## Team GitHub monitoring

Sign in to the GitHub CLI on the machine running FaifoEngine. A team's recorded
GitHub.com PR can use Event Streams with GitHub CLI 2.105.0 or later and GitHub
preview access. The daemon keeps using its periodic checks when the stream is
unavailable. See [Team pull request monitoring](decisions/2026-12-12-team-github-event-streams.md).

## Team token accounting

`python3 tools/journal_usage.py /path/to/journal.sqlite3 --weeks 4 --team 17` reads the
local SQLite journal in read-only mode and emits JSON by UTC week, team, role and
provider. Omit `--team` for all conversations. `--end YYYY-MM-DD` sets the exclusive
end date. The default report includes this week's partial data.

The report combines retained delivery and replay rows by session, generation and
cursor. It prefers the valid delivery copy on overlap and uses older retained
rows to seed a baseline for the first reporting week. Group dates follow the
turn's retained user message, or its first retained accounting event when the
message is missing. Current membership is a fallback for historical events.
`wake_sources` separates recorded Team wakes, inferred historical Team wakes,
schedules, user releases, Agent and user input, compactions, and unclassified input.

The last usable cumulative snapshot of each retained turn supplies its counters.
Claude reports uncached input, cache writes, cache reads and output separately.
Codex cumulative input includes cache reads, so the report subtracts cached input
to get uncached input. Codex cache writes remain null. Codex
`tokenUsage.last` and Claude context probes measure occupancy and never supply
token deltas. Deltas require the immediately preceding turn's baseline in the
same provider context. Missing turns, context resets and resumes, provider
changes and retained runtime stops break the comparison. A decrease in any snapshot
invalidates that turn's delta, even when a later snapshot exceeds the old
counter. Zero is a measured value. Null means
no measurable contribution in that group.

`coverage` records selected event counts by source, observed turns, usable
snapshots, occupancy and measured turns by counter. `usage_samples` counts
turns with at least one measured delta. `unattributed_usage_samples` counts
turns with a usable snapshot and no measurable delta. These are retained
samples, so detail retention and unreported provider usage can reduce coverage.
Totals sum the measurable turns. Fork histories copied into a separate session
have a separate identity and can contribute to more than one session's totals.

`compaction_context` sums paired occupancy within compact turns. The report
uses the last occupancy before the first completed compaction item and the first
occupancy after the last item in that turn. It can also use the first sample after
a successful idle completion in the same turn. For idle compact, an adjacent prior turn in
the same context can supply the before reading. Both readings are required.
`reduction_tokens` is the signed difference between the paired sums. This
measures retained context occupancy. Provider spend and counterfactual savings
require separate measurements.

### Retained Team baseline

One local journal snapshot for 2026-11-23 through 2026-12-19 UTC, aggregated
across all Team-attributed turns. Replay reached back to September 24 and
delivery to December 8. For Claude and Codex in this window, 71,521 selected
rows came from replay and 6,281 from delivery after deduplication. Membership
and wake attribution are historical for this sample.

| Provider | Observed turns | Usable snapshots | Measured deltas | Occupancy samples by turn |
| --- | ---: | ---: | ---: | ---: |
| Claude | 3,204 | 3,178 | 2,573 | 3,175 |
| Codex | 2,034 | 2,019 | 1,687 | 2,019 |

Among those turns, 1,270 Claude and 582 Codex wakes were historically inferred.
Wake source is unclassified for 1,928 Claude and 1,444 Codex turns,
including turns known to originate from an Agent.
Another 166 turns used providers without cumulative counters in the report.

| Provider | Uncached input | Cache write | Cache read | Output |
| --- | ---: | ---: | ---: | ---: |
| Claude | 1,359,654 | 51,046,062 | 2,753,342,070 | 12,401,108 |
| Codex | 34,060,194 | Unknown | 1,720,075,095 | 4,202,183 |

| Provider | Compact turns with markers | Paired compact turns | Before tokens, paired sum | After tokens, paired sum |
| --- | ---: | ---: | ---: | ---: |
| Claude | 97 | 71 | 20,293,809 | 4,136,117 |
| Codex | 9 | 2 | 182,652 | 161,469 |

The markers cover historical native and idle compact, including 5 Claude and
7 Codex idle completion records. The paired sample describes the retained
compact turns with both readings. Codex's two pairs provide limited coverage,
and this snapshot predates the post-turn 150k policy.

## Windows

The Windows build uses MSVC (Visual Studio 2022 Build Tools, x64), Ninja and
the same presets as other platforms. Source is edited on a Mac and mirrored
with [mutagen](https://mutagen.io) to a Windows machine that builds over ssh;
nothing here names a host, so pass it through the environment.

### Toolchain

On the Windows machine, in an administrator PowerShell or over ssh as an
administrator, run `tools/windows/install-toolchain.ps1` (copy it with
`install_qt.py`; both sit side by side). `-Root` selects the install folder
(default `C:\dev\faifocode-runtime`). It installs Python 3, CMake, Ninja, MSVC Build
Tools 2022 with the Windows SDK, Qt 6.11 `msvc2022_64` with the add-ons the
project needs (WebSockets, WebView, Core5Compat, ShaderTools, ImageFormats) and
the prebuilt OpenSSL 3 that Qt publishes. Qt is fetched by `install_qt.py`
directly from `download.qt.io`, because aqtinstall does not read the Qt 6.11
repository layout; no Qt account is needed. Re-running skips what is present.
The Visual Studio installer must be recent enough for the Qt build (MSVC 14.4x);
an old Build Tools install is brought up to date with
`vs_BuildTools.exe update --quiet --wait --installPath <path>`.

Do not move the tools folder by copying it: the Python installer registers its location and CMake
finds Python through that registration, so a build keeps using the old copy. Uninstall that Python
with its installer (`/uninstall /quiet`), then run `install-toolchain.ps1 -Root <new folder>`.

`tools/windows/vsenv.cmd <command>` runs a command with `vcvars64`, CMake,
Ninja, `QT_ROOT` and `OPENSSL_ROOT_DIR` set from `FAIFOCODE_TOOLS_ROOT` (default
`C:\dev\faifocode-runtime`); run it without arguments to print the resolved tools. A
`QT_ROOT` already set wins; otherwise `FAIFOCODE_QT_VERSION` (for example
`6.11.3`) selects a version, and without it the highest installed version is
used (compared as version numbers). The
presets already read `$env{QT_ROOT}`, so no Windows-specific preset is needed.

MSVC links with `/INCREMENTAL:NO` (`core/cmake/MsvcOptions.cmake`): incremental linking
leaves a ~180 MB `.ilk` beside every executable, which filled the disk of a Windows build
machine with the full Pro test set.

### Sync and build from a Mac

Install mutagen (`brew install mutagen-io/mutagen/mutagen`, or unpack a release
into `~/.local/bin`), make sure `ssh` to the Windows machine works without a
password prompt, then from a worktree. Three conditions on the Windows machine:
the OpenSSH default shell must stay `cmd.exe` (the scripts use `cd /d` and
`if not exist`); `git config --global core.autocrlf false` must be set, because
the build clones dependencies and patches them with LF-only patterns, which a
CRLF checkout breaks; and `qtwebview` is installed without a WebEngine, so
check that a WebView backend plugin is present before relying on it. Install Git for Windows
2.47 or newer (the installer upgrades in place: `Git-<version>-64-bit.exe /VERYSILENT
/NORESTART` keeps `C:\Program Files\Git\cmd` on `PATH`). The runner snapshot library (linked by the daemon) stages files with `git add` and
`attr:` pathspecs, which Git for Windows 2.38 rejects (`pathspec magic not supported by this
command: 'attr'`) and 2.47 accepts; `SealedGit::checkVersion` runs that command once and reports
`GitTooOld` when git refuses it, so an older Git fails with that message instead of in the middle
of a snapshot:

```sh
export FAIFOCODE_WIN_HOST=user@host            # required
export FAIFOCODE_WIN_ROOT=C:/dev/faifocode-work  # optional parent folder on Windows
tools/windows/win-sync.sh start              # also: stop | status | flush
tools/windows/win-run.sh cmake --preset lite-dev
tools/windows/win-run.sh cmake --build --preset lite-dev
tools/windows/win-run.sh ctest --preset lite-dev
```

Each worktree gets its own session and Windows folder, named after the
worktree directory (`FAIFOCODE_WIN_NAME` overrides it), so parallel worktrees do
not collide. The sync is one-way (Mac to Windows) and skips `build/`,
`build-*`, `.cache/` and `.git`; the Windows build tree stays on the Windows
machine. `win-run.sh` flushes the sync before it runs, so edits made on the Mac
are always built. The remote shell is `cmd.exe` and `win-run.sh` passes its
arguments through unchanged, so an argument with spaces or `cmd` metacharacters
needs `cmd` quoting inside the shell quoting, for example
`win-run.sh 'ctest -R "two words"'`. Stop a session with `win-sync.sh stop` when the worktree is
removed.

### Windows package

One command produces the ZIP (from a Windows shell with the toolchain; over ssh use
`tools/windows/win-run.sh`):

```sh
cmake --preset daemon-release            # Pro: `cmake --preset release`
cmake --build --preset daemon-release --target package
```

`package` runs `cmake --install` into CPack's staging tree, so nothing is copied from the build
tree by hand, and zips `bin\`, `plugins\`, `lib\faifocode\` and `share\licenses\faifocode\` as
`FaifoCode-Daemon-<version>-Windows-AMD64.zip` (`FaifoCode-<version>-windows-AMD64.zip` for the
desktop). The install rules are in `packaging/windows/WindowsDeploy.cmake`: `windeployqt` runs on
every executable (Qt DLLs and plugins), the MSVC runtime DLLs and the two OpenSSL 3 DLLs are
installed beside them, and the license texts come from the shared rules. `Qt-Third-Party-Notices.txt`
is generated at install time by `packaging/QtNotices.cmake` from the SBOM that the Qt build
installs in its `sbom/` folder, for the Qt libraries and image-format plugins actually staged.
Without `sbom/`, or without Python 3 for the [component SBOM](release-process.md#component-sbom),
`cmake --install` warns and `package` stops. To install without zipping: `cmake --install build\daemon-release --prefix <dir> --component Runtime`.

Check a staged or unzipped tree as a user's machine would meet it (PATH reduced to the Windows
directories, so a local Qt or OpenSSL cannot hide a missing DLL):

```sh
cmake -DSTAGE=<dir> -DFAIFOCODE_VERSION=<x.y.z> -P packaging/windows/VerifyStagedTree.cmake
```

On the Pro tree it also starts `FaifoCode.exe` with `QT_QPA_PLATFORM=offscreen` and expects it to
still be running after a few seconds; a missing Qt DLL or plugin shows as an early exit. That
proves the libraries load, not that the window looks right.

The Pro package (`release` preset, `FAIFOCODE_BUNDLE_BROWSER_RUNTIME` default ON for Release) also
installs the browser runtime in `lib\faifocode\faifocode-browser`, where `FaifoCode.exe` finds it
(ADR 0009): the pinned `node.exe` (win32-x64 zip, sha256 in `apps/browser/runtime/node-runtime.json`),
the `apps/browser` production dependencies and the skill, staged by
`apps/browser/scripts/package-runtime.mjs` (`packaging/windows/BrowserRuntime.cmake`). Staging needs
a build-host `node` 22+ on `PATH` (or `-DFAIFOCODE_NODE_EXECUTABLE=<node.exe>`) and network for the
Node archive and the npm packages; `-DFAIFOCODE_BROWSER_RUNTIME_DIR=<staged dir>` installs a runtime
staged earlier, `-DFAIFOCODE_NODE_CACHE=<dir>` supplies the Node archive, and
`-DFAIFOCODE_BUNDLE_BROWSER_RUNTIME=OFF` leaves the runtime out. No browser is bundled: the runtime
drives the installed Google Chrome or Microsoft Edge, and otherwise downloads Chrome for Testing
on first need or reports `BROWSER_UNAVAILABLE` with the reason. The runtime's notices are also
installed in `share\licenses\faifocode\browser-runtime`, and `VerifyStagedTree` checks them by name
and starts the bundled `node.exe` against the browser server.

#### Microsoft Store package (MSIX)

The Pro desktop is also packed as an MSIX for the Microsoft Store, after a full build:

```sh
cmake --build --preset release
cmake --build --preset release --target msix
```

`msix` installs the `Runtime` component into `build\release\msix\stage` (the tree the ZIP
carries), checks that tree with `VerifyStagedTree.cmake` (as for the ZIP: programs, DLLs, plugins,
license texts, and every program started with only the Windows directories on `PATH`), adds
`AppxManifest.xml` and the logos from `packaging/windows/msix`, indexes the logos into
`resources.pri` with `makepri` (configured by `msix/priconfig.xml`) and runs `makeappx pack` into
`build\release\FaifoCode-<version>-windows-x64.msix`. The target exists only when `makeappx` and
`makepri` are found (Windows SDK; the Visual Studio developer environment puts them on `PATH`). The
manifest carries the identity the Store assigned to the product (`FAIFOCODE_MSIX_*` cache
variables in `packaging/windows/Msix.cmake`), the version as `<major + 1>.<minor>.<patch>.0` of
the project version (`MsixVersion.cmake`; packing fails on a version the Store refuses), and
`faifoctl.exe` as an execution alias of the package's one application (a second `Application`
for it fails the certification kit's application count). File system and registry write virtualization are off
(`unvirtualizedResources`), so agents and tools started by the app write to the user's real
`AppData` (ADR [2026-12-08](decisions/2026-12-08-windows-store-msix.md)).

The logos are exported by `assets/icons/generate-app-icons.sh pro` (macOS): each of `StoreLogo`,
`Square44x44Logo` and `Square150x150Logo` at scale 100, 125, 150, 200 and 400, and
`Square44x44Logo` at the target sizes 16, 24, 32, 48 and 256, plated and unplated. The manifest
names the logos without qualifiers; Windows picks the file through `resources.pri`.

A FaifoCode whose files belong to the package it runs in updates through the Microsoft Store
(ADR 2026-12-08): `modules/store` asks `Windows.Services.Store`, and Settings → Updates and the
sidebar report it. Any other FaifoCode on Windows says to replace it by hand and asks nobody. A
package installed by the test methods below also counts as installed from the Store, but the
Store knows no update for it.

The package is unsigned; the Store signs it on submission. To install it locally first, sign a
copy with a test certificate whose subject equals the manifest `Publisher` and trust that
certificate (`LocalMachine\TrustedPeople`; this changes the machine's trust list, so remove it
afterwards), or register the staged
folder with `Add-AppxPackage -Register build\release\msix\stage\AppxManifest.xml` with
Developer Mode on.

The Claude sidecar runs on the browser runtime's `node.exe`, as on macOS; a package without the
runtime uses `node` from `PATH`, and `FAIFOCODE_CLAUDE_NODE` overrides both.

Not done yet: code signing, an installer (NSIS/WiX), and a check of the Pro window on a real
Windows desktop.

## Build presets

For the independent Linux server target, see
[`linux-headless-daemon.md`](linux-headless-daemon.md). `daemon-dev` and
`daemon-release` configure `FAIFOCODE_BUILD_DESKTOP=OFF`; their Qt dependency set
excludes Widgets, QML and WebView; Linux additionally uses Qt DBus for Secret Service. Set the release Control URL explicitly before
staging a complete install tree. The product and bundled daemon version is 0.3.0;
replacement bundles advance it so an older installed daemon can upgrade when its turns are idle.
The `faifoctl` terminal QR encoder is built from vendored source. Its MIT notice
is included by the standard runtime license install rules.

- `dev`: Debug Pro build with integration tests in `build/dev`.
- `lite-dev`, `lite-release`: the Lite edition in `build/lite-dev` and
  `build/lite-release`; the application is under `core/`.
- `FAIFOCODE_EDITION`: `lite` or `pro`; defaults to `pro` on macOS, `lite` elsewhere.
- `release`: Release build without tests in `build/release`.
- `FAIFOCODE_BUILD_TESTS`: controls Pro tests.
- `FAIFOCODE_BUILD_BENCHMARKS`: controls benchmark executables.
- `FAIFOCODE_USE_COMPILER_CACHE`: inherited from FaifoCode and enabled by
  default. CMake selects `sccache`, then `ccache`, if installed.

### Copilot CLI policy helpers

`apps/daemon/src/providers/CopilotCli` implements the discovery, launch and
authentication policy in [ADR 0120](decisions/0120-github-copilot-acp-provider.md).
The daemon parser accepts `--copilot <absolute-path>` into
`DaemonConfiguration::copilotExecutable`; `FAIFOCODE_COPILOT` is the next discovery
override. Invalid overrides fail explicitly. Empty and relative `PATH` entries
are skipped so discovery does not execute a CLI from the conversation's cwd.
The resolver takes platform, environment, home and a runnable-file callback;
`systemDiscoveryContext()` supplies the real host inputs.

The launch result contains `program`, `arguments`, `nativeArguments` and an
error. On Windows the adapter must apply `nativeArguments` through
`QProcess::setNativeArguments` as well as the normal arguments: Qt's normal
argument quoting does not implement `cmd.exe` parsing. Pass the daemon's
environment to the builder so wrappers resolve under `SystemRoot/System32`,
without searching the conversation's cwd. Command wrappers disable
AutoRun and delayed expansion, quote the path, and reject percent/quote
characters in that path rather than expanding them. See
[Qt's process documentation](https://doc.qt.io/qt-6/qprocess.html#setNativeArguments)
and [Microsoft's cmd reference](https://learn.microsoft.com/en-us/windows-server/administration/windows-commands/cmd).

These helpers and the configuration field do not register a Copilot provider or
start a CLI. Adapter integration follows separately. Authentication detection
requires an explicit diagnostic; an exit code or generic ACP server error alone
is insufficient. stderr diagnostics are considered only after a nonzero exit.
The guidance contains no copied provider output or credentials.

Build only the affected target during iteration:

```sh
cmake --build build/dev --target faifocode_agent_tests
build/dev/faifocode_agent_tests
```

Build or inspect the headless local daemon with:

```sh
cmake --build build/dev --target faifoengine
build/dev/faifoengine --help
```

Desktop normally starts this executable on demand. To connect Desktop and a
local Control API to one already-running daemon, give both processes the same
`FAIFOCODE_DAEMON_SOCKET`, `FAIFOCODE_DAEMON_TOKEN_FILE`, and
`FAIFOCODE_DAEMON_STATE` paths. The Control API only needs the socket and token.

Run the desktop application with:

```sh
open "build/dev/FaifoCode.app"       # macOS
./build/dev/faifocode-pro            # Linux
build\dev\FaifoCode.exe              # Windows
```

For UI-only review of the Connections sign-in and Add-device QR flow, configure
a dedicated Debug tree and then opt in at launch:

```sh
cmake -S . -B build/remote-demo -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DFAIFOCODE_ENABLE_REMOTE_DEMO=ON \
  -DCMAKE_PREFIX_PATH="$QT_ROOT"
cmake --build build/remote-demo --target faifocode_pro
FAIFOCODE_REMOTE_DEMO=1 open "build/remote-demo/FaifoCode.app"
```

Both the compile-time option and environment flag are required. Continue in
browser then signs in without opening a browser, and Add generates a local
synthetic QR code. The bypass never stores credentials, enrolls a machine, or calls the
remote service. CMake does not compile it into Release builds.

In that tree, `FAIFOCODE_CONNECTIONS_CAPTURE=<dir>` with
`QT_QPA_PLATFORM=offscreen` makes `faifocode_remote_workspace_tests` save the signed-in
Connections page (`connections-light.png`, `connections-dark.png`) for the side by
side with `FaifoCodeMock --screen=connections`.

## Developer packages

FaifoText, FaifoTerm and FaifoCode embed Porto Faifo Sans and Porto Faifo Mono
1.3.0 from the official `PFSans-1.3.0.zip` and `PFMono-1.3.0.zip` releases, verified by
SHA-256 in `core/cmake/BundledFonts.cmake`. Both are SIL OFL 1.1. Configure downloads the
archives once; offline builds can set `-DFAIFOCODE_PORTO_FAIFO_SANS_ARCHIVE=/path/to/PFSans-1.3.0.zip`
and `-DFAIFOCODE_PORTO_FAIFO_MONO_ARCHIVE=/path/to/PFMono-1.3.0.zip` (the same hashes are
required). The fonts are compiled into Qt resources and registered at startup; their licence
ships with the application notices. Porto Faifo Sans is the interface default and Porto
Faifo Mono the code default in every edition.

The macOS package contains one `FaifoCode.app`; its per-user daemon is embedded at
`Contents/Helpers/faifoengine`. Codex CLI and Cursor CLI remain external
integrations and are deliberately not copied into the application.

Build an unsigned production DMG with the `release` preset. This preset enables
`FAIFOCODE_PRODUCTION_RELEASE=ON` and targets `https://api.ketplus.app`:

```sh
cmake --preset release
cmake --build --preset release
cmake --build build/release --target package
```

For a staging/QA DMG, use a new build directory and explicitly disable production
mode and select the staging URL:

```sh
cmake --preset release -B build/staging-release \
  -DFAIFOCODE_PRODUCTION_RELEASE=OFF \
  -DFAIFOCODE_CONTROL_URL=https://ketplus-staging.ketviet.vn
cmake --build build/staging-release
cmake --build build/staging-release --target package
```

Do not reuse a production build directory for staging/QA. The control URL is
cached: turning `FAIFOCODE_PRODUCTION_RELEASE` off does not reset the production URL
already selected in that directory. Use a fresh directory and an explicit URL for
each deployment, then verify the bundled daemon's `--build-info` before use.
Any QA launch must also follow the native-settings isolation requirements in
[`testing.md`](testing.md).

A build for any other relay is a dev build: its daemon keeps Codex CLI, the ACP CLIs
and the Claude sidecar at their newest release
([decision](decisions/2026-12-15-dev-build-agent-updates.md)).
`FAIFOCODE_DEV_AGENT_UPDATES` (`AUTO` by default, `ON` or `OFF`) controls it; staging
and production builds resolve it to `OFF`, and `ON` there stops the configure. Check
`agent_updates` in the daemon's `--build-info`. On a dev machine,
`FAIFOCODE_DISABLE_AGENT_UPDATES=1` in the daemon's environment turns it off.

For a macOS app-only build (no DMG), use
`cmake --build --preset release --target faifocode_bundle_browser_runtime` so the app
includes its matching daemon, Claude sidecar and browser/Node runtime. With browser
bundling explicitly disabled, use `faifocode_bundle_daemon` instead. Building only
`faifocode` does not refresh those helpers. Product versions must advance when distributing changed daemon behavior;
equal versions do not trigger the idle-daemon replacement handshake.

Never distribute the app directly from the build tree or copy an individual executable
into an existing deployed bundle. Stage it with `cmake --install <build> --prefix <stage>`
so macdeployqt relocates the Qt dependencies, then replace the entire staged bundle.
Before providing replacement instructions, check `otool -L` on the main executable
for absence of Homebrew dependencies, verify `codesign --verify --deep --strict`,
and compare the bundled daemon's `--build-info` control URL with the intended
deployment (not merely an old build cache). Use a separate build directory and an
explicit `-DFAIFOCODE_CONTROL_URL=...` for each deployment.

`cmake --install` produces an ad-hoc-signed engineering bundle. Before giving it
as a replacement for the user's installed app, sign a copy with the same Developer
ID Application identity used for previous replacements:

```sh
packaging/macos/sign-notarize-dmg.sh --app <stage>/FaifoCode.app \
    --output <signed-stage>/FaifoCode.app \
    --identity "Developer ID Application: <team name> (<team id>)" --skip-notarize
```

Check `codesign -dv --verbose=4` for the Developer ID authority and expected Team ID,
and `codesign -d -r-` for a certificate-based designated requirement. A successful
`codesign --verify --deep --strict` alone also accepts ad-hoc signatures: their
designated requirement is tied to a build's cdhash, so macOS privacy grants may no
longer match after updates. Do not replace/reset the user's TCC database, broaden
their permissions, re-sign a running app, or interrupt its child processes.
Moving from an old ad-hoc build can require a new consent decision; previously
launched children keep their old attribution until the user restarts them.
`--skip-notarize` is for a local replacement; public distribution still requires
notarization and stapling as described in `release-process.md`.

Every build stages the Claude sidecar (`package-sidecar.mjs`). By default it holds only
FaifoCode's own files, needs no network, and runs the Claude Agent SDK and Claude Code that you
install with the command Settings > Providers shows. `-DFAIFOCODE_BUNDLE_CLAUDE=ON` bundles
both into a development build: staging then runs `npm ci`, which needs a build-host `node` and
network access, unless `FAIFOCODE_CLAUDE_SIDECAR_DIR` points at an already staged tree. Such a
build cannot be packaged or released. Claude sidecar staging
preserves npm's relative symlinks so the bundle remains
relocatable after the temporary install directory is removed. The macOS bundle
layout check rejects broken or absolute links inside the sidecar.

The sidecar pins Claude Agent SDK 0.3.354 in both package metadata and the lockfile.
The model picker uses the SDK's live model catalog, including Sonnet 5.5; changing
only a UI label does not upgrade the provider runtime.

Claude Team queries pass a names-only `skills` allowlist to the SDK. It includes
project skills in `.claude/skills/<name>/SKILL.md` at the workspace root and
under its subdirectories, the repository development skills, and
`faifocode-browser`. The scan skips hidden directories such as `.git`, dependency
trees named `node_modules`, output directories named `build` or starting with
`build-`, and directories named `dist`, `target`, `out`, `vendor`,
`DerivedData`, or `venv`. It visits directories breadth-first up to eight levels
below the root and checks at most 4,096 workspace directories, including the
root. It skips symlinked subdirectories and supports a linked `.claude` at the
workspace root. The sidecar caches project skill names by working directory
for the life of the process. A new sidecar process picks up changes to the
workspace's skill directories.

Leaders, developers and reviewers receive the same SDK skill allowlist for a
given workspace, including `ket-atlas`, `enterprise-grade`, `frontend-design`
and `faifo-design`. Across providers, the host includes the same bundled skill
routes for all Team roles and ordinary conversations. Faifo Design is used when
selected by the user or already used by the project.
The bundled browser instructions remain available and reference the browser
skill file directly.
Ordinary conversations retain default discovery.

The SDK may still advertise filtered skills in its slash-command inventory.
The pinned SDK loopback test verifies that the model-facing Skill tool accepts
a listed skill and rejects an unlisted one. The SDK still controls skill source
discovery, so adding a nested skill name to the allowlist preserves eligibility
when Claude discovers it. Normal filesystem permissions govern direct reads.

Keep `settingSources` at the SDK default (user, project and local) to preserve
filesystem permission settings and memory. The `plugins` option adds local
plugins to the launch and does not serve as a filter for discovered skills.
Plugin hooks and other plugin capabilities remain under Claude Code settings.
The skill allowlist is a context filter. Treat filesystem and tool permissions
as the security boundary.

### Linux runner package

`faifocode-runner` ships as its own unsigned engineering `.deb`, separate from the
desktop package and from a build directory of its own: configure a fresh Release
tree with the Runner install component on and the desktop off, build the runner
and its job executor, and assemble the package from that component.

```sh
cmake -S . -B build-runner -G Ninja -DFAIFOCODE_EDITION=pro -DCMAKE_BUILD_TYPE=Release \
    -DFAIFOCODE_BUILD_DESKTOP=OFF -DFAIFOCODE_LINUX_RUNNER_PACKAGE=ON \
    -DFAIFOCODE_CONTROL_URL=https://<hosted service>
cmake --build build-runner --target faifocode-runner faifocode_job_executor
SOURCE_DATE_EPOCH=$(git log -1 --format=%ct) \
    packaging/linux/runner/build-runner-package.py --build build-runner \
    --out dist/runner --expected-control-url https://<hosted service> [--revision N]
```

The script installs the `Runner` component (`cmake --install --component Runner`),
refuses a component with a missing file, a GUI plugin, a SQL driver other than
SQLite, a symlink leaving the package, a run path other than `$ORIGIN`, an absolute
`qt.conf` path, a binary naming the build or source tree, or a library `ldd` cannot
resolve on the build host, and takes the package's `Depends` from the system
libraries it loads. The version is the project version (`faifocode-runner --version`
must report it) plus `-N`, 1 by default. It writes
`faifocode-runner_<version>-<N>_<arch>.deb` and `SHA256SUMS`. A tree configured with
`FAIFOCODE_LINUX_RUNNER_PACKAGE=ON` must not be used for the desktop package: a plain
`cmake --install` installs every component.

Installed, the package holds:

- `/usr/lib/faifocode-runner`: the runner, `faifocode_job_executor` beside it, and
  their Qt libraries and plugins;
- `/usr/bin/faifocode-runner`: a wrapper that runs the runner as the
  `faifocode-runner` account with the state directory `/var/lib/faifocode-runner/state`
  and the work directory `/var/cache/faifocode-runner/work`;
- `faifocode-runner.service`: a system service under that account, started once the
  runner is registered; jobs run in the account's user manager, which the package
  keeps running with `loginctl enable-linger`;
- `/etc/apparmor.d/faifocode-job-executor`: allows user namespaces for the job
  executor only, where Ubuntu restricts them. Processes a job starts inherit it,
  nested user namespaces included.

Register as root, with the token on standard input so it stays out of the process
list and the sudo log; the wrapper starts the service when registration succeeds:

```sh
sudo faifocode-runner register - --name <name> < token-file
sudo faifocode-runner status
systemctl status faifocode-runner
sudo faifocode-runner deregister
```

`pair`, `unpair` and `deregister` take the state directory's lock, so the wrapper
stops a running service for them and starts it again afterwards, except after a
successful `deregister`. `status` reads without the lock.

Removing the package stops and disables the service, unloads the AppArmor profile
and turns off the linger the package turned on; it keeps the account, the
registration, the state and the profile file. Purging deletes the state, the work
directory, the job control directory, the profile file and its compiled cache, the
service drop-in, and the account and its group only when the package created them.
Maintainer scripts make no network call: deregister before purging, or remove the
runner on the hosted service afterwards. An upgrade restarts a running
service.

A package built for an `http` loopback hosted service needs `--test-only`; it is named
`..._test-only.deb`, says so in its description, and is never published.
`faifocode_runner_fake_relay_server --port N --token-file PATH` (from `tests/runner`) serves
the test hosted service on that port, writes a registration token to `PATH` and prints one
line per registration, heartbeat (with the state the runner reported) and
deregistration.

### In-app updates (macOS)

Builds do not check for updates by default. Use the
[`release-macos-updates` preset](release-process.md#building-macos-pro-with-sparkle)
for operator-configured releases. For an explicit local macOS test build, supply
a scoped HTTPS appcast, its EdDSA public key and a single target architecture
(ADR 0019):

```sh
cmake --preset dev -B build/dev-sparkle-arm64 \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DFAIFOCODE_UPDATE_CHANNEL=staging \
  -DFAIFOCODE_UPDATE_FEED_URL=https://updates.example.invalid/staging/arm64/appcast.xml \
  -DFAIFOCODE_UPDATE_PUBLIC_ED_KEY="$QA_SPARKLE_PUBLIC_KEY"
```

Configuring then downloads the pinned Sparkle release (set
`FAIFOCODE_SPARKLE_ARCHIVE` to a local copy offline). `cmake --install` embeds
`Sparkle.framework`, and the bundle check fails if the framework or the plist
keys do not match the configuration. Never pass the private key to CMake.
`packaging/macos/publish-update.sh` archives an installed app and regenerates
the appcast with the key from the Keychain or from a file outside the
repository (including resolving the final symlink). Supply explicit channel and
architecture inputs and matching scoped output/feed paths; release mode requires
Developer ID signing and a stapled ticket. See `docs/release-process.md` and the
native-settings isolation procedure in `docs/testing.md` before local QA. It does not
upload. Without a feed, Settings → Updates says that
the build is not configured.

The direct-download install flow is: open the KetSuite-provided DMG, drag
`FaifoCode.app` to its `Applications` shortcut, and replace the existing app when
upgrading. There is no separate daemon or Codex installer. Opening the installed
application negotiates the daemon product version. An idle older daemon exits
and Desktop launches the new bundled helper. An active daemon is retained until
a later launch so replacing the app never terminates a turn. Application state
stays below the user's application-data directory and is not stored in the
replaceable app bundle.

When distributing a replacement build, increment the product version even for a
packaging-only repair. The daemon upgrade handshake accepts only a newer version;
reusing the version can leave the previous daemon running from the renamed backup
bundle. Finish active turns before replacing the app, and retain backup bundles
until no process is using them.

The DMG uses a deterministic Finder layout rather than controlling Finder while
packaging. Its compact retina background, fixed icon positions, hidden chrome,
and drag direction are therefore reproducible in local and headless release
builds without macOS Automation permission.

This target proves layout and runtime dependency deployment only. A package is
not a production artifact until the application, nested helper, and container
have passed the signing, notarization, notice, and release gates.

## Cache stages

Local and CI builds use independent cache stages:

1. Qt SDK, managed by the package manager locally and the Qt action in CI.
2. FetchContent sources in `.cache/fetchcontent`, shared by all build trees.
3. Compiler objects in the selected `sccache` or `ccache` store.
4. Generated and linked output in the preset-specific `build` directory.

Changing a pinned dependency invalidates the source cache key in CI. Changing
source normally invalidates only the affected compiler objects and downstream
links. For a cold build, remove only the stage being investigated.

## Relay probe

`faifoctl probe http|ws` (target `faifocode_relay_probe`, sources in `apps/daemon/src/probe`,
Qt Core, Network, Concurrent and WebSockets only) measures a relay endpoint given on its command
line. Build `faifoctl` and `faifocode_relay_probe_tests`; see [relay-probe.md](relay-probe.md).
It has no default endpoint, and no real address or measurement is committed.

## Formatting and review

Format changed C++ sources before committing:

```sh
clang-format -i path/to/changed.cpp path/to/changed.h
git diff --check
```

Do not mechanically format vendored files or unrelated source. Check the final
diff for generated data, absolute paths, and credentials.

## Verified merge worktree cleanup

The leader starts it with `team_task_cleanup`; no agent and no background job does. Inspect
`merged_worktree_cleanup` in task details for the state and reason. `ready` waits for the
leader's call, `removing` describes a recorded dispatch still being reconciled, `removed`
records a Git-confirmed result, and `kept` records a reason that needs attention: resolve it
and call the tool again. The Team Storage page also offers a kept checkout for manual removal.
A record of an older daemon in `queued` or `agent` is read as `ready`. What is checked, and
what else goes with the task, is in ADR 0140 ("The leader cleans up").

Nothing retries by itself. When the write before the dispatch fails, Git is not started. When
the write after it fails, or the daemon stops in between, the record stays `removing` and the
leader's next call reconciles it against the saved registration.
If the checkout path has already been reused when the daemon records a removal
receipt, cleanup records `kept` and preserves the replacement checkout.
The conversations of cleanup children that an older version started are archived when the
daemon starts, so neither the sidebar nor the phone lists them.

## UI and team content language

The application UI is English. Team content follows the user's prompt and explicit content
instructions; `team.language` is only an optional fallback (`auto`, `en`, `vi`). See the
[contract](decisions/2026-11-18-english-ui-team-content.md) and
[source inventory](team-content-language.md). Never install a translator based on team or
OS language, infer content language from UI language, or rewrite stored content.

The historical Vietnamese catalog remains in `modules/remote/translations`. New English
UI text needs no translation. `faifocode_team_translation_catalog_tests` checks its preserved
entries with `--check-preserved`; the refresh utility remains available for explicit
historical maintenance, not as a required UI-development step. Run
`faifocode_team_page_language_tests`, `faifocode_team_language_tests`, protocol/paired language
fixtures and relevant dialog/sidebar tests. For shared desktop changes, build and run
the consumer tests (`testing.md`, Selective build); the full suite runs only as `testing.md` says.

## External tools

The regular build does not require an authenticated provider call. Codex CLI,
Mermaid CLI, and KetAtlas are runtime integrations. Their installation and
opt-in checks are documented in `agent-workspace.md`, the root README, and
`testing.md`.

On macOS the desktop build also builds `FaifoComputer.app` from
`apps/computer` with the Xcode Swift toolchain (`FAIFOCODE_BUNDLE_COMPUTER_AGENT`,
default ON). The default ad-hoc signature changes on every build, which resets
its Screen Recording and Accessibility grants. To keep the grants across
rebuilds, configure `-DFAIFOCODE_COMPUTER_SIGN_IDENTITY=<codesigning SHA-1>`.
Release signing (`sign-notarize-dmg.sh`) re-signs the nested app with the
release identity.

The standalone browser feasibility app is outside the CMake build. It requires
Node.js 22+. It uses system Chrome/Edge or downloads Chrome for Testing on first
use. The pinned Playwright Chromium below is an optional deterministic test engine:

```sh
cd apps/browser
npm install
npm run install:browser
npm test
```

Run `npm start` for its raw newline-delimited JSON-RPC surface or
`npm run start:mcp` for an Agent-facing MCP server. Neither command starts or
changes FaifoCode. The host origin ceiling is set with
`FAIFOCODE_BROWSER_ALLOWED_ORIGINS` and defaults to loopback.

## Keep a compatible running daemon

For a Desktop-only staging replacement, configure
`-DFAIFOCODE_AUTO_UPGRADE_DAEMON=OFF`. The default is `ON`; `OFF` prevents Desktop
and `faifoctl` from requesting an idle daemon upgrade while preserving local
authentication and feature negotiation. The complete bundle still includes its
matching helper for startup when no daemon is running.

The existing daemon keeps its own compiled service URL. This option cannot switch
it to staging; inspect its `--build-info` independently. Activity summaries need
a daemon advertising `transcript.activity_groups/1`; an older daemon continues
with the existing local grouping until a separately scheduled daemon upgrade.

### Native host transport (phase 3)

The daemon build fetches the pinned, data-only libdatachannel dependency from
`cmake/WebRtc.cmake`. Offline builds may provide
`FETCHCONTENT_SOURCE_DIR_FAIFOCODE_LIBDATACHANNEL` with the complete pinned source
and its three pinned submodules. Dependency build trees stay local to each build.
The daemon advertises the peer-transport capability; it admits offers only after a heartbeat
negotiates that capability. Hosted service feature flags remain the rollout control.
No provider account or quota is needed for `faifocode_daemon_peer_transport_tests`.

`FAIFOCODE_CAPTURE` and `FAIFOCODE_BENCHMARK_STARTUP` runs of Lite use a temporary
INI preference store. They neither restore nor overwrite the installed app's
session/window settings. Captures therefore start from a clean profile; use
`FAIFOCODE_CAPTURE_THEME=light|dark` to choose the preview theme, and see
`docs/design-system.md` for zoom and capture steps.
