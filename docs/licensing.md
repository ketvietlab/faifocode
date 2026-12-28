# Licensing and distribution

This document records the license boundary planned for FaifoCode, the licenses of
the dependencies currently used by the development tree, and the work required
before distributing official binaries. It is an engineering compliance record,
not legal advice.

## Product boundary

The repository and licensing split is (ADR 0029):

| Repository or product | Visibility | License |
| --- | --- | --- |
| `faifocode` / FaifoCode (Lite) and FaifoCode Pro | Public | MPL 2.0 |
| the private mobile app | Private | Proprietary |
| Ketsuite cloud services (hosted service, gateway, accounts, KétRouter) | Private | Proprietary |

The Lite edition contains only `core/`: the native editor, workspace, Git
integration, terminal, and local document preview. Pro adds Agent Workspace,
model-provider adapters, Atlas, the daemon, and the service client. Until ADR 0029
Pro was a separate proprietary repository; the copyright holder
relicensed that source under MPL 2.0 when importing it here.

MPL 2.0 applies at file level. Files that are not MPL-covered state their own
license, such as the MIT agent skills below and third-party license texts. A fork may combine this source with
proprietary files, but a shipped modification to an MPL-covered file must stay
available under MPL 2.0.

Reference: https://www.mozilla.org/en-US/MPL/2.0/FAQ/

## Trademarks

The FaifoCode and FaifoCode Pro names, the earlier FaifoCode and FaifoCode Pro names, the
icon (`assets/brand/faifocode-icon*.svg` and every derivative: app icons, installer
artwork), the drawn logo (`core/assets/brand/faifocode-logo-*.svg`) and the wordmark
lockups are trademarks, all rights reserved.
They are visible in the public tree but not licensed: not by MPL 2.0, and not by the
OFL texts that cover Porto Faifo Symbols, the Terminal icon and the fonts.
[TRADEMARKS.md](../TRADEMARKS.md) lists the covered files and the permitted uses. A
distribution of a fork must replace them with its own name and icon.

## Direct dependencies

The following components are compiled, linked, or embedded into the current
application.

