# The team leader cleans up folders on build machines

Status: proposed
Date: 2026-12-24

## Context

Agents sign in to build machines over SSH, make checkouts and build trees there, and leave them.
FaifoCode never hears of these folders, so nothing removes them and the disks fill up. The product
owner decided who cleans up: **the leader runs the cleanup after a task is merged**, from the places
the members reported. There is no cleanup agent and no job that deletes in the background.

A read-only survey on 2026-12-24 found:

| Machine | Free | Work folders | In folders whose work is merged |
| --- | --- | --- | --- |
| Mac build machine | 172 GiB | 139 GiB in 89 folders | 26 GiB |
| Linux build machine 1 | 227 GiB | 128 GiB | 89 GiB |
| Linux build machine 2 | 428 GiB | 463 GiB | 191 GiB |
| Windows build machine | not measured: it did not answer | | |
| Computer running FaifoCode | 15 GiB on the system disk | 33 GiB temporary, 42 GiB staged bundles | not attributable |

The Mac was measured after the product owner approved removing the build trees of 12 merged checkouts.
Before that it had 95 GiB free, 217 GiB of work folders and 104 GiB in merged ones. That one cleanup
freed about 77 GiB and kept the logs and screenshots, which took less than 20 MiB.

The last column is an upper bound on what a cleanup can free. On the Mac a folder counts when its
commit is in `integration`; on Linux, when its pull request is merged. Neither shows whether someone
still uses the folder, and some hold uncommitted changes, among them two Linux folders of 44 and
45 GiB.

Five findings shape the design:

- **Build trees are the problem.** They were at least 179 of the 217 GiB on the Mac. A full tree is 15 to
  23 GiB there and mostly 40 to 45 GiB on Linux.
- **Linux trees are mostly repeated debug information.** In one 43 GiB tree, 248 test programs take
  36.5 GiB. In the program examined, 214 of 248 MiB is debug information, linked again into each one.
- **A name or a commit does not identify the owner.** Task numbers repeat across teams (three
  different tasks were "T-9"), and one commit belongs to many pull requests once it is merged.
- **Checkouts are often nested or have no Git data.** Several sit one level down, beside scripts and
  logs, so a check of the top folder alone would miss their changes.

- **Processes are left behind too.** The Mac had 13 SSH servers without a parent, most of them about a
  day old. Tests start them (`tests/daemon/SshFixture.h`) and nothing stops them when the test itself
  is killed. Their working directory is `/`, so no folder check finds them.

What exists today:

- The daemon removes the worktree of a merged task on its own computer
  ([ADR 0140](0140-team-worktree-lives-until-merge.md)), with the checks in
  `modules/tools/src/LinkedWorktreeRemoval.cpp`. T-19 makes this the leader's command.
- The team page warns below 20 GB free and advises stopping builds below 12 GB, for the local disk
  only (`apps/daemon/src/teams/TeamStorage.h`, `apps/desktop/src/teams/TeamPageStorage.cpp`).
- The runner keeps its own store within 50 GiB and evicts the least recently used workspaces
  (`budgetBytes` in `apps/runner/src/snapshot/SnapshotStoreReceiver.h`, `evictionsFor` in
  `apps/runner/src/snapshot/ReceiverOffer.cpp`, `tidy` in `apps/runner/src/snapshot/ReceiverWork.cpp`).
  It ships for Linux only (`apps/runner/CMakeLists.txt`) and sees only work sent through it.
- The desktop already runs a bundled Python script on a Linux machine over SSH to install the engine
  (`modules/remote/src/ssh/SshDaemonInstaller.cpp`, `modules/remote/src/ssh/install/transaction.py`).

## Decision

### 1. Four kinds of folder

| Kind | What it is | Kept until | Removed by |
| --- | --- | --- | --- |
| `checkout` | Source, with any build tree inside it | The task is merged | Leader, after the Git checks |
| `build` | A build tree or staged bundle on its own | The task is merged, or its owner is done with it | Leader; it can be built again |
| `cache` | Compiler cache, fetched dependencies | A task's own: until merged. Shared: always | A task's own: leader. Shared: only the cache tool's size limit trims it |
| `log` | Logs, screenshots, measurements | 14 days after the merge | Leader, at the first cleanup after that; evidence a pull request needs is attached to it first |

### 2. Members report where they worked

The format is shared with T-19, which stores it in the team's data. A task has `workplaces`:

