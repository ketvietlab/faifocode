# Linux Pro engineering packages

`packaging/linux` builds the Pro desktop as an unsigned AppImage and a Debian
package. Ubuntu 24.04 (glibc 2.39) is the minimum baseline. Builds are native:
amd64 uses an x86_64 host, and arm64 uses an aarch64 host. The recipe never
registers binfmt handlers or changes the host's emulation configuration.
The Lite and headless-daemon recipes remain separate.

These are **engineering artifacts, not approved release downloads**. The
production release signing key remains unset; verification stays fail-closed.
Nothing in this recipe signs, uploads, publishes or enables a host service.
The exact Qt notices/source offer and the AppImage runtime's static dependency
source/relink obligations in `licensing.md` must be completed before distribution.

## Build

Use a clean public checkout including its submodules, a task-owned build directory
outside temporary storage, and Docker on the native Linux host. A one-way Mutagen
source sync may transport the checkout; ignore `.git`, build trees and caches,
and retain a matching Git checkout on the destination for build identity. Sync
the committed source before the final build. Never run from a dirty source tree
when recording release provenance.

The image takes its Ubuntu packages, such as the OpenSSL the AppImage carries, when
its layers are built. `--pull --no-cache` keeps a rebuild from reusing older ones
from the local layer cache.

```sh
docker build --pull --no-cache --build-arg FAIFOCODE_DESKTOP=1 \
  --build-arg 'QT_MODULES=qt5compat qtwebengine qtwebview qtwebsockets qtwebchannel qtpositioning qtshadertools' \
  -f packaging/linux/Dockerfile.build -t faifocode-pro-builder .
mkdir -p "$BUILD_ROOT/home"
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/build/home \
  -v "$PWD:/src:ro" -v "$BUILD_ROOT:/build" faifocode-pro-builder \
  bash /src/packaging/linux/build-desktop.sh /src /build/desktop
```

`BUILD_ROOT` must name a new or this task's existing absolute directory. The
output directory must be new; packaging refuses to delete existing artifacts.
`FAIFOCODE_LINUX_PACKAGE_OUTPUT_DIR` can select a new output when reusing a build.
The script builds Release Pro with `FAIFOCODE_PRODUCTION_RELEASE=ON`, remote demo
disabled, and the production control policy; it does not change account or
service configuration. Qt 6.11.3, Node and browser/sidecar dependencies use their
existing pins. The AppImage runtime is pinned by immutable asset ID and SHA-256
in `appimage-runtime.json`; a download or cache hash mismatch aborts packaging.
Before assembling either format, a pinned notice supplement restores the MIT
library notice missing from `standardwebhooks@1.1.1`'s published npm archive.
A package-manifest/notice mismatch fails assembly, and a different existing
upstream LICENSE is never overwritten. This does not conclude SDK redistribution
rights or the remaining Qt/Chromium/source-offer review.

The build uses three compiler jobs and `SOURCE_DATE_EPOCH` from the public source
commit. Package timestamps and ownership are normalized. Dependency downloads,
the compiler image and generated code can still vary; this is a repeatable
recipe, not a claim of bit-identical artifacts across arbitrary SDKs or hosts.
Keep the Docker image identity, source commit, metadata and checksums with results.
The staged browser import probe uses a private temporary home and a minimal
environment, so numeric container users do not need a passwd entry and do not
inherit the build user's browser settings, credentials or Node preloads.

## Installed layout and checks

