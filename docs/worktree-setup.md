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
| `setup.files` | Files that decide whether a finished setup still counts, such as a lock file. A change asks for approval again and sets up again. |
| `setup.outputs` | What setup makes. Setup fails when one is missing at its end, or is a link that leads out of the worktree, and runs again when that is so later. List a file here when a step makes it, a command names it and Git does not ignore it: otherwise its appearance counts as a change and setup starts over. |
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
branch chosen when it created the worktree, the default branch of `origin`, and the branch of
the main checkout. The dialog names the branch and commit and lets you choose another of them,
also when the first has no usable file. It does not fetch.

The commands themselves run on the worktree's files as they are, so a script such as
`scripts/generate.sh` is the worktree's own version.

## What approval covers

The dialog shows the source, the machine or the Runner label, the folder and every command. The
approval is for exactly that, together with the content of the files in `setup.files` and of the
scripts the commands name (`sh scripts/generate.sh`, `./build.sh`), and of `package.json`, a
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

The machine that runs a step checks its paths again when the step starts: a folder it changes to,
runs a script in or writes to, and every other word of the command that names a place in the
worktree, such as the target of `cp`, must still be in the worktree, also when an earlier step made
it. A link
that a command makes and then uses itself is not checked in between.

A path that holds another variable or a pattern (`"$DIR/x.sh"`, `scripts/*.sh`), a script that
starts other scripts, what a script or a module imports, a folder that a loop makes and enters again
inside itself, and what a package manager downloads are not followed. List a file in `setup.files`
when a change to it should ask again. Approved commands run with the access of your account, or of
the Runner's user: approval is not a sandbox.

## On this machine

One setup runs at a time on a machine, whichever conversation asked for it. Others wait and say
so. Its state, output and **Stop** are in the background tasks of the conversation that started
it, and opening **Set up or test…** in any conversation of that worktree shows it too.

A step that fails stops the rest. Trying again goes on at that step while the configuration, the
files, the outputs and the scripts of the finished steps are the same, whether or not Git ignores
them; choose **Run every setup step again** to start over. A setup that makes a link and changes
to it runs once more the next time, since the link gives the folder a second name. Build
and test always run again.

Local setups need macOS or Linux: background commands are not available on Windows yet.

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