| Field | Meaning |
| --- | --- |
| `id` | `W-1`, `W-2`, given by the daemon, unique within the task |
| `machine` | `local`, or the name of a build machine |
| `path` | Absolute path on that machine, in its own syntax. No `~`, `..`, wildcard, line break or disk root |
| `kind` | `checkout`, `build`, `cache` or `log` |
| `shared` | It existed before the task, or others use it. Cleanup never removes it |
| `reported_by`, `reported_at` | Filled in by the daemon |
| `cleanup` | `state` (`removed`, `kept` or `unreachable`), `reason` and `at`; absent until tried |

- **How:** the task's owner, its reviewer and the leader call `team_task_places`. Reporting the same
  machine and path again updates the entry. The reporter or the leader can withdraw a wrong one.
- **When:** as soon as the folder is made, so a crashed turn does not lose it, and again at handover.
- **Confirmation:** each member confirms its own list in `workplaces_confirmed`, also when it used no
  other place. This tells "nothing to report" from "forgot to report".
- **Missing confirmation:** the leader asks that member once. Without an answer it cleans what was
  reported and tells the user which member did not confirm.
- **Privacy:** the list stays in the team's local data. It goes into no repository or pull request,
  and not to paired phones, whose view carries no local path (`apps/daemon/src/teams/TeamRemoteView.h`).

**The folder name proves the owner.** A member names its folder `team<team id>-t<task number>-<slug>`,
directly under the machine's work folder. Cleanup removes a folder only when its name matches the
task. A mistyped path can therefore reach only that task's own folders, and the owner can be read
from the disk alone.

### 3. The leader orders, a small script checks and removes

`team_task_cleanup`, the leader's tool from T-19, also accepts `workplace_ids` when it names exactly
one task. It takes no path and has no force option. `all_merged` does not include remote folders:
the leader has to choose those.

For each folder the daemon runs a script that ships with FaifoCode on the machine, over SSH. Nothing
is installed there, and the script always matches the daemon's version. The request goes in as data
on standard input, never as part of a command line.

The user lists the build machines in Settings: name, SSH destination, work folders and limits. The
daemon connects only to listed machines, uses the known host key, and never asks for a password. A
name an agent reports cannot become an SSH option or a new destination.

The script does these steps in order and stops at the first refusal:

1. Resolve the path. It must be a direct child of a listed work folder, belong to the account, and be
   neither a link nor a mount point. Its name must match the task.
2. Refuse when another task on this daemon that is not done reports the same machine and path,
   whatever `shared` says. The daemon checks this before it connects.
3. Find every Git checkout in the folder. Refuse on uncommitted or untracked files, a stash, or a
   commit on no remote branch, unless that commit is the verified merged head of the task.
4. Refuse when a process has its working directory in the folder, or when a build log there changed in
   the last 30 minutes by the machine's own clock. If this cannot be checked, refuse.
5. Rename the folder to `.trash-<name>` beside it, then delete that. A linked worktree's registration
   is then removed by its exact path, without a broad prune.

The tool answers in about 20 seconds. A longer deletion returns `pending`, and the leader calls again
to read the result. This is the only deletion that outlives a call, and the leader started it.

**Processes.** The script also lists the account's processes that belong to the folder: those with their
working directory, program or a command argument inside it. For each it gives name, PID, age and whether
its parent is gone, and never the arguments. Such a process keeps the folder. The leader asks the member
to end it, or calls again with `stop_processes`, naming the listed PIDs. The script then ends only those
that still have the same start time and still belong to the folder. Members keep a task's temporary files
in its folder (`TMPDIR`), so that test servers can be matched this way. A process that belongs to no known
folder is only listed, and needs the user's approval like an unclaimed folder.

### 4. Folders nobody claims

A folder that no task reports and whose name matches no known task is **unclaimed**. All folders from
before this decision are. The leader may list them with size, age and Git state, and may ask the
teams. Only the user can have one removed, by choosing it in the app; the same checks then run, and
the app shows what would be lost.

### 5. Limits

Three levels per machine, checked when a member is about to make a folder and when the leader cleans
up. There is no timer.