The AppImage has `AppRun` and `usr/`; the deb installs the same runtime under
`/opt/faifocode-pro`, with a `faifocode-pro` launcher, desktop entry and hicolor icons.
`faifocode-pro --build-info` reports the bundled daemon's build identity and fixed
production URL. `faifocode-pro --daemon` starts that daemon. Both formats include
dynamic Qt libraries, QPA/QML plugins, the WebView backend, QtWebEngineProcess,
WebEngine resources/locales, the browser helper's pinned Node runtime, the Claude
sidecar (without the Claude Agent SDK or Claude Code), and license inventory. The browser engine follows the existing browser
runtime's first-use installation policy; the package does not preinstall Chromium.
Provider CLIs and provider authentication are user-managed.
Relative ELF RUNPATHs and `qt.conf` beside the app and WebEngine helper locate
the bundled Qt runtime. The launcher does not set `LD_LIBRARY_PATH`,
`QT_PLUGIN_PATH`, `QML*` or `QTWEBENGINE*`; child processes retain the user's
original values (including unset and empty values). The installed app's
`--check-child-environment` diagnostic spawns a child and reports only these
loader/Qt variables for the offline smoke to compare against its input.
Only the product's SQLite driver is deployed. Optional vendor SQL drivers and
serial/NMEA hardware positioning are excluded. X11/Wayland, GTK3, graphics and
font system libraries are declared in `runtime-packages.txt` and deb dependencies;
an AppImage still needs this supported desktop baseline, not just a bare kernel.
OpenSSL 3 is the exception, because Ubuntu 26.10 installs OpenSSL 4 by default. The AppImage
carries `libssl.so.3` and `libcrypto.so.3`, the build distribution's own that the product linked;
the deb depends on `libssl3t64`, which 24.04 and 26.10 both have and which gets the
distribution's security updates. An OpenSSL fix therefore needs a new AppImage, not a new deb.
Assembly checks both rules on the final payload and records the version, source and license.
The ARM Qt WebEngine SDK additionally uses the distribution's Snappy, Opus,
WebP demux/mux and MiniZip libraries; the common baseline declares these too.

### Desktop session

The package carries Qt's Wayland and X11 platform plugins. When a Wayland session also offers
X11 (`DISPLAY` is set), the app is an X11 client through XWayland; with Wayland alone it is a
native Wayland client. `QT_QPA_PLATFORM=wayland` or `xcb` set by the user wins, and children
never inherit the app's choice (`LinuxDisplay`).

X11 comes first because of trials in KDE Plasma 6 with Qt 6.11. The chat views are windows
embedded in the main window. A Wayland compositor gives the keyboard to the main surface only and
Qt does not pass it on, so the chat box took clicks but no typing, while under XWayland typing,
Escape and Vietnamese input worked there unaided. For sessions without X11,
`EmbeddedWindowInput` makes the embedded window Qt's focus window and sends it the keys; the
same trial then passes on native Wayland. That was with Qt's IBus module. The compositor's own
input method (text-input) is still unchecked, so try it before putting Wayland first again.
As an X11 client the app reads the screen scale at startup: it opens sharp at 150%, and a scale
changed while it runs applies after a restart.
`SESSION_PLUGINS` in `build-packages.py` lists what a session needs (platforms, xdg-shell,
OpenGL, window frames, portal dialogs, input methods); assembly fails and names a missing one.

On Linux the app also differs from macOS and Windows in these ways:

- **One running app** (`AppInstance`). A launcher starts the executable again on each
  click. The first process of a profile and display holds a file lock in
  `XDG_RUNTIME_DIR`, or in the app's data directory when the session has none; a later one hands it the paths and the launcher's activation token over a
  socket only the user can open, and exits. Without a path the window used last is raised, a
  file opens in the This Mac window used last, and a folder opens as itself: the window that
  shows it is raised, a checkout goes to its repository's window, and a folder inside a checkout
  gets a window of its own. Windows on another display of the same user are never raised: the
  repository sockets (`RepositoryRouter`) are per display too. The kernel releases the lock however the process ends.
  While the lock is held a launch never starts a second app. It waits up to 60 seconds, because
  a first start on a cold disk cache took up to 32, and becomes the app if the other process
  ends meanwhile. After that it says that FaifoCode is not responding, and exits. Only where no
  lock or socket can be made does each launch start its own app.
- **Taskbar count** (`LinuxLauncherBadge`). The app sends the Unity `LauncherEntry` signal
  itself: Qt's `setBadgeNumber()` puts the application name in the D-Bus object path, where
  the space in "FaifoCode Pro" is not allowed.
- **File dialogs** (`LinuxFileDialogs`). Qt has native dialogs for GTK desktops only. Elsewhere
  the app selects Qt's `xdgdesktopportal` platform theme when the desktop's portal can choose
  folders (FileChooser version 3), and otherwise keeps Qt's own dialog. A
  `QT_QPA_PLATFORMTHEME` set by the user wins, and children never inherit the app's choice.
