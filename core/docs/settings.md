# Settings architecture

FaifoCode owns the reusable settings shell and preferences that are useful
without a proprietary service. Product-specific consumers may add pages through
`SettingsPage`, but CM does not know the meaning or storage contract of those
pages.

## Current public settings

`AppearanceSettings` is a user-wide, normalized value containing:

- interface font size;
- editor font family, font size, and line height;
- terminal font size and line height;
- preview font size and line height.

The existing `editor/*` keys remain unchanged. New settings use
`appearance/interfaceFontSizePixels`, `terminal/*`, and `preview/*`. Font sizes
are bounded before use, and each content line height is at least its font size.
Interface line height is deliberately automatic because control geometry comes
from the design-system density rather than document typography.

`SettingsDialog` retains its editor-only constructor and signal for compatible
consumers. New code should pass `AppearanceSettings` and `ThemeManager`, listen
for `appearanceSettingsSaved`, and apply the complete snapshot atomically.

`terminal/automaticallyMarkPromptLines` (default on) is not part of
`AppearanceSettings` and has no row in the dialog: Automatically Mark Prompt Lines
in a terminal's Marks menu writes it. Each terminal reads it when Return is pressed,
so a change applies to every open terminal at once. Commands that the shell reports are always marked.

## Shell integration

`terminal/shellIntegration` (boolean, `true` by default) starts zsh, bash and fish with a script that
tells the terminal where each prompt, command and output is and which directory the shell is in. No
startup file of the user's is changed. Set it to `false` to start the plain login shell. It applies
to terminals started afterwards, has no control in Settings yet, and does not change how the
terminal reads the marks a shell prints by itself. A FaifoTerm profile's command gets the script only
when it is just zsh, bash or fish, with no options besides `-l` and `-i`.

## FaifoTerm profiles

FaifoTerm keeps its settings in its own `QSettings` domain, apart from the editor's. A profile
says how a tab looks and what it starts. **Settings…** (`Cmd+,`) adds, duplicates, renames,
deletes and reorders profiles; every change applies and is saved as it is made. The embedded
terminal of the editor and of FaifoCode Pro has no profiles and keeps using
`AppearanceSettings`.

One key, `terminal/profiles`, holds every profile as a JSON string, so a change is written whole:

```json
{"version": 1, "default": "standard", "profiles": [{"id": "standard", "name": "Standard"}]}
```

`default` is the id of the profile `Cmd+N` and `Cmd+T` open. `profiles` is in menu order. Each
profile has these fields:

| Field | Value | Default |
| --- | --- | --- |
| `id` | Identity; never changes | `standard` for the built-in profile, else a UUID |
| `name` | Name in menus and Settings, up to 80 characters | |
| `fontFamily` | Font family; empty uses the kit's monospace | empty |
| `fontSizePixels` | 8 to 48 | 14 |
| `lineHeightPixels` | 12 to 96, at least the font size | 22 |
| `colorScheme` | Color scheme id; empty follows the app, light or dark | empty |
| `colors` | `#rrggbb` by role over the scheme: `fg`, `bg`, `cursor`, `selection`, `ansi0` to `ansi15` | none |
| `cursorShape` | `block`, `bar` or `underline` | `block` |
| `cursorBlink` | Whether the cursor blinks | `true` |
| `scrollbackLines` | 0 to 50,000, kept in memory | 5,000 |
| `restoreScrollback` | Whether Resume saves the text and marks of its terminals | `true` |
| `command` | Run by the login shell; empty starts that shell | empty |
| `environment` | `NAME=value` entries, set before the shell reads its startup files | none |
| `startFolder` | `currentTab`, `home` or `custom` | `currentTab` |
| `customFolder` | Folder for `custom`; may start with `~` | empty |
| `onExit` | `close`, `keep` or `keepOnFailure` (closes after exit code 0) | `keep` |

A field that is missing, damaged or out of range takes its default or the nearest bound without
affecting the others, and unreadable data gives the Standard profile alone. Anything that saves a
tab must keep the profile's `id`, not its name or position. An id that no longer exists stands
for the default profile, and there is always at least one profile.

Without `terminal/profiles`, the Standard profile takes the family FaifoTerm had saved in
`terminal/fontFamily`; nothing is written until a profile is changed. Its size stays 14 on 22:
FaifoTerm never read `terminal/fontSizePixels` or `terminal/lineHeightPixels`.

Changing a running tab's profile, or editing the profile it uses, applies colors, text, cursor
and scrollback at once; the command and environment apply from the next start or restart.
**Bigger Text** and **Smaller Text** are kept per window, on top of each profile's size, and are
not saved. A file opened with FaifoTerm runs in the login shell even when the profile has a
command; **Restart Session** on that tab then starts the profile's command.

## Other FaifoTerm settings

Also in FaifoTerm's own domain, and set from its menus:

- `appearance/theme` and `appearance/interfaceZoom`;
- `terminal/secureKeyboardEntry` (macOS, off by default): Secure Keyboard Entry in the
  FaifoTerm menu. While it is on and a FaifoTerm terminal window is active, other apps cannot
  read what is typed, and screen-control and text-expansion tools cannot type into the
  terminal. The Settings window does not hold it. See the
  [decision](../../docs/decisions/2026-12-22-terminal-secure-keyboard-entry.md).

## FaifoTerm window groups

**Window > Save Windows as Group…** saves the open windows, **Open Window Group** opens a group
beside the windows already open, and **Edit Window Groups…** renames and deletes groups and
chooses the one that opens when FaifoTerm starts. That one does not open when FaifoTerm was
started to open a file or folder.

