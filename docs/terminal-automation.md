# Automating FaifoTerm

On macOS, AppleScript can open windows, tabs, panes and window groups in FaifoTerm, run commands in
them and read them. Shortcuts does it through its **Run AppleScript** action.

The first time an app controls FaifoTerm, macOS asks whether it may. The answer is kept in
**System Settings > Privacy & Security > Automation**. An app you allow can read every tab and run
any command as you.

A program that runs in FaifoTerm counts as FaifoTerm itself, and the permission is for the app, not
for one tab. If you ever allow FaifoTerm to control FaifoTerm, every program in every tab can read
and type into the others, also where `ssh` or `sudo` is open. Do not allow it unless you need it.

Release builds do not carry the entitlement that macOS wants from an app that controls others. So
expect `osascript` in a FaifoTerm tab not to work, whichever app it is for. Run such scripts from
Shortcuts, Script Editor or another terminal. This has been tried only with a small ad-hoc signed
trial app scripting itself, not with a released FaifoTerm.

Script Editor shows the whole dictionary: choose **File > Open Dictionary** and FaifoTerm.

## Shortcuts

Add a **Run AppleScript** action and replace its text with one of these. In the Shortcuts settings,
**Advanced > Allow Running Scripts** has to be on.

### Open Terminal at Folder

Give the action a folder, such as the one selected in Finder, as its input.

```applescript
on run {input, parameters}
	tell application "FaifoTerm"
		activate
		create tab at folder (item 1 of input)
	end tell
	return input
end run
```

### Run Command in New Tab

```applescript
on run {input, parameters}
	tell application "FaifoTerm"
		activate
		set theTab to create tab at folder "~"
		do script "uptime" in theTab
	end tell
	return input
end run
```

To put the shortcut's input in the command, write
`"ls -l " & quoted form of POSIX path of (item 1 of input)` for a file or folder, or
`"echo " & quoted form of (item 1 of input as text)` for text. A file `as text` is not a path the
shell knows. Without `quoted form of`, the shell runs whatever the input contains.

### Open Window Group

```applescript
on run {input, parameters}
	tell application "FaifoTerm"
		activate
		open window group "Work"
	end tell
	return input
end run
```

## Scripts

Open a tab in a folder, run a command, wait for it and read the tab:

```applescript
tell application "FaifoTerm"
	set theTab to create tab at folder "/tmp"
	do script "ls -l" in theTab
	repeat while busy of theTab
		delay 0.2
	end repeat
	return {title of theTab, contents of theTab}
end tell
```

| Command | What it does |
| --- | --- |
| `create window [with profile "…"] [at folder …]` | Opens a window. Answers the window. |
| `create tab [in window] [with profile "…"] [at folder …]` | Opens a tab, in the front window if none is given. Answers the tab. |
| `do script "…" [in tab, pane or window]` | Types the text and presses Return, in a new window if nothing is given. Answers the tab. |
| `split tab or pane [direction right or down]` | Answers the new pane. |
| `open window group "…"` | Opens a saved group beside the open windows. |
| `close window, tab or pane` | Closes it and ends what runs in it, **without asking**. |

A folder is a file reference or a full path, which may start with `~`.

- The application has `profile names`, `window group names` and windows, the front one first.
- A window has `id`, `title`, `custom title`, `current tab` and tabs.
- A tab has `id`, `title`, `custom title`, `working directory`, `busy`, `profile`, `contents` (the
  screen), `history` (the scrollback and the screen), `current pane` and panes. A pane has the same
  except `custom title` and panes. What a tab says about its shell is about its focused pane.
- `custom title` can be set; an empty one returns to the automatic title.
- `do script` types into whatever runs in the tab. Check `busy` first if that must be the prompt.
  The text may have several lines but no tabs, at which a shell completes, or other control
  characters. Inside `tell application "FaifoTerm"`, AppleScript reads `tab` as the class, so
  `"a" & tab` is the text `atab`.
- `busy` is also true for a second after `do script`, until the command has started. With shell
  integration it covers everything the prompt waits for. Without it (`sh`, or integration turned
  off) only programs count: a loop or `wait` in the shell itself does not.
- A new shell gets the command at its first prompt. One that shows none gets it after three
  seconds at most.
- A reference to something that was closed is an error; it never becomes the next tab.
- When a script starts FaifoTerm, the windows of the last time are open before its first command
  runs. What a script closes does not come back the next time, and its saved text is deleted.

| Error | Meaning |
| --- | --- |
| -1743 | macOS does not let this app control FaifoTerm. |
| -1728 | There is no such window, tab, pane, profile or group. |
| -50 | A path that is not a full path, or a tab or control character in a command. |
| -43 | The folder could not be opened. |
| -10000 | FaifoTerm could not do it: no room for a pane, the shell has ended, or a panel is open. |

## Command line and Linux

FaifoTerm is built for macOS only, so there is nothing to run on Linux yet. This is what its command
line takes, in code that does not depend on macOS:

| Instead of | Command line |
| --- | --- |
| Open Terminal at Folder | `FaifoTerm /path/to/folder` opens a window there. |
| Run Command in New Tab | `FaifoTerm /path/to/script` runs a shell script in a new window, in the script's folder. There is no argument for a command or a tab. |
| Open Window Group | No argument. Choose a group under **When FaifoTerm starts** in the window groups window. |

Several paths open several windows, and a path that does not exist is ignored. Each start is a
FaifoTerm of its own; it does not reach one that is already open.
