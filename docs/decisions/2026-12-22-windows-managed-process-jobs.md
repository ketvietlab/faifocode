# Managed process jobs on Windows

Status: accepted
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

The workload inherits its standard input, output and error handles and nothing else
(`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`), so no job, pipe, receipt or output handle reaches it. If
the list cannot be set, the workload is not resumed.

Stop and timeout call `TerminateJobObject` at once: Windows has no equivalent of `SIGTERM` for
a tree. When the root command exits, remaining members are terminated and the root's exit code
is kept, as on Linux, so that helpers such as compiler servers do not hold a finished build open.

### Launch order

The Engine commits the job directory and lease, starts the supervisor, commits the handshake,
and only then sends the execution spec. The supervisor persists the root identity before it
calls `ResumeThread`. Any earlier failure ends the suspended process without running it. A
reconnect never sends `start` again. A thread ID is reused once its thread ended, so the
supervisor holds the workload's process handle while resuming and resumes only a thread whose
open handle reports that process as its owner.

A program that cannot be found, or a script whose arguments cannot be passed, is a failed spawn:
the job ends as `failed` with `spawn_failed` and no workload (ADR 0127 §4). macOS ends a missing
executable the same way. Linux does not: its isolated helper execs inside the namespace, so the job
ends as `failed` with exit code 127 and no `spawn_failed`. That mode is unchanged here.

### Surviving an Engine restart

The Engine's job permits no breakaway, except for the one `CreateProcess` call that starts a
supervisor: under a lock, `JOB_OBJECT_LIMIT_BREAKAWAY_OK` is set, the supervisor is created with
`CREATE_BREAKAWAY_FROM_JOB` and no inherited handles, and the flag is withdrawn on every path out.
If the flag cannot be set, the launch fails. If it cannot be withdrawn, that is an error: the new
supervisor is ended and later launches are refused until the job forbids breakaway again. An
Engine that is not in a job of its own starts the supervisor without the flag. The Engine calls
`CreateProcess` itself rather than `QProcess::startDetached`, which returns only a PID: the
handle it keeps is the one it ends the supervisor with, so a reused PID is never terminated.

The flag cannot stay set. Not every direct child of the Engine has a private job (the Antigravity
adapter, the model catalogs, the version probe, the provider updater, Git and the pull request
streams run in the Engine's job), and a provider's private job is assigned only once the process
has started. A private job forbids breakaway, and
[Windows does not let a process leave a job chain when its immediate job forbids it](https://learn.microsoft.com/en-us/windows/win32/procthread/nested-jobs).

The lease is 15 seconds, as on macOS, measured with a clock that leaves out the time the machine
slept (`QueryUnbiasedInterruptTime`), so that a supervisor does not end its job on waking before
the Engine could renew the lease. A restarted Engine reconnects to the live supervisor; a
supervisor whose lease lapses ends its job as `interrupted`.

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

- `argv`: a program written as a path is resolved against the job's `cwd`; a bare name is
  searched on the job's `PATH` only, never in the working directory or the executor's own.
  `.cmd`, `.bat` and `.ps1` targets use the existing script launch policy, which rejects
  arguments that cannot be passed safely.
- `explicit_shell_command`: `%SystemRoot%\System32\cmd.exe /d /s /c`, in a UTF-8 console. The
  executor starts itself as the root of the job, sets its console's code page and then starts
  `cmd.exe` with the command verbatim: `cmd.exe` keeps the code page it started with for its own
  output, so `chcp` on the same line comes too late. `cmd.exe` takes one line, so a command with a
  line break is refused. The tool description agents read says so.

## Consequences

Windows offers `process` jobs with kernel-enforced tree cleanup.

Limits:

- While a supervisor is being created, for the length of that one call, another process already in
  the Engine's job and outside a private job could start a child that breaks away.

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
