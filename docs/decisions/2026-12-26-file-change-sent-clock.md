# A change to a machine's files counts from when it left the window

Status: accepted
Date: 2026-12-26

## Context

The window of a Linux machine saves, creates, renames and deletes files with `fs.*` requests over SSH, and
stops listening for the answer after 20 seconds. When the connection stands still, it says that the machine
did not answer and asks the user to check the file. Once the connection moved again, the daemon still ran
the request.

By then somebody may have made a new file of the same name. An Overwrite or a Save As, which name no
content that they expect, replaced it. A delete moved it to the Trash, and a rename took it away. An ordinary
save names the content it replaces, so it only ran while the file was still as the editor had read it.

Git commands had the same weakness and now [count from when they left the
window](2026-12-25-git-sent-clock.md).

## Decision

Requests that change files use the same clock. The hello feature is `fs.sent_clock/1`, and a daemon that has
it also has `git.sent_clock/1`, which brings `clock_ms` and `daemon.clock`.

- **Which requests.** `fs.write`, `fs.write_begin`, `fs.write_part`, `fs.write_commit`, `fs.mkdir`,
  `fs.rename` and `fs.remove`. Reads and watches change nothing. `fs.write_abort` only drops an upload, so
  it is welcome however late it comes.
- **What they carry.** `timeout_ms`, how long the window still listens, and `sent_clock_ms`, as Git
  commands do. A window whose estimate of the clock is old asks for `daemon.clock` first. That wait is part
  of the 20 seconds, and a request whose time runs out meanwhile is not sent.
- **One check.** The daemon looks at the age right before it would run the request. Less than a second
  left for the answer means `fs_expired`: nothing on the disk is changed.
- **Large saves.** A late `fs.write_begin` takes none of the four places for uploads. A late
  `fs.write_part` or `fs.write_commit` drops the upload, but only one that the same client began for the
  same path.
- **What the user reads.** When the refusal arrives in time: "This change reached the machine too late, so
  nothing was changed. Try again." A window that has given up keeps its message that asks to check the
  file, because it cannot tell. The text stays in the editor, marked as not saved, either way.

## Consequences

- With a current window and daemon, a change that was on its way until the window gave up does not run. One
  held up for a moment still runs.
- If either side is older, files work as before, and a late change can still run. A request without
  `timeout_ms` comes from an older app and is never refused for its age.
- A change that has started runs to its end. Its answer can still come too late, so the window cannot
  promise that nothing happened.
- When the connection breaks, the outcome of a request that had been sent is unknown, as before.
- A paused virtual machine whose clock stood still can run a change late, as with Git commands.
