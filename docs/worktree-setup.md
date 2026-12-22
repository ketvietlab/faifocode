# Worktree setup, build and test on request

A new worktree is ready to read, edit and review at once. When it needs installed packages,
generated files, a build or a test, a repository can describe those commands in
`.faifocode/worktree.yaml`. FaifoCode never runs them by itself: a person opens **Set up or
test…**, reads the exact commands and where they run, and approves them. The decision and its
security properties are in the
[on-demand worktree setup decision](decisions/2026-12-22-worktree-setup-on-demand.md).

## Open it

In a conversation, from the worktree's menu in the sidebar, or from **Repository & worktree**.
The setup belongs to the worktree the conversation works in now. **Try again…** on a setup in the
background tasks is about that setup's worktree instead, also after the conversation moved on; it
is refused once that worktree is gone. A conversation needs its first
message before it can run a setup, and a read-only conversation cannot run one.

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
| `timeout_minutes` | The whole run, waiting included. 1 to 1440; 120 when left out. |
| `setup.files` | Files setup reads, such as a lock file. Needed only for one that Git ignores: its content is then part of the approval, also for a Runner, which does not get it. |
| `setup.outputs` | What setup makes. Setup fails when one is missing at its end, or is a link that leads out of the worktree, and runs again when that is so later. What is below an output may change without setting up again, so list what setup makes and Git does not ignore, and what a build or a tool keeps writing to, such as a cache folder. |
| `setup.steps`, `build.steps`, `test.steps` | Commands in order. Build and test are optional and run only when chosen. |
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
checkout. The first is the branch chosen in the desktop's dialog or on a phone, and for a team's
task the team's integration branch, as `origin` has it when it was fetched. The dialog names the
branch and commit and lets you choose another of them, also when the first has no usable file. It
does not fetch.

A worktree that does not know its branch starts at the default branch of `origin`: one made with
git itself, by an earlier FaifoCode, for a team's leader or for an agent's background job. Name
its branch with `git config branch.<worktree's branch>.faifocode-base <base branch>`.

The commands themselves run on the worktree's files as they are, so a script such as
`scripts/generate.sh` is the worktree's own version.

## What approval covers

The dialog shows the source, the machine or the Runner label, the folder and every command. The
approval is for exactly that, together with the content of every file of the worktree that Git does
not ignore, as Git lists it: committed, changed or new. A file no command names, such as a module a
script imports, is part of it too, so any change to the worktree, also while the run waits, asks
again. A worktree whose files Git cannot list one by one, such as a changed submodule or another
repository inside it, or more than 4096 files that are not committed, cannot be approved. For files
Git ignores, the approval holds the content of the files in `setup.files` and of the scripts the
commands name (`sh scripts/generate.sh`, `./build.sh`), and of `package.json`, a
`Makefile` or a `justfile` when a command uses its tool. Where a link leads counts as well: a
command that goes through `selected` asks again once `selected` leads to another folder, even when
the files there are the same. When any of it changes, also while the run waits for its turn,
nothing runs and FaifoCode asks again.

