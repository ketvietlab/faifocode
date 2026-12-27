# Terminal shell integration: marks from the shell, as untrusted annotations

Status: accepted
Date: 2026-12-22

## Context

The terminal saw one stream of cells. It did not know where a command started, what it printed,
how it ended or which folder the shell was in, and several features need that (#599). Shells
have two established ways to say it: OSC 133 marks the prompt, the command, its output and its exit
code, and OSC 7 names the directory. fish 4 prints both; zsh, bash and older fish need a script.

Two things had to be decided: how a script gets into the user's shell, and how far the terminal
believes what it reads.

## Decision

### The terminal starts the shell with the script

No file of the user's is changed. The scripts are resources of `terminal_core`, written to
`shell-integration/<content hash>` in the app's cache folder, readable by the user only, and
compared with the resource at each start.

| Shell | How the script is read | What the user's configuration sees |
| --- | --- | --- |
| zsh | `ZDOTDIR` points to our `.zshenv`, which puts the user's `ZDOTDIR` back before reading their `.zshenv` | The same files, in the same order, read by zsh itself |
| bash | `--init-file`; our file reads `/etc/profile` and the first of `~/.bash_profile`, `~/.bash_login` and `~/.profile` | The same files in the same order. `shopt login_shell` is off; `logout` and `~/.bash_logout` still work |
| fish | `-C "source …"`, which runs after `config.fish` | The same files, read by fish itself |

A FaifoTerm profile can name a command, which the login shell runs. When that command is only zsh, bash
or fish, by name or path and with no more than `-l` and `-i`, the script goes to that shell instead of
the login shell, and a bash without `-l` reads `~/.bashrc` as usual. Any other command runs exactly as
written, without a script. The profile's environment is set first; its `ZDOTDIR` is the one zsh gets
back.

Any other shell, Windows, and a start where the scripts cannot be written get the plain login shell.
`terminal/shellIntegration` (on by default) turns the scripts off. The terminal reads marks
either way, so a shell or a remote host that prints its own keeps working.

The scripts do not look for other integrations. `TerminalCommandLog` accepts a repeated, missing or
misplaced mark, so a shell that is marked twice is recorded once.

### Marks are program output

Anything that prints to the terminal can print a mark: a file shown with `cat`, a remote host, a
build log. The marks therefore only annotate:

- Reading one never runs, opens or sends anything, and never touches the file system. A directory is
  reported as text; whoever uses it checks it.
- A feature that acts on a record (run again, open, notify) needs a user action, or
  must be harmless when the record is forged. `commandIsExact` is false when the text was
  cut, contained control characters or was read from the screen; such text is not run again
  without the user seeing it.
- A directory on another host is reported as unknown, not as a local path.
- Memory is bounded: 16 KiB per sequence, 4,096 characters per command, 1,000 records.
- Marks on the alternate screen are ignored.

### Lines have ids

A record outlives the rows it was printed on. `TerminalSession::lineAt` gives a line an id that
scrolling and trimming do not change. When a resize reflows the screen or a program clears it,
`linesMoved` carries a `TerminalLineMap` from old ids to new ones. Commands use this, and bookmarks
and other anchors use the same ids.

libvterm does not report where a resize puts a line. It moves whole wrapped lines in order, so the
map is worked out from which rows continue the row above, before and after, and from
the number of rows that went to and came from the scrollback. libvterm's reader of those flags only
answers for the visible screen, so `VtermLineInfo.c` reads them for the primary one.

## Consequences

- Features read `commands()` and `currentDirectory()` and do not parse output.
- fish 4 names the machine in its own OSC 7 report. A terminal on another machine does not know
  that name and reports the directory as unknown, so the script replaces fish's
  `__fish_update_cwd_osc` with one that names no host. A host name the terminal does not know is
  still refused, as a shell reached with `ssh` from inside the terminal needs. A fish started inside
  the shell, under tmux or by typing `fish`, loads no script, so on another machine its directory
  can still be unknown.
- bash before 4.4 has no `PS0`, so the script uses a `DEBUG` trap. If the user has one, it stays and
  commands are not recorded. That bash also does not call the trap for a line that is only a
  subshell, such as `(make)`, so it records nothing for it.
- A bash command that `HISTCONTROL` keeps out of the history is read from the screen and is not
  exact.
- A program that rewrites lines above it without the alternate screen, or scrolls part of the
  screen, can leave a record pointing at other text until the next prompt.
- Updating libvterm means checking the fixes in `core/cmake/Dependencies.cmake`.

- The end of output is a column too, because the next prompt can share its last row. zsh prints a
  `%` and spaces before it says that a command without a final line break ended; the terminal
  recognises that and leaves the sign out.
- The scrollback remembers which rows wrap, so copied output has the lines that were printed, also
  after a resize.

### Re-run places text and never runs it

Added with command blocks (#603). Re-run is chosen by the user, puts the command at the prompt and
leaves Return to them. It is off while a command runs in that pane, when `commandIsExact` is false,
and while the terminal takes no input: not started, ended, or on another machine that is out of reach
or whose old output is still being read.
The text goes the way of a paste, without control characters. Several lines are sent only to a shell
that takes them as one bracketed paste; for any other shell the user is asked and can only place them
joined to one line, whatever their paste settings say. A program can leave bracketed paste on when it
ends, and the shell would then run each line, so a mode that was already on when the last command
ended does not count.

## Alternatives considered

- **Editing the user's dotfiles**, or asking them to: the first is not ours to change, and the second
  leaves most users without the features.
- **Typing a `source` command into the shell**: it shows in the terminal and the history, and races
  with the user's typing.
- **`PROMPT_COMMAND` in the environment for bash**: keeps a true login shell, but a startup file that
  sets the variable removes the script and then exports its own value to every child.
- **bash's `--posix` with `ENV`**: Apple's bash 3.2 does not read it.
- **A secret in each mark** to reject forged ones: the shell's environment and output are readable
  by the programs it runs, so it would promise more than it gives.
- **Parsing prompts with patterns**: prompts are the user's own.
