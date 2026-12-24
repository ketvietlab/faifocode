# The team leader cleans up folders on build machines

Status: accepted
Date: 2026-12-24

## Context

Agents sign in to build machines over SSH, make checkouts and build trees there, and leave them, so
the disks fill up. A read-only survey on 2026-12-24 found 139 GiB of work folders on the Mac build
machine and 128 and 463 GiB on two Linux ones. On each, part of it belonged to work that was already
merged. Three findings matter for cleaning up:

- **A name or a commit does not identify the owner.** Task numbers repeat across teams, and one commit
  belongs to many pull requests once it is merged.
- **Checkouts are often nested.** Several sit one level down, beside scripts and logs, so a check of
  the top folder alone would miss their changes.
- **A quiet log does not prove that a build has ended.** One long step can write nothing for more than
  30 minutes.

An earlier version of this record proposed that FaifoCode check and remove these folders over SSH.

## Decision

On 2026-12-24 the product owner decided: **the team leader cleans up folders on remote machines, not
FaifoCode.** After a task is merged, the leader signs in over SSH and removes them itself. FaifoCode has
no feature that deletes on a remote machine.

T-19 provides what this needs and describes it in
[ADR 0140](0140-team-worktree-lives-until-merge.md):

- Members report the places they used with `team_task_places` and confirm the list at handoff.
- `team_task_cleanup` removes places only on the computer running the daemon. It lists those on other
  machines with a reason and does not connect to them.
- The leader records what it did on another machine with `team_task_places` `cleaned`: `removed`, `kept`
  or `unreachable`, with a reason unless it was removed.

### Before the leader removes a remote folder

All of these must hold. If one fails or cannot be answered, the folder stays and is recorded as `kept`.

1. **Right place.** The task is merged. The machine and the absolute path are exactly those a member
   reported: no wildcard, no folder above it.
2. **No other task uses it.** No open task reported the folder, one inside it or one around it.
3. **Not shared.** It is not marked `shared` and holds no shared place, such as a common cache.
4. **Git work is saved.** Every checkout in it, at any depth, has no uncommitted or untracked file, no
   stash, and no commit that is neither on a remote branch nor in the merged head. Otherwise the leader
   asks the member to push.
5. **Logs are old enough.** A place of kind `log` stays until 14 days after the merge, and so does a
   folder that holds one.
6. **Nothing runs in it.** No process or container uses it. Look at the processes, not at the age of a
   log, and look again just before removing.

**Ask the user first** about a folder that belongs to another team or whose owner is unclear, including
one that nobody reported. The leader does not remove it without the user's answer for that exact folder.

## Possible later work, not approved

These two steps of the earlier proposal delete nothing remotely. The product owner has not chosen to do
them, and neither may start without approval.

| Step | Change | Why |
| --- | --- | --- |
| 1 | Keep debug information out of the Linux test programs in the development presets, with split DWARF | In one 43 GiB tree, 248 test programs take 36.5 GiB. In the program examined, 214 of 248 MiB is debug information. No tree has been built this way yet, so the saving is an estimate |
| 9 | Tests clean up after themselves: the SSH server of `tests/daemon/SshFixture.h`, the folders of the runner snapshot tests, the journals of the storage and retention tests | One Linux machine had 1,870 leftover test folders and the Mac over 2,600. The Mac also had 13 SSH servers without a parent process |

## Consequences

- FaifoCode opens no SSH session to clean up and needs no list of build machines.
- The leader makes the remote checks itself; no code enforces them. The list above and the record on the
  task take that place.
- It depends on members reporting. A folder nobody reported stays until the user decides.
- While a leader is paused or out of quota, folders stay. FaifoCode does not watch the disks of build
  machines, so one can fill up without a warning.

## Alternatives considered

The product owner's decision rules out the first two. The others existed only to support them, or need
FaifoCode to manage the build machines.

- *A script the daemon runs over SSH, with `team_task_cleanup` removing remote folders*: the same checks
  every time, but FaifoCode would delete on machines it does not manage.
- *A cleanup tool installed on each machine, or the runner*: also FaifoCode deleting remotely, with
  installation and updates on top. The runner is Linux only and does not see folders made over SSH.
- *Disk limits watched by the daemon, and a view of each machine on the team page*: both need the daemon
  to connect to every build machine.
- *Shared build trees lent by the daemon*: they need leases that the daemon grants and takes back on a
  remote machine.
- *A Windows version of the script*: there is no script to port.
- *Delete automatically after the merge or when a disk is full*: nobody would ask a member whether the
  folder is still in use.
