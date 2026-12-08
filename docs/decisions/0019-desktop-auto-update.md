# 0019: Desktop in-app updates through Sparkle

Status: accepted
Date: 2026-10-04

## Context

FaifoCode Desktop is distributed as one `FaifoCode Pro.app` that embeds the per-user
daemon (ADR 0003). Users update by downloading a DMG and replacing the app by
hand, so many keep running old builds and the daemon rollover only happens when
they remember to. Agent turns run in the daemon for minutes or hours, so an
update must never interrupt them, and an update channel is a code-execution
path that must not trust the download server or the network.

## Decision

- macOS Desktop uses [Sparkle 2](https://sparkle-project.org) (2.10.0, MIT),
  downloaded at configure time from the pinned GitHub release archive and
  checked against its SHA-256. `FAIFOCODE_SPARKLE_ARCHIVE` points at a local copy
  for offline builds. No Sparkle source is vendored.
- The appcast URL and the EdDSA public key are build settings:
  `FAIFOCODE_UPDATE_FEED_URL` (HTTPS, no query) and
  `FAIFOCODE_UPDATE_PUBLIC_ED_KEY`. They are written to `Info.plist` as
  `SUFeedURL` and `SUPublicEDKey`, together with
  `SUVerifyUpdateBeforeExtraction`. Both must be set together; when both are
  empty (the default) Sparkle is neither downloaded nor bundled and the app
  never contacts an update server. The Sparkle delegate pins this compiled URL;
  a restored `SUFeedURL` user default cannot override it.
- Each published item declares its executable architecture through the
  Sparkle item channel `faifocode-arm64` or `faifocode-x86_64`. The delegate
  allows only the running executable slice, and rejects untagged or invalid
  items before offering them. Release tooling checks the Mach-O slice before
  generating the item, and R2 publication and rollback validate its tag.
  Sparkle's public extraction callbacks provide an appcast item without the
  extracted bundle path. The Desktop check therefore enforces the declared
  architecture. Publisher-side binary validation remains required.
- Every archive is verified against the compiled-in EdDSA key before it is
  extracted. The private key is never stored in this repository and never
  passed to CMake. `packaging/macos/publish-update.sh` signs archives with the
  Keychain key from Sparkle's `generate_keys`, or a key file or standard input
  supplied from outside the repository, and refuses a key inside the checkout.
  It prepares the appcast but does not upload it. A run that fails, for example
  while signing, removes the archive and release notes it created and leaves the
  existing `appcast.xml` untouched, so the same version can be prepared again.
  `generate_appcast` updates a copy of the published feed (keeping its file
  mode) in a staging directory next to the updates directory, and the copy
  replaces `appcast.xml` by rename. After that point a failure no longer
  removes the archive or notes the new feed references.
- `AppUpdater` is the process-wide interface (`apps/desktop/src/update`). The
  Sparkle implementation wraps `SPUStandardUpdaterController`. Unconfigured
  builds and other platforms use a disabled implementation, and tests install a
  fake.
- In explicit [QA settings isolation mode](../testing.md#desktop-update-qa-isolation),
  Desktop disables Sparkle when its bundle identifier matches the production app
  or is missing. A disposable bundle with a different identifier can use Sparkle
  under its own preference domain.
- Sparkle's standard windows show release notes, download progress and the
  install prompt. FaifoCode adds Settings → Updates, a "Check for Updates…"
  item in the application menu and the sidebar user menu, and a sidebar
  reminder. Since #166 the page follows the design mock. It has:
  - a version card: "Up to date" with the last check, "Available", or "Ready"
    with Restart now (Sparkle's install prompt) and Later;
  - "Check for updates automatically" and "Download updates automatically"
    checkboxes. Turning checks off also turns downloads off, and turning
    downloads on also turns checks on. The mock shows only the second one; the
    first keeps the scheduled check under the user's control;
  - a "Check for updates" button.

  The mock's Channel select is left out, because the feed has a single channel.
- Automatic checks are on by default (`SUEnableAutomaticChecks`), so Sparkle
  never asks for permission on the second launch. Background downloads are off
  until the user turns them on. FaifoCode always asks before relaunching.
- Scheduled checks use Sparkle's gentle reminders: if FaifoCode is not in focus,
  Sparkle does not raise a modal alert. The sidebar shows "Update ready" until
  the user opens it or Sparkle ends the update session. Its detail reads
  "Restart to install" once Sparkle has downloaded the update, and "Review and
  install" before that (2026-11-10, #164).
- Installing an update relaunches only the Desktop. The running daemon keeps
  serving its turns. The new Desktop then performs the ADR 0003
  `prepare_upgrade` handshake: an idle daemon is replaced, and a busy daemon
  keeps running until a later launch.

## Consequences

- Release builds that should update must be configured with the feed and public
  key. Rotating the key requires an update that ships the new public key, signed
  with the old one.
- Production updates still require Developer ID signing and notarization of the
  app and the embedded Sparkle helpers. EdDSA verification is required either
  way. `publish-update.sh` defaults to release mode and refuses missing Developer ID
  signing or a stapled notarization ticket. Explicit `--mode local-qa` is for
  disposable local fixtures only; its output must never be published.
- Update preparation binds an explicit staging/production channel and arm64/x86_64
  architecture to the output path, HTTPS download prefix, compiled feed and appcast
  metadata. Feeds and archives are separate for each pair. The mode in the appcast
  distinguishes release output from local QA, including QA feeds prepared over HTTPS.
  The opt-in `release-macos-updates` preset reads release settings from the operator's
  environment. CMake requires a single architecture and scoped HTTPS feed, and
  installation verifies that the embedded appcast scope matches the executable's
  Mach-O architecture. The default presets leave updates disabled.
- Cloudflare R2 hosts the static feed and assets under `<channel>/<arch>/`. The
  release owner provisions bucket-scoped credentials outside the checkout and
  approves publication after reviewing the dry run. The separate uploader uses
  conditional writes for immutable assets and changes the short-cached appcast
  last. Before replacing a live feed it saves a version and digest-addressed
  snapshot under `<channel>/<arch>/snapshots/`. Restoring a snapshot withdraws a
  release from future checks without downgrading installed clients. See the
  [release process](../release-process.md#publishing-the-macos-update-to-r2).
- Every published version needs a higher `PROJECT_VERSION`, which is both
  `CFBundleVersion` and `CFBundleShortVersionString`.
- Sparkle replaces the bundle while the old daemon may still be running from
  it. A daemon that later loads a plugin or sidecar file from the bundle path
  gets the new version's file. Versioned daemon runtime directories are the
  follow-up if this causes failures. Until then, a busy daemon is only replaced
  at the next Desktop launch, not on a timer.
- Windows and Linux have no in-app updater. They keep the manual install path.

## Alternatives considered

- A FaifoCode-specific updater (download a DMG, verify it, swap the bundle with a
  helper). It would duplicate Sparkle's signed-update verification, safe
  bundle replacement and relaunch, which are the security-sensitive parts.
- Updating through the hosted service or the daemon. That would tie desktop updates to
  account state and give the hosted service a code-delivery role. The appcast is a
  separate static feed.
- A feed URL chosen at run time (settings or environment). It would let a local
  setting redirect updates. The build-time URL and key keep a shipped app bound
  to one channel.
