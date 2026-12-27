# A dev build keeps the provider CLIs and the Claude sidecar current

Status: accepted.

## Problem

A dev build is tested against the provider CLIs as they ship. Codex CLI, the ACP CLIs
(Cursor, Copilot) and the Claude Agent SDK release often, and an out-of-date CLI on the
dev machine hides breakage until a staging or production user meets it. Updating them by
hand on every dev machine is easy to forget. Staging and production must not change a
user's installed CLIs, nor run an SDK the release was not built with.

## Decision

1. **Dev builds only, decided at configure time.** `cmake/FaifoCodeAgentUpdates.cmake`
   resolves `FAIFOCODE_DEV_AGENT_UPDATES` (`AUTO`, `ON` or `OFF`, default `AUTO`). A build
   is staging or production when it is a production release, talks to the production or
   the staging relay, or has a Sparkle update channel. `AUTO` turns updates on for every
   other build (another relay, a loopback relay) and off for staging and production; `ON`
   for a staging or production build stops the configure. The result is compiled into
   the daemon, which reports it as `agent_updates` in `--build-info`; the bundle check
   refuses a production daemon that reports `true`, and any daemon whose value differs
   from its build's configuration. `FAIFOCODE_DISABLE_AGENT_UPDATES=1` turns them off on
   a dev machine.
   No public build contains it: released packages are built with
   `FAIFOCODE_PRODUCTION_RELEASE=ON`, and a source build that sets no relay uses the staging
   relay; both resolve to `OFF` (ctest `faifocode_agent_updates_policy_tests`). Elsewhere
   FaifoCode installs and updates nothing: it shows commands that name the tested release
   ([0015](0015-provider-cli-versioning.md)).
2. **The daemon updates, between turns.** Two minutes after start, then every six hours,
   the daemon checks each CLI it found by itself (an explicit `--codex`, `--cursor` or
   `--copilot` path is the user's choice and is left alone):
   - a CLI whose resolved path is in npm's global `lib/node_modules/<package>` is
     reinstalled with that prefix's npm when `npm view <package> version` names a newer
     version (Codex `@openai/codex`, Copilot `@github/copilot`);
   - one in a Homebrew `Cellar` or `Caskroom` is upgraded with `brew upgrade`;
   - Cursor's `agent` updates itself with `agent update`;
   - any other install is left as it is.

   Nothing is installed while a turn runs; the step waits and the next pass comes after
   ten minutes. Windows installs are not updated: npm's `.cmd` shims would run through
   cmd.exe.
3. **The bundled sidecar stays as signed.** The newer Claude Agent SDK is installed into
   a copy of the bundled sidecar's files under the daemon's
   `agent-updates/claude-sidecar/<version>`, with the system npm, and
   `agent-updates/claude-sidecar/current` names it once npm installed exactly that
   version. The daemon runs the copy only while the bundled sidecar's files are the ones
   it was copied from (a digest in its `runtime.json`) and its SDK is newer than the
   bundled one, so a newer app never runs an older app's sidecar scripts.

   Every pass ends by removing old copies, also when it installed nothing and while turns
   run. The current copy stays, and so do the previous one (the newest copy older than the
   current), any copy newer than the current one, and the copy the running sidecar started
   from, however many updates came since: the SDK loads its files, its native Claude
   executable among them, long after the sidecar started. Turns need no other copy, and a
   sidecar that starts meanwhile starts from the current copy or the bundle, so removal does
   not wait for an idle daemon; on a machine that always has a turn running it would never
   happen. Staging folders (`<version>.partial`) of interrupted installs go too. A
   folder counts as a copy, to keep or to remove, only when its `runtime.json` names the
   sidecar and the version the folder is named after; the installer writes that file first
   and a removal takes it away last. Links, any other folder (`1.2.0-backup`, say) and
   `current` itself are left alone, and nothing is removed when `current` cannot be read or
   names no copy, or when the running sidecar's file cannot be found. The removal runs on
   another thread, so it checks each folder again before it deletes anything: one replaced
   by a link or another folder since the pass listed it stays.
4. **An idle sidecar moves to the current copy.** After an install, and at the start of
   each pass, a sidecar still running from another copy is stopped as a planned reload
   (`reloaded("sidecar_updated")`, not a crash) when no turn runs anywhere, no call is
   outstanding in it and no Claude conversation has a background task it runs. Its idle
   conversations resume in the new sidecar on their next turn. Otherwise the restart
   waits for the next pass, ten minutes later, and the copy stays meanwhile. Once the
   sidecar has moved, the end of that pass removes its old copy unless it is the previous
   one.

## Consequences

- A dev machine runs the newest CLIs without anyone updating them, and the daemon log
  says each update (`agent updates: ...`).
- A dev build can break when a CLI release changes its protocol; that is the breakage
  this is meant to surface before staging.
- Updates need the network and npm or Homebrew on the dev machine; without them the pass
  logs the reason and changes nothing.
