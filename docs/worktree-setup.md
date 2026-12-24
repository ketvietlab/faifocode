# Worktree setup, build and test

A new worktree is ready to read, edit and review at once. When it needs installed packages,
generated files, a build or a test, a repository can describe those commands in
`.faifocode/worktree.yaml`. You read and approve them once on your computer. From then on
FaifoCode sets up the worktree of every new team task by itself, and you can run setup, build and
test in any worktree from **Set up or test…**. The reasons and the security properties are in the
[worktree setup decision](decisions/2026-12-22-worktree-setup-on-demand.md).

## The file

Commit `.faifocode/worktree.yaml` to the branch worktrees start from:

```yaml
version: 1
timeout_minutes: 60
setup:
  files:
    - package-lock.json
  outputs:
    - node_modules
  steps:
    - name: Install packages
      run: npm ci
    - name: Generate the client
      run: sh scripts/generate.sh
build:
  steps:
    - name: Build the web app
      run: npm run build
      directory: web
test:
  steps:
    - run: npm test
```

| Key | Meaning |
| --- | --- |
| `version` | Required. `1` is the only version. |
| `timeout_minutes` | The whole run. 1 to 1440; 120 when left out. On this machine waiting for another setup is not counted. |
| `setup.files` | Files setup depends on, such as a lock file. Setup runs again when the content of one changes. |
| `setup.outputs` | What setup makes. Setup fails when one is missing at its end, or is a link that leads out of the worktree. When one is missing later, setup runs again. |
| `setup.steps`, `build.steps`, `test.steps` | Commands in order. Build and test are optional and run only when you choose them. |
| `run` | Required. One command, or several lines with <code>&#124;</code>. It runs with `/bin/sh -e`. |
| `name` | Shown while it runs; the command's first line when left out. |
| `directory` | Where it runs, below the worktree's root; the root when left out. |

Paths are relative to the worktree's root and cannot leave it. The file is at most 64 KiB, with
at most 32 steps of 8 KiB each. FaifoCode reads a small part of YAML: mappings, lists, plain and
quoted values, comments and `|` blocks. Anchors, tags, `{}` and `[]`, `>` and tabs are refused
with the line they are on, as is an unknown key.

## Which version of the file counts

The file is read from the branch the worktree starts from, not from the worktree. Editing it in
the worktree changes nothing until it reaches that branch. FaifoCode uses, in this order, the
branch it created the worktree from, the default branch of `origin`, and the branch of the main
checkout. The dialog names the branch and commit and lets you choose another of them, also when the
first has no usable file. It does not fetch. For a team's task FaifoCode reads the file at the
commit the task started from, also when the branch has moved on since.

A worktree that does not know its branch starts at the default branch of `origin`: one made with
git itself, by an earlier FaifoCode, for a team's leader or for an agent's background job. Name
its branch with `git config branch.<worktree's branch>.faifocode-base <base branch>`.

The commands run on the worktree's files as they are, so a script such as `scripts/generate.sh` is
the worktree's own version.

## Approve once

Open **Set up or test…** in a conversation, from the worktree's menu in the sidebar, or from
**Repository & worktree**. Choose this machine or a Runner label; neither is chosen for you. The
dialog shows the file's branch and commit, every command and its folder, and where they run. Read
them, tick the box and start.

The approval is for the repository, this computer, the place (this machine, or those Runner
labels) and the exact content of the file, build and test included. It is kept by FaifoCode on this
computer, not in the repository, and covers every worktree of the repository. FaifoCode asks again
only when the content or the place is another one. Changing code does not end it.

**Withdraw approval** in the same dialog takes back every version of the file you approved for that
repository and place. A setup that still waits then does not start; one that runs goes on until you
stop it. The button is there as long as any version is approved, also when the file has changed
since and the dialog shows a version you have not approved. When the dialog has no commands to show,
because the file is missing or cannot be used or because a setup is at work, it lists each place you
approved for this repository, with its own **Withdraw approval**. So does a Runner label that is no
longer paired.

Only FaifoCode's own window on this computer can approve or withdraw. Agents have no tool for it,
and phones and other remote devices are refused.

**There is no sandbox on this machine.** Approved commands run with the access of your account: they
can read and change what you can, also outside the worktree. Approve only what you would run
yourself. On a Runner they run in the managed job's containment, and a Runner that cannot contain a
job refuses it.

## Team tasks

When a task is assigned and FaifoCode made its worktree, an approved setup is queued as a background
job of the Developer's conversation, on this machine. The Developer does not wait for the setup. The
assignment says that the job runs only when it is really queued; reading the file for that, after
FaifoCode restarted for example, holds up nothing else. Only `setup` runs, never build or test.

- **Nothing changed yet:** the worktree is still what the task started from, and your approval is
  enough.
- **The Developer already changed something** before the setup's turn came: the member's own
  permission decides. Full access runs it, Ask asks in that conversation with the commands of the
  setup, and a read-only member does not run it. Files that Git ignores do not count as a change.
- **Not approved, or the file cannot be used:** the setup is left out and the task goes on. The
  Developer's conversation says so once for that version of the file, not for every task.
- **It fails:** the Developer is woken with the end of the log, and can run the commands again with
  its own tools and permission. A setup that succeeds, or that you stop, starts no turn.
- **The task goes to another member:** a setup that has not finished starts again for the new one.
- **The worktree is removed:** its setup is cancelled or stopped first, also when Git then refuses
  the removal, for example because of commits on no remote branch.

A daemon that restarts while a setup waits ends it as interrupted, and wakes the Developer. When the
task goes to another member after that, the setup is queued again for the new one. The
checkouts of a team's leader or of Planning, and worktrees outside a team, are set up only from the
dialog.

## On this machine

One setup runs at a time on a machine, whichever conversation asked for it. Others wait and say
so. Its state, output and **Stop** are in the background tasks of its conversation, and opening
**Set up or test…** in any conversation of that worktree shows it too. **Try again…** on a setup in
the background tasks is about that setup's worktree, also after the conversation moved on; it is
refused once that worktree is gone. A conversation needs its first message before it can run a
setup, and a read-only conversation cannot start one.

A step that fails stops the rest, and trying again goes on at that step. Build and test always run
again.

Local setups need macOS or Linux. The commands, and the script FaifoCode puts around them, run with
`/bin/sh`, which Windows does not have: its background jobs run a program, or one line with
`cmd.exe`. On Windows the dialog still shows the commands and says that they cannot run on this
machine; nothing can be approved for it, and a team's task goes on without a setup, which its
conversation says once. A Runner can run them.

## When a finished setup counts

Finished setup steps are skipped while all of this holds, on the same machine or Runner and in the
same worktree:

- the content of `.faifocode/worktree.yaml` is the same;
- the content of every file in `setup.files` is what it was when that setup began;
- everything in `setup.outputs` is there;
- the record of the finished steps is whole. One that was cut short or changed counts for nothing,
  and every setup step runs again.

So list the lock files and scripts setup depends on, and what it makes. FaifoCode does not notice a
change to another file, to a tool or cache outside the worktree, to what the network answers, or
below an output. Choose **Run every setup step again** then.

## On a Runner

Choose a label of a paired Runner. The Runner gets a snapshot of the worktree, sets it up if it
has not done so for this worktree, then builds and tests as chosen, all in one job. The worktree on
your machine stays as it is. While no Runner is free the job waits; it never runs on your machine
instead. Another Runner, or one that lost its files, sets up again.

A file that Git ignores is not in the snapshot, so the commands must not depend on one. The Runner
keeps the setup's progress in `.faifocode/.setup-state` of its own copy, so that path must not
exist in the worktree.
