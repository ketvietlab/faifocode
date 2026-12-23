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
| Computer running FaifoCode | 15 GiB on the system disk | On that disk: 58 GiB iOS simulators, 33 GiB temporary, 11 GiB old FaifoCode bundles. On another disk: 42 GiB staged bundles | not attributable |

The Mac was measured after the product owner approved removing the build trees of 12 merged checkouts.
Before that it had 95 GiB free, 217 GiB of work folders and 104 GiB in merged ones. That one cleanup
freed about 77 GiB and kept the logs and screenshots, which took less than 20 MiB.

The last column is an upper bound on what a cleanup can free. On the Mac a folder counts when its
commit is in `integration`; on Linux, when its pull request is merged. Neither shows whether someone
still uses the folder, and some hold uncommitted changes, among them two Linux folders of 44 and
45 GiB.

Sizes are what `du` reports, which can be far more than a removal frees. On the computer running FaifoCode
it counted 132 GiB in one system folder, of which 123 GiB was 56 copy-on-write clones of an installed
browser that take almost no space of their own. For build trees the two agree: with the cleanup above the
work folders shrank by 78 GiB in `du`, and free space grew by 77.

Eight findings shape the design:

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
- **The computer running FaifoCode fills up with agents' scratch files.** Of the 33 GiB in the system's
  temporary folder, 11 GiB is in folders named only after a task number, 7 GiB in folders named after a
  project, 6 GiB is Xcode output, 5 GiB review checkouts and 4 GiB a provider's own scratch space. The
  largest are mobile and web work, and FaifoCode's own tests left almost nothing there. macOS clears old
  entries once a day; everything found was from the last three days, so this space refills.
- **iOS simulators are the largest group found on that computer's system disk.** There are 39. Of these,
  22 are named after a task number and hold 36 GiB, and some were last started more than a month ago.
  FaifoCode does not know of them. The Mac build machine has no simulator tools.
- **Tests leave folders on the build machines.** Linux machine 2 had 1,870, of which 1,675 were empty. Most
  of the 14 GiB is journals of about 1 GiB each from the storage and retention tests. The Mac had over
  2,600 from the two runner snapshot tests. The runner receiver test left folders in multiples of 31 on
  Linux, which points to a leak in every run. The cause has not been established.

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

### 1. Four kinds of folder, and simulators

| Kind | What it is | Kept until | Removed by |
| --- | --- | --- | --- |
| `checkout` | Source, with any build tree inside it | The task is merged | Leader, after the Git checks |
| `build` | A build tree or staged bundle on its own | The task is merged | Leader; it can be built again |
| `cache` | Compiler cache, fetched dependencies | A task's own: until merged. Shared: always | A task's own: leader. Shared: the cache tool's size limit trims it, and only the user can have it removed |
| `log` | Logs, screenshots, measurements | 14 days after the merge | Leader, at the first cleanup after that. It lies outside every folder removed earlier (section 2) |
| `simulator` | An iOS simulator a task created. It is a device with a UDID, not a folder | The task is merged | Leader, by UDID (section 3) |

### 2. Members report where they worked

The format is shared with T-19, which stores it in the team's data with the first four kinds. Step 11 of
the plan adds `simulator`; until then a member writes the UDID in a note on the task. A task has
`workplaces`:

| Field | Meaning |
| --- | --- |
| `id` | `W-1`, `W-2`, given by the daemon, unique within the task |
| `machine` | `local`, or the name of a build machine |
| `path` | Absolute path on that machine, in its own syntax. No `~`, `..`, wildcard, line break or disk root. For a `simulator`, its UDID and nothing else |
| `kind` | `checkout`, `build`, `cache`, `log` or `simulator` |
| `shared` | It existed before the task, or others use it. The leader cannot remove it without the user's approval |
| `reported_by`, `reported_at` | Filled in by the daemon |
| `cleanup` | `state` (`removed`, `kept` or `unreachable`), `reason`, `at` and `by`; absent until tried |

- **How:** the task's owner, its reviewer and the leader call `team_task_places`. Reporting the same
  machine and path again updates the entry. The reporter or the leader can withdraw a wrong one.