Groups are not in `QSettings` but in `window-groups.json`, in FaifoTerm's application data folder
(`QStandardPaths::AppDataLocation`), which only the user can read. A group holds each window's
place, screen, tabs, panes, profiles, folders and titles. It holds no output, running commands or
environment. A damaged or edited file is copied to `window-groups.json.backup` before the next
change, and a file from a newer FaifoTerm is never changed. The
[decision](../../docs/decisions/2026-12-23-terminal-window-layout-format.md) has the format, its
limits and its versions.

## FaifoTerm Resume

FaifoTerm opens the windows that were open when it last ran, with their text above new shells in
the same folders. `terminal/resume` (boolean, `true` by default) is **Reopen windows when FaifoTerm
starts** at the bottom of the Settings window; turning it off deletes everything that was saved.
**Restore scrollback** in a profile (`restoreScrollback`) does the same for the text of that
profile's terminals.

The windows and the text are not in `QSettings` but in the folder `resume` in FaifoTerm's
application data folder, which only the user can read and Time Machine leaves out. Text is saved
when FaifoTerm quits and every five minutes, without colors, up to 1 MiB for each terminal. Clear
Scrollback, Restart Session, `clear` and closing the terminal delete its saved text. Closing the
last window deletes everything. Text shown while Secure Keyboard Entry is on is saved too. The
[decision](../../docs/decisions/2026-12-23-terminal-resume-storage.md) has the files, their limits
and what happens to damaged ones.

## Terminal paste

The terminal asks before a risky paste: text with a line break while the program has not enabled
bracketed paste, text with control characters, or text longer than a set number of lines. The
**Terminal** page of Settings, and **Edit > Paste Settings…** in FaifoTerm, change two keys. Each
application keeps its own values, and a change applies to the next paste.

| Key | Value | Default |
| --- | --- | --- |
| `terminal/askBeforeRiskyPaste` | Whether to ask; when `false`, text is pasted at once | `true` |
| `terminal/pasteLineLimit` | Lines, 1 to 10,000; a longer paste asks | `100` |

Control characters other than tab and line breaks are removed from every paste, whatever these keys
say: they can end a bracketed paste early. `PasteGuard` in `core/src/terminal` holds the rules.

## Command notices

A command that finishes while its tab or window is not in use puts a badge on the tab and sends a
system notification with the command, its exit code and how long it ran. The bell puts a badge there
too. FaifoTerm changes this in **Shell > Command Notifications…**, FaifoText on Linux on the
**Terminal** page of Settings. FaifoText on macOS and Windows and FaifoCode do not have it. A change
applies at once.

| Key | Value | Default |
| --- | --- | --- |
| `terminal/commandNotice` | `notify` for a badge and a notification, `badge`, or `off` | `notify` |
| `terminal/commandNoticeSeconds` | Seconds a command must have run, 1 to 3,600 | `10` |

The shell has to report its commands (shell integration); a shell that does not still has the bell.
macOS asks for permission at the first notification. The rules for what a notification may show are
in the [decision](../../docs/decisions/2026-12-23-terminal-command-notices.md).

## Titles and the Inspector

**Shell > Show Inspector** (`Cmd+I`) follows the window's active tab, and in a split
tab its focused pane. Nothing in it is saved yet.

A title typed for a tab stays when a program sets its own; clearing the field gives the title back
to the program, or in a Git repository to the
[repository and branch](../../docs/git.md#faifoterm-tabs), which name the tab while the title is
empty and only the program's title is picked. The title and its parts belong to the tab: they stay whichever pane has the focus,
while the program's title, folder, command and size shown are the focused pane's. A title typed
for the window does the same against the active tab's title. **Show in
the tab title** picks the parts beside it: the program's title (on by default), the working folder,
the active process, its arguments and the terminal's size. Active process and Arguments come from
the command the shell reports, never from the system's process list, so they need shell integration
and are left out when no command runs. That text is untrusted: control characters are removed, its
length is limited, leading `NAME=value` assignments are left out, and it is never written to
settings or logs. An argument can still hold a secret, so both are off by default.

The process list reads the system only while the Inspector is on screen, and at most once a second.
Changing the tab or pane empties the list and waits for the next read, so it can take up to a second
to fill. Hiding or closing the Inspector stops it. A session without a terminal on this computer,
such as one whose shell has ended, has no process list and the Inspector says so. **Interrupt**, **Terminate** and **Kill** send
SIGINT, SIGTERM and SIGKILL to the selected process alone after a confirmation. The pane's terminal
is read again just before sending, and nothing is sent unless the same process (pid, start time and
name) is still on it.

## Extending the dialog

A consumer can subclass `SettingsPage`, buffer its values locally, and add the
page with `SettingsDialog::addPage`. `resetToDefaults()` and `apply()` participate
in the dialog-wide Reset and Save actions. Pages override `hasChanges()` and emit
`changed()` whenever their buffered state changes so the shared Save action tracks
dirty state accurately. Cancel must leave persisted state unchanged.

Extensions must keep proprietary values in their own namespaces and modules.
Do not add account, AI-provider, remote-control, entitlement, or other private
contracts to CM merely to display their settings page.

## Theme selection

The Appearance page currently lists the built-in Két Light and Két Dark themes
and supports following the operating-system appearance. Selection previews use
`ThemeManager::previewMode`; preview never changes the committed `QSettings`
value. Save commits the mode and Cancel restores the committed theme.

The UI reserves import entry points for VS Code, JetBrains, and Open VSX themes,
but those actions remain disabled until a secure importer, immutable catalog,
resolver, compatibility report, and transactional storage are implemented.
Import must never execute extension code.
