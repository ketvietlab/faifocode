# A Git command counts from when it left the window

Status: accepted
Date: 2026-12-25

## Context

The window of a Linux machine sends `git.*` commands to FaifoEngine over SSH and stops listening after
30 seconds (60 for a new worktree). Each command says in `timeout_ms` how long the window still listens.
The daemon counts that from when the command reached the machine.

When the connection stands still just after the user commits, the window reports that Git did not answer.
Once the connection moves again, the daemon receives a command that looks new, and commits. The daemon
could not tell, because nothing in the command says how long it was on its way.

## Decision

The daemon tells the window its own clock, and the window says when a command left by that clock. The hello
feature is `git.sent_clock/1`:

- Every answer to the machine's owner carries `clock_ms` beside `correlation_id`: the milliseconds since
  this daemon started. An answer that fills its frame to the limit goes without it.
- `daemon.clock` does nothing and is answered with `ok`, so its answer brings the clock.
- A `git.*` payload carries `sent_clock_ms`: the daemon's clock, as estimated by the window, when the
  command was sent. `timeout_ms` stays.

The daemon takes `clock now - sent_clock_ms` as the command's age, unless the command has been on the
machine for longer. All deadlines follow from that as before, and a command that is too old is answered
with `git_expired` without running. `sent_clock_ms` can be below zero, for a time before the daemon
started. A value that is not a finite number, or that lies in the future, is ignored.

Only the socket of the machine's owner has this. Agent connections and Control v2 have neither the fields
nor the request.

### The estimate is never ahead

A window sends a request at `S`, gets the answer at `R`, both by its own clock, and finds `D` in it. The
daemon read `D` in between, so its clock is ahead of the window's by at least `D - R` and at most `D - S`.

The window keeps the largest `D - R`. It can only be too low, and then a command looks older than it is:
it may be refused early, but it does not run late. A slow or queued answer gives a low value and changes
nothing.

- **Drift.** Two clocks may run apart by one part in a thousand. The window takes that off for the time
  since its best answer.
- **A clock that stood still.** An answer whose `D - S` is below the estimate shows that the daemon's clock
  stood still. The window then drops the estimate and takes that answer's `D - R`, however slow the answer
  was: the daemon may have read its clock only at the end.
- **An old estimate.** Once a second has been taken off, after about 17 minutes without a better answer,
  the window sends `daemon.clock` before its next `git.*` command. Git commands wait for the answer in
  their order; other requests do not. A command whose time runs out meanwhile has not left the window.
  When the daemon answers with an error, the window sends with the estimate it has.
- **A new connection** starts without an estimate. The answer to `daemon.hello` gives the first one, before
  any command is sent.

### Sleep while a command waits

A command can wait up to 15 seconds in the daemon for its turn or for its checkout to be found. The timers
for that stand still on Linux while the machine sleeps, so the queue also keeps both deadlines on the clock
below. It checks them before it looks for the checkout, once the checkout is found, and before the command
starts, and it takes the time asleep off what is left for the answer.

### The clocks

Both sides need a clock that nobody sets and that also counts sleep. Otherwise a machine that slept would
take an old command for a new one.

| System | Clock | Why |
|---|---|---|
| Linux | `CLOCK_BOOTTIME` | `CLOCK_MONOTONIC`, which `std::chrono::steady_clock` uses, stands still during sleep |
| macOS | `CLOCK_MONOTONIC_RAW` | Counts sleep; `CLOCK_UPTIME_RAW` does not |
| Windows | `GetTickCount64` | Counts sleep. Its steps of 10 to 16 ms do not matter beside the second kept for the answer |

## Alternatives

- **Comparing `sent_at` with the daemon's time of day.** The two computers' times can differ by minutes,
  and either can be set while a command is on its way. A wrong time would refuse every command, or let a
  late one run.
- **Sending a refused command again.** The window could repeat a command that was refused only because the
  estimate was low. It would have to prove that repeating a change is safe and keeps the order, and it
  would not help a command that a low estimate stopped early (`git_timeout`) or left without time to wait
  (`git_busy`). Asking for the clock first avoids all three.
- **A request that takes a command back.** It would wait behind the command on the same connection.

## Consequences

- With a current window and daemon, a command that was on its way until the window gave up does not run. One
  held up for a moment still runs.
- If either side is older, Git works as before, and a late command can still run.
- When a virtual machine is paused and its clock with it, a command on its way at that moment can still run
  late. The daemon cannot notice; the window corrects its estimate with the next answer.
- A command that has started is not stopped for time the machine then sleeps. Halfway through, stopping it
  could leave Git's index lock behind.
- When the only answer so far took very long to arrive, a command can be refused although the window still
  listens. The refusal brings a better estimate, so trying again works.
- `fs.*` requests have the same weakness and do not use this yet. The clock and the estimate are not
  specific to Git, so they can.