- **By hand:** the leader can record `removed` or `kept` with a reason for a place on another machine.
  Until step 4 of the plan is done, it cleans those up by hand, and only the exact folders the user
  approved. Reporting a cleaned place again keeps its mark unless the member sends `reopen`.
- **After the task is done** places can still be reported, withdrawn and marked.
- **When:** as soon as the folder is made, so a crashed turn does not lose it, and again at handover.
- **Confirmation:** each member confirms its own list in `workplaces_confirmed`, also when it used no
  other place. This tells "nothing to report" from "forgot to report".
- **Missing confirmation:** the leader asks that member once. Without an answer it cleans what was
  reported and tells the user which member did not confirm.
- **Privacy:** the list stays in the team's local data. It goes into no repository or pull request,
  and not to paired phones, whose view carries no local path (`apps/daemon/src/teams/TeamRemoteView.h`).

**The folder name proves the owner.** A member names its folder
`<computer>-team<team id>-t<task number>-<slug>`, directly under the machine's work folder, with only
lower-case letters, digits and hyphens. `<computer>` is a random label that each daemon makes once and
keeps in its journal. It is needed because team ids are counted per daemon
(`apps/daemon/src/storage/LocalJournalTeams.cpp`), so two computers can both have a team 75 with a T-20.
A mistyped path can reach only that task's own folders, and the owner can be read from the disk alone. A
simulator gets the same name when the member creates it.

**Evidence lies beside the folder, not in it.** Checkouts, build trees, caches and temporary files go into
the task's folder. Logs, screenshots and measurements go into a second folder with the same name and
`-logs` at the end, reported as its own place of kind `log`. Removing the first leaves the second, which
is kept for its 14 days. Files that Git ignores count as build output, so a member copies a log it wants to
keep out of the build tree before handover.

### 3. The leader orders, a small script checks and removes

`team_task_cleanup`, the leader's tool from T-19, also accepts `workplace_ids` when it names exactly
one task. It takes no path and has no force option. `all_merged` does not include remote folders:
the leader has to choose those.

For each folder the daemon runs a script that ships with FaifoCode on the machine, over SSH. Nothing
is installed there, and the script always matches the daemon's version. The command line sent over SSH is
a constant. Paths, names and ids go in as JSON on standard input, so no remote shell reads them.

The user lists the build machines in Settings: name, SSH destination, work folders and limits. The
daemon connects only to listed machines, uses the known host key, and never asks for a password. A
name an agent reports cannot become an SSH option or a new destination.

The daemon and the script check in this order, and the first failure keeps the folder. A check that gives
an error or an incomplete answer has failed.

| # | Check | Can the user approve past it? |
| --- | --- | --- |
| 1 | The daemon has verified that the task is merged | Yes, for a task closed without a merge or an unclaimed folder. Never for an open task |
| 2 | No other task on this daemon that is not done reports the same machine and path, a folder above it or one inside it, whatever `shared` says | No |
| 3 | It is not marked `shared`, and is no shared cache or slot | Yes, when no lease and no open task uses it |
| 4 | The path is a direct child of a listed work folder, belongs to the account, and is neither a link nor a mount point | No |
| 5 | The name carries this computer's label and matches the task | Yes, for a name without any computer's label. Never for another computer's label |
| 6 | Every Git checkout is found and saved: no uncommitted or untracked file, no stash, and no commit that is only here | Yes, after seeing what would be lost |
| 7 | Everything else in the folder is a place the task reported, and neither it nor the folder itself is a `log` whose 14 days are not over | Yes, after seeing the list |
| 8 | Nothing is running or building in it | No |

*Check 6* searches the whole tree at any depth, including submodules and bare repositories. If any
directory cannot be read, the check fails. A commit counts as saved when it is on a remote branch, or when
it is the merged head that the daemon verified for this task or an ancestor of it.

*Check 8* must prove that no build is running. A quiet log is no proof, because one long step can write
nothing for more than 30 minutes; a log that changed in the last 30 minutes only adds a reason to refuse.

- For each machine the user states in Settings where builds can run: under this account, in containers, or
  also somewhere the script cannot look.
- Under this account, the script reads the working directory, program and arguments of every process of the
  account.
- In containers, it also asks the container runtime for every running container and its mounts, and
  refuses when one mounts the folder, a folder above it or one inside it.