| Machine | Limit for work folders | Warn below | Stop below |
| --- | --- | --- | --- |
| Mac build machine | 150 GiB | 60 GiB free | 30 GiB free |
| Linux build machine 1 | 150 GiB | 150 GiB free | 70 GiB free |
| Linux build machine 2 | 300 GiB | 150 GiB free | 70 GiB free |
| Windows build machine | set after it is measured | 20 GB free | 12 GB free |
| Computer running FaifoCode | 40 GiB | 20 GB free (today's value) | 12 GB free (today's value) |

Warn leaves room for about three full trees and stop for about one and a half. The Linux values can
drop once its trees are smaller (section 6). Linux machine 2 and the
computer running FaifoCode are over their limit today, and the Mac is close to it.

- **Warn, or over the limit:** the leader is told in its next digest and cleans up merged tasks.
- **Stop:** members make no new folder and start no full build there. They reuse a tree, use another
  machine, or block the task. Running builds go on. The leader tells the user.
- **Nothing is deleted because a disk is full.** The levels only change who is told and what may start.

The leader frees space in this order, and stops when the machine is back above warn:

1. `.trash-` folders left by an interrupted removal.
2. Build trees of merged tasks, then the rest of their checkouts and their own caches.
3. Logs past 14 days.
4. Build trees of open tasks, only after the task's owner agrees.
5. Unclaimed folders, only after the user agrees.

A folder in use fails step 4 of section 3, so it is skipped wherever it is in this order.

### 6. Reuse build trees

- **Shared trees.** Each machine keeps a few named `slot-<preset>-<number>`: three on the Mac, three
  on Linux machine 2 and one on Linux machine 1. A task takes a free one, checks out its commit and
  builds what changed. Cleanup releases a slot and never deletes it.
- **One user at a time.** Taking a slot creates the folder `<slot>.lease`, which only one task can do,
  with the team and task written inside. A lease does not expire by time. It ends when its task gives
  it back or the leader cleans up that task. This prevents two builds writing one tree, which has
  already happened.
- **Caches.** One compiler cache per machine with a size limit, instead of one per task (six private
  ones hold 6.3 GiB on the Mac). Each slot has its own fetched dependencies, about 1 GiB, because
  builds sharing one folder have broken each other's libraries.
- **Smaller Linux trees.** Keep debug information out of the test programs, with split DWARF.

Estimated savings. They overlap with each other and with the cleanup, so they must not be added up:

| Change | Basis | Estimate |
| --- | --- | --- |
| Slots on the Mac | 5 folders of about 15 GiB or more hold 97 GiB; keep the 3 largest | 34 GiB (87 GiB before the cleanup) |
| Slots on Linux machine 2 | 9 folders hold 461 GiB; keep the 3 largest | 272 GiB |
| Slot on Linux machine 1 | 2 folders hold 85 GiB; keep 1 | 41 GiB |
| Split DWARF | 214 of 248 MiB in one program, applied to 36.5 GiB | up to 31 GiB per Linux tree |

The split DWARF figure is a calculation: no tree was built with it. As a fallback, compressing the
debug sections of a copy of that program halved it, from 248 to 125 MiB.

### 7. What the user sees

The team page's storage section gets one row per machine: free space, level, space used by tasks, and
space unclaimed. Opening a row lists the folders with task, pull request, reporter, size and last
result, such as "Kept: 2 commits are on no remote branch". Sizes are measured when the user presses
Refresh, because measuring a full disk takes minutes. A machine that does not answer shows the time of
its last answer.

These always need the user's approval, for the exact folders shown:

- an unclaimed folder, or one whose name does not match its task;
- anything with uncommitted changes, or commits on no remote branch;
- a task closed without a merge;
- a shared cache or a slot;
- ending a process that belongs to no known folder;
- adding a build machine or a work folder to the list.

## Failure cases

| Case | What happens |
| --- | --- |
| Machine offline | `unreachable`, nothing changed. The leader tries again at its next cleanup; the user sees it |
| Connection lost during removal | The result is unknown until the next call, which looks for the folder and its `.trash-` name and continues |
| Build still running after its job ended | Working-directory or build-log check refuses: `kept`, with the process name and PID. It is stopped only when the leader names it |
| Test server left by a killed test | Listed with its age and missing parent; matched to the task when its files are in the task's folder |
| PID reused between listing and stopping | The start time differs, so nothing is stopped |
| Build in a container the account cannot inspect | The build-log check still sees it. If neither check can answer, the folder is kept |
| Two teams use one folder | Refused while the other task is open. A team on another computer is unknown to this daemon; the folder name protects it |
| Two tasks report one path, neither says `shared` | Same check, so the flag is not trusted alone |
| Uncommitted changes or unpushed commits | `kept`. The leader asks the member to push, or the user decides |
| Removal stops halfway | The folder already has its `.trash-` name, so nobody builds in it; the next cleanup finishes |
| Wrong path reported | Outside the work folder or wrong name: refused. Not found: `kept` with "not found", and the leader asks the member |
| Leader not running at the merge | Nothing is removed. The folders stay listed, the leader is reminded in its next turn, and the user can remove them from the team page |
| Clocks differ | Ages use only the machine's own clock. A time in the future counts as in use. Leases have no expiry |
| Task reopened after cleanup | The branch is on the remote; the member makes a new folder or takes a slot |

