# A team's leader reads updates that can wait in one turn

Status: accepted. Amends decision 1 of
[The leader is woken at once](2026-12-09-leader-woken-at-once-reviewer-context-per-pr.md).

## Problem

The leader has the largest context of a team, and every turn reads it again. Routine progress
was gathered for three seconds only, and a member's message started a turn by itself. In a team
of several developers most of the leader's turns then handled one small piece of news, such as
an idle developer, a clean review or a note that needs no answer, and those turns were the
largest part of the team's cost. Minutes later the next piece started another one.

## Decisions

1. **Three classes of updates.**
   - *Now*: everything the user does, questions and requests that expect a reply, urgent
     messages, blocked tasks, findings, stalls, and every kind the code does not list. They
     start the idle leader's turn at once, as before.
   - *Routine*: an idle developer, a task that entered review or is ready to merge, and a
     member's message that expects no reply. Replies to what the leader asked have a hold of
     their own.
   - *Information only*: what the leader has nothing to do about yet.
2. **The user sets how long each may wait.** Settings → Teams has **Leader updates**: routine
   updates (off, or 1 to 15 minutes; 2 by default), replies (off, 30 seconds or 1 to 15 minutes;
   30 seconds by default), and whether information-only updates go with the next update
   (on by default; alone they are sent after ten minutes). A change applies at once to every
   team, also to those that already run, except a team with values of its own (**Leader
   updates…** in its settings menu). Everything off is the behaviour before this decision.
3. **The hold counts from the first update**, not the last, so a stream of news never postpones
   the turn. Whatever is due first takes everything held along: an update of class *now*, a
   message from the user, or any other turn of the leader.
4. **Only an idle leader waits.** A leader at work reads what is held when its turn ends, unless
   it may wait longer. A paused team holds as before.
5. **The wait is visible.** The team's JSON has `leader_waiting` (`count`, `due_at`) while an idle
   leader's turn is held. The leader's chat says how many updates it gathers and when it reads
   them, its row on the team page and in the sidebar says it gathers, and a folded team shows
   the same clock. The sender of a held message is told that the leader reads it shortly.
   A leader that looked stuck would only make the user write to it, which starts the turn the
   hold was to save.

## Consequences

- A developer with no task, or a finished review, can wait up to the hold before the leader acts.
  That is the price of fewer turns, and the user's to choose.
- The stall watchdog is unchanged: held updates do not count as a stall.
- Values and times are kept by the engine, so they also hold when the app is closed. After a
  restart the hold still counts from when the update was written; that of an idle developer
  starts again.
- The desktop shows the settings only when the engine sends `leader_updates`. Paired devices
  receive neither the settings nor `leader_waiting`.
