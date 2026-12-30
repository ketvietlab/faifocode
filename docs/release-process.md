# Release process

Linux Pro engineering packages use the native Docker recipe in
[linux-desktop-packaging.md](linux-desktop-packaging.md). Build AppImage and deb
on each native architecture, verify installed `--build-info`, run the SDK-free
smoke for both formats, and retain SHA-256 checksums and metadata. These unsigned
build-only artifacts must not be published until the Qt/AppImage source and
notice audit and release approval are complete. Debian repository signing is a
separate follow-up; no production signing material belongs in the build image.

## Branch policy

Three long-lived branches carry every change (ADR 0030):

```text
feature/fix -> test what you changed -> pull request into integration -> merge
                                                                          |
                                         pull request integration -> develop
                                         (promotion provenance + full build,
                                          tests on several OS versions)
                                                                          |
                                             release: main fast-forwards to develop
```

- `integration` receives every feature and fix pull request. Only its lightweight
  public-tree guard runs on PRs; native Linux packaging runs through the normal
  promotion/release build workflow, not integration PRs (ADR 0030).
  Before pushing, the author runs the tests for the part they changed (see
  `docs/testing.md`) and records the commands and results in the pull request.
- `develop` is verified. It receives only promotion pull requests whose head is
  `integration` in this repository and points at the integration tip; the
  `promotion provenance` job refuses anything else. Merge a promotion with a
  merge commit, never squash or rebase: the next promotion recognizes the
  previous one by its second parent. A failed promotion is closed and
  fixed through `integration` (see [Promotion](#promotion)).
- `main` is production and moves only through a release.

Each feature or fix has one pull request, into `integration`. Both editions
release from the same commit history; a change to `core/` and to Pro lands in
one pull request.

A hotfix also goes through `integration`. If an incident forces a direct change
to `develop`, get explicit approval, run the affected tests and merge the same
commit back into `integration` before the next promotion, or the promotion
check refuses it.

### Promotion

The full suite runs here, not during development. When an agent team works on the repository,
its leader starts a promotion once the team has no task left:

1. Check that every finished task is merged into `integration`, then open a pull request with
   head `integration` and base `develop`. Do not promote from a copy of the branch: the
   `promotion provenance` job accepts only the `integration` tip.
2. Hold merges into `integration` while the checks run. Each merge moves the head of the pull
   request, and CI cancels the run and starts again.
3. If every check passes, the promotion is ready to merge, with a merge commit.
4. If a check fails, close the pull request and return to `integration`. Compare the failure
   with the base (`docs/testing.md`, rule 3), fix it with a normal pull request into
   `integration`, and run the failed and related tests only. Then open a new promotion pull
   request.

Branch protection: `integration` has no required checks but allows no
force-push or deletion; `develop` requires `promotion provenance` and the
`build` workflow's jobs (including `linux-daemon (1/10)` through `linux-daemon (10/10)`
and every `os-suite` build and test entry listed in `docs/testing.md`), including
for administrators; `main` keeps its release rules.
The `develop` rule is the intended configuration and must be set by a repository
owner; until then (not configured as of 2026-11-09) a failing promotion check
does not block the merge.

Workflow actions use full upstream commit SHAs (ADR 0080), retaining the previous
version/ref as a comment. Updating one requires verifying the replacement commit
in its owning upstream repository. Build, promotion and spike jobs use explicit
read-only content permissions and do not persist checkout credentials. These
settings do not replace hosted promotion/release checks or the dependency audit.

## Versions and tags

Each edition keeps its own version:

| Edition | Version source | Tag |
| --- | --- | --- |
| FaifoText | `project(FaifoCodeCM VERSION ...)` in `core/CMakeLists.txt` | `lite-vMAJOR.MINOR.PATCH` |
| FaifoCode | `project(FaifoCode VERSION ...)` in `CMakeLists.txt` | `pro-vMAJOR.MINOR.PATCH` |

Tags up to `cm-v0.3.6` are FaifoCode releases from before the merge (ADR 0029)
and stay as they are. To release:

1. Promote the change into `develop` and require every CI job to pass.
2. Raise the edition's version. A `core/` change shipped in Pro also raises the
   Pro version.
3. Fast-forward `main` to the verified commit.
4. Create and push an annotated tag for each edition released.
5. Verify CI on the production `main` commit.

```sh
git switch main
git merge --ff-only develop
git tag -a pro-v0.1.52 -m "FaifoCode 0.1.52"
git push origin main pro-v0.1.52
git switch develop
```

Do not retag, force-push a release branch, or release an unverified `develop`
commit.

## Desktop rename and upgrades

FaifoText is the editor built with `FAIFOCODE_EDITION=lite`. FaifoCode is the
IDE built with `FAIFOCODE_EDITION=pro`. FaifoTerm remains the standalone macOS
terminal. Publish the FaifoText replacement before distributing a FaifoCode
installer under the new filename.

| Platform | FaifoText | FaifoCode | Upgrade |
| --- | --- | --- | --- |
| macOS | `FaifoText.app` | `FaifoCode.app` | Install and open FaifoText first. If the old Lite `FaifoCode.app` is still in Applications, move that bundle to a backup location before dragging the new FaifoCode into Applications. Check the bundle ID if both products have used that filename. |
| Windows | `FaifoText.exe` | `FaifoCode.exe` | Extract portable releases into separate fresh directories and update shortcuts. The previous `FaifoCode.exe` belonged to the Lite editor. Microsoft Store installs use the existing package identity. |
| Linux | FaifoText launcher | FaifoCode launcher and `FaifoCode-<version>-<arch>.AppImage` | Keep the existing desktop IDs, executable names and Debian package name so launchers, scripts and package upgrades continue to find their application. |

On macOS, `dev.faifocode.lite` identifies the old Lite bundle and FaifoText.
`dev.faifocode.pro` identifies the old Pro bundle and FaifoCode. For a staged
install, CMake rejects an occupied `FaifoCode.app` destination unless its
bundle ID is `dev.faifocode.pro`. Finder drag-and-drop uses a filename and
requires the check in the table. If manually replacing Pro, quit it, install
the complete new bundle, and archive the old `FaifoCode Pro.app` after
verifying the new app. Back up or move bundles only. The settings and application
data directories stay in place.

Before promoting the rename to the production Sparkle feed, use disposable
installations to exercise the signed update from an old `FaifoCode Pro.app`.
Test with and without the old Lite `FaifoCode.app` next to it. Check that Pro
updates and relaunches, Lite is untouched, and settings, credential access and
the staged helpers still work. Exercise a fresh install and coexistence with
FaifoText as well. Retain the feed scope, signing identity and keys; the archive
keeps the existing versioned filename convention. Existing appcasts retain
their title and bytes during preflight, while new feeds use the FaifoCode title.

## Pro release

Production Pro desktop DMGs and Linux daemon packages use
`https://api.ketplus.app`. The `release` and `daemon-release` presets enable
`FAIFOCODE_PRODUCTION_RELEASE=ON`; a manual configure must pass that flag explicitly.
It selects the production URL and refuses a conflicting `FAIFOCODE_CONTROL_URL`.
Bundle verification checks the daemon's `--build-info`, rejects another URL and
rejects a runtime-overridable production daemon. For example:

```sh
cmake --preset release
# Headless Linux package:
cmake --preset daemon-release
```

Developer/QA configurations retain the staging default until the staging domain
cutover is approved. A generic `CMAKE_BUILD_TYPE=Release` without the production
flag remains available for explicitly configured staging and isolated local QA.
Use a fresh build directory and explicitly pass both
`-DFAIFOCODE_PRODUCTION_RELEASE=OFF` and the intended `-DFAIFOCODE_CONTROL_URL=...`;
see the [staging/QA DMG commands](development.md#developer-packages).
Turning production mode off in an existing production build does not reset its
cached control URL. Never repurpose that directory for staging/QA; verify the
resulting daemon's `--build-info` against the intended deployment before use.

Windows reaches users through the [Microsoft Store](#microsoft-store-submission) only (decided
2026-12-24): there is no signing certificate, and no Windows ZIP is published. The package checks,
downloads and installs its updates from inside FaifoCode
([ADR](decisions/2026-12-08-windows-store-msix.md)).

For testing, a ZIP is built by `cmake --build --preset daemon-release --target package`
(`release` for the desktop), checked with `packaging/windows/VerifyStagedTree.cmake` after
unzipping; see [development](development.md#windows-package). They are unsigned: until
Authenticode signing exists, sign every `.exe` and `.dll` under `bin\` before the ZIP is
published, and do not publish an unsigned Windows build as a production release. Windows
artifacts are audited for the license notices in `share\licenses\faifocode` like the others.
On every platform the Qt notice file lists each bundled third-party component with the license, copyright and
source recorded in Qt's SBOM, and includes the texts of the licenses that SBOM defines itself
(`LicenseRef-*`). Texts of standard SPDX identifiers (MIT, Zlib, BSD, ...) are not in the Qt
installation and are not copied here: supplying them is left to the legal review before a public
release.

The Pro package carries the browser runtime with the pinned `node.exe`; its Node.js and npm
licenses are in `share\licenses\faifocode\browser-runtime`. The runtime's `node.exe` and the
`.exe`/`.dll` files in `node_modules` are signed with the others before publication.

A production desktop release additionally requires:

- a clean commit on `main` reached through the approved release flow;
- a successful supported-platform build and test matrix;
- packaging, signing, and notarization;
- for builds that update in place, the configured feed and public key, and an
  appcast prepared with `packaging/macos/publish-update.sh` (ADR 0019);
- the license files and exact third-party notices required by `licensing.md`;
- an About surface that identifies the source revision;
- no tokens, transcripts, or signing material in the repository or packages.

Collect the [staged inventory and digest-bound component review](artifact-inventory.md)
for each platform artifact. Its completeness/integrity gate must pass with reviewed
notices and source materials; final archive payload, legal sufficiency, signing and
release approval remain separate requirements. The tooling never authorizes publication.

### Component SBOM

Installing a Pro build writes `SBOM.spdx.json` (SPDX 2.3) beside the license texts:
`FaifoCode.app/Contents/Resources/licenses` on macOS, `share/licenses/faifocode`
elsewhere. `packaging/component_sbom.py` finds where each installed program and library
came from by comparing it with the files of the build machine: the Mach-O UUID or the
GNU build ID, which survive signing and run path changes, or the SHA-256 on Windows.
Components that no file shows, because they are linked statically or embedded as data
(fonts, symbols, design tokens, color themes), come from `packaging/components.json`.
The npm packages are listed with their folder, name and version.
A component has exactly one version in a package, so libraries with version numbers of
their own are separate components, such as the Visual C++ runtime, the Universal C
runtime and each Direct3D compiler DLL.
Lite builds are not covered.

| Step | Missing SBOM, unknown component, npm package that differs from the SBOM, or missing or empty license text |
| --- | --- |
| `cmake --install` | Warns, so a local trial build keeps working |
| `package` target or `cpack` (DMG, ZIP, daemon archive), MSIX | Stops |
| `build-packages.py`, `build-runner-package.py` (Linux) | Stops |
| `sign-notarize-dmg.sh` | Stops; only warns with `--skip-notarize` |
| `publish-update.sh` | Stops in `release` mode |

An unknown component is a library that is new in the package. Add it to `libraries` in
`packaging/components.json` with its license, its notice file and the database that
follows it. Do not rename or exclude the file to pass the check. To check an installed
tree by hand:

```sh
python3 packaging/component_sbom.py check --stage <prefix or FaifoCode.app>
```

Before publishing, scan the SBOM of every package for vulnerabilities. This is the only
check that sees the libraries of the build machine, such as OpenSSL from Homebrew:

```sh
python3 tools/ci/scan_dependencies.py sbom <SBOM.spdx.json> --require-all
```

It must exit with 0. The results and the exceptions are explained in
[testing](testing.md#dependency-scan). For the Linux packages, the `scan-sbom` job of
`linux-pro-packages.yml` scans `SBOM-deb.spdx.json` and `SBOM-appimage.spdx.json`. The
packages of a failed scan must not be published. The DMG and the
Windows package have no such job; scan them by hand.

`Qt-Third-Party-Notices.txt` is written while installing, from the SBOM files of the Qt
build. When one of them does not name a deployed Qt library or plugin, the notices are not
written, and the steps above that stop on a missing license text stop.

Update preparation validates a filename-safe bundle version and readable HTML/Markdown
notes before creating an archive. Existing archive or notes destinations, including
dangling symlinks, are refused rather than overwritten (ADR 0082). This preflight
does not make artifact generation transactional or safe for concurrent writers.

### Microsoft Store submission

The Microsoft Store receives the Pro desktop as an MSIX (`--target msix`, see
[development](development.md#microsoft-store-package-msix)). The Store signs the package, so it
needs no Authenticode certificate of ours. Submitting it is done by hand by the holder of the
Partner Center account; no script or CI job signs in there or publishes anything.
The full CI run packs an MSIX of its own and checks that it installs and starts
([testing](testing.md#windows-store-package-in-ci)); that package is not the one to submit, and it
does not replace the steps below.

Before the upload:

1. Raise the project version: the Store takes each package version once. The package version is
   `<major + 1>.<minor>.<patch>.0` (project 0.3.16 is package 1.3.16.0, project 1.0.0 is package
   2.0.0.0), because the Store
   [refuses a first part of 0](https://learn.microsoft.com/en-us/windows/apps/publish/publish-your-app/msix/app-package-requirements#package-version-numbering).
   The app and the file name keep the project version.
2. Build the package from the release commit with the `release` preset on Windows, in the
   toolchain of [development](development.md#toolchain), and note its SHA-256:

   ```powershell
   cmake --preset release
   cmake --build --preset release
   cmake --build --preset release --target msix
   Get-FileHash build\release\FaifoCode-*-windows-x64.msix -Algorithm SHA256
   ```

   CI builds the same targets with `cmake -S . -B build`; the preset form above has not been run
   as written.

3. Run the [walkthrough](testing.md#store-walkthrough) on the release commit. It builds a package
   of its own, so it checks the source, not the file you upload.
4. Run the Windows App Certification Kit on the package. It installs it, so sign a copy with a
   throwaway test certificate and upload the unsigned original. Do this on a disposable machine,
   in an elevated developer PowerShell of the signed-in desktop (`signtool` on `PATH`):

   ```powershell
   $msix = (Resolve-Path build\release\FaifoCode-*-windows-x64.msix).Path
   $manifest = [xml](Get-Content build\release\msix\stage\AppxManifest.xml)
   $certificate = New-SelfSignedCertificate -Type Custom -KeyUsage DigitalSignature `
       -Subject $manifest.Package.Identity.Publisher -KeyExportPolicy NonExportable `
       -CertStoreLocation Cert:\CurrentUser\My -NotAfter (Get-Date).AddDays(1) `
       -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
   Export-Certificate -Cert $certificate -FilePath "$env:TEMP\msix-test.cer"
   Import-Certificate -FilePath "$env:TEMP\msix-test.cer" -CertStoreLocation Cert:\LocalMachine\TrustedPeople
   Copy-Item $msix "$env:TEMP\msix-test.msix"
   signtool sign /fd SHA256 /sha1 $certificate.Thumbprint "$env:TEMP\msix-test.msix"
   $appcert = "${env:ProgramFiles(x86)}\Windows Kits\10\App Certification Kit\appcert.exe"
   & $appcert reset
   & $appcert test -appxpackagepath "$env:TEMP\msix-test.msix" -reportoutputpath "$PWD\certification-report.xml"
   # Afterwards, stop trusting the test certificate and delete it.
   Remove-Item "Cert:\LocalMachine\TrustedPeople\$($certificate.Thumbprint)"
   Remove-Item "Cert:\CurrentUser\My\$($certificate.Thumbprint)" -DeleteKey
   Remove-Item "$env:TEMP\msix-test.cer", "$env:TEMP\msix-test.msix"
   ```

   These commands ran on a hosted `windows-2025` runner for 0.3.53, with only the two paths
   under `build\release` pointing at a downloaded package and its unpacked manifest. They have
   not been run on a desktop computer.

The kit reports an overall PASS for the 0.3.16 and 0.3.53 x64 packages, with one optional item failing:
**Blocked executables**. Microsoft states that the optional Desktop Bridge tests are
[informational and not used in Store onboarding](https://learn.microsoft.com/en-us/windows/uwp/debug-test-perf/windows-desktop-bridge-app-tests).
The item looks for process-launch calls and for names such as `cmd`, `powershell`, `bash` and
`reg` in binaries and text files, ours and bundled third-party ones alike. It is not fixed:
starting shells, Git and agent CLIs is what the terminal and the agents do. The consequence is
that those features are not expected to work on Windows in S mode, which blocks such programs.
A failure of any other item needs its own review before an upload.

After the first published update, try on a real Store install what a sideloaded package cannot
show (ADR 2026-12-08), on Windows 11 24H2 or later and on an earlier Windows:

- Settings → Updates finds the new version and downloads it.
- "Restart now" with nothing running installs and reopens FaifoCode. From 24H2 check that it
  reopens on the new version: the helper does not wait for the Store after FaifoCode exits.
- With an agent turn running it says what it waits for, and the turn finishes.
- With every window closed and the engine idle, the engine installs and starts again, and a
  phone reaches it afterwards.
- With the Store's automatic updates on, note what the Store does to a running FaifoCode.
- With the app closed, a failed or refused install leaves a message and a working engine.
- Whether the Store answers a cancelled install.
- After a cancel and an exit of the process that asked: whether the package is still in the
  Store's queue, whether the install goes on, and whether the engine started again is closed by
  it. Try this on both Windows versions. Microsoft's
  [download queue](https://learn.microsoft.com/en-us/windows/uwp/packaging/self-install-package-updates#get-download-queue-info)
  notes, written about optional packages, say queued items can outlive a closed application.

Also compare the Certification Kit's report with the previous submission's: the update helper
adds a `powershell.exe` launch to the blocked-executables item.

In Partner Center:

1. Open the FaifoCode product and start a new submission.
2. Product identity: check that `Package/Identity/Name`, `Package/Identity/Publisher` and
   `Package/Properties/PublisherDisplayName` equal the `FAIFOCODE_MSIX_*` defaults in
   `packaging/windows/Msix.cmake`. A mismatch rejects the package.
3. Packages: upload `FaifoCode-<version>-windows-x64.msix`, for the Desktop device family only.
4. Submission options: give the justification for each restricted capability (below).
5. Properties: category Developer tools; the privacy policy URL and support contact are required
   because the app uses the network. Declare that the app can install and run other software
   (agent CLIs and packages the user asks for) if the form asks.
6. Age ratings: complete the questionnaire.
7. Store listings (at least one language): description, at least one screenshot of the real app
   on Windows, and the Store logos the form asks for.
8. Pricing and availability: markets and price, then submit for certification. In the notes for
   certification, say that agent features need an account with an agent provider, and give test
   instructions that work without one.

Restricted capability justifications (adjust the wording, keep the facts):

- `runFullTrust`: FaifoCode is a Win32/Qt desktop IDE. It runs as a full-trust desktop
  application and starts the user's own developer tools (compilers, Git, terminals, agent CLIs)
  as child processes.
- `unvirtualizedResources`: FaifoCode and every process it starts must read and write the same
  `AppData` files and `HKCU` keys as the same tools run outside the app: Git, SSH, npm and
  agent CLI configuration, credentials and caches, and FaifoCode's own settings shared with its
  background engine and `faifoctl`. With write virtualization on, a sign-in or a package installed
  inside FaifoCode would exist only inside the package and be lost on uninstall, and tools outside
  it would not see it. The manifest only turns off file system and registry write virtualization;
  it asks for no elevation.

### Building macOS Pro with Sparkle

Use the opt-in `release-macos-updates` preset for a release that checks an R2
appcast. The `dev` and `release` presets leave updates disabled by default.
The release owner supplies `QT_ROOT` for the target architecture: the official
Qt 6.11.3 SDK for macOS in its own folder, not the Homebrew formulae, which move to new
versions on their own (development builds may still use them). One way to get it:

```sh
python3 -m venv "$QT_TOOLS/venv"
"$QT_TOOLS/venv/bin/pip" install aqtinstall==3.3.0
"$QT_TOOLS/venv/bin/aqt" install-qt mac desktop 6.11.3 clang_64 -O "$QT_TOOLS/qt" \
  -m qt5compat qtwebsockets qtwebview
export QT_ROOT="$QT_TOOLS/qt/6.11.3/macos"
```

The SDK is universal. Installing cuts its frameworks and plugins down to the one architecture in
`CMAKE_OSX_ARCHITECTURES`, or the build machine's when that is empty; with both listed the
bundle stays universal. The bundle's SBOM names the Qt it carries: `versionInfo` of the `SPDXRef-Component-qt`
package in `Contents/Resources/licenses/SBOM.spdx.json`. OpenSSL still comes from the build
machine's Homebrew, so scan that SBOM before publishing (see [Component SBOM](#component-sbom)).
The release owner also supplies
the approved `FAIFOCODE_UPDATE_BASE_URL` (the public HTTPS base before channel
and architecture), and `FAIFOCODE_UPDATE_PUBLIC_ED_KEY` (the Sparkle public key
for that feed). Keep operator configuration outside this repository.

Run once per channel and architecture. This example stages a production Apple
Silicon build in fresh operator-supplied `INSTALL_STAGE` and `SIGNED_STAGE`
directories outside the checkout.

```sh
export FAIFOCODE_UPDATE_CHANNEL=production
export FAIFOCODE_UPDATE_ARCH=arm64
: "${FAIFOCODE_UPDATE_BASE_URL:?set the approved public HTTPS base}"
: "${FAIFOCODE_UPDATE_PUBLIC_ED_KEY:?export the public key for this feed}"
UPDATE_DOWNLOAD_PREFIX="${FAIFOCODE_UPDATE_BASE_URL%/}/$FAIFOCODE_UPDATE_CHANNEL/$FAIFOCODE_UPDATE_ARCH/"
export FAIFOCODE_UPDATE_FEED_URL="${UPDATE_DOWNLOAD_PREFIX}appcast.xml"

cmake --preset release-macos-updates
cmake --build --preset release-macos-updates
cmake --install "build/release-macos-updates/$FAIFOCODE_UPDATE_CHANNEL/$FAIFOCODE_UPDATE_ARCH" \
  --prefix "$INSTALL_STAGE" --component Runtime
```

Use `x86_64` with the corresponding Qt/toolchain for the Intel release. The
bundle check compares `SUFeedURL` and `SUPublicEDKey` with the build settings,
then checks that the feed ends in the selected channel and architecture and
that the executable carries exactly that Mach-O architecture. Each pair has a
separate build directory. For a staging build, set the update channel to
`staging`. When targeting staging for daemon Control as well, pass the same
production-mode and Control URL overrides described above.

After the owner approves signing and notarization, stage the signed app and
prepare its scoped feed. Use the `bin` directory of the pinned Sparkle SDK as
`SPARKLE_BIN` and provision the Sparkle signing key through the release Keychain.
Keep the same update prefix, channel and architecture through the R2 upload.

```sh
packaging/macos/sign-notarize-dmg.sh --app "$INSTALL_STAGE/FaifoCode.app" \
  --output "$SIGNED_STAGE/FaifoCode.app" --identity "$DEVELOPER_ID_IDENTITY" \
  --notary-profile "$NOTARY_PROFILE"

UPDATE_DIR="$UPDATE_ROOT/$FAIFOCODE_UPDATE_CHANNEL/$FAIFOCODE_UPDATE_ARCH"
packaging/macos/publish-update.sh --app "$SIGNED_STAGE/FaifoCode.app" \
  --updates-dir "$UPDATE_DIR" --download-url-prefix "$UPDATE_DOWNLOAD_PREFIX" \
  --channel "$FAIFOCODE_UPDATE_CHANNEL" --arch "$FAIFOCODE_UPDATE_ARCH" \
  --sparkle-bin "$SPARKLE_BIN"

python3 -I packaging/macos/upload-update-r2.py publish \
  --updates-dir "$UPDATE_DIR" --download-url-prefix "$UPDATE_DOWNLOAD_PREFIX" \
  --channel "$FAIFOCODE_UPDATE_CHANNEL" --arch "$FAIFOCODE_UPDATE_ARCH"
```

The last command is a dry run. The owner follows the R2 review and execution
steps below before adding `--execute`. Run the publication sequence manually,
outside the build and promotion workflows.

### Preparing a scoped macOS update

`publish-update.sh` defaults to `--mode release`: strict code-signature verification,
a Developer ID Application authority and a valid stapled notarization ticket on the
app are required before archiving. `--mode local-qa` explicitly permits an ad-hoc
signed local fixture, but still requires a valid signature. Never publish QA output.
Apple account use and notarization require the release owner's approval.

Pass `--channel staging|production` and `--arch arm64|x86_64` explicitly. Use a
separate output directory ending in `<channel>/<arch>` and an HTTPS download prefix
ending in `/<channel>/<arch>/`. Local QA also accepts HTTP on a literal loopback
address (for example `127.0.0.1` or `[::1]`); HTTP elsewhere and HTTP release output
are refused. Channel/architecture scoping still applies to QA. The app's compiled feed must equal that prefix plus
`appcast.xml`, and its main executable must have exactly the selected architecture.
For example, with operator-supplied paths:

```sh
packaging/macos/publish-update.sh --app "$STAGED_APP" \
  --updates-dir "$UPDATE_ROOT/production/arm64" \
  --download-url-prefix https://updates.example.invalid/production/arm64/ \
  --channel production --arch arm64 --sparkle-bin "$SPARKLE_BIN"
```

Substitute the approved distribution origin when configuring and preparing the app.
The command only prepares files; it never uploads or authorizes publishing.
Existing feeds must carry matching `urn:faifocode:release` channel, architecture
and release mode metadata and scoped archive URLs. Legacy feeds without mode or
scope require a clean output directory and an explicit release migration. Keep
QA and release artifacts in separate directories, even when both use HTTPS.
Identity metadata is created only for a new feed before Sparkle generation.
Existing appcasts are validated without rewriting any bytes, preserving namespace
prefixes, declarations and signatures. Exported signing-key paths are resolved through
all symlinks before a filesystem-identity ancestry check (including case aliases) and before being passed to Sparkle.
The app pins the compiled feed through its delegate: restoring an old `SUFeedURL`
preference cannot switch the build's channel or redirect it to HTTP.

Architecture-aware clients require every appcast item to carry the Sparkle
channel `faifocode-arm64` or `faifocode-x86_64`, matching its scoped release.
`publish-update.sh` validates the executable and adds the item channel before
Sparkle generates or signs the feed. R2 validates the tag on every item before
publishing or restoring an appcast.

For an existing untagged feed, prepare the next release in a clean
`<channel>/<arch>` output directory using the same approved download prefix.
Keep the old appcast bytes for incident records. R2 can snapshot an untagged
live feed during the switch. For rollback after the switch, use a snapshot
with matching item tags. Older clients listen to Sparkle's default channel,
so users of those builds need a one-time install of the first architecture-aware
release from its signed DMG before they can receive tagged updates. Coordinate
that transition before replacing a live untagged feed.

For local update QA, follow the native-settings isolation procedure in
[testing](testing.md#desktop-update-qa-isolation). Use only a throwaway key,
a loopback feed and a disposable complete bundle. Never replace or relaunch the
normal installed application. One manual update check on the real release build
remains an owner-operated pre-release check.

### Publishing the macOS update to R2

Cloudflare R2 serves the static feed and update assets. The release owner maps
the approved public HTTPS prefix to the R2 keys `<channel>/<arch>/appcast.xml`,
`<channel>/<arch>/FaifoCode-<version>.zip`, and sibling delta and release-note
files. Snapshots are stored at
`<channel>/<arch>/snapshots/<version>/<sha256>.xml`. Keep snapshots and every
object they reference for the rollback window. The public route only needs to
serve the appcast and its assets. Keep the snapshot path out of the public route
when access is controlled by a proxy or Worker.

Use Python 3 and AWS CLI v2 with `s3api put-object` support for `--if-match` and
`--if-none-match`. The owner issues a bucket-scoped R2 S3 token with object read
and write access and provides the expected bucket and S3 endpoint through the
release environment. Set `FAIFOCODE_R2_BUCKET` and `AWS_ENDPOINT_URL_S3` there. Use
an owner-provisioned `AWS_PROFILE` in the AWS files outside the checkout or
inject `AWS_ACCESS_KEY_ID` and `AWS_SECRET_ACCESS_KEY` from the release secret
store, with `AWS_SESSION_TOKEN` for temporary credentials when applicable.
Keep these values outside the checkout, command arguments and release logs.

Run this plan first with the prepared release directory and the same public
prefix used in the app bundle. The dry run checks local inputs and lists the
keys it would write. It works without AWS configuration and does not contact R2.

```sh
python3 -I packaging/macos/upload-update-r2.py publish \
  --updates-dir "$UPDATE_ROOT/production/arm64" \
  --download-url-prefix https://updates.example.invalid/production/arm64/ \
  --channel production --arch arm64
```

Keep the prepared directory stable during publication and retain the files
referenced by its appcast. The owner reviews the plan, confirms the signing and
notarization checks, destination scope and staging verification, then reruns
the same command with `--execute`. Check the public feed and its archive URLs
after publication. Configure the public cache to honor the appcast's 60-second
TTL (or bypass edge caching for `appcast.xml`), and verify that behavior during
staging. Versioned assets use a one-year immutable cache policy.

Execution checks R2 before uploading. Identical objects are reused and any
content collision under an existing asset key stops the release. The tool uses
conditional writes so a concurrent publisher cannot overwrite an asset or
replace an appcast that changed during the run. It uploads the archives, deltas
and notes first, saves the exact previous live appcast as a snapshot if it is
changing, then writes `appcast.xml` last. Record the printed snapshot key in the
release record. First publication has no previous appcast to snapshot. If an
upload or connection fails, review the live appcast and rerun the plan before
retrying. Unreferenced artifacts left by a failed attempt can be reused if
their contents match.

### Rolling back the macOS update feed

Use a snapshot ID printed during an earlier publish or rollback. Omit the scope
and `snapshots/` from `--snapshot` and pass only `<version>/<sha256>.xml`.

```sh
python3 -I packaging/macos/upload-update-r2.py rollback \
  --snapshot "$SNAPSHOT_ID" \
  --download-url-prefix https://updates.example.invalid/production/arm64/ \
  --channel production --arch arm64
```

After reviewing the scope and snapshot, the owner adds `--execute`. The tool
checks the snapshot's digest, metadata and referenced objects, snapshots the
displaced live feed, then restores the prior bytes. Confirm the public appcast
afterward and purge its edge cache if it still serves the withdrawn feed.
Rollback withdraws the newer version from future feed checks. It does not
reverse updates already downloaded or installed, and the app never downgrades.
For clients already updated, publish a fixed release with a higher version.

### Packaging the macOS app

Packaging is not complete yet. Passing CI is necessary but does not by itself
authorize distribution of an official binary.

The unsigned package layout is available through the CMake `package` target as
a branded drag-to-Applications DMG with a deterministic Finder layout that does
not require Automation permission during packaging. It installs the per-user
daemon inside `FaifoCode.app` and deliberately excludes Codex CLI. Replacing the
app preserves journal/token state outside the bundle; on first open, version
negotiation replaces an older daemon only when it has no active turn. Package
creation fails if the helper, Qt/QML runtime, SQLite driver, or nested code
signature is incomplete.

`packaging/macos/sign-notarize-dmg.sh` turns that DMG into one Gatekeeper opens
on other Macs. It signs the app inside-out with a Developer ID Application
identity and the hardened runtime: bundled `node` gets
`faifocode-browser-node.entitlements`, and nested code already signed by another
team's Developer ID keeps that signature. It notarizes and staples the app
itself, then signs, notarizes and staples the DMG. The app needs its own ticket:
Gatekeeper assesses the copy in `/Applications`, and without a stapled ticket
the first launch waits on an online lookup and a scan of every bundled file
(about 6,800), which on macOS 27 left the process at `_dyld_start` long
enough to be reported as not responding.

```bash
packaging/macos/sign-notarize-dmg.sh --dmg build/release/FaifoCode-<version>-arm64.dmg \
    --identity "Developer ID Application: <team name> (<team id>)" \
    --notary-profile faifocode-notary
```

The same tool accepts `--app <staged>/FaifoCode.app --output <signed>/FaifoCode.app`
for a complete app-only replacement. It copies the source, signs nested code in
the same order, requires a Developer ID authority and matching Team ID, and checks
that the app's designated requirement is not a cdhash. `--skip-notarize` does not
weaken signing; it only skips the Apple submission/stapling steps and is limited
to local use. Keep the bundle identifier and signing Team stable across updates
so TCC can recognize the app. Ad-hoc engineering builds must not be offered as
replacements merely because strict signature verification succeeds.

The identity's private key stays in the login Keychain. The person holding the
Apple ID creates the notary profile once per machine with
`xcrun notarytool store-credentials faifocode-notary --apple-id <id> --team-id <team>`
and types an app-specific password at its prompt. Neither secret enters this
repository, the script's arguments, CMake arguments or logs. Each archive is published under a new
`PROJECT_VERSION`; the EdDSA private key stays in the release Keychain or secret
store and never enters this repository, CI logs, or CMake arguments.