## Implementation plan

Each row is one pull request. **Step 1 saves the most space per tree and depends on nothing.** It
affects only trees built after it. Existing merged folders are freed by a one-time cleanup that needs
no code, but needs the user's approval because they are unclaimed.

| Step | Pull request | Needs | Accepted when |
| --- | --- | --- | --- |
| 1 | Keep debug information out of Linux test programs in the development presets | – | The same commit is built before and after: tree size recorded, at least 20 GiB smaller; a debugger still shows source lines; the compiler cache still hits; release packages are unchanged |
| 2 | List of build machines with work folders and limits | – | Invalid destinations and folders are refused; an unlisted name never starts SSH; free space is read; tests use a fake SSH program |
| 3 | The check-and-remove script for macOS and Linux | – | Every refusal in section 3 has a test on a temporary folder, including nested checkouts, links, an interrupted removal and a reused PID |
| 4 | `team_task_cleanup` removes reported remote folders | 2, 3, T-19 | Only the leader can call it; `workplace_ids` needs one task; offline, pending and repeated calls are tested; a path another open task reports is refused |
| 5 | Limits and the list of unclaimed folders for the leader | 2, 3 | Each level tells the right role once per change; nothing is deleted at any level |
| 6 | Storage section of the team page | 4, 5 | Rows, reasons and offline state are shown; each removal of an unclaimed folder asks for approval and names what is lost |
| 7 | Shared slots with leases | 3, 4 | Two tasks cannot take one slot; cleanup releases and never deletes it; a second task builds incrementally, with times recorded |
| 8 | Windows version of the script | 4, and the machine measured | The same tests pass on Windows; an open file causes a refusal, not a partial removal |

Independent of these steps, `tests/daemon/SshFixture.h` should end its SSH server when the test process
dies. That is one small pull request, accepted when killing the test leaves no server on macOS or Linux.

## Consequences

- Remote folders get an owner, a visible state and one way to be removed.
- It depends on members reporting. The folder name and the unclaimed list catch what they forget.
- A leader that is paused or out of quota leaves folders in place. The levels make this visible, but
  a disk can still fill up.
- The daemon opens SSH sessions on build machines. Today only its Git commands may use SSH
  (`apps/daemon/src/runtime/TeamGit.cpp`). The user's list of machines limits where it connects.
- Team ids are unique per computer. If a second computer runs teams on the same machines, folder
  names need a computer label first.

## Alternatives considered

How the leader removes a remote folder:

| Option | For | Cost |
| --- | --- | --- |
| The leader writes SSH commands itself | Works today, no code | Each deletion is improvised by a model, with a different shell on Windows; checks can be skipped and nothing is recorded. Acceptable only until step 4 |
| **A script FaifoCode runs over SSH (chosen)** | Same checks every time, tested, nothing to install or update, results recorded | One script for macOS and Linux, one for Windows; needs Python on the machine, which the Mac and both Linux machines have |
| A tool installed on each machine | Could work without SSH from the daemon and could reserve space locally | Install, signing and updates on every platform; versions drift apart. Automatic engine installation is Linux only today |
| Through the runner | Already has limits, eviction and pairing | Linux only; its workspaces are snapshots without Git data; it does not see folders made over SSH. Porting it to macOS and Windows means new isolation and process control on each |

Also rejected:

- *Delete automatically when the pull request is merged or the disk is full.* The product owner chose
  the leader. An automatic job also cannot ask a member whether a tree is still in use.
- *A marker file inside the checkout.* It makes the checkout look modified and disappears first in an
  interrupted removal. The folder name does neither.
- *Leases that expire by time.* A long build or a wrong clock would hand one tree to two tasks.