- When builds can also run where the script cannot look, or a query fails, every folder there is kept
  with the reason "cannot prove that builds have stopped".

An approval covers the folder and what was shown: the commits, the changed files and the size. If the
checks then find something else, the folder is kept and the user is asked again.

**Removing.** The daemon makes a random id and records it with the place before it connects. The script
creates `.trash-<id>` beside the folder. Creating it fails if that name exists, so nothing is ever moved
into an older one. The script renames the folder into it, runs check 8 again for the old and the new path,
and deletes. If something started in between, it moves the folder back. An interrupted removal continues
only for a `.trash-<id>` that this daemon recorded; any other is an unclaimed folder. A linked worktree's
registration is removed last, by its exact path, without a broad prune.

The tool answers in about 20 seconds. A longer deletion returns `pending`, and the leader calls again
to read the result. This is the only deletion that outlives a call, and the leader started it.

**Processes.** The script also lists the account's processes that belong to the folder: those with their
working directory, program or a command argument inside it. For each it gives name, PID, age and whether
its parent is gone, and never the arguments. Such a process keeps the folder. The leader asks the member
to end it, or calls again with `stop_processes`, naming the listed PIDs. The script then ends only those
that still have the same start time and still belong to the folder, and all checks run again. Members keep
a task's temporary files in its folder (`TMPDIR`), so that test servers can be matched this way. A process
that belongs to no known folder is only listed, and needs the user's approval like an unclaimed folder.

**Simulators.** They are removed with `simctl delete <UDID>`, one UDID per call, and never by deleting their
files. The daemon first looks the UDID up in `simctl list` and refuses when:

- the task is not merged;
- it is not there, or its name does not carry this computer's label and the task;
- it is marked `shared`, or another task that is not done reports it;
- it is not shut down. The daemon does not shut it down; the leader asks the member to.

It never uses `delete all`, `delete unavailable` or `erase`, and never removes a simulator runtime. The
simulators Xcode creates, and any the user made, do not carry a task's name, so the leader can never remove
them on its own. As for folders, the user can approve past a name without any computer's label, a task
closed without a merge, and `shared`. Nobody can approve past an open task, another computer's label or a
simulator that is running. Screenshots and logs inside a
simulator go with it, so the member copies them to its `-logs` folder before handover. This
runs only on the computer running FaifoCode: no listed build machine has simulators today.

**Space freed.** Each cleanup reads the disk's free space before and after, and reports the difference as
the space freed. Other work writes to the disk meanwhile, so this is approximate. A size from `du` is
shown only as "up to".

### 4. Folders nobody claims

A folder that no task reports and whose name matches no known task is **unclaimed**. All folders from
before this decision are, and so is a simulator no task reports. A folder with another computer's label is
not unclaimed: it is shown as that computer's and can be removed only from there. The leader may list
unclaimed ones with size, age and Git state, and may ask the teams. Only the user can have one removed, by choosing it in the
app, which shows what would be lost. Section 3 says which checks this approval passes; the others still
run and can keep the folder.

### 5. Limits

Three levels per machine, checked when a member is about to make a folder and when the leader cleans
up. There is no timer. Simulators count towards the limit of the computer running FaifoCode.

| Machine | Limit for work folders | Warn below | Stop below |
| --- | --- | --- | --- |
| Mac build machine | 150 GiB | 60 GiB free | 30 GiB free |
| Linux build machine 1 | 150 GiB | 150 GiB free | 70 GiB free |
| Linux build machine 2 | 300 GiB | 150 GiB free | 70 GiB free |
| Windows build machine | 0 until it is measured: no new folder | 20 GB free | 12 GB free |
| Computer running FaifoCode | 40 GiB | 20 GB free (today's value) | 12 GB free (today's value) |

A machine without a measured limit has limit 0: members make no new folder there and use another machine or
block the task, until the user has set one. This is the Windows machine's state today.

Warn leaves room for about three full trees and stop for about one and a half. The Linux values can
drop once its trees are smaller (section 6). Linux machine 2 and the
computer running FaifoCode are over their limit today, and the Mac is close to it.

- **Warn, or over the limit:** the leader is told in its next digest and cleans up merged tasks.
- **Stop:** members make no new folder and start no full build there. They reuse a tree, use another
  machine, or block the task. Running builds go on. The leader tells the user.
