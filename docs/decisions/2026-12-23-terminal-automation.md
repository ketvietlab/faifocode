# FaifoTerm is automated with AppleScript only

Status: accepted
Date: 2026-12-23

## Context

People want to open FaifoTerm in a folder, run a command in it or open a window group from
Shortcuts, a script or another app (#616). Whatever can do that can run any command as the user.

## Decision

- **Apple events are the only way in.** The app has a scripting dictionary (`FaifoTerm.sdef`) and
  answers it with Cocoa Scripting. macOS asks the user before an app may control FaifoTerm and
  keeps the answer under Automation. There is no network port, URL scheme, watched file or
  escape sequence that runs a command, so a terminal's output cannot reach the bridge.
- **One gate.** Every command, and every reference to a window, tab, pane, profile or group, passes
  `scriptingTarget()`. Without a target it refuses all of them, so a switch that turns automation
  off has one place to go. Only the application's own `name`, `version` and `frontmost` answer
  without it; they say nothing about what is open.
- **It is idle until a script calls.** `TerminalScripting` makes the changes through
  `TerminalWindows`, like the menus, and `ScriptingObjects` and `ScriptingCommands` translate.
  Nothing is observed, timed or numbered before the first call.
- **A script does what it says, without a question.** `close` ends what runs, and `do script`
  with several lines does not ask as a paste does: the user has allowed the app, and a script
  cannot answer a dialog.
- **`do script` types into whatever runs there**, as in macOS Terminal. `busy` tells a script
  whether that is the prompt. In a new shell the text waits for the prompt. Control characters
  other than line breaks are refused and nothing is typed. So is a tab, at which a shell completes
  and may run something else.
- **References are ids that are not used again**, not positions. A script that keeps a reference
  to a closed tab gets an error; it never reaches the tab that took its place. The ids start from
  a random number, so one kept from before a restart does not match either.
- **A refused command changes nothing** and answers an error number and a sentence. That includes
  opening or closing while a system panel is open, which would pull its window away.
- **No App Intents.** Shortcuts reaches FaifoTerm through Run AppleScript. Actions of its own need
  a Swift target and its build tools, which is a separate decision.

## Consequences

- An app that is allowed to control FaifoTerm can read every tab and run anything as the user.
  Secure Keyboard Entry does not limit it, and the help says so.
- macOS counts a program started in FaifoTerm as FaifoTerm, and the permission is for the app. Once
  the user allows FaifoTerm to control FaifoTerm, every program in every tab can reach the other
  tabs, such as one with an open `ssh` or `sudo` session. The guide warns about it. There is no
  switch of our own: macOS refuses until the user allows it, and the user can take it back under
  Automation.
- FaifoTerm has neither the `com.apple.security.automation.apple-events` entitlement nor an
  `NSAppleEventsUsageDescription`. Under the hardened runtime, which release signing turns on,
  macOS requires the entitlement for sending Apple events to other apps, so a script run in a tab
  is expected to control no app, FaifoTerm included. Scripts from other apps are not affected.
  Adding the two is a separate decision, as it also makes the point above reachable.
- What was tried: an app of its own that starts shells the same way, on macOS 27.2.1, signed ad hoc
  with and without the hardened runtime. `osascript` in its shell, aimed at that app, was held and
  no event arrived; the system log named an undecided Automation request, and for the hardened
  build also the missing entitlement. A FaifoTerm signed with a Developer ID and other target apps
  have not been tried.
- `quit` is AppKit's own command, not one of the dictionary, and takes the same way out as Quit in
  the Dock.
- `history` is one string. Reading a full scrollback blocks the window while it is copied.
- FaifoTerm is built for macOS only. Its command line opens folders and files, and is no
  replacement for the dictionary.
