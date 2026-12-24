# Terminal links: found under the pointer, opened by one rule

Status: accepted
Date: 2026-12-23

## Context

Output names files (`src/main.cpp:12:5`) and web addresses, and programs can link any text to any
target with OSC 8. Users expect to click them (#607). Everything about such a link is program
output: a file shown with `cat`, a remote host or a build log can print one, and an OSC 8 link can
say one address and go to another. Opening the wrong one can run a program or send the user's
credentials to a host.

## Decision

### Links are found on demand

Nothing is searched while output arrives. When the pointer is on a cell and Cmd is held (Ctrl
outside macOS), `findTerminalLink` reads the wrapped line of that cell and tries, in order, an OSC 8
hyperlink, an `http` or `https` address and a file name. A file name may contain spaces, so the disk
decides where it ends: at most 128 names around the pointer are looked up, longest first. Relative
names start from `currentDirectory()`, which is the shell's directory when it reports one (OSC 7) and
the folder it was started in otherwise.

libvterm does not keep a hyperlink with its cells. `TerminalHyperlinkLog` remembers the last 1,000 by
line id, with their text. Cells that show other text are not the link anymore.

A wrapped line is read whole, also in the scrollback, which records which rows continue. A row wider
than the window is read to its end, so an address is never opened cut short. A program can break lines
itself at the last column, so each row boundary is also tried as the end of a file name.

### One function decides what opens

`TerminalLinkPolicy` decides when the link is shown and again at the click.

| Target | Opens |
| --- | --- |
| `http`, `https` | Unless it has a user name, which can pose as the host |
| `mailto` | Unless it asks for an attachment |
| A file, by name or `file://` | A regular file on this computer |
| Any other scheme | Never |
| Control characters, or characters that reverse text | Never |

- `currentDirectory()` is empty while the shell is on another computer. Then no file opens, since its
  name means a file there. An OSC 8 link also remembers whether it was printed in that state.
- A terminal of another machine (`machineName()` is set) never opens a file, by name or `file://`,
  relative or absolute. Its directory is not empty but names a folder there, so the directory alone
  cannot tell. The same path can exist here, so the file is refused before anything looks at this
  disk. Web and mail addresses open as usual.
- Network paths (`//host/share`, `\\host\share`, `/net/host`) are refused without looking at them. On
  Windows, looking is enough to send the user's credentials to the host.
  An automounter path such as `/net/host` is an ordinary folder on Windows, which has no automounter.
- Windows drops full stops and spaces at the end of a name, so `main.cpp.` at the end of a sentence
  finds `main.cpp`. A name that Windows would change is not a file there; the shorter name is tried
  next. Elsewhere such a name is a file like any other.
- Symbolic links are resolved first, so the user sees and opens the same file.

### Only a click opens, and only what the user could see

- A click must press and release on the same link, with Cmd held at the press. Without a link under
  the pointer the event goes on: to the program that takes the mouse, or to the selection.
- The text of an OSC 8 link proves nothing. A card shows the target, fully encoded so that a
  look-alike letter in a host shows as `xn--`. A click before the card is there only shows it.
- A link never runs a program. FaifoTerm gives a file to its default application, unless it is
  executable or of a type that a double click runs, installs or follows elsewhere. On macOS such a
  file opens in the default text editor when it is text; anything else is refused with a message. Pro
  uses the file opening that transcripts use, which shows such files in the file manager. Lite opens
  every file in its own tabs, as its Explorer does, and hands nothing to the system.

## Consequences

- An OSC 8 sequence longer than 2,048 bytes, or a link over more than 32 rows, is plain text.
- A program that draws the same text again without a link, at the same place, keeps the old one.
- Looking up names is a file system access in the UI thread, while Cmd is held over text and only when
  the pointer reaches another cell. A slow network mount can delay it.
- The list of launched types needs care when a platform adds one.

## Alternatives considered

- **Searching all output for links**, to underline them all the time: costs time on every line, mostly
  for links nobody uses, and needs the disk to know what is a file.
- **Patching libvterm to store a link per cell**: exact when a program redraws, but one more patch to
  carry in a pinned dependency, and memory for each cell.
- **Asking before each unfamiliar scheme**: users learn to accept such questions; the four schemes cover
  what terminal output names.
- **Opening folders**: `cd` is a better answer in a terminal, and a folder can be an application bundle.