- **Nothing is deleted because a disk is full.** The levels only change who is told and what may start.

The leader frees space in this order, and stops when the machine is back above warn:

1. `.trash-` folders of this daemon's own interrupted removals.
2. Build trees of merged tasks, then the rest of their checkouts, their simulators and their own caches.
3. Logs past 14 days.
4. Unclaimed folders, only after the user agrees.

The leader never removes a folder of an open task to make room. The task's owner can delete its own build
tree when it needs the space. A folder in use is refused by the checks of section 3 wherever it is in this
order.

### 6. Reuse build trees

- **Shared trees.** Each machine keeps a few named `slot-<preset>-<number>`: three on the Mac, three
  on Linux machine 2 and one on Linux machine 1. A task takes a free one, checks out its commit and
  builds what changed. Cleanup releases a slot and never deletes it.
- **One user at a time.** Taking a slot creates the folder `<slot>.lease`, which only one task can do,
  with the computer label, team and task written inside. A lease does not expire by time. It ends when
  its task gives it back or the leader cleans up that task. This prevents two builds writing one tree,
  which has already happened.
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

These always need the user's approval, for the exact folders shown. They are the "yes" rows of the table
in section 3, and approval never passes a "no" row:

- an unclaimed folder or simulator;
- uncommitted changes, or commits that are only there; the verified merged head is not one of these;
- files that no place accounts for, or logs before their 14 days are over;
- a task closed without a merge;
- a place marked `shared`, a shared cache or a slot, once no lease or open task uses it;
- ending a process that belongs to no known folder;
- adding a build machine or a work folder to the list, or changing where its builds can run.

## Failure cases

| Case | What happens |
| --- | --- |
| Machine offline | `unreachable`, nothing changed. The leader tries again at its next cleanup; the user sees it |
| Connection lost during removal | The result is unknown until the next call, which looks for the folder and the recorded `.trash-<id>` and continues |
| Build still running after its job ended | Check 8 refuses: `kept`, with the process name and PID. It is stopped only when the leader names it |
| Build silent for more than 30 minutes | Same: its process or container is found, whatever the log says |
| Build starts during the removal | The second run of check 8 finds it, and the folder is moved back |
| Test server left by a killed test | Listed with its age and missing parent; matched to the task when its files are in the task's folder |
| PID reused between listing and stopping | The start time differs, so nothing is stopped |
| Build in a container the account cannot inspect, or the process query fails | `kept`: "cannot prove that builds have stopped". The user cannot approve past it |
| Simulator still running | `kept`; the leader asks the member to shut it down |
| Simulator already deleted, or wrong UDID | `kept` with "not found", and the leader asks the member |
| Much less space freed than `du` showed | The result gives the measured difference, so the leader does not count on space that was shared |
| Two teams use one folder | Refused while the other task is open. A team on another computer is unknown to this daemon, so members use a folder of another computer only through a slot with a lease |
| Two computers have the same team and task number | The computer label differs, so check 5 refuses |
| Two tasks report one path, neither says `shared` | Same check, so the flag is not trusted alone |
| Uncommitted changes or unpushed commits | `kept`. The leader asks the member to push, or the user decides |
| Removal stops halfway | The folder is already inside `.trash-<id>`, so nobody builds in it. The next cleanup finishes it when this daemon recorded the id |
| A `.trash-` folder with that name exists | Creating it fails and nothing is moved |
| Checkout nested deep in the folder | Found, because the whole tree is searched; an unreadable directory keeps the folder |
| Logs left inside the folder | Check 7 keeps the folder until they are moved, reported or approved |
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
| 2 | List of build machines with work folders, limits and where builds can run; the computer label | – | The label is made once and survives a restart; a machine without a limit reports 0; invalid destinations and folders are refused; an unlisted name never starts SSH; free space is read; tests use a fake SSH program |
| 3 | The check-and-remove script for macOS and Linux | – | Every check in section 3 has a test on a temporary folder, including a deeply nested checkout, an unreadable directory, links, a failed process or container query, a silent build, an existing `.trash-` name, an interrupted removal, another computer's label and a reused PID |
| 4 | `team_task_cleanup` removes reported remote folders | 2, 3, T-19 | Only the leader can call it; `workplace_ids` needs one task; offline, pending and repeated calls are tested; an open task and a path another open task reports are refused; the SSH command line is the same for every request; an approval passes only the "yes" rows |
| 5 | Limits and the list of unclaimed folders for the leader | 2, 3 | Each level tells the right role once per change; nothing is deleted at any level |
| 6 | Storage section of the team page | 4, 5 | Rows, reasons and offline state are shown; each removal of an unclaimed folder asks for approval and names what is lost |
| 7 | Shared slots with leases | 3, 4 | Two tasks cannot take one slot; cleanup releases and never deletes it; a second task builds incrementally, with times recorded |
| 8 | Windows version of the script | 4, and the machine measured | The same tests pass on Windows; an open file causes a refusal, not a partial removal |
| 9 | A temporary folder for each task, on the disk of its worktree, reported as a place. Members' `TMPDIR` points to it and their instructions name it | T-19 | A member's temporary files land there on macOS and Linux; the leader's cleanup removes it with the worktree; local socket paths stay within the system's limit |
| 10 | Tests clean up after themselves: the SSH server of `tests/daemon/SshFixture.h`, the folders of the runner snapshot tests, the journals of the storage and retention tests | – | A full run leaves no new folder and no process on macOS or Linux; killing the SSH test leaves no server |
| 11 | Report and remove iOS simulators on the computer running FaifoCode. Adds the kind `simulator` to T-19's list. Needs no SSH; adds `workplace_ids` for local places if step 4 has not | T-19 | A `simulator` takes only a UDID, stored in upper case, and a UDID with another kind is refused; lists saved before this step still load. Tests use a fake `simctl`: exactly one UDID is passed, never `all` or `unavailable`; every refusal in section 3 is covered; the freed space is reported |

