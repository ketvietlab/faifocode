# 0141: Rename KetPlus to FaifoCode

Status: accepted
Date: 2026-12-08

## Context

The product is called FaifoCode (Lite) and FaifoCode Pro. The repository, which was
`ketvietlab/ketplus`, is now `ketvietlab/faifocode`; GitHub redirects the old URLs.
The source tree still used the KetPlus name in roughly 3,300 places: text people
and agents read, bundle and package names, code identifiers, and identifiers that
existing installs depend on (data directory, settings, bundle identifiers, keychain
items, relay headers, Linux packages and units).

Some of those names are not labels but inputs to cryptography or protocol
negotiation with services and paired devices that already run.

## Decision

Rename in steps, each its own pull request:

1. **What people and agents see.** Window and dialog text, agent instruction
   markers (`[FaifoCode …]`), bundle and executable names (`FaifoCode Pro.app`,
   `FaifoCode.app`, `FaifoTerm.app`, `FaifoComputer.app`; `faifocode-pro` and
   `faifocode` on Linux, `FaifoCodePro.exe` and `FaifoCode.exe` on Windows), package,
   DMG volume and update archive names, repository URLs and documentation. Readers of
   old data keep accepting the old text: journals with `[KetPlus agent message]` and
   color schemes labelled `KetPlus`.
2. **Code identifiers.** The C++ namespace, CMake targets, functions, options and
   file names. A configure reads an old `KETPLUS_*` cache option once into its
   `FAIFOCODE_*` name and warns (`core/cmake/LegacyCacheNames.cmake`).
3. **Runtime names without stored state.** Environment variables become
   `FAIFOCODE_*`: each entry point moves an old `KETPLUS_*` variable to its new name
   before anything reads the environment (`core/src/core/LegacyEnvironment.h`), and
   the runner refuses job environment variables with either prefix. The MCP servers
   become `faifocode_agents`, `faifocode_browser` and `faifocode_computer`; readers
   of journals written before keep recognising `ketplus_*` tool calls.
4. **FaifoAgent.** The daemon is named FaifoAgent in everything people read. Its
   executables become `faifoagent` and `faifoctl` (`.exe` on Windows; macOS ships
   `Contents/Helpers/faifoagent`), and its local socket or pipe `faifoagent-v0`.
   The desktop app tries the old `ketplus-daemon-v0` endpoint when the new one is
   absent and keeps using a daemon found there until it stops, so the usual
   version handshake retires it when idle. The SSH probe and installer accept a
   runtime installed under the old names, and Linux installs keep `ketplus_daemon`
   and `ketplusctl` as links for one release. Internal names (`apps/daemon`, the
   `faifocode::daemon` namespace, `faifocode_daemon_*` targets, `daemon.*` methods)
   stay.
5. **Data and settings.** The data directory FaifoCode Pro shares with FaifoAgent
   moves from `<GenericDataLocation>/Ketsuite/KetPlus` to `Ketsuite/FaifoCode`
   (`core/src/core/LegacyAppData.h`). It moves when the desktop app starts, when it
   is about to start FaifoAgent and when FaifoAgent starts on its own, and only while
   no daemon holds the journal lock inside it; until then every reader keeps using
   the old directory. On macOS and Linux the old path is left as a link to the new
   one, so a path read before the move, or a downgraded build, still reaches the
   data. The applications take new settings names: organization `Ketsuite` and
   application `FaifoCode Pro`, `FaifoCode Lite` or `FaifoTerm` (they were `KetPlus`
   for both in Pro, `KetPlus CM` and `KetPlus Terminal`). On first start an empty
   settings store copies every key of the old one, with paths into the old
   per-application data directory rewritten, and that directory moves the same way.
   The old settings store stays for a downgrade. A directory set with
   `FAIFOCODE_DAEMON_DATA_DIR`, Linux units and SSH installs keep their paths until
   step 7.
6. **Relay headers.** Requests to the relay send each `X-KetPlus-*` header again as
   `X-FaifoCode-*` until the relay reads the new names; the relay ignores headers it
   does not know. Dropping the old names is a later release.
7. **Linux packages and units.** The `ketplus-pro` and `ketplus-runner` packages, the
   `ketplus-daemon.service` user unit, its data path and the runner's state directory
   move with packages that replace the old ones and units that take over from them.

The compatibility readers of steps 2 to 5 are removed one release after they ship.
Names that belong to a dependency the build does not own keep theirs: the
`ketplus::syntax` library, its `KETPLUS_SYNTAX_*` options and the FetchContent
cache directories.

These constants keep the KetPlus name permanently, each marked with a comment that
points here:

- `ketplus-session-key-v1` (HKDF info) and the `"ketplus"` element of the
  wrapped-session-key signing input in `CloudCrypto.cpp`;
- the WebSocket subprotocols `ketplus.control.v2` and `ketplus.atlas.v1`, including
  the Atlas tunnel's authenticated data;
- the `dev.ketplus.remote.control.*` storage namespace.

These installed identities keep the KetPlus name too, because something that already
runs on users' machines finds or trusts them by it:

- the bundle identifier `dev.ketplus.editor` of FaifoCode Pro. Sparkle finds the new
  application in an update by the installed one's name or bundle identifier; the
  installed name is still `KetPlus` on existing installs and the update's is
  `FaifoCode Pro`, so only the identifier connects them. Changing it would end
  automatic updates for every existing install;
- the bundle identifiers `com.ketsuite.ketplus.cm` (FaifoCode), `com.ketsuite.ketplus.terminal`
  (FaifoTerm) and `dev.ketplus.computer` (FaifoComputer): macOS keys privacy
  permissions such as Accessibility and Screen Recording to them, so a new identifier
  would ask every user to grant them again;
- the code-signing identifier `ketplus_daemon` of `Contents/Helpers/faifoagent`
  (`packaging/macos/sign-notarize-dmg.sh`). A helper without an Info.plist is
  otherwise identified by its file name, and the login-keychain items FaifoAgent
  writes trust the identifier of the helper that wrote them; FaifoAgent reads them
  without a Keychain prompt, so a new identifier would lose the relay credentials
  and the Claude key on update;
- the credential storage names `dev.ketplus.credentials.v1.*` (macOS Keychain), the
  `dev.ketplus.control` Secret Service attribute and `vn.ketviet.ketplus.claude-api`.
  They hold the relay credentials of every paired device; renaming them is a
  migration of secrets for a name only the Keychain Access app shows.

## Consequences

- Changing any of the constants above would make stored session keys undecryptable
  and break every paired device, runner and relay connection, so they stay as they
  are even after the rest of the tree is renamed.
- The Sparkle build used here does not rename an installed application, so an
  update keeps the installed folder name. A `KetPlus.app` updated in place runs the
  FaifoCode build under its old folder name until it is reinstalled from a DMG.
- The `KetPlus Syntax` library keeps its name; it lives in its own repository.