- **Keys** are kept only in the desktop's Secret Service (GNOME Keyring or KDE Wallet). An
  account without a default keyring cannot create its host identity, and the daemon log and
  sign-in say so; there is no plaintext fallback.

The deb contains `faifocode-pro-agent.service` as an **optional, disabled user
unit**. It has no maintainer script and never starts a daemon at install time.
Enable it only after a user explicitly chooses to run a background daemon.
Uninstall/rollback through the package manager; stop a user-enabled unit first.
AppImage rollback selects the previous complete AppImage. Neither path replaces
individual files inside an active installed runtime.

```sh
docker build -f packaging/linux/Dockerfile.desktop-smoke -t faifocode-pro-smoke .
docker run --rm --network=none -v "$BUILD_ROOT/desktop/linux-packages:/artifacts:ro" \
  faifocode-pro-smoke /artifacts/FaifoCode-VERSION-x86_64.AppImage https://api.ketplus.app
docker run --rm --network=none -v "$BUILD_ROOT/desktop/linux-packages:/artifacts:ro" \
  faifocode-pro-smoke /artifacts/faifocode-pro_VERSION_amd64.deb https://api.ketplus.app
```

The clean image has no Qt SDK, account or provider executable. It tests actual
AppImage extraction/deb installation, dynamic linkage, fixed build-info policy,
daemon/CLI workspace operations with synthetic local data, token permissions,
SIGTERM, child-environment isolation, GUI startup under Xvfb and a window in a headless
Wayland compositor that has no XWayland. The root-only test disables the WebEngine
sandbox inside the disposable container; the shipped launcher never does.
No browser session, hosted account, provider quota or external network is used.

Artifacts include both packages, `BUILD-METADATA.json`, `SHA256SUMS`, and
`SBOM-deb.spdx.json` and `SBOM-appimage.spdx.json`, copies of the
[component SBOM](release-process.md#component-sbom) each package carries. They differ:
only the AppImage brings OpenSSL and its own runtime. After assembly, offline extraction inventories the entire
deb (control metadata and wrapper/data tree) and AppImage (actual runtime prefix plus
SquashFS root). Each format's `deb-evidence/` or `appimage-evidence/` contains a detailed
file/component SBOM, an unapproved review template and `ARTIFACT-EVIDENCE.json` binding
the package, metadata, inventory and SBOM digests. See [artifact inventory](artifact-inventory.md)
for the fail-closed review check and its limits. `publicationAuthorized` is always false; a successful
smoke test does not satisfy the remaining licensing or release-signing gates.
The release checklist must add complete transitive notices, corresponding source
and any relinking materials, a per-platform audit, and Debian repository signing.

## Native CI

`linux-pro-packages.yml` is reusable. The normal build/release workflow calls it
for both architectures only at its existing promotion/release triggers. Integration
PRs have no native build CI (ADR 0030). amd64 uses Ubuntu 24.04; arm64 uses the native
`ubuntu-24.04-arm` runner with the same recipe. Read-only repository permissions
and a seven-day workflow artifact keep the SBOMs, evidence files, build metadata
and checksums. The packages themselves are not uploaded; build them locally with
the commands above for QA. The records are uploaded after successful assembly,
before the clean smoke. Artifact existence alone is not a pass: the native
job and both clean-format smokes must finish green before release acceptance.
The `scan-sbom` job then looks up the libraries of both packages in the vulnerability
databases ([Dependency scan](testing.md#dependency-scan)). It must be green too.
There is no release upload, feed update, production secret or signing step.
No manual release workflow dispatch is needed. Native ARM CI is the selected
execution route; never enable host emulation as a fallback.
Native ARM run [43395056220](https://github.com/ketvietlab/faifocode/actions/runs/43395056220)
already passed compilation, tests and both SDK-free artifact smokes. That earlier
build-only PR run remains engineering evidence; its integration PR caller was
removed, and no replacement run is dispatched for the review fixes.