Steps 1, 2, 3 and 10 can start now. For the system disk of the computer running FaifoCode, steps 9
and 11 are the ones that matter. Step 11 covers the largest group. Step 9 moves scratch files to the
larger disk and gives them an owner. Files a tool writes to the system's temporary folder by a fixed path
are not moved. The old bundles there need only the user's approval.

## Consequences

- Remote folders get an owner, a visible state and one way to be removed.
- It depends on members reporting. The folder name and the unclaimed list catch what they forget.
- A leader that is paused or out of quota leaves folders in place. The levels make this visible, but
  a disk can still fill up.
- The daemon opens SSH sessions on build machines. Today only its Git commands may use SSH
  (`apps/daemon/src/runtime/TeamGit.cpp`). The user's list of machines limits where it connects.
- A journal copied to a second computer copies its label too. The user then has to renew the label on one
  of them before both use the same build machines.
- Proving that builds have stopped keeps more folders than a guess would. A machine where the script
  cannot look at every build is never cleaned by it.

## Alternatives considered

How the leader removes a remote folder:

| Option | For | Cost |
| --- | --- | --- |
| The leader writes SSH commands itself | Works today, no code | Each deletion is improvised by a model, with a different shell on Windows; checks can be skipped and nothing is recorded. Acceptable only until step 4, and only for folders the user approved |
| **A script FaifoCode runs over SSH (chosen)** | Same checks every time, tested, nothing to install or update, results recorded | One script for macOS and Linux, one for Windows; needs Python on the machine, which the Mac and both Linux machines have |
| A tool installed on each machine | Could work without SSH from the daemon and could reserve space locally | Install, signing and updates on every platform; versions drift apart. Automatic engine installation is Linux only today |
| Through the runner | Already has limits, eviction and pairing | Linux only; its workspaces are snapshots without Git data (`modules/runner/src/snapshot/WorkspaceStore.cpp` deletes every `.git`); it does not see folders made over SSH. Porting it to macOS and Windows means new isolation and process control on each |

Also rejected:

- *Delete automatically when the pull request is merged or the disk is full.* The product owner chose
  the leader. An automatic job also cannot ask a member whether a tree is still in use.
- *A marker file inside the checkout.* It makes the checkout look modified and disappears first in an
  interrupted removal. The folder name does neither.
- *Leases that expire by time.* A long build or a wrong clock would hand one tree to two tasks.
