# 0141: Rename KetPlus to FaifoCode

Status: accepted
Date: 2026-12-08

## Context

The product is called FaifoCode (Lite) and FaifoCode Pro. The repository, which was
`ketvietlab/ketplus`, is now `ketvietlab/faifocode`; GitHub redirects the old URLs.
The source tree used the KetPlus name in roughly 3,300 places: text people and
agents read, bundle and package names, code identifiers, and identifiers stored on
users' machines (data directory, settings, bundle identifiers, keychain items, Linux
packages and units).

No build under the old name has reached users, so nothing installed depends on the
old identifiers. Some names, however, are inputs to cryptography or protocol
negotiation with the hosted relay and the mobile app, which live outside this
repository.

## Decision

Rename everything this repository owns, with no migration and no compatibility
readers:

- **Products.** `FaifoCode Pro.app` (`dev.faifocode.pro`), `FaifoCode.app`
  (`dev.faifocode.lite`), `FaifoTerm.app` (`dev.faifocode.term`) and
  `FaifoComputer.app` (`dev.faifocode.computer`); `FaifoCodePro.exe` and
  `FaifoCode.exe` on Windows; the `faifocode-pro` and `faifocode-runner` Linux
  packages, with the `faifoengine.service` and `faifocode-pro-agent.service` user
  units. Packages, DMG volumes and update
  archives are named FaifoCode.
- **FaifoEngine.** The daemon is FaifoEngine in everything people read. Its executables
  are `faifoengine` and `faifoctl` (`.exe` on Windows; macOS ships
  `Contents/Helpers/faifoengine`), and its local socket or pipe `faifoengine-v0`.
  It was first named FaifoAgent; it became FaifoEngine on 2026-12-09, before any
  release, because "agent" already names the AI providers the daemon runs and
  the agent tools it gives them. `faifoctl` kept its name.
  Internal names (`apps/daemon`, the `faifocode::daemon` namespace,
  `faifocode_daemon_*` targets, `daemon.*` methods) keep "daemon".
- **Code.** The `faifocode` namespace, `faifocode_*` and `FaifoCodeCM::*` targets,
  `FAIFOCODE_*` CMake options and environment variables, file and resource names.
- **What agents see.** Instruction markers `[FaifoCode …]` and the MCP servers
  `faifocode_agents`, `faifocode_browser` and `faifocode_computer`.
- **Stored state.** The data directory FaifoCode Pro shares with FaifoEngine is
  `<GenericDataLocation>/Ketsuite/FaifoCode` (`core/src/core/ProductData.h`); the
  settings use organization `Ketsuite` and applications `FaifoCode Pro`,
  `FaifoCode Lite` and `FaifoTerm`; credentials are stored under
  `dev.faifocode.*` names.

These keep the KetPlus name:

- **Protocol constants shared with the hosted relay and the mobile app.** The
  WebSocket subprotocols `ketplus.control.v2` and `ketplus.atlas.v1`; the
  `ketplus-session-key-v1` HKDF info, `ketplus.cloud-item-key.v1` and the
  `"ketplus"` first element of every canonical signing tuple; the
  `dev.ketplus.remote.control.*` storage namespace; `ketplus_device_` device ids; the
  `ketplus://pair` link scheme; the `ketplus.relay` entitlement; the hosted service
  addresses; and the `X-KetPlus-*` request headers. Requests send each header again
  as `X-FaifoCode-*`, which the relay ignores until it reads them. Renaming any of
  these is a coordinated change with the relay and the mobile app.
- **The external KetPlus Syntax library.** `ketplus::syntax`, its `KETPLUS_SYNTAX_*`
  options, the `ketplus-syntax` repository and its licence file, and the
  `faifo::Profile::ketPlus` profile in FaifoQt. They belong to their own
  repositories.

`tests/hygiene/test_product_name.py` rejects any other KetPlus name in tracked paths
and text, except in historical records (security audits, evidence, benchmark
results), `TRADEMARKS.md` and the public-tree guard.

## Consequences

- A machine that ran a development build under the old name keeps its old data
  directory, settings, keychain items and Linux units; nothing moves them. Developers
  copy or delete them by hand.
- macOS asks again for the privacy permissions FaifoComputer needs, because they are
  keyed to the new bundle identifier.
- Changing a kept protocol constant without the relay and the mobile app would make
  stored session keys undecryptable and break every paired device, runner and relay
  connection.