Quotes, `sh -c '…'`, `$PWD`, `$HOME` and a `cd` or `make -C` to another folder are followed, through
`&&`, `||` and `( … )` as the shell does. For `python -m a.b` that is `a/b.py` and the `__init__.py`
and `__main__.py` of its packages, also below a `PYTHONPATH` the command sets. For `node tools` or
`bun tools` it is `tools/index.js` and the file that `main` (or bun's `module`) in
`tools/package.json` names. A loop, a condition,
a function, `eval`, `trap`, `cd -` and `popd` may change folder in any order, so a command that has
one of them and could leave the worktree by any order of its `cd`s is refused: give the step a
`directory`, or move the command to a script. A script, a program, an input or an output outside the
worktree is refused, by an absolute path, through `..` or through a link: copy it into the worktree.
Installed tools such as `/usr/bin/env` and `/dev/null` may be named. On a Runner a script or program
at another absolute path is refused as well, since it cannot be read from here; that includes this
worktree's own absolute path, which is another place there. A program in the worktree that is a link
to an installed tool, such as `.venv/bin/python`, counts as outside: activate the environment
instead (`. .venv/bin/activate && python …`).

A name in the worktree that a link takes out of it, such as `cp lock.txt selected` while
`selected` leads elsewhere, is refused. A folder to change to, a path to write, a script or a
program that a variable, a pattern or another command decides (`cd "$DIR"`, `sh "$f"`,
`> "$OUT"`) is refused as well, since it can only be known once it runs: write the path out.

The machine that runs a step checks its paths again when the step starts: a folder it changes to,
runs a script in or writes to, and every other word of the command that names a place in the
worktree, such as the target of `cp`, must still be in the worktree, also when an earlier step made
it. For a path that is not there yet, the nearest place on its way that is there must lead into the
worktree, so `mkdir -p made/child` stops when an earlier step made `made` a link out of it. A link
that a command makes and then uses itself is not checked in between.

What is enforced, and what only helps you read the commands:

- **Enforced:** the approved content above, read again just before the job leaves the queue and,
  for the files a step names, by the job's script before that step; the folder each step runs in;
  and the paths the commands name, resolved on the machine that runs them as above. On a Runner the
  job gets a snapshot of exactly the approved files, in the managed job's containment; a Runner
  that cannot contain a job refuses it.
- **Not a boundary:** reading the commands. What a script starts or writes, what a module imports,
  what a package manager downloads, and a path an argument builds at run time are not followed.
  Approved commands run with the access of your account, or of the Runner's user: on this machine
  approval is not a sandbox, and a command can write outside the worktree wherever your account
  can.

## On this machine

One setup runs at a time on a machine, whichever conversation asked for it. Others wait and say
so. Its state, output and **Stop** are in the background tasks of the conversation that started
it, and opening **Set up or test…** in any conversation of that worktree shows it too.

A step that fails stops the rest. Trying again goes on at that step when nothing else changed, as
the next section says. Build and test always run again.

Local setups need macOS or Linux: background commands are not available on Windows yet.

## When a finished setup counts

A step can read any file, so finished setup steps are skipped only when all of this is as they left
it, in the same worktree and on the same machine or Runner:

- the commands, the outputs and the commit that is checked out;
- every file Git does not ignore, whether or not a command names it;
- every other file in the worktree that is not below an output, such as an ignored `.env.local`:
  its size, its identity and the time the system last changed it, so one that was written again
  with the same content counts as changed.

Files that a build or a test adds do not count against setup. When one of them changes or removes a
file that setup left, setup runs again the next time; list that file or its folder in
`setup.outputs` when it should not. Fixing a script, staging a file or making a commit sets up
again too.

Where FaifoCode cannot tell, it sets up again: a link that leads out of the worktree or nowhere, a
folder that cannot be read or a file name with a line break outside the outputs, a file system that
does not say when a file changed to the nanosecond, or a run that was killed. A Python environment
has such links, so list `.venv` in `setup.outputs`. A setup that makes a link and changes to it runs
once more the next time, since the link gives the folder a second name.

FaifoCode does not see a changed tool or cache outside the worktree, another environment, a package
the network now answers differently, what changed below an output, or an ignored file you edit while
setup itself runs. Choose **Run every setup step again** then.

## On a Runner

Choose a label of a paired Runner. The Runner gets a snapshot of the worktree, sets it up if it
has not done so for this worktree and these inputs, then builds and tests as chosen, all in one
job. The worktree on your machine stays as it is. While no Runner is free the job waits; it never
runs on your machine instead. Another Runner, or one that lost its files, sets up again.

A file that Git ignores is not in the snapshot. The dialog names those the commands use. One that
`setup.files` lists still counts: a change to it here asks again and sets up again there.

A Runner keeps the files earlier runs made. The approval does not cover those, so before the first
command the script removes from the Runner's copy each file a command names that the snapshot does
not hold. It keeps one that is as the finished setup left it, or that has the approved content of a
`setup.files` entry. A link that the snapshot does not hold goes the same way, wherever it is on
the path of a file or folder a command names; only the link is removed, never what it leads to. It
stays when the finished setup left it leading to the same place in the copy. When one that setup
left has changed, setup starts over, and it then also
removes an output that holds such a file and nothing of the snapshot, for example `node_modules`. A
program that build makes and test runs is therefore built each time: choose Build together with
Test. The
Runner keeps the setup's progress in `.faifocode/.setup-state` of its own copy, so that path must
not exist in the worktree.
