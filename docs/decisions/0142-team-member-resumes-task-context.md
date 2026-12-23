# 0142: A team member resumes its context when it returns to a task

Status: accepted. Amends [ADR 0114 §11](0114-agent-teams.md) (context reset, T-1). Amended
2026-12-09 for reviewers: [one context per pull request](2026-12-09-leader-woken-at-once-reviewer-context-per-pr.md).

## Problem

ADR 0114 §11 gives a developer or reviewer a fresh native thread whenever a turn the team
starts is about another task than its context's (`task_changed`). The member's context
remembered one task only. A reviewer rarely reviews one task's rounds back to back: while the
developer fixes round 1 of T-7, the reviewer reviews T-24. Each return to T-7 counted as a new
task, so every round began from a briefing. The reviewer did not remember its own findings,
reread the whole branch, and paid for it again.

The installed daemon's journal shows how often this happens. It holds 518 `task_changed`
resets. In 145 of them the member was returning to a task it had already worked on in the
same conversation. One reviewer's resets read `T-6 → T-7 → T-24 → T-7 → T-36 → T-7`.

## Decision

1. A member's context mark keeps, per task, the native contexts it left for another task
   (`ContextMark.parked`: provider, thread, the turns it ran, when its last turn ended and
   its last known context size). A `task_changed` reset parks the context it leaves. Parked
   contexts are kept in the team document, so they survive a restart.
2. A turn for a task whose context is parked resumes that thread instead of starting a fresh
   one. This happens only while none of the reset rules would have ended the context:
   - the same provider;
   - fewer turns of its own than `context_reset_turns`;
   - below `context_reset_tokens` (any size when that is 0, Native);
   - not a cold cache (`context_reset_idle_minutes` with at least 50,000 tokens).

   The daemon journals `session.context_resumed` (`reason: task_returned`, `task_id`,
   `provider`), and the first prompt begins with a short note: the task as it is now, its
   last review and the changes since, and the last history entries. A resumed context keeps
   counting its own turns toward the threshold.
3. When the parked context is past those rules, the return starts fresh as before. The parked
   context is dropped either way once its task becomes current again.
4. A member keeps at most four parked contexts, those of tasks that are not done. The one
   left longest ago is dropped first. The left thread stays listed in the conversation's
   provider threads, so deleting the conversation still deletes it.
5. The briefing of a fresh context, and the resume note, now name the task's last review:
   - its round, reviewer and commit;
   - up to six findings with their status;
   - the command for what changed since: `git diff <reviewed commit>..HEAD` in the task
     worktree.

   A later round therefore starts from the changes even when the context could not be
   resumed.
6. The leader is unchanged: it is never reset and keeps no mark.
7. A thread the team did not start is adopted with the contexts already parked; adopting it
   never drops them. Examples are the fresh context a provider handoff begins, or a thread
   the provider began on its own. The handoff's context takes the task of the next team turn,
   which continues it. Cursor and Copilot, which take
   their working directory only when a thread begins, park and resume per task worktree
   in the same way (ADR 0114, provider switch).

## Consequences

- A reviewer's second and third rounds of a task continue the context in which it wrote its
  findings, as long as the rounds are less than the team's idle setting apart (60 minutes by
  default).
- Clients that do not know `session.context_resumed` show nothing for it. The desktop shows
  "Resumed the context of T-n". Its notice for a reset now also names the `context_size` and
  `cache_cold` reasons, which it used to show as a reached turn threshold.
- `LocalJournal::threadActivity` treats `session.context_resumed` as a thread boundary, like
  a reset. After a restart, the resumed thread's activity is unknown until its next turn, and
  an unknown activity is never judged cold.
