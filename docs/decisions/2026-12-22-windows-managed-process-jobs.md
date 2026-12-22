# Managed process jobs on Windows

Status: proposed
Date: 2026-12-22

## Context

[ADR 0127](0127-daemon-background-tasks.md) gives FaifoEngine ownership of background jobs.
`process` jobs run on macOS and Linux only; Windows refuses them with
`containment_unavailable`. FaifoEngine on Windows already places itself in a kill-on-close job
object so that provider processes never outlive it
([ProcessTree](../../apps/daemon/src/platform/ProcessTree.cpp)). A job supervisor has the
opposite requirement: it must survive an Engine restart.

## Decision

### One executor, four platform parts

`NativeJobClient`, `NativeJobSupervisor`, their recovery, the receipt, the output spool, the
control protocol and the runtime transitions stay shared. Windows supplies only process
identity, the control address and private directory, the launch gate, and tree tracking and
termination. POSIX behaviour does not change.

### Holding the whole tree

The supervisor first joins its own kill-on-close job. Each workload gets a second kill-on-close
job nested inside it. Neither permits breakaway.

The workload is created suspended and assigned to its job before it runs any instruction. The
supervisor's own job covers a supervisor death between creation and assignment. Only the
supervisor holds the job handles; they are not inheritable. When the supervisor exits or is
killed, Windows closes them and ends every member.

Stop and timeout call `TerminateJobObject` at once: Windows has no equivalent of `SIGTERM` for
a tree. When the root command exits, remaining members are terminated and the root's exit code
is kept, as on Linux, so that helpers such as compiler servers do not hold a finished build open.

### Launch order

The Engine commits the job directory and lease, starts the supervisor, commits the handshake,
and only then sends the execution spec. The supervisor persists the root identity before it
calls `ResumeThread`. Any earlier failure ends the suspended process without running it. A
reconnect never sends `start` again.

### Surviving an Engine restart

The Engine's job adds `JOB_OBJECT_LIMIT_BREAKAWAY_OK`. The supervisor is created with
`CREATE_BREAKAWAY_FROM_JOB` and no inherited handles. Provider processes stay in their private
jobs, which do not permit breakaway, and
[Windows does not let a process leave a job chain when its immediate job forbids it](https://learn.microsoft.com/en-us/windows/win32/procthread/nested-jobs),
so provider helpers cannot use this. Admission refuses with `containment_unavailable` when the
Engine's immediate job forbids breakaway.

The lease is 15 seconds, as on macOS. A restarted Engine reconnects to the live supervisor;
a supervisor whose lease lapses ends its job as `interrupted`.

### Identity

A process is identified by PID plus creation time. A handle is opened first and its creation
time compared with the record; only that handle is used to terminate or to test for exit, so a
reused PID is never signalled.

### Cleanup evidence

Records keep `containment_mode=native_best_effort`. An empty workload job
(`ActiveProcesses == 0`) is reported as `cleanup_status=verified` with
`cleanup_verification=job_object_empty`. It never sets `fullScopeVerified`: see the limits.
When the supervisor is lost, recovery verifies only after the supervisor, the root and every
recorded identity are gone.

### Access

- The control channel is `\\.\pipe\faifocode-job-<hash of directory and lease>` with an access
  list naming the current user only.
- Before sending the lease, the client requires the pipe's server process to be the recorded
  supervisor and to run as the current user.
- The job directory gets a protected, owner-only access list, so output and receipts do not
  depend on the state directory's location.
- The supervisor's command line carries the directory, task id and lease, as on the other
  platforms. The execution spec and environment travel over the pipe only.

### Commands

- `argv`: the program is resolved against the job's `cwd` and `PATH`, never the executor's own
  directory. `.cmd`, `.bat` and `.ps1` targets use the existing script launch policy, which
  rejects arguments that cannot be passed safely.
- `explicit_shell_command`: `%SystemRoot%\System32\cmd.exe /d /s /c`, with the console set to
  UTF-8.

## Consequences

Windows offers `process` jobs with kernel-enforced tree cleanup. The Engine's job now lets a
direct child that asks to break away do so.

Limits:

- A process created on the job's behalf by another process is outside the job: services, WMI,
  Task Scheduler, out-of-process COM servers, or a deliberate reparent to another process of
  the same user. This is not a sandbox.
- Logoff, shutdown, the end of an outer job the Engine was started in (such as an SSH session),
  a tree kill of the Engine by parent PID, or a package update that closes the application ends
  the job as `interrupted`.
- A long-running server must be the job's root command; `start` from a shell does not keep it.
- A running supervisor keeps the executor and its libraries open, which an in-place upgrade
  has to account for.
- The same user and administrators can inspect and end jobs.

## Alternatives considered

- A separate Windows runtime: duplicates the durability and recovery rules that carry the risk.
- Starting the supervisor through WMI or Task Scheduler to leave the Engine's job: loses the
  environment and the parent's knowledge of what was started.
- A Windows service: needs administrator installation.
- Removing the Engine's job, or `SILENT_BREAKAWAY_OK`: gives up the cleanup of provider
  processes.
