# A Linux machine's Atlas is shown from a private copy on this computer

Status: accepted
Date: 2026-12-22

A machine window here is now the machine's workbench in the one window
([decision](2026-12-30-one-window-for-every-machine.md)). Settles how Atlas works in a machine window ([ADR 0144](0144-machine-windows.md)) for the SSH route.
It builds on `fs.watch/1` (watching a machine's files) and `fs.parts/1` (files up to 16 MiB). The
limits are design choices, not measurements, unless the text says measured.

## Context

Before this decision a machine window refused Atlas, because every part of it reads this computer's
disk:

- **Finding.** `AtlasIndex` runs `git ls-files` and reads each `*.ketatlas/atlas.json`.
- **Viewing.** `AtlasProcess` runs `ketatlas serve` on a free loopback port for the in-app WebView.
  `ManagedAtlasViewers` does the same for the external browser.
- **Following changes.** `AtlasBuilderTab` watches the bundle's folder and reloads the preview.

What KetAtlas 0.6.1 does, checked with the real CLI and its documentation:

- It is one Node.js 22+ package without dependencies, under a proprietary license that allows
  running the official build.
- It serves only files below the bundle's folder. Dotfiles and symlinks that lead outside answer 404.
- It reads each file again for every request. A changed file shows after a reload.
- **It has no access check for files.** Any process that reaches the port gets them, with any `Host`
  header. Only the progress and managed operations need a token.
- `--read-only` turns off its one kind of write, the progress record.
- `--renderer` runs a command that the bundle names.

Bundles are small. Measured over 79 different bundles in the checkouts of one developer:

| | Files | Size |
| --- | --- | --- |
| Median | 5 | 0.14 MiB |
| Second largest | 155 | 10.3 MiB |
| Largest | 1,076 | 25.5 MiB |

The largest single file is 1.9 MiB, and none of the bundles contains a symlink.

The daemon can already run KetAtlas on its host. `AtlasLiveRuntime` starts a read-only viewer for a
paired phone and carries it through the hosted service. It accepts only KetAtlas 0.5.2, while the
desktop needs 0.6.1.

## Options

| | A. Run KetAtlas on the host, forward the port | B. Copy the bundle, run KetAtlas here |
| --- | --- | --- |
| Installed on the host | Node.js 22+ and KetAtlas | Nothing |
| Started on the host | A viewer for each open Atlas | Nothing |
| Open port on the host | Yes, readable by every account there | None |
| New network path | A port forward, or byte streams through the daemon | None; requests on the owner's socket |
| When the connection drops | The preview stops | The preview stays, marked as a copy |
| First view | Loads what is on screen | Waits for the whole bundle |
| Large bundles | No limit | Limited in size |
| Screens that need `--renderer` | Possible later, with its own consent | Not possible |
| Code reused | `AtlasLiveRuntime`, after changes | `AtlasProcess`, `AtlasTab`, Builder preview, `fs.*` |

## Decision

**Option B.** The window copies the opened bundle into a private folder on this computer, keeps the
copy current, and shows it with the KetAtlas already used for local bundles.

The deciding points are the first three rows. Atlas on a machine then needs no installation and no
consent for one, and starts no process there. On a host with several accounts, option A would let
the others read the bundle.

### 1. New read operations in the daemon

Existing operations are not enough: `git.run` does not allow `ls-files`, and `fs.list` does not say
which entries are symlinks. The hello feature `fs.bundles/1` adds three requests:

| Request | Reply |
| --- | --- |
| `fs.find_bundles` `{path, manifest?}` | The checkout's bundles: relative path, title, description, flows, number of screens, and the manifest's size and time. With `manifest`, only that one, for a result card |
| `fs.list_bundle` `{path}` | Every file of one bundle: relative name, size and SHA-256; the folders without a file; and how many entries were left out |
| `fs.read_bundle` `{path, files}` | The content of up to 64 small files, at most 512 KiB together. Each is named with its size and SHA-256 from the listing |

- `fs.find_bundles` runs `AtlasIndex::scan`, which the daemon already links. Its Git ignore rules,
  excluded folders and the 4 MiB manifest limit are those of a local window.
- `fs.read_bundle` exists because of round trips. Read one by one, four at a time, over a link with
  a 50 ms round trip, 1,076 files take about 13 seconds before any transfer time (calculated).
- A file above 512 KiB is read with `fs.read_part`. That request checks its parts against its own
  revision, not against the listing. The window therefore compares the SHA-256 of the joined file
  with the listing before the file goes into the copy.
- `fs.list_bundle` applies the limits of section 4 itself. It first walks the folder and adds up the
  sizes, and stops with `too_large` at the first entry that passes a limit. Hashing starts only for
  a bundle within the limits, and stops the same way if the files grow meanwhile. The walk also
  stops after 20,000 entries, counting those it leaves out, and below 32 folders.
- Replies stay within the connection's 1 MiB frame: the names of a listing may take 448 KiB, and the
  found bundles 768 KiB, after which the reply says that it is `truncated`. The window then says that
  not all Atlases are listed.
- Several of these replies can be ready before the window has read the first one, and together they
  pass the 2 MiB that may wait for one connection. The daemon keeps a finished reply back until the
  window has read enough. It keeps at most 32 for a connection, twice what a window asks for at once
  and at most 32 MiB; one more drops the connection, as for any client that stopped reading. What is
  kept goes with the connection.
- Scanning and hashing run off the daemon's main thread.

On a daemon without the feature, Atlas is disabled with "Update FaifoEngine on this machine."

### 2. Safety boundary

**On the host**

- The three requests are owner-only, as all of `fs.*`: the local socket, including the one forwarded
  over the user's SSH access. Control v2 gets `forbidden`. The `fs.` prefix brings them under the
  existing rule. `atlas.*` stays what a paired phone uses and does not change.
- The path must resolve inside a registered worktree and name a `*.ketatlas` folder.
- Only regular files are listed. Symlinks, devices, pipes, dotfiles and names that are not valid
  UTF-8 are left out and counted, so the window can say so. A symlink is left out even if it stays
  inside the bundle. A bundle whose own folder is a symlink fails with `linked`.
- Listing, hashing and `fs.read_bundle` open files with the daemon's existing `openBeneath`. It goes
  down from the worktree's resolved root one descriptor at a time and follows no symlink in any part
  of the path. It opens without blocking, so a pipe cannot hang the daemon, and checks the file type
  on the open descriptor. Folders are walked under the same rules.
- `fs.read_bundle` names the SHA-256 from the listing. A file replaced in between, also by a symlink,
  fails with `conflict`. For a large file, `changed` from `fs.read_part` or a different SHA-256 of
  the joined file means the same. The window then lists again, within the bound in section 4.
- Nothing is written, started or installed.

**On this computer**

- The copy lives in a new folder with owner-only access, below the app's cache folder. The app
  chooses that folder's name; no machine path is used for it. The system's temporary folder does not
  work: macOS removes files there that were not used for some days, also of a running app.
- Names are checked again before writing: relative, no `..`, no empty part, no leading dot.
- Names that this computer's disk could take for one file do not open, and the message names both.
  That covers names that differ only in case (`Home.html`, `home.html`) or only in Unicode form (`é`
  as one character, NFC, or as `e` and an accent, NFD), a file named like a folder in this way, and
  one folder spelled in two ways (`Screens/a.html`, `screens/b.html`). On Windows, names that Win32
  reads as something else do not open either.
  Names are compared after normalization and case folding, on every platform, without asking the disk.
- KetAtlas gets the copy as its only root, with `--read-only`.
- **A renderer never runs.** `atlas.renderer.json` names a command from the machine, and
  `ManagedAtlasViewers` would run it here. For a machine's bundle it neither offers "Run once" nor
  passes `--renderer`. [ADR 0128](0128-atlas-renderer-per-launch-consent.md) is unchanged.
- A card's picture is the first screen, read from this disk. The manifest names it, so it is read only
  when it is a file of the copy, and only in a format that cannot name other files (not SVG).
- Titles, flow names, paths and errors are shown as plain text. Qt would read a name with an `<img>` in
  it as HTML and load that file from this disk, so labels are set to plain text and tooltips and
  placeholders, which have no such setting, are escaped (`atlas/AtlasText.h`).
- A machine path is never looked up on this disk. An Atlas gets two separate values: its identity
  (machine and path there) and the folder to serve.

**What this does not protect against.** The HTML and JavaScript of a bundle run in the WebView or
browser, as for a local bundle, and can use the network like any page. KetAtlas sandboxes the screens,
but opening an Atlas means trusting its content. Other processes of this computer can read
the viewer's loopback port, as today.

### 3. Installing KetAtlas

- **On the host: never by the app.** Nothing in this design needs it there.
- **On this computer:** the existing flow. Without the CLI, the tab offers the same explicit install.
- **Agents.** The Builder's agent runs on the host and writes the bundle there. Its instructions do
  not tell it to install KetAtlas, and this does not change. If it wants to run the CLI there, that
  is an ordinary command under the conversation's own permissions.

### 4. Life of a copy and its viewer

1. **Open.** The window lists the bundle, copies it and starts `AtlasProcess` on the copy. The tab
   shows the progress as files copied of the total.
2. **Change.** On a notice, the window lists the bundle again and fetches only files whose SHA-256
   changed. They wait beside the copy until all have arrived and match the listing. Then each file is
   replaced atomically: new and changed files first, the manifest next and removals last, so the
   viewer never reads a manifest that names a missing file. The preview then reloads as it does for a
   local change.
3. **Bundle written all the time.** One update runs at a time, and notices during it count as one.
   After a `conflict` the window lists again at most three times, with a growing pause. Then it gives
   up: the old copy stays as it was, and the tab says that the bundle keeps changing and from when
   the copy is. The next try starts once no notice has come for two seconds, or with Refresh. On the
   first view there is no old copy, so the tab shows the message with Refresh.
4. **Connection lost.** The preview stays usable and says that it is a copy and from when. Nothing is
   read until the machine is back. The window then lists again and copies the differences.
5. **Worktree switched.** The list is read again for the new worktree. An open tab stays bound to its
   worktree and bundle, as in a local window.
6. **Bundle or worktree gone.** The tab says so and keeps the last copy until it is closed.
7. **Close.** Closing the tab stops the viewer and deletes the copy. An external browser view holds
   the copy until its viewer ends. Copies left by a crash are deleted when the app next shows a
   machine's window, only inside the app's own folder and only when no running app holds them.

Several tabs and the browser view of one bundle share one copy.

| What | Limit |
| --- | --- |
| Files in a bundle | 4,000 |
| Size of a bundle | 64 MiB |
| Size of a file | 16 MiB, from `fs.parts/1` |
| Entries visited in a bundle's folder | 20,000, including those left out |
| Bundle requests in flight | 4 for each copy, of the 16 that `DaemonClient` allows |
| Watched for open bundles | 500 folders and 400 files, of the 2,000 and 1,000 of a connection |
| New listings after a `conflict` | 3 for each update |

Above a limit the bundle does not open, and the message names the limit. It is never shown with
files missing without saying so.

### 5. What is reused

- **`fs.watch/1`.** A connection has one watch set, and each request replaces all of it. The window's
  existing owner of that set therefore adds the open bundles to those of the Explorer and the editor.
  Atlas does not send `fs.watch` itself. A watched folder reports what is added, renamed or removed,
  but not a file written in place, so the set names the files of a bundle as well as its folders,
  also those that are still empty. A
  bundle that does not fit what the table above allows is followed by the checkout's `git` notices
  when it lies in the window's checkout. Those notices also cover the list of bundles. When neither
  works (another checkout, a `limited` watch, or a daemon without one), the tab says that changes do
  not show by themselves and has a Refresh button. Once one of them works again, the copy is compared
  with the machine once, since nothing reported what changed before. The Atlas list of a machine
  always has a Refresh button.
- **`fs.parts/1`.** Files above 512 KiB, with its revision check, then the SHA-256 of the whole file.
- **Machine images.** The same approach to private temporary files. The code is shared only if a
  common part becomes clear.
- **`AtlasProcess`, `AtlasTab` and the Builder's preview.** They work on the copy. The Builder's own
  folder watch sees the copy change, so it needs no second mechanism.

### 6. What changes in the desktop

- `AtlasIndex` gets a source: the local scan as today, or the machine's requests.
- `AtlasDescriptor` separates identity from the served folder. Code that compared `atlas.path` alone
  compares `atlasId()`, which has the machine too: `MainWindow::openAtlas`, which looks for an open
  tab in every window, and `ManagedAtlasViewers`, which keys its running viewers.
- Paths given to an agent, shown to the user or opened in the editor are the machine's. Only the
  viewer sees the folder of the copy.
- Wherever the app opens a file of a bundle, it opens the file on the machine. Links from a screen to
  its source code do not exist for local bundles either, and are not part of this decision.
- Result cards in the transcript read the manifest from the machine.
- Cards in the Atlas list show no thumbnail until the bundle has been opened.

## How it is checked

- **Daemon.** Scope, refusal for Control v2, symlinks in the last and in a middle part of the path, a
  pipe that must not hang it, dotfiles, a file replaced between list and read, limits that stop
  before hashing, and a checkout that did not change on disk.
- **Desktop.** Hostile names, names that collide by case and by Unicode form (NFC and NFD), a large
  file whose joined content does not match the listing, a bundle that never stops changing and keeps
  its old copy, a different bundle at the same path on this computer, a renderer file that must not
  run, order of replacement, leftover copies.
- **Window over a loopback SSH server.** List, open, follow an edit, lose and regain the connection,
  switch the worktree.
- **On a real Linux host.** The same, with the largest bundle at hand, and the time to its first view.
- Local Atlas tests pass unchanged.

## Consequences

- Atlas works on a machine without Node.js, and on one that this account shares with others.
- The first view waits for the whole copy. For the median bundle that is a few requests.
- Progress cannot be edited in a machine's viewer. Agents can still change the record on the host. A
  later change could send the write with `fs.write`.
- Screens that need a running framework show as static, as they do for a paired phone.
- The content of an opened bundle is on this computer's disk while it is open.
- Teams with bundles above the limits need option A, or a copy that loads files on demand.

## Alternatives considered

- **A with an SSH port forward.** The tunnel today carries one Unix socket over `ssh -W` and turns
  all other forwarding off. A port forward adds a second login and a local listener, and hosts can
  forbid it (`AllowTcpForwarding`) while the current tunnel still works.
- **A with streams through the daemon.** `AtlasLiveTunnel` shows that this works. It would share
  the connection with Chat and terminals, need its own flow control there, and still leave the open
  port and the installation on the host. It is the way to go if renderers are wanted later.
- **The hosted service's Atlas route.** It needs pairing and an account, and a machine reached over
  SSH may have neither.
- **Only `fs.list` and `fs.read`.** No new requests. It takes one request for each folder and file,
  cannot leave out symlinks, and cannot find bundles without walking the checkout.
- **Fetch files when the viewer asks.** The first view would be faster. It needs our own HTTP server
  in front of KetAtlas or instead of it, and a preview could lose files when the connection drops.