| Component | Pinned version | Integration | License | Distribution requirement |
| --- | --- | --- | --- | --- |
| Qt | 6.11 required; release packages for macOS, Linux and Windows use 6.11.3 | Dynamic frameworks/libraries | LGPL 3.0, GPL alternatives, or commercial | Follow the selected Qt license and include Qt and third-party notices |
| Scintilla | `rel-5-5-2`, commit `a1c86144eed9e3d2187e3a8b391d11ca909f00d2` | Compiled statically | Scintilla permissive license | Preserve its copyright and permission notice in copies and supporting documentation |
| Lexilla | `rel-5-5-2`, commit `3e6f317eed854bc312b4c4453206189d381c7ae7` | Compiled statically | Scintilla permissive license | Preserve its copyright and permission notice in copies and supporting documentation |
| libvterm | `v0.3.3`, commit `9d6d2112335080312ef8c36667fa717ded4f7daf` | Compiled statically | MIT | Include its copyright and license text |
| miniz | 3.1.2, commit `77d0dce8627735138c51770d1799a1ef48f2117d` | Compiled statically for bounded ZIP theme reads; no executable or network transport | MIT | Ship `miniz-MIT.txt` complete with Lite and Pro |
| Project Nayuki QR Code generator | v1.8.0, commit `720f62bddb7226106071d4728c292cb1df519ceb` | Vendored C++ encoder compiled statically into `faifoctl` and the Windows and Linux desktop; local QR generation | MIT | Ship `Nayuki-QR-Code-generator-MIT.txt` with `faifoctl` and with those desktop packages |
| KetPlus Syntax | commit `d2aaafeb812600d0dc7742d520749f9e263c09f7` | Compiled statically; brings Lexilla, tree-sitter and its TypeScript and JavaScript grammars as submodules | MPL 2.0 | Ship the license text; publish source for any modified file |
| FaifoQt | commit `79afca457dbd4b58cf00c84feaa19843e23bcd6f` (the devices icon, PR #84; dialogs and toasts above native children on X11, PR #83; hover cards show whole on their first open, PR #82; the bell icon, PR #81; no black corners around popups on Windows, PR #80; spinners step at 60 Hz, one frame a step, PR #79; command palette search icon, PR #78; no sidebar repository or team counts; diff syntax colours and diff text size; even file tree indent, PR #75; HoverCard since PR #74; Porto Faifo Symbols 1.1.1 since PR #70) | Compiled statically into the Qt UI (ADR 0035) | MPL 2.0 | Ship the license text; publish source for any modified FaifoQt file |
| tree-sitter | v0.27.2, commit `3fb7be49` (inside KetPlus Syntax) | Compiled statically for TypeScript and JavaScript locals (ADR 0137) | MIT | Include its copyright and license text (`tree-sitter-MIT.txt`) |
| tree-sitter-typescript | v0.23.2, commit `f975a621` (inside KetPlus Syntax) | Generated parsers compiled statically; KetPlus Syntax's locals queries derive from its queries | MIT | Include its copyright and license text (`tree-sitter-typescript-MIT.txt`) |
| tree-sitter-javascript | v0.25.0, commit `44c892e0` (inside KetPlus Syntax) | Generated parser compiled statically; KetPlus Syntax's locals queries derive from its queries | MIT | Include its copyright and license text (`tree-sitter-javascript-MIT.txt`) |
| Faifo Design tokens | 0.4.0, inside FaifoQt | Compiled into FaifoQt | MIT | Include the copyright and license text (`Faifo-Design-LICENSE.txt`) |
| Porto Faifo Symbols | 1.1.1 SVGs, inside FaifoQt | Embedded unmodified in FaifoQt Qt resources | SIL OFL 1.1 | Ship the copyright and complete OFL text (`Porto-Faifo-OFL-1.1.txt`, the same text as the fonts) |
| FaifoQt icons | The kit's own SVGs, inside FaifoQt, Copyright 2026 The FaifoQt Authors | Embedded in FaifoQt Qt resources | SIL OFL 1.1 | Ship the copyright and complete OFL text (`FaifoQt-Icons-OFL-1.1.txt`) |
| FaifoTerm app icon | `core/assets/brand/faifoterm.svg`, Copyright 2026 Két Việt | Rendered into the FaifoTerm app icon | SIL OFL 1.1 | Keep the SPDX lines in the SVG; ship the OFL text (`Porto-Faifo-OFL-1.1.txt`) |
| Porto Faifo Sans and Porto Faifo Mono | 1.3.0 official ZIPs pinned by SHA-256 | Five unmodified Sans TTF faces (Light to Bold) and three Mono faces (Regular, Medium, Bold) fetched at build time and embedded in Qt resources of FaifoCode, FaifoTerm and FaifoCode Pro | SIL OFL 1.1 | Ship the copyright and complete OFL text (`Porto-Faifo-OFL-1.1.txt`) |
| Faifo Design | 0.4.0 color-scheme snapshots in `core/resources/color-schemes` | Embedded configuration data | MIT | Include the publisher notice in CM color-scheme resources |
| Sparkle | 2.10.0 release archive pinned by SHA-256 | Unmodified framework in `Contents/Frameworks`, only when `FAIFOCODE_UPDATE_FEED_URL` is set (ADR 0019) | MIT, plus the bsdiff and other notices in its `LICENSE` | Ship `Sparkle-MIT.txt` complete |

Scintilla and Lexilla license:
https://www.scintilla.org/License.txt

libvterm license:
https://github.com/neovim/libvterm/blob/v0.3.3/LICENSE

### Daemon peer transport dependencies

`cmake/WebRtc.cmake` pins libdatachannel 0.24.6 (MPL-2.0), libjuice
`cb523763255f241442da1fbdd72c498f33a54b35` (MPL-2.0, the upstream zero-tiebreaker
fix), usrsctp `fec583d54493f879d2ae44a743423bf8a04371ab` (BSD-3-Clause) and
plog `94899e0b926ac1b0f4750bfbd495167b4a6ae9ef` (MIT). They are statically linked
into the daemon. libdatachannel, usrsctp and libjuice each carry a local patch, published as
`cmake/patches/libdatachannel-transports.patch` (MPL-2.0),
`cmake/patches/usrsctp-send-timer-count.patch` (BSD-3-Clause) and
`cmake/patches/libjuice-dual-stack-port.patch` (MPL-2.0), each under the licence
of the files it changes; the other upstream sources are unmodified. Media, SRTP, upstream
WebSockets, examples and tests are disabled. Qt still owns the hosted service socket.
OpenSSL Crypto and SSL are dynamic SDK dependencies (Apache-2.0 for supported
OpenSSL 3+), and must be bundled/audited alongside Qt for a redistributable app.
The Linux AppImage bundles both from the build distribution, with only the run path of
`libssl.so.3` changed; its SBOM names the exact source package. The Linux deb bundles neither
and depends on the distribution's OpenSSL 3 package.
Source URLs and complete notices ship in `THIRD_PARTY_NOTICES.md` and
`third_party/licenses`. Upstream development headers/libraries are excluded from
the product install. This adds no code to `core/`.

### Qt modules

Linux Pro engineering packages dynamically deploy the Qt 6.11.3 SDK, including
WebView/WebEngine and the Wayland platform plugin (part of qtbase, under the same terms
as the Qt libraries beside it), and add the pinned AppImage type2 runtime. The runtime's full
upstream license inventory is in `AppImage-runtime.txt`; its MIT license does not
replace the licenses of statically linked musl, libfuse, squashfuse, zstd and zlib.
The pinned runtime's build recipe also declares mimalloc and links fuse3; its
installed notice does not name mimalloc. Recover the exact build's package
identities and complete notices rather than treating that list as a closed SBOM;
see the [AppImage evidence](security-audit/artifacts/t10-appimage-arm64-0.1.52/README.md).
Before public binary distribution, provide the exact Qt/Chromium third-party
notices and source offer and satisfy the runtime's static dependency source and
relink requirements. The preliminary SPDX inventory deliberately records these
unresolved conclusions as `NOASSERTION` and sets no publication authorization.
Package creation and local smoke testing do not waive these release gates.

The current CMake configuration references these Qt modules:

```text
Core, Gui, Widgets, Network, DBus, WebSockets, Sql, Concurrent,
Core5Compat, Svg, SvgWidgets,
Quick, Qml, QuickControls2, WebView
```

FaifoText links `DBus` itself on Linux only, for desktop notifications. The module is part
of `qtbase`, so it adds no package and no notice.

`Qt6::Test` is used only by test executables and is not intended to ship in the
application bundle.

Both editions use `Sql` with its SQLite driver (`QSQLITE`, which carries SQLite, public
domain) for the editor's declaration store (ADR 0138), so a Lite package must deploy
`sqldrivers/qsqlite` as the Pro packages already do.

For both editions, the initial distribution
plan is to use Qt under LGPL 3.0 and link it dynamically. Before release, the
distribution process must:

1. Bundle or otherwise resolve the required dynamic Qt libraries without
   relying on developer-specific Homebrew paths.
2. Include LGPL 3.0 and GPL 3.0 license texts, Qt notices, and notices for the
   third-party components actually shipped inside Qt.
3. Provide the complete corresponding Qt source used for the build, including
   applied modifications, or a compliant written offer under Ketsuite's
   control. A link controlled only by the Qt Project is not sufficient for the
   planned compliance process.
4. Permit replacement and relinking of the Qt libraries. Any end-user terms
   must preserve the LGPL exception for reverse engineering needed to debug
   such modifications.
5. Record the exact Qt build, patches, build configuration, deployed plugins,
   and transitive libraries in the release SBOM.

Qt's official guidance on the LGPL option, including dynamic linking:
https://www.qt.io/development/open-source-lgpl-obligations

Qt module and third-party license inventory:
https://doc.qt.io/qt-6/licenses-used-in-qt.html

The current macOS development executable links dynamically but points to
frameworks below `/opt/homebrew/opt`. Its application bundle contains no Qt
frameworks and is not a distributable release artifact.

Qt WebView uses a native system web view on macOS. On Linux it depends on Qt
WebEngine, which brings Chromium and a much larger third-party license set. The
Lite build omits Atlas, WebView, Quick/QML, and AI modules unless a `core/`
feature requires them. If a Linux product build ships Qt WebEngine, its
Chromium notices must be generated from the exact deployed build.

Qt WebView licensing:
https://doc.qt.io/qt-6/qtwebview-index.html

Qt WebEngine licensing:
https://doc.qt.io/qt-6/qtwebengine-licensing.html

## External tools

The application currently discovers or invokes the following separately
installed executables. They are not linked or bundled into FaifoCode, so their
licenses do not change the FaifoCode source license.

| Tool | Current use | License |
| --- | --- | --- |
| Git CLI | Repository status, diffs, and worktrees | GPL 2.0 |
| Codex CLI | AI app-server process | Apache 2.0 |
| Cursor CLI (`agent`) | AI ACP process | Anysphere proprietary terms; not redistributed. https://cursor.com/terms-of-service |
| Mermaid CLI (`mmdc`) | Optional diagram rendering | MIT |
| KetAtlas CLI | Optional Atlas process | MIT |
| Node.js and npm | Runtime used by optional CLI tools (the browser runtime bundles its own Node; Claude reuses that binary, see below) | Separate upstream licenses |
| Google Chrome, Microsoft Edge | Browser driven by the bundled browser runtime | Vendor terms |

Calling a user-installed executable across a process boundary is different from
redistributing it. If an official installer later bundles any of these tools,
the tool and all content in its binary or package must be audited again and its
required notices and sources must be included. In particular, bundling Mermaid
CLI may also bundle Puppeteer or Chromium.

Git licensing: https://git-scm.com/about

Codex licensing: https://github.com/openai/codex/blob/main/docs/license.md

Mermaid CLI: https://github.com/mermaid-js/mermaid-cli

### Bundled browser runtime

`apps/browser` is not linked into FaifoCode, but macOS Release bundles built with
`FAIFOCODE_BUNDLE_BROWSER_RUNTIME` (default ON) redistribute it as a separate
helper process in `FaifoCode.app/Contents/Resources/faifocode-browser`
(on Windows, the Pro package installs the same tree in `lib\faifocode\faifocode-browser` with the
same pinned Node.js, as `node.exe`, and copies its notices to
`share\licenses\faifocode\browser-runtime`)
(`decisions/0009-bundled-browser-runtime.md`). That directory contains:

| Component | Pinned version | Integration | License | Distribution requirement |
| --- | --- | --- | --- | --- |
| Node.js | v24.21.0 (sha256 pinned in `apps/browser/runtime/node-runtime.json`) | Unmodified executable, separate process | MIT plus the third-party licenses in Node's `LICENSE` | Ship Node's complete `LICENSE` |
| playwright-core | 1.63.0 | JavaScript package | Apache-2.0 | Ship the license, `NOTICE` and `ThirdPartyNotices.txt` |
| @modelcontextprotocol/server, core | 2.3.1 | JavaScript packages | Apache-2.0 | Ship license texts |
| pixelmatch | 7.2.0 | JavaScript package | ISC | Ship license text |
| pngjs | 7.0.0 | JavaScript package | MIT | Ship license text |
| Zod | 4.6.6 | JavaScript package | MIT | Ship license text |

`apps/browser/scripts/package-runtime.mjs` copies every production package's
license and notice files into `faifocode-browser/licenses/` and generates
`faifocode-browser/THIRD_PARTY_NOTICES.md`, so a dependency update cannot silently
drop a notice. The `playwright` package (test runner and CLI) and the MCP client
SDK 2.3.1 (Apache-2.0) are development-only and are not bundled. The browser server
source and skill are MPL 2.0 with the rest of the repository.

### FaifoTerm

FaifoTerm links the Apple system frameworks Foundation and UserNotifications for the notification
about a finished command (`MacDesktopNotifier.mm`). System frameworks are not distributed with the
app and add no third-party notices.

### FaifoComputer

`apps/computer` (ADR 0030) is MPL 2.0 with the rest of the repository. It links only
Apple system frameworks (AppKit, ApplicationServices, Carbon, CoreGraphics, CryptoKit,
ImageIO, ScreenCaptureKit, UniformTypeIdentifiers) and has no Swift Package
dependencies, so it adds no third-party notices.

### FaifoTerm

FaifoTerm's AppleScript support uses Cocoa Scripting from AppKit and Foundation, which are Apple
system frameworks that Qt already links. It adds no third-party notices and no Swift runtime.

### Default agent skills

`assets/agent-skills` is copied to `FaifoCode.app/Contents/Resources/agent-skills`
(ADR 0021). `ket-atlas`, `enterprise-grade`, `frontend-design` and `faifo-design` are
© KETVIET JSC under MIT; each ships with its `LICENSE`.

### Claude sidecar

Packages carry `apps/daemon/providers/claude-sidecar`, FaifoCode's own JavaScript, and
**do not redistribute** the Claude Agent SDK, Claude Code or anything npm installs with them.
The user installs those from the npm registry with the command FaifoCode shows; use is subject
to [Anthropic's legal agreements](https://code.claude.com/docs/en/legal-and-compliance)
([ADR](decisions/2026-12-25-claude-user-installed-pair.md)). `packaging/CheckNoClaude.cmake`
stops the packaging and release steps when a tree holds them. Node is not duplicated: the
daemon executes `index.mjs` with the bundled browser runtime's Node.

A development build configured with `-DFAIFOCODE_BUNDLE_CLAUDE=ON` copies the SDK and its
platform CLI beside the sidecar. It is not for distribution: shipping one needs a separate
decision of the project owner and the redistribution terms. The native `claude` binary there is
nested Mach-O and `VerifyBundle.cmake` checks its signature. The earlier
[evidence on the bundled packages](security-audit/artifacts/t10-deb-arm64-0.1.52/README.md)
describes artifacts built before this change; `standardwebhooks@1.1.1`, one of the SDK's
transitive packages, omits LICENSE, and `packaging/linux/npm-notice-supplements.json` supplies
it where a development tree holds it.

No browser is redistributed. The runtime drives the user's installed Google
Chrome or Microsoft Edge, and otherwise downloads Chrome for Testing, checked
against pinned hashes, into the user's data directory
(`Ketsuite/FaifoCode/browser-runtime/chrome`). Chrome for Testing is subject to
Google's terms and Chromium's notices as downloaded by the user's machine; a
future build that ships any browser binary must add that exact build's notices
and source obligations before the release gate can pass. Source checkouts keep
using `npm run install:browser` for Playwright's own Chromium in the user cache.

## Known gaps

The following gaps exist in the current tree and packaging configuration:

- `Qt-Third-Party-Notices.txt` is generated from the SBOM of the deployed Qt build on
  every platform. It names each bundled component with its license, copyright and
  source, but holds only the license texts that SBOM defines itself, not those of
  standard identifiers such as MIT or Zlib. On Linux it includes the components and
  license texts of Chromium from the separate SBOM Qt ships for it. Whether that list
  is complete has not been reviewed.
- Some components of a package have no license text installed: Mesa's software
  renderer and the Microsoft runtime DLLs on Windows. `component_sbom.py check`
  prints them as `NOTE`.
- CMake installs license files and shared About exposes build source revision,
  its public source and installed notices/licenses. Missing source identity or
  installed files are explicit unavailable states. Verify access in each final
  platform package; a source build does not establish installed-artifact acceptance.
- The referenced libvterm repository is archived. This does not change its MIT
  license, but upgrades and security maintenance need an explicit upstream or
  maintained fork. FaifoCode compiles copies of its `src/screen.c`
  and `src/state.c` with the resize, text and scroll fixes that
  `core/cmake/Dependencies.cmake` lists and explains.
- Every package carries `SBOM.spdx.json`, made from the files really installed; a
  release path stops when it is missing or names an unknown component (see
  [Component SBOM](release-process.md#component-sbom)). The Linux recipe also makes
  file/component inventories and digest-bound review inputs. Neither establishes
  legal sufficiency or publication approval; see
  [artifact inventory](artifact-inventory.md). Exact per-platform release audits,
  corresponding-source availability and final artifact acceptance remain open.

## Required distribution files

Each official binary distribution should expose at least:

```text
licenses/
  FaifoCode-MPL-2.0.txt
  Qt-LGPL-3.0.txt
  GPL-3.0.txt
  Qt-Third-Party-Notices.txt
  Scintilla.txt
  Lexilla.txt
  KetPlus-Syntax-MPL-2.0.txt
  tree-sitter-MIT.txt
  tree-sitter-typescript-MIT.txt
  tree-sitter-javascript-MIT.txt
  libvterm-MIT.txt
  Porto-Faifo-OFL-1.1.txt
  FaifoQt-Icons-OFL-1.1.txt
  FaifoQt-MPL-2.0.txt
  Faifo-Design-LICENSE.txt
THIRD_PARTY_NOTICES.md
SBOM.spdx.json
```

The About dialog of each edition should identify the source revision used by
the build and link to the corresponding public source. It should also
provide access to the installed license and notice files.

## Release gates

No public source push or official binary release should proceed until all
applicable items are complete:

- [ ] Public history contains only source and assets reviewed for publication.
- [ ] License and source headers are consistently MPL 2.0, except files that
      state their own license.
- [ ] No credentials, signing material, or transcripts are committed.
- [ ] Every bundled library, plugin, font, icon, and executable is represented
      in the generated SBOM.
- [ ] License texts and notices are copied into the installed application.
- [ ] The About dialog exposes notices and the source revision.
- [ ] Qt is dynamically linked and deployed from a controlled, reproducible
      release toolchain.
- [ ] The matching Qt source archive, patches, and build information are hosted
      or offered under Ketsuite's control.
- [ ] No end-user terms restrict rights required by MPL or LGPL.
- [ ] macOS, Windows, and Linux release artifacts are audited independently,
      because their Qt plugins and transitive dependencies differ.
- [ ] A final legal review is completed before the first commercial release.


### Claude BYOK

The API key feature in [ADR 0026](decisions/0026-claude-api-key.md) uses each user's
own Anthropic account and keeps the upstream CLI binary unmodified. It does not
resell Claude Code usage or change the existing runtime authentication options.
Review Anthropic's current [integration conditions](https://code.claude.com/docs/en/legal-and-compliance)
before release; SDK cost estimates must not be used to bill FaifoCode users.

## Bundled color-scheme data

Eight third-party palette conversions are embedded as data alongside the two
existing Két Design System bases. Licenses were verified at the exact official
repository revisions below; complete unmodified notices ship with Lite and Pro.
No upstream extension/plugin implementation is distributed or executed. Generated
files preserve authors, source URLs, commit IDs, SHA-256 hashes, import reports
and input-preparation notes. See `docs/color-schemes.md` and the reproducible lock
at `core/tools/color-schemes/sources.lock.json`.

| Theme data | Pinned revision | Author | Verified license | Distributed text |
| --- | --- | --- | --- | --- |
| VS Code Dark 2026, VS Code Light 2026, Solarized Dark | [`ec32a0c5dc71afc3675562ea111716d85375c1f8`](https://github.com/microsoft/vscode/tree/ec32a0c5dc71afc3675562ea111716d85375c1f8) | Microsoft Corporation | [MIT](https://github.com/microsoft/vscode/blob/ec32a0c5dc71afc3675562ea111716d85375c1f8/LICENSE.txt) | `VSCode-Themes-MIT.txt` |
| Darcula, IntelliJ Light | [`417e214ea024cd783179244f51329df01277bb93`](https://github.com/JetBrains/intellij-community/tree/417e214ea024cd783179244f51329df01277bb93) | JetBrains s.r.o. | [Apache-2.0](https://github.com/JetBrains/intellij-community/blob/417e214ea024cd783179244f51329df01277bb93/LICENSE.txt) | `JetBrains-Themes-Apache-2.0.txt` |
| Dracula | [`9726e1f6b51a4382334bc36e03128fcf02c3fb45`](https://github.com/dracula/visual-studio-code/tree/9726e1f6b51a4382334bc36e03128fcf02c3fb45) | Dracula Theme | [MIT](https://github.com/dracula/visual-studio-code/blob/9726e1f6b51a4382334bc36e03128fcf02c3fb45/LICENSE) | `Dracula-MIT.txt` |
| One Dark Pro | [`75c80ab18d90655e05ad837bb8d89f5e68d5ce53`](https://github.com/Binaryify/OneDark-Pro/tree/75c80ab18d90655e05ad837bb8d89f5e68d5ce53) | Binaryify | [MIT](https://github.com/Binaryify/OneDark-Pro/blob/75c80ab18d90655e05ad837bb8d89f5e68d5ce53/LICENSE.txt) | `OneDarkPro-MIT.txt` |
| Nord | [`8ead09822c02d0d49d0f764104505e5a34d3689f`](https://github.com/nordtheme/visual-studio-code/tree/8ead09822c02d0d49d0f764104505e5a34d3689f) | Arctic Ice Studio / Sven Greb | [MIT](https://github.com/nordtheme/visual-studio-code/blob/8ead09822c02d0d49d0f764104505e5a34d3689f/license) | `Nord-MIT.txt` |

JetBrains' `JetBrains-Themes-NOTICE.txt` also accompanies its Apache-2.0 license.
The selected 2024 snapshot predates later IDE open-source-build terms; no newer
IDE-build agreement is used as the redistribution grant. Dracula's official
v2.24.3 VSIX is a hash-locked developer input only. Solarized is credited to Ethan
Schoonover through Microsoft's MIT port. Theme names credit their respective
authors and do not imply endorsement. No palettes are recolored after import.

Solarized original palette notice: Ethan Schoonover, MIT; pinned official source
[`62f656a02f93c5190a8753159e34b385588d5ff3`](https://github.com/altercation/solarized/blob/62f656a02f93c5190a8753159e34b385588d5ff3/LICENSE),
complete text in `third_party/licenses/Solarized-MIT.txt`.
