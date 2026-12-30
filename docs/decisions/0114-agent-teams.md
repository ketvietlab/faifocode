# ADR 0114: Agent teams — a leader, developers and a reviewer on one goal

Review lifecycle amendment: [ADR 0132](0132-bounded-review-arbitration.md) supersedes
free-form manual acceptance, automatic retry after source-integrity failure and
execution beyond two content rounds. Historical settings remain readable; further
review requires explicit leader arbitration. [The 2026-12-08 decision on automatic
passes](2026-12-08-max-review-passes-run-automatically.md) runs every pass up to Max review
passes automatically. The original decisions below describe
the earlier contract where the amendment does not say otherwise.
[The 2026-11-30 decision](2026-11-30-owner-review-pass-limit.md) makes Max review passes
the owner's limit: the leader grants a further pass only below it, the user allows one
beyond it, and the last allowed pass keeps minor findings on the task.

Status: accepted (Jay, 2026-11-10 for the rules marked *decided*; the open points
below were fixed in this ADR with the recommendation of epic #450). Implements
ketvietlab/faifocode#450; this record is #454.

See also: ADR 0027 (agent messaging), ADR 0067 (Reviewer agent), ADR 0030
(integration branch), ADR 0107 (conversation tags), ADR 0111 (worktrees belong to
conversations). Design reference: the `teams` screen of `mockups/qt` (#451).

## Context

Conversations already coordinate through agent messaging (ADR 0027). Messaging gives
them a way to talk and nothing else: no task has an owner, nobody has a role, there is
no shared view of the work, and the user is asked the same question in several
transcripts. A **team** adds those four things — roles, tasks, one place for decisions
and a digest instead of status messages — and leaves messaging as it is.

## Decision

### 1. The model (decided)

- A **team** belongs to one repository and has a name, a goal, an integration branch,
  a merge setting (`mergePolicy`), `leaderWritesRequirements`, a `paused` switch,
  members, tasks, decisions and updates. The daemon stores it.
- Exactly **one leader**, **one to ten developers** and **up to three reviewers**
  (T-23; five and two until [2026-12-16](2026-12-16-larger-teams.md)). With no reviewer
  the leader reviews ([2026-12-14](2026-12-14-leader-reviews-without-reviewer.md)).
  A conversation is on at most one team. Members belong to the team's repository.
  The repository is the main worktree git names for a path. The daemon asks git for it
  only where a repository is named or a conversation is to join a team (`team.list`,
  `team.create`, `team.member.add`), off its event loop before the command runs, and
  keeps git's answer. A path it was not asked about beforehand is still asked on the event
  loop, the first time.
  In a Git repository with a named integration branch, the leader's conversation works
  on its own copy of that branch: `team/<id>/leader`, tracking `origin/<integration>`
  (or the local integration branch without an origin), in a linked worktree
  `<repository>-team-<id>-leader` beside the repository. Git allows a branch in one
  worktree only, so sharing the integration branch made the leader wait whenever the
  user's own conversations ran a turn or kept uncommitted work in its checkout. The
  daemon creates or reuses that worktree at team creation and before each leader turn,
  including turns started by the team, and fast-forwards the leader's branch to the
  fetched integration branch; a leader branch with no commits of its own follows it with
  `reset --keep`. Uncommitted and untracked files in the leader's checkout move along
  unless the update would overwrite them; then, or when the branch has commits of its
  own, the checkout stays where it is and the leader's turn still runs there. The
  journal records `conversation.checkout_blocked` with `turn_runs`, `needs_attention`,
  the leader's branch, the integration branch and the colliding files, and the turn
  input tells the leader why and to keep notes in the team plan.
  Git preparation runs off the daemon's event loop. The primary
  checkout and any checkout of the integration branch keep their branch and local work.
  A repository or integration branch change reselects the checkout when the leader is
  idle, or before its next turn if one is active. Local changes, unpublished commits
  relative to existing remote refs, and unreferenced detached commits protect the
  linked checkout the leader would leave. A local branch can keep its commits in a
  repository without remote refs. The conversation journal shows the refusal with
  folder names. Absolute paths are available only in local checkout error replies.
  A user turn from Desktop or remote control waits for its checkout, not for the
  remote. When the checkout is already the one the team asks for, the daemon only
  fast-forwards it to the integration ref fetched last, on a pool that other teams'
  Git work does not use, and starts the turn. A fetch then runs behind the turn, after
  one that is already running. It moves refs only: a checkout where a turn or a managed job
  works keeps its files, and gets the new integration before a later turn. The move and the
  start of a turn or job in that checkout exclude each other: work that starts first, even while
  the remote answers, keeps the move out, and work that comes while Git writes the files is
  accepted and starts once they are written. A job never holds the
  leader's turn back: that turn runs beside it on the same commits and is told so. The turn input
  names the age of the last fetch, however recent: one from before the user's message may
  miss the merge that message is about. After a
  failed fetch, or when another Git command holds the repository for more than 100 ms, the
  turn runs on the checkout as it is, and its input says why. With no turn waiting, the
  checkout does not give up on a busy repository: the daemon tries again, from 100 ms up to
  a second apart, holding no thread between the tries, and a turn that arrives makes the
  next try at once. Updates no turn waits for run on their own threads: a turn runs its
  update on threads idle leaders never hold, taking over one still queued behind them.
  What passes by itself (a busy repository, a turn or job in the checkout, a failed fetch)
  is not the conversation's business: it is journaled only when it refuses a turn, and a
  failed fetch also once when a turn runs on the older commits, until a fetch works again,
  which the journal records as `conversation.checkout_ready`, or as
  `conversation.checkout_fetched` when another notice is shown and stays. Another notice in
  between does not make the failure new. The notice shown is read back
  from the journal, so a daemon restart does not repeat it; a refused turn and one that runs
  are told apart even when the reason reads the same. That read looks only at the newest
  2,000 cursors of each event table, since nothing indexes the event type and the first
  read runs on the daemon's main thread: after a restart, a notice older than that is taken
  as gone and may be journaled once more.
  Desktop leaves out the rows earlier versions journaled for those reasons while the turn
  still ran; the journal keeps them. A missing or different checkout, and an integration
  branch the leader's branch does not follow yet, still wait for the fetch and the whole
  preparation on the team Git worker, and a failure there still refuses the turn. Turns
  started by the team wait for a recent fetch as before, without holding a user turn back.
  A turn whose checkout changed after Git prepared it waits for another preparation, at most
  twice. It is then refused with `team_checkout_blocked`, never answered
  `team_checkout_preparing` after it has waited.
  The daemon's own Git commands that write refs, branches, configuration, worktrees or a
  checkout, the removal of finished worktrees among them, take one lock per repository, so the
  pools never write one repository at the same time.
  *Rejected*: a shorter fetch limit, since every turn would still pay for the remote, and
  moving a running leader's checkout when the fetch ends, since its files would change
  under it.
  The broker keeps its messages queued while the checkout is blocked, retrying
  after 2 seconds and doubling the delay up to 60 seconds without charging the
  team's turn budget. A checkout-ready event wakes delivery immediately.
  The daemon advertises the lock to Desktop. The read-only Repository & worktree
  control displays the actual checkout and explains the required branch in its
  tooltip. Other conversations can still choose their worktrees. The daemon marks
  linked checkouts it creates and can remove one after selecting a different checkout
  if no conversation uses it and Git permits removal without force.
  On creation, before leader turns the team starts (including merge wakes), behind a user's
  turn, before an assignment or handover makes a task's worktree, and every minute, the daemon
  fetches the named integration branch from `origin`. It creates a missing local
  branch from that ref or fast-forwards a clean checkout of it; that local sync is best
  effort and never holds up the leader or an assignment. In the leader's own checkout,
  uncommitted changes, unfinished Git operations and unpublished or diverging commits pause
  synchronization and surface a reason; an active checkout that needs to move waits without
  one.
  Task worktrees start from `origin/<integration>`; only a failed fetch stops an
  assignment. That refusal goes to whoever assigned and marks nothing on the leader's
  checkout. Without an origin the existing local checkout rules apply. Assignment checks the task's own repository and
  integration branch when it has them. Existing task branches keep their commits, and a
  task that already has its branch is assigned or handed over without asking git.
  Review patches and Changed files use the merge base between the reviewed commit
  and the latest fetched `origin/<integration>`, including while the local branch
  needs attention. When no remote-tracking ref is available the review uses the local
  integration ref, or the recorded task base if no integration branch was configured.
  *Rejected*: more than one leader, since two leaders split the plan, and more than two
  reviewers. A second reviewer was rejected here at first, because "it only hides a
  queue that a second team removes". The user reversed that on 2026-11-12: a second
  reviewer shortens the queue of one team. Each task is still reviewed by one reviewer,
  never by two (§2). New team offers one or two reviewers. In the team's settings
  (`team.member.add` with `role: "reviewer"`, `team.member.remove`) a second one is added,
  and either one is removed while the other stays. A third reviewer is refused with
  `role_taken`. [The 2026-12-16 decision](2026-12-16-larger-teams.md) raises this to
  three reviewers; a fourth is refused. Removing the last one was refused with `last_reviewer` until
  [the 2026-12-14 decision](2026-12-14-leader-reviews-without-reviewer.md), which lets the
  leader review instead. A paired phone's New team
  keeps one reviewer. On the desktop, the Team page's queue banner offers "Add a second
  reviewer" while a team with three or more developers has one, and each reviewer's row
  shows its own review and how many tasks wait for it (`reviews`).
- The **leader** is the only member that reports to the user. It breaks the goal into
  tasks, writes their acceptance criteria (unless `leaderWritesRequirements` is off),
  assigns them, changes lanes and orders the merges. It neither writes code nor
  reviews.
- A **developer** has a lane: a name for its part of the work (§4).
- A **reviewer** reviews each task against its criteria. It owns no task, so it never
  reviews its own work, and it never merges.
- **No new authority**: nothing a member sends approves a permission request, answers a
  decision or merges a protected branch. ADR 0027 is unchanged; members may address
  `leader` and `reviewer` by role as well as by number. With several reviewers,
  `reviewer` names the one that reviews the sender's tasks. When that is not one
  reviewer, the send is refused with `ambiguous_role`, which names every number. The
  team's description (`team_get`'s `you.reviewers`) lists them all.

### 2. The reviewer reuses ADR 0067 and reviews per task (decided)

One engine, a second trigger. A task entering `in_review` sends the team's reviewer a
`review` message with the task's criteria and the diff of the task's branch against the
integration branch it was cut from. The verdict line of ADR 0067 decides: `no findings`
makes the task `ready`; `findings` returns it to its owner with round + 1. Past
`max_rounds` the task is `blocked` and the leader's digest says why (see *Review rounds
and where a team reviews* below).

The developer records verification in the handoff note: the tested commit, commands
or CI runs, results, and any skipped checks with reasons. The reviewer reads the note
and checks that its evidence applies to the reviewed head and covers the criteria.
They reuse applicable results and run targeted checks only to fill an evidence gap
or investigate a concrete review concern. They report why they ran them and the results.

A reply without the line has **no verdict** (T-19): it does not count a round and goes
to no one but the reviewer, which is asked once more as the same round. A second reply
without a verdict blocks the task with one actionable update for the leader. The
history records each such reply as a `verdict` entry with `no_verdict`. The leader
corrects the record with two tools, refused with `role_forbidden` for any other role:
`team_review_void` (task and reason) voids the last counted round of a task that is
`ready`, `in_progress` or blocked by its review, and returns it to `in_review` with the
round back by one and its open merge decisions withdrawn; `team_review_decide` (task,
evidence such as a pull request review's URL, and reason) makes a task in review, or
blocked by its review, `ready` and drops a queued or running review of it. Both leave
history (`verdict_voided`, `review_accepted`) and need no new commit.

A verdict whose findings carry no readable `faifocode-findings-v1` block is kept, and the
same reviewer is asked once, in the same round, for the block alone
([ADR 0132](0132-bounded-review-arbitration.md), *Asking once for the severities*). Without
a usable answer every finding blocks, and the verdict's line says so.

A busy reviewer **queues** requests first in, first out, instead of skipping them.
**Sharing requests (T-23).** Each reviewer has its own review in flight and its own
queue, so several reviewers review several tasks at the same time. A task entering
`in_review` goes to exactly one of them:
1. the reviewer of its last round, while that reviewer is on the team;
2. otherwise an idle one;
3. otherwise the one with the shortest queue (the first to join on a tie).

A reviewer with no review in flight or queue takes the oldest eligible queued
task from the busiest other reviewer that has one. This applies when an empty slot opens, including
when a reviewer joins, and when the daemon reloads a team. The other reviewer
keeps its review in flight or its next task, and a later round or retry stays
with the reviewer that already reviewed the task.

When a reviewer leaves (removed or deleted), the others take its queue. The review
it had not finished goes first, as the same round: it is not counted again. A team
without a reviewer keeps its tasks waiting, and the next reviewer takes them. The
team's document stores this as `reviews` (`reviewer`, `reviewing`, `reviewing_message`,
`queue`) and `review_waiting`. It still writes `reviewing`, `reviewing_message` and
`review_queue` for a reader from before: the first review in flight and every waiting
task. The daemon reads the diff off its event loop before the review
starts and stores nothing until it has it: the task stays queued meanwhile, a restart asks
again, and a diff that is no longer for the next task or the team's integration branch is
read again. The reviewer is a Claude conversation, the provider that enforces the review
guard, or (faifocode#295) a Codex or Cursor conversation with Full access: a new Codex or
Cursor reviewer takes the team's `execution_policy` only when it is `full`, and is refused
with `reviewer_unsupported` ("Codex can review only with Full access.", "Cursor can review
only with Full access.") otherwise. A Codex or Cursor review round runs with that Full access, and the daemon compares the task's worktree HEAD,
symbolic ref, porcelain status, `head_commit` and remote branch head before and after it
(ADR 0067, "Codex reviews with Full access", including its residual risk). A change voids
the round: it is not counted, the task stays In review, its history gets a
`review_tampered` entry with each field before and after, the leader gets an actionable
`review_tampered` update, the owner's conversation a notice, and nothing is reverted. Like
a reply without a verdict, the reviewer is asked again once; a second change blocks the
task for the leader (`review_block` `review_tampered`, back to In review when answered),
and `team_review_decide` does not accept it. A Claude team review round runs under the guard's
**verify** profile (ADR 0067): the reviewer may build, run tests and use the browser
without a prompt and write only in its own scratch directory; it cannot change a
tracked file, commit, push, merge, approve or close a pull request, delete a branch or
worktree, or change its own permissions. No permission prompt is forwarded from a
review turn. The reviewer's other turns (its clean-up, the leader's messages) keep its
own mode, as before. A member's own Reviewer setting stays
stored but does not run while it is on a team, and `session.reviewer.set` is refused
with `team_member`. *Rejected*: a second review engine — it would drift from 0067.

**Review rounds and where a team reviews (T-40, decided 2026-11-12).** These are team
settings, chosen in New team and changed in the team's Review settings (`team.create` and
`team.update` take `max_rounds`, `review_place` and, since 2026-12-23 for `team.create`,
`developer_fixes_minor`):

- `max_rounds` is **1 to 5, or 0 for Unlimited** (below), default 2 (T-53, 2026-11-12: the user asked for "Max
  review passes per PR" as a team setting; it was 1 or 2 under T-40). Any other value
  is refused with `invalid_payload` ("A team reviews a task in one to five passes
  before the leader decides."). A stored team with a value outside 1 to 5 reads as
  two. A change is logged in Updates as "Max review passes: N". With N passes, a task
  whose pass N ends with findings is `blocked` for the leader with the `round_limit`
  update. Since 2026-11-30 that holds for findings that block at the last pass only:
  minor ones are kept on the task and it becomes Ready, and a pass beyond N needs the
  user's answer to a `review_pass` decision
  ([decision](2026-11-30-owner-review-pass-limit.md)).
- A lowered limit applies from the **next review request**, never retroactively: a
  review in flight keeps its limit, and a task that already had as many passes as the
  team now allows is `blocked` with an actionable `round_limit` update when it next
  enters In review, or when a reviewer takes it from the queue if the limit was
  lowered while it waited, instead of being reviewed. Its limit then becomes the
  team's, so a leader who hands it to review again gets that pass. A raised limit gives
  a task its new passes at its next request. Voiding a pass (`team_review_void`) after
  the limit was lowered hands the task back to In review, so the same check applies:
  it is blocked, and the leader hands it to review once more to get the voided pass
  again. A team stored with `max_rounds: 3` before T-53, when three was out of range
  and read as two, now reads as three.
- **Unlimited** (2026-12-28, the user asked for it) is `max_rounds: 0`, offered where the
  engine advertises `teams.review_unlimited/1`. Findings that block always go back to the
  developer and are reviewed again: no pass is the last, nothing is `blocked` with
  `round_limit` and no `review_pass` decision is raised. The automatic turn budget still
  pauses the team. With no last pass, the leader may `accept_findings` for p2 and nit once
  a task had two passes; p0 and p1 stay the reviewer's. A pass that starts under Unlimited
  records `round_limit` and `pass_limit` -1 (0 stays "not recorded"), so a change of the
  setting in either direction applies from the next request. The phone's contract takes
  one to five, so it reads Unlimited as five. An engine from before reads a stored 0 as
  two.
- `review_place` is `board` (default) or `pull_request`; anything else is refused in
  words.
- `developer_fixes_minor` (2026-12-21, on unless set to `false`; a team stored without it
  is on) lets the developer close a pass whose findings are all p2 or nit, of any known
  impact and without a mandatory rule: the developer fixes them on a new commit, checks
  again, marks every criterion met and hands the task back to In review with a note that
  names the new commit, the checks and their results. The host then marks those
  findings `fixed_by_developer` at the new head, logs `findings_resolved` with the route
  `developer_verified_fix`, and the task becomes Ready without another pass. A handback
  on the reviewed commit, any p0/p1 finding, a mandatory rule, or a finding of unknown
  severity or impact still goes to the reviewer. Such a fix takes no pass, so the limit
  does not stop it (2026-12-23): when the last pass ends with p2 findings that are not kept
  on the task (a requirement or required check), they go back to the developer instead of
  blocking the task, and a limit lowered meanwhile does not block the handback. A handback
  with an unmet criterion is refused with `acceptance_incomplete`, because Ready without a
  reviewer's verdict needs every criterion met, and one without a note on the task by the
  developer, since the verdict, that names the commit handed back is refused with
  `verification_missing`: nobody else checks the fix. A `question` sent along is not a note. The host reads that the record is there
  and which commit it is about, not whether the checks were enough. The acceptance holds only while the setting is on and the
  head is the one the findings were closed at: turning the setting off withdraws it, and turning
  it on again does not restore it. Anything but true or false is refused with
  `invalid_payload`, by `team.create` before any member's conversation starts; a change is
  logged in Updates. New team shows the same checkbox as the Review settings, on by default.
- A task takes its rounds and place when it **enters a round** (`round_limit`, `review_place` on the
  task), so a change applies to tasks that enter review afterwards; a round in flight
  keeps what it started with. The place is `board` for a task without a pull request
  URL, and the review message and the history say so ("Reviewed on the board: the task
  has no pull request").

On the pull request, the reviewer reviews the same diff under the same verify guard and
replies as on the board, with the verdict line; the message tells it that its reply is
posted as a review comment on the task's pull request and not to post it itself. The
guard keeps refusing `gh pr comment` and `gh pr review`: the reviewer stays read-only,
and **the daemon posts the reply** with `gh pr comment <url> --body-file -` on the same
bounded worker as the pull request probe (ADR 0118), headed with the task id and the
round only. The pull request may be public, so the reviewer is told to write the comment
in English and name no folder of this computer and no person, and the daemon replaces
the task's worktree, the team's repository and the home folder in it (`<task worktree>`,
`<repository>`, `~`) before posting; no member's name or task title is in the header. A
round past a limit lowered since the task's last round shows as its own last round
("round 2 of 2"), never "2 of 1". *Rejected*: letting the guard allow a comment — it would widen a security
property of ADR 0067 for one provider, and the daemon reaches the same comment for every
reviewer. While the comment is posted the review stays bound to its request, so a stale
or repeated answer is ignored and the reviewer takes no other review. Then the board
follows it as it follows a review on the board:

- the round is counted; the `verdict` entry keeps the verdict, the round,
  `place: pull_request` and `comment_url`, not the findings' text;
- findings return the task to its owner with the comment's link and the findings;
- the round limit blocks it for the leader, the question naming the link;
- `team_review_decide` on such a task names the last comment's link in its history
  (`comment_url`) beside the leader's evidence.

A comment that cannot be posted (no `gh`, not signed in, offline) does not lose the
review: the verdict is recorded on the board with the findings' text, `comment_error`
and the reason in words. A reply without a verdict is never posted. On daemon startup,
a board review bound to a delivered, unanswered request is handled as an interruption.
Its round does not count, the owner can submit the task again, and the reviewer takes
the next queued task. Queued requests still deliver normally. A restart while a comment
is posted leaves the review bound with no answer coming; the leader voids or accepts it
as any stalled review.

### 3. Decisions live on the team page (decided)

A question that changes the product is one **decision** on the team: question, context,
two to four choices, the leader's recommendation, the task it blocks. Only the leader
raises one; the daemon raises its own (the first plan, a used-up budget, a merge that
waits for the user, an empty role). The answer is the user's, sent by a client, and is
delivered once to the leader and to the owner of the blocked task as a `decision`
message. The team page shows it first; the team's folder shows the count; the leader's
row shows the "Waiting for you" status of #125. *Rejected*: an app-wide inbox — a
second place to look for the same question.

*Amended (T-55, 2026-11-13)*: the card's last choice is **Other…**, the user's own words.
It opens a multi-line field on the card: Enter sends, Shift+Enter adds a line, Esc or
Cancel puts the card back, and Send waits while the text is blank. The text is the
`choice` of `team.decision.answer`, which the daemon trims to 4,000 characters and
refuses when empty. A refusal (`decision_closed`, `invalid_payload`) shows on the card
and keeps what was typed, because the page keeps the text across its rebuilds. The answer
goes to Updates as "D-N answered: <text>", as a choice does. The card no longer has
"Answer in the conversation"; a decision is answered on its card. The phone sends choices only
for now; the phone app tracks a written answer as a follow-up.

**Decision batches.** The team page stages radio selections and free-text answers locally.
The card shows the question and highlights the task it blocks. Other opens a field where
Enter adds a line. Skip for now clears that draft and leaves the question open and its
task blocked. Submit all sends
`team.decisions.answer_batch {team_id, answers: [{decision_id, answer}]}` once.
The desktop shows the answers as given at once: their cards, the sidebar's count and
Attention drop them before the daemon replied, and other open decisions can be answered
meanwhile. The directory keeps the daemon's own state apart and lays the answers on their
way over it, so an older event does not bring a card back. A decision that is refused, or
an answer that does not reach the daemon, brings its card back with the answer still
chosen and the reason under it; the draft is dropped only once accepted. After 10 seconds
without a reply the page says that it still waits.
The user is the only caller. Each valid open answer is applied in the same journal
transaction as its Updates entry. The response includes accepted decision IDs and
rejected entries with their IDs and error reasons. An empty or all-rejected submit
does not wake anyone. The leader receives one decision digest with every accepted
answer and the questions still open. Each affected owner receives one message about
its own answered questions. If an answer releases a blocked task, the task transition
is recorded in the same transaction and described in the decision wake. Those batch
Updates are recorded as `actionable=false` and do not schedule an additional digest. The batch rejects a trimmed answer
longer than 4,000 characters, while the legacy operation truncates it. User
submission reopens quiescence, while staging or
skipping answers leaves the lock in place. The older `team.decision.answer`
operation remains available to existing clients. Paired devices continue to answer
individually with `team.decision.answer`. Batch submission for paired devices is a
separate follow-up. If several budget or stall answers are submitted together, a
pause answer takes precedence over a resume answer regardless of their order.

*Amended (2026-12-29)*: the answer to a leader's question about a task that is in progress, or
goes back to it with the answer, starts a turn of that task's developer only. The developer
acts on it. The leader gets no turn: it reads the answer, and what came of it, in its next
digest. Before, both were woken, and one answer led to several turns. The leader still gets
the answers it must act on: a question without a task or without a developer, a task that is
Ready or in review, and every decision the daemon raises. A batch is split the same way.

The leader may name one choice as `close_choice` on `team_decision_raise`. Choosing it lets the
task's developer close the task without a merge: `team_task_close` with the decision id as the
evidence, once the rest of the answer is done. The card's context says so in the daemon's own
words, so the user sees what the choice allows. The daemon refuses it when the user answered
anything else, also in free text, when a newer question about the task is open or answered,
and while the worktree has uncommitted work. The worktree and the branch stay. The leader hears
that the task is done in one digest. See ADR 0134.

*Amended (2026-12-13)*: the leader asks the user about a team decision in its own
conversation as that decision, not as a copy. `request_user_decision` takes
`team_decision_id` (`D-N`, at most 32 characters of `[A-Za-z0-9_-]`) with no choices; a
summary that starts with an open decision's id links it the same way. The decision must be
open and the caller the team's leader, or the call is refused with `invalid_payload`. The
card then carries the board's question as its summary, its context, and every choice in
full with the recommendation. Answering the card answers the board's decision through the
same path as `team.decision.answer` (actor `user`), even while the leader's turn runs, and
sends no chat reply: the leader learns the answer once, from the team's `decision`
message or, for a task in progress, from its next digest. The answer comes back as a
receipt `{source: "team", request_id, choice_id, label, sent_at}`; a second answer gets `decision_already_answered` with the first one's
receipt, and a withdrawn decision `stale_decision`. A linked card is not bound to the
leader's checkout: after a worktree switch raises the context revision it stays answerable
and listed as the open question. The answer still has to name the request as recorded
(request id, revision, turn sequence, the context revision it was made with, conversation
and generation), and whether it is open comes from the team's decision. The transcript window marks a linked
card `decision_open` while its decision is open and adds the receipt once it is answered,
on the card or on the board. A card open in the window when the board answers it shows
the answer when the window is read again.

### 4. A lane is a name; the leader renames it (decided, amended by T-10)

A developer's lane is a name for its part of the work, such as "Web" or "Payments". The
leader renames a lane with `team_lane_set {developer, lane, reason}` (the user can with
`team.member.update {session_id, lane, reason?}`). An empty name is refused
(`invalid_payload`), an unchanged one changes nothing, and two developers may share a name.
The change goes to Updates (`lane_changed`, with the old and new name and the reason) and
to the history of every open task of the lanes it touches. It starts no turn. The leader
raises a decision only when a change alters what the product does. *Rejected*: asking
the user for every lane change — it is about who does which part, not what the product
does.

A team's document reaches clients in one 1 MiB frame, so a history entry keeps at most
2,000 characters of text and 50 items per list, with the full count as `<key>_total`;
documents written before the bounds are bounded when read.

*Removed (T-10)*: lanes no longer own path prefixes. Before T-10 a lane was a name and
path prefixes, a prefix belonged to one lane (`lane_overlap`), the team had shared paths
and a task allowed paths (`team_paths_allow`), and after each developer turn the daemon
compared the task's changed files with them and flagged the task outside its lane. In use
the check cost more than it caught: every edit of a contract, fixture, test or generated
file had to be allowed first, a flag raised a digest and a leader turn about files nobody
had to act on, and the git work ran after every turn. Who changes which file is the
leader's call through tasks and review; the reviewer reads the whole diff either way. So
the paths, the shared and allowed paths, the outside-lane flag and `team_paths_allow` are
gone. A team stored with them still loads: they are read and dropped, and never written
again. A client that still sends `paths` on `team.create` (per developer),
`team.member.add`, `team.member.join` or `team.member.update`, or `shared_paths` on
`team.create`, is answered as if it had not; the paths are ignored, never refused. The
phone's task summary and detail still carry `outside_lane_total` (always 0) and
`outside_lane` (always empty), because shipped phone apps require them (ADR 0116). An
Update written as `outside_lane` before T-10 still shows as a warning.

### 5. Who merges a reviewed task is a team setting (decided)

`mergePolicy` is `leader` (default) or `user`. With `leader`, the leader merges a
`ready` task whose dependencies are `done`. With `user`, a `ready` task raises a
decision "Merge T-n?"; choosing "Let the leader merge this one" allows exactly that
merge. Changing the setting is logged and, since 2026-12-23 (the user's decision), also
applies to the tasks that are already `ready`; before, it waited for the next one. Their
reviews stand (ADR 0134). Every open merge decision is withdrawn, every permission for one
merge ends, and each task that can be merged is offered again under the new setting. A
leader that had been told to merge one is woken to hear that it may not. Merging the
integration branch onward always stays with the user.

### 6. Tasks

- Id `T-n` within the team, never reused. Title, description, lane, dependencies,
  ordered acceptance criteria with a met mark, at most one owner (a developer), branch,
  worktree, pull request, review round.
- Optional ordered steps, each holding a run of the criteria; a task is one deliverable and
  its follow-ups and checks are steps ([team task steps](2026-12-09-team-task-steps.md)).
- States: `todo`, `in_progress`, `in_review`, `ready`, `blocked`, `done`.

| Move | Who |
| --- | --- |
| → `todo` (create, unassign) | leader, user |
| `todo`/`blocked` → `in_progress` | owner (dependencies `done`) |
| `in_progress` → `in_review` | owner, work committed |
| `in_progress`/`todo` → `blocked` | owner, daemon |
| `in_review` → `ready` / `in_progress` / `blocked` | daemon (review) |
| `ready` → `done` | daemon (ancestor check) |

- A developer has at most one task `in_progress`. Only the leader (or the user) edits
  the text of a criterion; the owner sets the mark. The history is append-only.
- A handover changes the owner and needs a reason; the worktree, branch and history
  move with the task. There is never a second owner, also when a handover fails.

### Shared rules

An owner can edit or clear shared rules in the Team settings. The local
`team.rules.update` command takes `team_id`, `expected_rules_revision` and
`shared_rules`. The text is limited to 2,048 UTF-8 bytes. An empty string
clears the rules. The revision starts at zero and advances on each actual
change, including a clear. An unrelated Team or task update leaves it alone.
The daemon stores the setting and a routine update in one journal transaction.

Members can read the text and revision with `team_get`. A leader can use
`team_decision_raise` to propose wording to the owner. A decision answer leaves
the save to the owner in Team settings. The daemon supplies the current version
when it prepares each provider turn, including after a context reset or a
provider change. Team rules are working instructions within existing execution
permissions, approved acceptance criteria and review requirements. Updating
them starts no turns and writes no task changes.

### 7. What wakes whom

| Event | Starts a turn of |
| --- | --- |
| assignment or handover | the new owner (`assignment` message) |
| task enters `in_review` | the reviewer (`review`) |
| review with findings | the owner (`review` reply) |
| a verdict kept while its severities are asked for | the reviewer (`review`), once |
| a verdict without findings, or at the round limit | the leader, in its next `digest` (T-75) |
| decision answered, its task in progress | the task's developer (`decision`) |
| decision answered, anything else | the leader, and the owner of the task it names (`decision`) |
| actionable updates | the leader, once, as a `digest` |
| a member's work left open, or the whole team idle with work left (§8) | that member (`nudge`), then the leader (`stall`) |
| anything else | nobody |

Actionable updates: a task became `ready`, `blocked` or `done`, a review verdict that
does not go back to an owner, a review hit its round limit, a developer has no task
left while one can be handed out, a merge another task waited for or that leaves no open
task, a developer's question. The daemon sends the leader a digest of updates grouped by task.
Routine progress uses a three-second window, while questions and blocks can wake the leader
immediately. Other updates ride along in the next digest. See the
[leader wake decision](2026-12-09-leader-woken-at-once-reviewer-context-per-pr.md).

**A leader turn that starts takes the due digest with it (decided 2026-11-30).** When a
teammate's message, a wait or an answered decision starts the leader's turn while actionable
updates wait, the daemon adds the digest to that turn's batch instead of sending it when
the turn ends. Before, every such turn was followed by a second one for the digest: about
one in ten automatic leader turns in the local journals. The
digest is added only after the team's budget has accepted the turn, it counts no turn of
its own, and it is not a leader wake that ends a developer's wait. Its updates are marked
read only after the digest is stored: one that could not be stored stays due for the timer
or the end of the turn, and a daemon that stops between the two sends it once more rather
than lose it. A paused or quiesced team adds nothing. A user's own turn is unchanged: its end sends the digest as before.

**Wakes that brought the leader nothing to do (decided 2026-11-30).** The local journals
show which digests the leader answered with almost no output. Three kinds stood out, and
each is now a line that rides along with the next digest instead of a reason for one:

- a findings verdict below the round limit on a task with an owner. The owner is sent the
  findings and starts a turn for them; the leader reads the line with its next digest. A
  verdict without findings, a verdict at the limit and findings on a task without an
  owner stay actionable;
- a merge observation, unless a task that is not done depends on the merged task or the
  merge leaves no open task. The freed developer is still covered by `idle_developer`;
- `idle_developer`, unless a `todo` task nobody owns has all its dependencies done. A
  blocked task of another member no longer counts: its own question already reached the
  leader.

The stall watchdog (§8) stays the backstop for a team that stops with work left.

**Every verdict reaches the leader (T-75, decided 2026-11-13; narrowed 2026-11-30 as
above).** A findings verdict sends
the task back to its developer, so before T-75 it moved no task to an actionable state, and
the leader heard of it only with a later actionable update or its own wait. Now each
verdict adds one actionable `verdict` update. That makes the leader's next digest due
after the quiet period, or when its turn ends if it is busy. The update covers findings,
no findings, and findings at the round limit. Its line names the task, the pull request
when the task has one, the round of its limit, the reviewer and the verdict. For findings
it adds the count by severity:

- `Verdict on T-61 (PR https://…/pull/12), round 1 of 2 by Reviewer: findings (0 High,
  0 Medium, 6 Low, 3 Nit). Back to its developer; decide on any finding outside the
  task's scope.`
- `… round 2 of 2 by Reviewer: no findings. Ready to merge.`
- `… findings (1 High, …). The round limit is reached: you decide.`
- `… findings (2 Low). All are p2 or nit: back to its developer, whose fix on a new commit
  makes it ready without another review.`
- `… findings (2 Low). The reviewer gave no usable severities, also when asked again, so
  every finding blocks, minor ones too, and the fix needs another review. …`

These counts come from the words of the review reply and decide nothing; what blocks is
read from the findings block only. A finding is a line that starts with its id
and severity, in the forms the team's reviewers write (`- **H1, High.** …`,
`- **L1 (Low), file:4:** …`, `**M1 — Medium — …**`), or with its severity alone
(``- **Low**, `file:4`: …``). An id is counted once, so a finding mentioned again in the
prose is not counted twice. A finding marked as settled is not counted, as round 2 lists
round 1's findings: ✅ or "đã sửa" anywhere on its line settles it
(`- **L1 (Low), …:** ✅ **đã sửa.**`), and so does "fixed" where it reads as the mark (at
the end, or before "in", punctuation or a dash: `L1 — Low — fixed in abc12`), not in a
finding's own words ("fixed findings count"). A line also marked ❌ is open. A severity
followed by a count (`- High: 0`) or by nothing (`none`, `không có`) is no finding. A reply
without such lines counts each line that names a severity before a colon, but not a
summary of counts (`High: 0, Medium: 1`). A reply that names no severity reads "severity not stated". At the
round limit the verdict line is the `round_limit` warning itself, so the leader reads one
line besides the task's blocked state. The same line is in the team page's Updates and in
the phone's team payload, which both show the team's updates. No message from member to member is added. The developer still
receives the findings as the `review` reply, and the leader reads only the line.

**A wait alone sends no digest (decided 2026-11-12).** A `wait` entry is shown on the
team page and in a digest that has something else in it, but it is never the reason for
one: when the only undigested updates are waits, the leader's own or a developer's, no
digest is sent and no turn starts. The waits stay undigested and ride along with the
next digest that has an actionable update. A member's new wait replaces its earlier
one, so a digest lists only the latest wait of each member; a leader that renews its wait
does not read it back several times. The wake-up when a wait's minutes are over (§8) is
unchanged.

**The leader's own actions are no reason for a digest (T-9, decided 2026-11-23).** An
update whose *actor* is the leader at the time of sending (closing a task, assigning,
creating a task, changing criteria) needs nothing from the leader. It is not counted as
actionable for the digest and carries no `[needs you]` mark. The actor of an update is its
source, not the caller of the command that stored it: what the daemon works out inside a
leader's command (a developer left with no task, a task now ready to merge, the goal
reached, a round limit) names the daemon as actor and stays actionable. When the only
undigested updates are the leader's own and waits, no digest is sent and no turn starts;
they stay undigested and are listed as ordinary lines in the next digest that has something
real in it. Updates by the user, the daemon (a developer with no task left, a merge seen
outside the app, a stall), a developer or a reviewer stay actionable as before, even when
they follow from what the leader did. After a handover only the current leader's updates are
skipped; the former leader's are actionable like any member's.

**A command is answered before what it sets off (decided 2026-11-12).** A wake is
decided when its cause is committed: the budget check, a hold while paused and the turn
it counts. The message, and for an assignment the worktree its owner is pointed at, go
into the team's stored `outbox` in that same commit. The command is answered next. The
daemon then sends the outbox one entry per event-loop pass, oldest first:

1. It points the receiver at its worktree, when the entry names one. A pending move of the
   same receiver out of a handed-over worktree is settled by that switch once it worked.
   An entry without a worktree, or one whose switch failed, settles such moves first.
2. It queues the message.
3. It forgets the entry.

Pointing a conversation at a worktree asks git. With two released assignments, that took
a first-plan Start 4 s with a git that answers in 2 s, and seconds on a busy machine. So
the checks that need no git run on the daemon's thread, git runs on the team's git
thread, and the switch is checked again and stored on the daemon's thread when git
answers. The entry stays stored meanwhile, and the next entry waits for it, so the order
is kept. A turn start likewise remembers its worktree's repository with git off the
daemon's thread. Each entry carries the id its message gets, and an entry whose message
is already queued is only forgotten. So a daemon that stops between a reply and its
sends sends what is left on its next start, once. A pause answered after a Start does
not hold what that Start released. Clients never see the `outbox`: the team JSON leaves
it out.

A receiver's entries keep their order, so one that waits holds those behind it. An
assignment waits for its task to match the approved Spec-driven snapshot only while the
task is unfinished and still the receiver's; otherwise it is dropped, as any assignment
that no longer applies (2026-12-30: assignments of finished tasks held every later
message to their developer).

Settling a move out of a handed-over worktree also runs off the daemon's thread
(T-32), wherever it happens: after a handover is answered, in an outbox entry, when the
member's turn ends, and on the next start for moves stored before a stop. One
conversation's switches run one after another: each decides where the conversation goes
once the switch before it is stored, and the outbox's message waits for them. A switch
that worked forgets its move. One that failed, also because the worktree changed while
git ran, keeps it and is tried again when the member's turn ends; after a handover the
reason is also noted on the task. A command that names a member standing in a task's
worktree finds that worktree's repository from the team, without git, so a handover is
answered before any git runs.

**Repeated blocks and quiescence.** A task owner's block question is keyed by its
task, destination state, and the SHA-256 digest of its whitespace-normalized NFC
text. Once included in a digest, an identical question stays in history without
requesting a new digest until the leader or user changes the task's assignment,
criteria, decision, or state. A different question can request a digest.

A team is quiesced when it has tasks and every task is done or explicitly parked
on an external event. To park a blocked task, the leader records a task-specific
`team_wait` after the current question has appeared in a digest. An open decision
keeps the team active. The routine updates are `idle_developer`, `goal_reached`,
and state transitions to done with `completion: merged`. They remain in the log
and ride along with the next actionable digest. Merge observations have a
separate update, actionable when a task waited for the merge or none is left open. A non-merge completion retains its actionability.
Quiescence suppresses digest and stall wakes. A direct user message to the team
leader, new work, an actionable change such as a new block or review outcome, or
the leader's wait ending reopens the team. Scheduled turns and direct messages
to developers or reviewers leave the lock in place. Pause, turn budget, and role
checks still apply. Team summaries expose `quiesced` and
`quiesced_reason` (`tasks_done` or `waiting_for_external_event`).

**Wakes the leader cannot use (T-12).** `idle_developer` is always recorded, but it
is actionable only while a task exists that the leader can hand out: a `todo` task
nobody owns whose dependencies are done (until 2026-11-30 also a blocked task of another
member). Otherwise it rides along with the
next actionable digest like the other routine updates. A leader's own `team_wait`
ends without a turn when any other turn (a digest, a developer's wait notice, a
failed-message notice) was delivered to the leader after the wait was set. Only a
turn actually sent counts: one that is held while the team is paused, or still
queued, does not. A wait dropped this way is not re-armed; a leader that still waits
for something external calls `team_wait` again, and the stall watchdog is the only
backstop. The existing digest test for an idle developer gains an unowned todo task
because an idle developer with nothing to hand out no longer needs the leader. When the team did
not change since the wait was set and is not quiesced, the first expiry only moves
the wait by its own length; the next expiry wakes the leader as before. Waits of
developers and the stall watchdog are unchanged.

The daemon rechecks assignment eligibility when delivering a digest. An unassigned
todo held by a dependency or Planning does not make an idle-developer update
actionable. The transition that clears the last dependency records an assignment
opportunity for a todo the leader can hand out. That opportunity is delivered once
and expires if the task is assigned or held again. The watchdog leaves
dependency-only todos out of its stall report.

The broker saves each modern digest's update range with the message and advances
the Team's cursor in the same journal transaction. Before a model receives the
digest, including after a restart or while attaching it to a user turn, the
broker renders that range against the current board. A range with no actionable
updates expires without starting a turn. An older journal message without a
range retains its original text. The inbox stores the refreshed body when the
digest is delivered. Worktree reminders are selected from the current board,
including work merged before the digest's range, and counted after delivery.
A completed task's merge and close
instructions are filtered out. Merge observations name the automatic close and
keep their actionability when there is newly available work, a final review of the
team's result, or worktree cleanup to do. Identical actionable items use the newest
occurrence in the digest and keep all occurrences in Updates. Dependency release
records its own assignment opportunity or owner resume. An old merge observation
can still wake the leader for pending worktree cleanup or final integration checks.

A merge conflict reaches the leader when the developer reports it as a blocked
task with a reason. A new report reopens the team and an already digested reason
does not request another wake. Pull request conflict detection belongs to the
pull request task tracking work (T-12) and must reopen the team when it signals
a new conflict.

### 8. A team that stops is moved on (decided 2026-11-11)

The table above is event-driven: a turn that ends with work left and no event to follow
leaves the team standing. It happened in the first real team: a developer's turn ended
with its task in progress, the leader ended its turn to wait for work outside the team,
and nothing woke either of them.

The daemon therefore watches each team. **3 minutes** after a member's turn ends it
looks at a team that is not paused, has no open decision and has a task that is not done
(or no task yet). A team no member of which ends a turn is not looked at, so starting the
daemon does not wake teams that were left long ago:

1. An idle developer that owns a task `in_progress`, and an idle reviewer with a task
   `in_review`, gets one `nudge`: go on, or block the task with what you wait for. Once
   per member until the team's work changes; other members working does not delay it.
2. When nobody works and nobody was just nudged, the leader gets a `stall` message that
   lists every open task with its owner, at most **twice** while the work does not change.
3. After that the daemon raises a `stalled` decision on the team page: "Wake the leader
   again" (recommended) or "Pause the team". An open decision stops the watch, so the
   team now waits for the user visibly instead of silently.

"The work changed" means a task's state, owner, met criteria, pull request or head
commit, or the number of decisions. Nudges and stall wakes are automatic turns and count
against the budget (open point 2). The count is kept in memory; a restart begins it again.

The user's Stop is respected: a member whose turn the user stopped is not nudged, and a
leader the user stopped is not woken, so step 3 follows at once. A member's next turn
that ends by itself lifts that, and "Wake the leader again" lifts it for the leader only.
A worker that exits without a new turn changes nothing.

**Waiting for a dependency.** A build or test runs as a managed
background job and its completion or notice wakes the member (ADR 0127 §7a): the member
ends its turn on the job, and the watchdog counts it as at work while it owns a job that
has not ended and looks again a stall period later, since a job the user stops ends as
cancelled and wakes no one. A job's wake leaves a wait the member set: that wait names
something else. For what FaifoCode does not track, such as a
deployment or another conversation, a leader or developer calls `team_wait` with what it
waits for and 1 to 60 minutes, then ends its turn. The wait is an entry in Updates. Until it ends the
watchdog treats that member as at work: it is not nudged and the leader is not woken on
its account. When it ends an idle member is woken to check (message kind `wait`), an
automatic turn counted against the budget and held while the team is paused; a member
that already works again is left alone. A member has one wait, a new one replaces it; the
user's Stop, leaving the team and deleting the team end it, and the Stop also drops a
wake that is held because the wait ended while the team was paused. Resume asks again:
a held `wait`, `message_failed`, `nudge` or `stall` is not delivered to a member that
is stopped at that moment. Waits are kept in memory: a
daemon restart loses them and the watchdog takes over. The reviewer does not wait.

`team_wait` accepts `waiting_on`: `external` (the default) for an untracked
deployment or another conversation, `user` for a user response, and `leader` for a developer
waiting on the leader to merge or decide. All three keep the timed reminder.
Only `leader` sends an immediate team message to the leader with the developer's
name, reason and task ID when available. If the developer omits the task ID, the
daemon uses their in-progress task when one exists. The notification starts a
turn when the leader is idle, uses one automatic turn and is held while the
team is paused. For developers `user` and `external` behave identically: both
only keep the timed reminder. Repeating the same leader, task, task state and
reason does not send a second notification, even after the developer's reminder
fires. The record ends when the developer's turn ends without a new wait, when
the wait is cancelled (the user's Stop), and when the member leaves the team, so a
later wait for the same thing notifies the leader again.

**Team messages never steer, except the leader's `urgent` (decided 2026-11-25, replaces the
2026-11-12 rule on urgent messages; amended 2026-11-26: a leader's `urgent` to a member of
its team steers the running turn, `steering` or `urgent_waiting`, and a developer or reviewer
sending `urgent` is refused with `urgent_leader_only`; the leader steers first and uses
`team_member_interrupt` only as the last resort, see
`docs/decisions/2026-11-26-leader-steers-first-interrupt-last.md`).** A message to a busy member waits for the end of its turn, also with `urgent`,
which only moves it to the front of the member's queue. The receipt says `queued`; `steering`
and `urgent_waiting` no longer exist. Everything queued for a member is delivered in one turn
when it goes idle, and the team's turn budget counts the turns that start, not the messages
queued: a batch is one automatic turn. For an idle member other than the leader, the
coordinator waits one quiet period when more than one ordinary message for the member is
eligible in the outbox. It posts those messages in order with delivery held, then releases
them together. The timer itself releases the burst, including when a coarse timer fires
slightly early. An assignment bound to a task checkout takes a separate turn after the host
verifies that checkout. It does not count toward the quiet burst. An assignment waiting for
its lane, dependencies, or a background job lets runnable messages pass.

**A message outside the team that failed.** When a member's message to a conversation
that is not on its team fails, expires or gets no answer, the broker's note in the
transcript is not read by the agent, whose turn has ended. The member is woken with what
happened (message kind `message_failed`) and decides: send again, go on, block the task,
or, for the leader, raise a decision. A member the user stopped is not woken. A turn the
provider refuses to start ends with `runtime.error` alone, so the host marks that event
`turn_start_failed` with the turn's `turn_sequence`, and the broker ends the requests
that turn carried as `turn_failed` instead of leaving them to expire. A `runtime.error`
without the mark, or of another turn, ends nothing: an error inside a turn that goes on
may be journaled after the turn has answered.

### 9. The goal is long and may mention conversations (decided 2026-11-12)

The goal is the leader's main input, so it is written like a brief, not a title.

- **Length.** A goal keeps its line breaks and holds up to 16,000 characters
  (`teams::rules::maximumGoalCharacters`) and up to 24 KiB of UTF-8
  (`maximumGoalBytes`). The leader's first turn is one team message, which the broker
  holds up to 32 KiB of UTF-8, so the rest of that turn fits beside the goal. Accented
  letters, other scripts and emoji take more than one byte each, so such a goal reaches
  the byte limit first. The daemon refuses a longer goal on `team.create` and
  `team.update` with `invalid_payload`, naming the count. Nothing cuts a goal: the
  leader's first turn, the journal and the remote summary carry it whole. New team shows
  the character count under the field and says, with the count, which limit a goal is
  over before Create.
- **Mentions.** `@agent/<number>` in the goal names a conversation on this computer
  that holds context, as in the composer. A mention means context only:
  - Creating the team messages nobody and adds nobody to it.
  - The leader's first turn lists the mentioned conversations, each with its number and
    title, or says that no conversation has that number. It lists the first 20, with
    titles cut at 80 characters, and counts the rest, so the turn stays one message. It tells the leader that it
    may ask them through agent messaging (`agents_send`).
  - A mention starts at the start of the goal, after a space, or after an opening
    bracket or quote, so an e-mail address is not one.
- **The field.** New team uses the kit's multi-line field (`faifo::TextArea`). It shows
  three lines (six until 2026-12-23), grows to fourteen, then scrolls. Return starts a new line, and
  Cmd/Ctrl+Return creates the team. Typing `@` opens the composer's conversation picker
  and inserts the mention as one token. A number no conversation has is marked, and the
  form names it before the team can start.
- **Where it shows.** The team page shows the goal under its name, folded after three
  lines with Show more, and a mention there opens its conversation. Every other place
  (the sidebar folder's tooltip) shows its first line, cut at the end. The desktop app
  has no place to change a goal after the team exists. A place added later uses the
  same field.

### 10. Disk space and the worktrees of done tasks (decided 2026-11-12)

> Amended by ADR 0140: a task's worktree stays through its review, and the daemon removes it
> on its own once the task's work is merged, through the checks below.

Every task has its own worktree, and a done task's worktree stays on disk until someone
removes it. A team of a few developers fills a disk quickly, so the team page says how much
space is left and offers the worktrees of done tasks for removal. It only offers: nothing
is paused, stopped or removed on its own at any level.

- **The disk.** The daemon measures the free space of the volume that holds the team's
  repository (where its worktrees are made, open point 1) with `QStorageInfo`, off the
  event loop. Two levels, constants in `teams::storage` (`TeamStorage.h`), in decimal
  gigabytes as the Finder counts them:
  - below `warnBytes`, 20 GB: *low*. A warning banner names the free space and suggests
    removing the worktrees of done tasks.
  - below `stopBytes`, 12 GB: *stop*. A danger banner names the free space and says
    builds should stop until space is freed.
  When the space cannot be read, the page shows no banner.
- **The offer.** Each done task whose worktree is still a folder on disk, and is not the
  repository's main checkout, is listed under "Worktrees of done tasks" with its path and
  its size on disk (blocks used, links not followed). The page reads it when it opens,
  when the team's done tasks or their worktrees change, and every minute. A worktree is
  walked only the first time it is listed; the daemon keeps its size, so the reading every
  minute asks the volume alone.
- **Removal.** Only after the user confirms it in a dialog. The daemon refuses, in words
  and changing nothing, a task that is not done, a worktree that is not on disk, the main
  checkout (by its canonical path, or a folder with a `.git` directory), the worktree of a
  conversation that is running a turn or waits for an answer or an approval, a worktree with uncommitted or untracked changes
  (`git status --porcelain --untracked-files=all`), and one with commits on no remote
  branch (`git rev-list HEAD --not --remotes`). Otherwise it runs `git worktree remove
  <path>` without `--force`, then `git worktree prune`, both in the main checkout, in
  the order of the team's other git work. A failure is shown in git's words and the task
  keeps its worktree entry; a removal clears the entry and adds `worktree_removed` to
  the task's history. The task's branch and its commits stay. An idle conversation still
  in the folder (the developer of the team's last task stays in its worktree) is moved to
  the main checkout, so its next turn does not start in a folder that is gone. The history
  entry is written once every move has answered and names what happened to each one; a
  conversation that could not be moved is named with the reason, in the history and in
  the answer's `note`, which the dialog shows instead of closing.
- **Remove all (T-62, 2026-11-13).** The section's header has "Remove all…" while at
  least one worktree is listed. One confirmation names how many worktrees and their total
  size ("at least" when a size is unknown); nothing is removed before it. The page then
  sends `team.worktree.remove` for each listed worktree, one after the other answered, in
  the list's order, so each goes through the same guards and the same git order as a
  single Remove; there is no bulk request in the daemon (a daemon with `teams.cleanup/1`
  takes them as one, below). A refusal or a failure keeps that
  worktree listed with its reason in the daemon's or git's words, and the others are still
  removed. The dialog and the page show a summary (removed N, kept M with their reasons),
  each removal adds `worktree_removed` to its task's history as before, and "Remove all…"
  and every Remove… are disabled while the run lasts. The page's summary stays when the
  run removed every worktree (the section then says none is left on disk), and goes once
  a worktree it names as kept is no longer listed, such as after removing it by hand.
- **Background cleanup (T-23, 2026-11-23).** Removing a worktree is slow when its folder
  holds a build tree of several gigabytes, and the confirmation dialog stayed open over the
  whole window until every removal answered. Neither event loop was blocked (the desktop's
  requests are asynchronous and the daemon runs git on worker threads); what held the user
  was that dialog, a page state that lived only in the page, and a removal that shared the
  team's single git thread with every other team's git work. The daemon now has
  `team.worktree.cleanup` (`{team_id, task_ids}`, one to 200 done tasks; feature
  `teams.cleanup/1`). It answers at once with `{cleanup}` and removes the worktrees one
  after another on a thread of their own (`teamWorktreeRemovals_`), each through the same
  `removeWorktree` as a single Remove, so every refusal above still applies, again when the
  worktree's turn comes, and nothing is forced. A task asked for twice is queued once; one
  asked for while a run is going joins it. `cleanup` is `{run, active: [{task_id, state:
  queued|removing}], last}`, where `last` is `null` or `{run, removed: [{task_id,
  size_bytes}], kept: [{task_id, reason}], notes: [{task_id, note}], freed_bytes,
  freed_exact, finished_at}`; the next run replaces it. `run` only grows, also across a daemon
  restart (it starts from the clock), so a client that closed an older summary still shows a
  later one. It is in `team.storage.get`'s
  `storage.cleanup`, and each of its `worktrees` the run holds has `removal`: `queued` or
  `removing`. A run's state is in memory only, so a restarted daemon has none that could stay
  "running". The daemon sends the notice `team.storage.changed` (`{team_id}`) to the local
  clients each time a run moves; it is not a team event and the phone's heartbeat does not
  carry it. The page asks for the storage again on it. The page closes the dialog once the
  daemon took the request, locks each held worktree (Remove… disabled, "Queued" with a clock
  or "Removing…" with the trash icon, static), disables Remove all…, shows "Removing N
  worktrees in the background", and at the end a summary (removed, freed, kept with each
  reason, notes) that stays until the user dismisses it or the next run. All of it is read
  from the daemon, so it is the same on a page opened again or for another team and back.
  `team.worktree.remove` is unchanged and answers when the removal ends, for older
  clients; a desktop whose daemon lacks `teams.cleanup/1` keeps the one-request-at-a-time
  behavior above. The phone and the relay do not carry either request (ADR 0116's
  allowlist has neither `team.worktree.*` nor `team.storage.get`).
- **Only the user.** There is no agent tool for either request. Agent connections reach
  only `agents.*` operations, the requests are `team.*` and served to trusted local
  clients only, the remote team path (ADR 0116) does not carry them, and the coordinator
  refuses any actor but the user (`role_forbidden`).

### 11. A member's context is reset between wakes (decided 2026-11-22, T-1)

Every turn a team starts used to resume the member's native provider thread, so a long team
grew each member's context, and its tokens, with every wake. A turn the team starts may
now begin a fresh native thread of the same provider instead. It is decided when the turn
starts, never while one runs, and never for a turn the user types: only a turn that the
team's messages alone start (the broker marks it `team_wake`) is considered, and a busy
conversation never reaches that point.

- `context_reset` is a team setting: `task_and_threshold` (the default), `threshold` or
  `never`. `context_reset_turns` is the threshold: 12 by default, 4 to 100, or 0 for none.
  `context_reset_idle_minutes` is how long a thread must have rested for a cold cache
  (below): 60 by default, 5 to 1440, or 0 for none. All three are in the team's document
  (and so in `team_get`), change through `team.update`, are validated there
  (`invalid_payload`) and read as the defaults from a document that holds anything else
  or lacks them. The desktop sets the turns and the rest in Team actions › Context…, with the
  context limits (amended 2026-12-23; until then it had a control for neither). It has none for
  `context_reset` itself: that dialog says what the team's rule makes of the developers' limits,
  which `never` leaves without effect.
- A developer or reviewer starts fresh when the turn is about another task than its
  context's (`task_changed`): the task the team's message named, else the developer's task
  in progress or the task the reviewer reviews now. Amended by [ADR 0142](0142-team-member-resumes-task-context.md):
  the context it leaves is kept, and a later turn for that task resumes it while these rules
  would not have ended it; the briefing names the task's last review and the changes since. The leader works across tasks and only
  has the threshold. Every role starts fresh when its context already holds at least the
  threshold's turns (`threshold`); user turns on that thread count too.
- Every role, the leader included, also starts fresh when the provider's cache of the
  thread has gone cold (`cache_cold`), under `task_and_threshold` and `threshold` alike
  (not under `never`, nor with an idle of 0), and only when both hold: the thread rested
  `context_reset_idle_minutes` or more, counted from the end of its last turn (not from the
  last message, so a long turn that has just ended is not rested) to the start of this one;
  and the context size the daemon last recorded for it (`usage.context`) is at least
  50,000 tokens (`context_reset::minimumColdContextTokens`). After a restart the daemon
  reads both from the journal, once for each conversation before the first turn its team
  starts: the newest turn end and the newest reported size after the thread began (its last
  context reset or provider change). A restart therefore no longer makes a large rested
  thread look warm (amended 2026-11-30). A thread whose size or turn end is in neither
  place, such as one from a provider that reports no usage, is never judged cold. Rewriting a cold cache of that size costs more than the briefing
  that replaces it: in three days of local transcripts, 184 of 243 Claude requests after more
  than an hour of rest rewrote about 190 thousand tokens each (35.4 million in all, about
  29% of the cache written), and Codex's cached share of input fell from 99.3% (under five
  minutes) to 48.2% (over an hour). The reasons are tried in the order `task_changed`,
  `threshold`, `context_size`, `cache_cold`, and the first that holds is journaled.
  The size reason uses the last reported request's context size. Set
  `context_reset_tokens` to 0 or a whole number from 100,000 to 1,000,000 through
  `team.create` or `team.update`. 0 is Native: it disables the size reason, here and for a
  parked context (ADR 0142), and leaves the turns, the rest and the change of task. Both
  threshold modes support it. Until 2026-12-23 every team had 150,000, which gives room
  before the observed 250,000-token tail; see the limits by role below.
  The rule runs at team-initiated turn boundaries, so a single long turn can
  exceed the threshold. Ordinary conversations keep their native threads because
  this reset depends on team policy and a team briefing to restore working context.

  The idle heuristic stays shared across providers. The Claude observations above
  measure cache writes after an idle, and the Codex observations measure cached
  input share. They do not establish equivalent cache lifetimes. Cursor and
  Copilot have no comparable local hit-rate or idle measurements. That evidence
  does not support separate idle settings by provider.

  An offline replay of 26 local Claude developer sessions (deduplicated by session
  ID, with requests deduplicated by assistant message ID) used 23,773 requests.
  Input context includes uncached, cache-read and cache-write input. At each
  non-meta user-message boundary excluding tool results, the model replaced the
  next request's context with that session's first-request size when the prior
  modeled request reached 150,000. It carried the removed context forward,
  reducing the offset when the recorded context shrank. Median context at
  requests 10 and 20 was 72,727 and 99,410 both before and after. The share over
  250,000 was 28.0% recorded (6,666) and 4.6% modeled (1,104), or 256.4 and 42.5
  requests per session. Mean total input context per session was 178.3 million
  recorded and 114.2 million modeled. This is a sensitivity estimate: the
  transcript boundaries approximate team wakes, the recorded trace already
  includes provider behavior, and a real reset can change later requests and
  cache costs.
- **Amended 2026-11-25 (T-9): the leader is never reset.** `context_reset::decide` returns
  no reason for a member whose role is `leader`, under every policy and idle, including
  `cache_cold` and `context_size`; the daemon writes no mark for the leader, and a stored
  leader mark is read and ignored. The fresh-context briefing is produced for developers and
  reviewers only. The leader's context stays bounded by sending it less: its digest holds at
  most 40 update lines and 8 KiB, the updates that need the leader first, and a longer
  backlog is summarised as "N older updates on tasks …, read them with `team_tasks`". Settings
  and wire (`context_reset*`) are unchanged and still govern the other roles. See
  [the batched delivery decision](2026-11-25-team-batched-delivery-and-leader-interrupt.md).
- **Amended 2026-12-23 (T-14): each role has its own context limit.** Three team settings, all
  in tokens and all 0 (Native, no team limit) or a whole number from 100,000 to 1,000,000:

  | Setting | Role | At the limit | New team |
  | --- | --- | --- | --- |
  | `leader_compact_tokens` | leader | compacts after a turn that ends above it (ADR 0139) | 150,000 |
  | `context_reset_tokens` | developers | starts fresh on a later wake (`context_size`) | 0 |
  | `reviewer_compact_tokens` | reviewers | compacts after a turn that ends above it, while the task it reviews is unfinished | 0 |

  A new team gets these defaults also from a client that sends none of them. A team saved
  without a field reads it as 150,000, the limit every role had, never as Native.
  `context_reset_tokens` once took any number up to 10,000,000: a saved value outside today's
  range still counts and may be sent back unchanged. A change applies from the next check (the
  end of a turn, or the next wake), never stops a running turn, and is one Update of kind
  `context_reset` whose text and `data` give the old and the new values (`leader_tokens_*`,
  `tokens_*` for the developers, `reviewer_tokens_*`, `turns_*`, `idle_minutes_*`, each `from`
  and `to`).
  While the team is planning (any kind: by pull request, Spec-driven or a round) the leader is
  Native: nothing compacts its turns, so the discussion with the user stays in its context. The
  saved `leader_compact_tokens` is not changed and applies from the first of the leader's turns
  that ends after planning; ending planning compacts nothing by itself. Developers' and
  reviewers' limits are not affected. The daemon advertises this as
  `teams.leader_limit_after_planning/1`, so a client says it only about an engine that does it.
- The leader interrupts a member with `team_member_interrupt {member, text, reason}` (T-11,
  decision 3 of that document). The daemon refuses every other role, the leader itself, a
  non-member and a paused team. A running turn of the member is stopped as the user's Stop
  does, but recorded as `turn.completed` with `reason: "leader"` and `stopped_by: "leader"`:
  the stall watcher and `cancelWait` treat it as a normal end, so the member's `team_wait`
  stays, and its managed background jobs and their wakes are untouched. That also holds for a
  stop kept while the turn is starting and sent after `turn.started`, and for a compaction
  (ADR 0139), which is a turn as well. A turn the user stops as
  well counts as the user's Stop, whichever came first. The message is
  stored urgent, first in the member's next batch, and starts that turn at once (one
  automatic turn). Task history of the member's open tasks and Updates get `leader
  interrupted <member>: <reason>` (`member_interrupted`); worktree and task state do not
  change. Receipt: `interrupted`, `message_id`, `delivery: "starting"`. At most 3 interrupts
  per member per hour (kept in memory, so a daemon restart resets the count); the fourth
  fails with `interrupt_limit`.
- The team keeps each member's context mark (`contexts`: its task, its native thread, and
  the conversation's turn count when it began) in the team document. Clients and `team_get`
  do not need it; `team_get` leaves it out. A reviewer's member entry instead names the
  unfinished task its current context belongs to, if any, in `unfinished_review_task`: the usage
  card reads it (ADR 0139). A thread the team has not seen, such as one a
  provider handoff began, is adopted as a new context, never reset.
- The reset takes the provider handoff's path (`SessionHost::startFreshContext`): the
  conversation's transcript is written to its handoff directory, the old thread is kept in
  `provider_threads` for scoped deletion, and the next turn starts without `resume`. The
  journal records `session.context_reset` `{reason, provider, task_id}`; one that cannot be
  journaled is undone. A transcript that cannot be written keeps the current thread, and
  the turn runs on it.
- The first prompt of the fresh context begins with a note that points at `transcript.md`,
  to read when needed and never to replay, and a team briefing of at most 4 KiB of UTF-8:
  the goal, the member's role and lane, its task (state, round, a short description, acceptance-criteria
  excerpts, and up to five recent history entries) or, for the leader, the first 20 open tasks, and `team_get` and
  `team_tasks` to read more. Like the handoff note, it is kept until the provider accepts
  that turn's `turn/start`; a pending provider handoff note replaces it. The task's reading
  list begins with `AGENTS.md` and includes up to seven unique relative file paths marked
  as inline code in the task description or criteria. It carries path hints only and
  never reads those files on the daemon's side. The briefing travels in the member's
  reset turn input, outside shared team prefix construction.

## Open points, fixed here

1. **A developer's working directory.** *Chosen*: a task owns its worktree. When a task
   is first assigned the daemon creates branch `team/<team-id>/t-<n>` from the head
   of the integration branch, in a worktree beside the repository as ADR 0111 places
   them (`<repository>-team-<team-id>-t-<n>`; since ADR 0123 §9 a new task's are
   `<type>/<slug>-t<n>` and `<repository>-<type>-<slug>-t<n>`), and
   re-points the owner's conversation at it with the worktree switch of ADR 0111 before
   the assignment turn starts. The task's worktree is the default checkout, not a
   prompt prohibition on required steps outside it. Existing permissions still apply.
   A handover re-points the new owner. The previous owner leaves
   the task's worktree only when its conversation stands in it: it goes to the task it
   works on, else to another task of its own, else back to the repository; a conversation
   that stands elsewhere is left alone. The move is stored with the handover
   (`relocations`). A conversation that cannot move during its turn leaves when the turn
   ends or before the team's next message to it, unless the task came back to it. The
   daemon makes the worktree off its event loop, and reads there what a hand to review
   needs (the worktree's status and the branch's commit). The command that asks for them
   (the user's `team.task.assign`, `team.task.handover` and `team.task.move`, a member's
   `team_task_assign`, `team_task_handover` and `team_task_update`) is answered when git
   has answered, and is checked then against the team as it has become. A command that
   would be refused asks git nothing, and one worktree is asked for a task however many
   commands wait for it. A worktree made for a command that was refused meanwhile stays
   with the task, because its path and its branch are taken. The worktree switch of
   ADR 0111 that follows still lists the repository's worktrees on the event loop, as the
   user's own switch does. *Rejected*: one
   worktree per developer switching branches — a handover would have to move
   uncommitted work between worktrees, and a developer could carry it into the wrong
   task.
2. **The automatic-turn budget.** *Chosen*: a team may start a **budget of automatic
   turns** of its members since the user last acted on it (created, resumed or answered a
   decision). When it runs out, the team pauses itself and raises one decision:
   "Continue (N more turns)" or "Stop", N being the team's own budget.
   - *Where the number comes from* (2026-11-12): the daemon keeps one global value,
     **40** until the user changes it in Settings → Teams (`team.settings.get` and
     `team.settings.update`, feature `teams.settings/1`, kept in the journal's
     `team_settings` table). A team created without `turn_budget` (an older phone, an
     agent, a client that sends none) takes it; New team shows it and lets the user send
     the team's own. Changing the global value changes no existing team.
   - *A running team*: `team.update {turn_budget}` (also from a paired phone) changes the
     team's own budget. It applies from the next automatic turn and the turns already used
     stay counted. A budget that leaves turns withdraws the open "used its N automatic
     turns" decision and resumes a team the budget paused; one that leaves none changes the
     number and keeps the pause. A team the user paused stays paused. The change is an
     Update of kind `turn_budget` (`data: {from, to}`).
   - *Range*: a whole number from **5 to 200**, the same for the global value, for
     `team.create` and for `team.update`. Anything else (4, 201, 7.5, a string) is refused
     with `invalid_payload` and "Automatic turns are a whole number from 5 to 200.";
     the desktop says the same words in the form, the team's dialog and Settings before
     sending. 5 keeps a team able to do a round of work; 200 keeps a forgotten team from
     running for days unattended. A value outside the range found in the journal counts as
     none (40).
   - *No limit* (2026-12-25): `turn_budget: 0`, in the same three places, is a team that
     never pauses for its turns. They are still counted and shown ("312 automatic turns
     used, no limit"), and the user's own pause holds the team as before. It is a choice of
     its own in New team, in the team's Automatic turns and in Settings → Teams, never the
     default, and a typed 0 is still refused: nothing stops a forgotten team without a
     limit. Taking the limit off a team its budget paused resumes it; setting a number
     again counts the turns already used.
   Inside a team the budget is the only limit on automatic turns. A turn that teammates'
   messages start (`agents_send` from one member to another) counts once against the
   budget, as a turn the team starts does; the loop guard of ADR 0027 (hop 6, 30 turns a
   chain, 20 an hour) does not apply to messages from the team or between its members. A
   member's message that finds the team paused or its budget used up is held as
   `team_paused` or `team_budget`; Continue or Resume delivers it, in order, together with
   messages an earlier build's loop guard held inside the team. A turn only the team
   started begins a new exchange, so what it sends outside the team is guarded from hop 1.
   Messages to or from conversations outside the team keep the loop guard. `paused` holds
   every team message until Resume, in order; a running turn is not interrupted.
3. **How the daemon knows a task is merged.** *Chosen*: the task's head commit is an
   ancestor of the integration branch (`git merge-base --is-ancestor`), checked when a
   member's turn ends and when a client reads the team. No hosting service is called, so
   a merge made outside the app is noticed the same way. The daemon asks git off its event
   loop (as it does for the lane check of §4): the read that asked is answered with the team
   as it is, and the merge follows as a `team.changed` event. One question is open for a team
   at a time, and its answer is applied only to a task that is still as it was asked about.
   An answer about an integration branch the team no longer has is dropped and asked again. The same check compares the
   branch with the commit that was reviewed: a ready task whose branch moved goes back to
   Blocked to be reviewed again, and one merged with commits after its review is done
   with a `merged_unreviewed` update to the leader. *Rejected*: pull request state
   from GitHub — it needs credentials and a network, and is not the branch that matters.
   *Amended (T-38)*: a task gets a head commit only from a commit made on its own branch
   after its base. At a hand to review the daemon reads the branch; its tip is the task's
   head only when it differs from the base, has the base as an ancestor, is not contained
   in the integration branch and is not the head another task was handed in at. A worktree
   checked out at its base, at the integration branch or at another task's commit therefore
   gives the task no head, and its review gets no diff of another task: the diff runs from
   the integration branch to the commit handed in, and a branch still at its base sends
   none. When git cannot read the branch or its ancestry the hand to review is refused with
   `git_unavailable`, to be tried again. Without a head of its own it is refused with
   `no_commits`, unless
   the task records its pull request: work done in another worktree or repository is
   handed in with `team_task_update {state: in_review, pull_request, head_commit}`. The
   daemon records `head_commit` (7 to 40 hexadecimal characters, optional) as the task's
   head and a `handoff` history entry, and the review request names the pull request and
   that commit instead of a diff. Git's rule makes a task done only when its branch has
   commits of its own (its tip is not the base) and it was handed in at one of them; a
   branch at its base, an empty or unknown base, or a task with an open pull request is
   never done because the integration branch contains it.
   *Amended by [ADR 0118](0118-team-tasks-done-by-pull-request.md)*: a task that records a
   pull request is done when the remote says it is merged, from any open state; the
   ancestor check counts only a branch with commits of its own and also accepts
   `origin/<integration>` after a fetch; the leader can close a task with
   `team_task_close`.
4. **Storage shape.** *Chosen*: three journal tables. `teams` keeps one JSON document
   per team (settings, members, tasks with criteria and history, decisions, the id
   counters) with its repository, revision and times; the id is
   `INTEGER PRIMARY KEY AUTOINCREMENT`, so it is never reused. `team_members` maps a
   session to its team with the session as primary key, so "at most one team" is a
   constraint of the database. `team_updates` is the append-only log with a digest
   mark. A team is small (at most fourteen members, tens of tasks) and always changes as a unit
   under one revision, so a document avoids six join tables and keeps every change
   atomic. Deleting a team deletes its three kinds of rows. Delete team… also offers
   "Also delete its conversations", on by default (T-69); unticked, they and their history
   stay. When a done task
   records a worktree, the dialog also offers "Also remove the worktrees of its merged
   tasks", on by default (T-10). The desktop then sends `remove_worktrees: true`, and the
   daemon removes each done task's worktree before it deletes the team. It goes through the
   single removal of §10, one after another, so `git worktree remove` runs without force and
   then `git worktree prune`, and an idle conversation in the folder moves to the main
   checkout. A worktree is kept, with its reason, when it has uncommitted or untracked
   changes, has commits on no remote branch, has a conversation running in it, or an open
   task also works in it. The team is deleted after the last one either way. The answer
   lists `worktrees: {removed, kept: [{path, reason}], notes}`, and the desktop shows the
   kept ones with their reasons. The phone's `team.delete` removes no worktree and deletes
   no conversation.
   - **Deleting the conversations (T-69)** is the engine's work: `team.delete` with
     `delete_conversations: true`, feature `teams.delete_conversations/1`. The order is
     stop, delete the team, delete the conversations.
     - From the request on, the team wakes nobody, raises no decision and starts no turn;
       commands on it are refused with `team_deleting`, a message to one of its
       conversations with `session_deleting`.
     - Each member's turn (waiting for an approval or an answer too) is interrupted and its
       background work stopped, with up to 30 seconds for all of them to end.
     - The team, its worktrees as above, and the list of conversations still to delete are
       committed together; the conversations are then deleted as the conversation's own
       Delete does, each reported as `session.deleted`. An engine stopped before that
       commit has the whole team at its next start; stopped after it, it deletes the rest.
     - A conversation whose work does not end in time stays, outside any team, and is named:
       the answer has `conversations: {deleted: [session_id], kept: [{session_id, title,
       reason}]}`, and the desktop lists the kept ones.
     - With an engine without the feature the desktop deletes them itself after
       `team.delete`, and the box is off and unavailable while a member runs a turn.
   - **Choosing the worktrees (T-69)**, feature `teams.delete_worktrees/1`, for the desktop
     on this computer only.
     - `team.worktrees.list` (`{team_id}`) answers every linked worktree the team leaves:
       those of its tasks in any state, archived ones too, and the ones its members work in,
       never a repository's main checkout. Each row has `path`, `branch`, `task_id`,
       `task_state`, `title`, `session_ids`, `size_bytes`, `uncommitted`, `unpushed`,
       `blocked` and `mark`, read off the event loop. A worktree that cannot be read is
       `blocked`, never clean; so is one that is locked, in use by a process, shared with a
       conversation or task outside the team, holds a submodule or another repository, hides
       files in its index, or has commits on no branch.
     - `team.delete` then takes `worktrees: [{path, mark}]`, with or without
       `delete_conversations`. After the members have stopped, each is read again just before
       it goes and is kept, with the reason, when its `mark` differs (new commits or changed
       files), when it is `blocked`, when a conversation that stays works in it, or when a
       member that did not stop owns or reviews its task. Only a ticked worktree loses
       uncommitted files; branches and their commits always stay. Worktrees not named stay.
       One already gone is passed over, so deleting again after a restart midway succeeds.
     - The answer's `worktrees` has the `removed` paths and the `kept` ones of those named.
     - `remove_worktrees: true` and the cleanup after a merge keep the rules above.
   - A **deleted** conversation leaves its team: a developer as if removed (its open
     tasks become unassigned); for the leader or the last reviewer the team is paused and
     a decision names the empty role; one of several reviewers leaves as if removed.
   - **Archiving** a member is refused with `team_member`.
   - A **fork** of a member is not a member.
5. **The first plan.** *Chosen*: the leader's first list of tasks waits for the user as
   one decision, "Start these N tasks?". Assignments made before it is answered are
   recorded and held; "Start" releases them. Any other answer goes to the leader, and
   the question is raised again when the leader's turn ends, until it is "Start". Later re-plans are logged only, because
   only the first plan fans out to every developer at once.

## Prompt-prefix reuse across providers

Keep the FaifoCode-controlled prefix stable within each **(provider, role)** pair.
Put stable policy and tool definitions first, in a deterministic order. Put
conversation identity, team name and goal, lane, worktree, task and delivery
state after the shared material. Keep role permissions and instruction
precedence intact. Group measurements further by model, tool configuration,
client version and account or endpoint. Treat reuse across members as possible
only where their rendered prefixes and provider cache scopes match. Apply the
provider-specific evidence and measurement rules in
[ADR 0021](0021-economic-compact-window.md#agent-cli-cache-evidence).

On the audited Codex path, [`SessionHostTurns.cpp`](../../apps/daemon/src/runtime/SessionHostTurns.cpp)
sets `developerInstructions` on `thread/start` and `thread/resume`.
[`CodexAdapter.cpp`](../../apps/daemon/src/providers/CodexAdapter.cpp)
adds applicable browser and response guidance before forwarding those parameters.
This is FaifoCode host guidance. Codex's repository `AGENTS.md` discovery is
independent. Turn input carries dynamic deliveries and handoff material.
[`SessionHostAgents.cpp`](../../apps/daemon/src/runtime/SessionHostAgents.cpp)
and [`AgentInstructions.cpp`](../../apps/daemon/src/agents/AgentInstructions.cpp)
now assemble the same host guidance for members of the same role. The first
turn's input carries the conversation number and team settings. Previously the
routing instructions included the number and team-specific text. Worktree
instructions, tool availability and provider context can still affect reuse.
See [the architecture notes](../architecture.md) for the lifetime of the
settings snapshot and the ACP history-load fallback.

A member switch uses the fresh native context and transcript handoff of
`session.start_turn`, including on a switch back. A whole-team switch
(`ee7db064`) schedules that same handoff for each eligible member's next turn.
Budget for cold destination input or a cache write for each changed member,
plus handoff processing and output. For a whole-team change, sum those costs
over the members that actually switch. Include any destination request that
reads the handoff transcript and use the destination payer's rates when known.
A matching destination prefix may already be warm, so the cold estimate is a
planning assumption. Members that keep their provider have no switch cost.

## Protocol

Features `teams/1`, `teams.tasks/1`, `teams.settings/1`, `teams.storage/1` and
`teams.cleanup/1` (T-23) in
`daemon.hello`. Requests, for
trusted local clients only (`forbidden` otherwise; agents use the tools below):
`team.settings.get`, `team.settings.update` (`{turn_budget}`; both answer
`{settings: {turn_budget, turn_budget_minimum, turn_budget_maximum, turn_budget_default}}`;
a `turn_budget` of 0 is no limit),
`team.list`, `team.get`, `team.create`, `team.update`, `team.delete`,
`team.member.add`, `team.member.join`, `team.member.update`, `team.member.remove`,
`team.provider.set` (below),
`team.task.list`, `team.task.get`, `team.task.create`, `team.task.update`,
`team.task.assign`, `team.task.handover`, `team.task.move`, `team.task.criteria.set`,
`team.task.step.add` (`{team_id, task_id, step: {title, kind, criteria}}`),
`team.task.step.remove` (`{team_id, task_id, step}`, the step's index from 0; see
`2026-12-09-team-task-steps.md`),
`team.task.findings.close` (`{team_id, task_id, findings: [{id, status: accepted |
handed_over, task?, criterion?}], note}`; the user closes open review findings of any
severity, see `2026-12-08-owner-controls-team-tasks.md`),
`team.decision.list`, `team.decision.answer`, `team.worktrees.list` (above), `team.storage.get` (`{team_id}`; answers
`{storage: {free_bytes, level, warn_bytes, stop_bytes, worktrees: [{task_id, title, branch,
path, size_bytes}]}}`, `free_bytes` and `size_bytes` null when unknown, `level` `low`,
`stop` or empty), `team.worktree.remove` (`{team_id, task_id}`; answers `{team, note}`) and
`team.worktree.cleanup` (`{team_id, task_ids}`; answers `{cleanup}` at once, T-23), §10. The
storage answer also carries `cleanup` and, on a worktree a run holds, `removal`; clients that
do not know them ignore them, and the notice `team.storage.changed` (`{team_id}`).
These are on the desktop wire only, not on the remote team path. Events `team.changed` (the team and its
revision) and `team.removed` go to every local client.
T-4: a local `team.member.add` may name several developers at once with `developers:
[{name, lane?}]` (one to the room left of five) instead of `name` and `lane`; they share the
request's `provider`, `model` and `effort`, and a lane left empty takes the developer's name.
Every one is checked before any conversation starts: a name the team or the request already
has, or a developer's lane it already has, is refused with `invalid_payload`, and more than
the room left with `team_full`. A conversation that cannot start discards the ones started
and answers `member_unavailable` saying whose it was; none joins. Otherwise all join in one
change: one revision of the team's members, one `member_added` update each. T-18: a paired
device sends `developers` too (§4 of ADR 0116).

`team.create` takes `execution_policy` (`read-only`, `ask` or `full`; `ask` when absent):
what the leader and the developers may do without asking. `full` needs
`risk_acknowledged`, as it does for one conversation (`execution_policy_denied` otherwise). It is the execution policy of
those conversations when the team starts them, at creation and for a developer added
later; the user changes one member in its conversation. A Claude reviewer is not in it:
its review turns run under the verify profile whatever its conversation's policy is (ADR
0067). A Codex or Cursor reviewer is started with `full` when the team's policy is `full`,
and is refused otherwise (faifocode#295).

`team.provider.set` (T-2) moves members to another agent:
`{team_id, provider, model?, effort?, members?, execution_policy?, risk_acknowledged?,
expected_revision?}`, `members` being
session ids (every member when absent). It is fenced on the team's settings and members.
The whole request is refused, recording nothing, when the provider is unknown
(`invalid_payload`), not installed (`provider_unavailable`) or last reported a sign-in
failure (`provider_not_ready`: signed out, expired sign-in or rejected API key, ADR 0110;
a reached limit does not refuse it), when a chosen member is not on the team
(`not_member`), and when a chosen reviewer could not review on that provider
(`reviewer_unsupported` with `role` and `session_id`): a Codex or Cursor reviewer, or a
leader that reviews because the team has no reviewer, needs the team's Full access. The request gives it only when it carries `execution_policy: "full"` with
`risk_acknowledged: true`, the acknowledgement `team.create` asks for (T-3): without it the
request is refused with `execution_policy_denied`, and any other `execution_policy` with
`invalid_payload`. Full access is the team's, not the reviewer's: the team's
`execution_policy` becomes `full` in the same change as the switch, with an
`execution_policy_changed` update, and every member but a reviewer keeps a
`pending_policy: "full"` in the team's document that its conversation takes when its next
turn starts (a running turn keeps its permissions; a reviewer takes Full access as a
Codex or Cursor reviewer, and a Claude reviewer keeps its read-only reviews). Nothing is granted when
the request is refused or when every chosen member is skipped. Each
chosen member then gets a result `{session_id, name, role, status}`: `pending` with
`applies` (`next_turn`, or `after_current_turn` while a turn runs or waits for an
approval), `unchanged` (already on that provider, and every model or effort given is the one
it has; a waiting switch is withdrawn), or `skipped`
with `error_code` and `reason` (`session_not_found` for a member whose conversation no
longer exists). A member whose conversation moved to another worktree moves like any other:
the handoff starts a fresh native context in the worktree the conversation is in now, on
every provider. Cursor and Copilot are told the working directory only when their ACP
session starts, so a later move of such a conversation also starts a fresh context of the
same provider in the new worktree (`session.context_reset` with reason `worktree_changed`,
pointed at the transcript); the move is refused with `session_busy` while one of their turns
runs. For a developer or reviewer of a team, that fresh context waits for the next turn: the
team's rules (§11, ADR 0142) decide first, and a task change parks the thread in the
worktree it left and resumes the thread the member had in the task's worktree. Only when they
neither reset nor resume does the turn start fresh with `worktree_changed`. The fresh context a
handoff begins is the member's context for the task of the next team turn, so that turn
neither resets it nor mistakes it for the unnamed thread of an earlier reset.
A pending switch is the member's `pending_switch {provider, model, effort, requested_at}` in the team's document, so `team.get` shows it and it survives a
restart; a newer request replaces it, and choosing the member's current provider
withdraws it. No turn is interrupted: the member's next turn, whoever starts it, runs on
the new provider through the provider handoff (a fresh native context, pointed at the
conversation's `transcript.md`). A model or effort not given is the new provider's
default; the previous provider's model is never carried over. A reviewer moved to Codex
takes the team's Full access, one moved away from Codex a conversation's default. When
the switch can no longer apply at that turn (the member moved to a worktree, the
provider signed out, the team lost Full access), the member stays on its agent and an
actionable `provider_switch_dropped` update says why. The switch is looked at only for a
turn the member can take and is recorded only once that turn is accepted: a refused
`session.start_turn` (busy, stale generation, journal error) leaves it pending, and the
accepted turn's `session.configuration_changed` names the model, effort or policy the
switch changed. Without `members` the provider
also becomes the team's `provider`, the agent a member added later without one starts
with; `team.create` sets it when every member runs on one provider. Updates
`provider_set` and `provider_switched` record the change and each member's move.
The phone sends the same request (ADR 0116 §4) and reads the results.

The newest choice the user makes wins, wherever it is made, and only for the member it is
made on (T-59, 2026-12-28):

- An agent chosen in a member's conversation is sent at once as `team.provider.set` with
  that conversation as the only member. The desktop keeps no copy of its own, so a later
  change of the whole team is never undone by it. The desktop sends it only when the user
  picked a provider, model or effort (the running one included), never by comparing values;
  a compact window or permission change alone stays on the running conversation and leaves
  a pending switch waiting. A refusal leaves the conversation on its
  agent and shows the reason. A compact window changed at the same time is applied to the
  running conversation and stays across the move; from an agent without one, set it after.
- A model or effort changed with `session.configuration.apply` withdraws the member's
  pending switch. Permission or compact window changes alone do not.
- A composer may send an agent with every turn, possibly one asked for earlier, so the
  options of a `session.start_turn` never cancel a pending switch on their own. With
  `options.agent_chosen: true` (the user chose with this turn, as a paired device may), the
  turn's provider (the pending one when omitted), model and effort win, also on the same
  agent or back to the running one, and the pending switch is withdrawn. With nothing
  pending, a turn that names another agent runs on it, as before. A reviewer is refused with
  `reviewer_unsupported` as for any switch.

`team.create` and `team.update` take `context_reset_turns` (0 or 4 to 100),
`context_reset_idle_minutes` (0 or 5 to 1440), and `leader_compact_tokens`,
`context_reset_tokens` and `reviewer_compact_tokens` (each 0 or 100,000 to 1,000,000);
`team.update` also takes `context_reset` (`task_and_threshold`, `threshold` or `never`).
Anything else is refused with `invalid_payload` and changes nothing. The team's document
returns all six (§11). A daemon that takes the limits by role advertises
`teams.context_limits/1`, so a client knows before it creates the first team. These are local
commands. The phone's `team.create` and `team.update` are
unchanged, so a phone creates a team with the defaults.

`team.create` and `team.update` take `max_rounds` (1 to 5; 2 when absent),
`review_place` (`board` or `pull_request`; `board` when absent) and `developer_fixes_minor`
(`true` or `false`; `true` when absent), and the team's document returns all three (§2). An
engine from before 2026-12-23 ignores `developer_fixes_minor` in `team.create` and makes the
team with it on; the team's Review settings then turn it off. These are local commands; the
hosted service contract and the phone's `team.update` are unchanged, so a phone creates a team
with two rounds on the board and developers closing minor findings. The
phone's team summary carries `max_rounds` read-only (T-53, ADR 0116).

Errors: `role_taken`, `role_required`, `team_full`, `last_developer`,
`already_member`, `other_repository`, `reviewer_unsupported`,
`team_member`, `not_member`, `team_not_found`, `teams_unavailable` (the journal could not be read, so no
team request is served; ask again), `task_not_found`, `invalid_transition`,
`not_owner`, `role_forbidden`, `dependencies_open`, `dependency_cycle`,
`uncommitted_work`,
`decision_closed`, `invalid_payload`, `worktree_not_removed` (§10, with the reason in
words).
A team's integration branch is a name git accepts (`git check-ref-format --branch`) and
never one that reads as an option; a team that has one changes it, not drops it
(`invalid_payload`). Every branch the daemon hands to git follows `--end-of-options`, and
paths are read with `-z`, so a path is spelled as it is.

Agent tools in the faifocode_agents server, served only to members: `team_get`,
`team_status`, `team_tasks`, `team_task_update` (developer, own task), `team_wait` (leader and
developers), `team_task_create`,
`team_task_assign`, `team_task_handover`, `team_task_criteria`, `team_task_close`
(ADR 0118), `team_lane_set`, `team_repository_set` (ADR 0123),
`team_decision_raise`, `team_decision_withdraw` and `team_member_interrupt` (leader). `team_task_create` takes an
optional `repository` and `integration_branch` for a task that works in another repository
than the team's (ADR 0123). A call by the wrong role names
the role that may.

`team_tasks` (T-36) answers in shapes bounded for a model's context:

- No `task_id`: `tasks`, one row per task: `id`, `title`, `state`, `round`, `owner`
  (`{number, name}` or null), `lane`, `depends_on`, `pull_request`, and `question` when
  blocked. `open: true` leaves out done tasks; `mine: true` keeps the caller's own and
  reviewed tasks.
- `task_id`: the task with its description and criteria and its newest 10 history entries,
  or `history_limit` (1 to 50) entries from `history_start`, with `history_total` and
  `history_start`; each entry carries its index as `entry`.
- `task_id` and `entry`: `{id, entry, history_total}`, that entry uncut, including a text
  the document keeps cut (ADR 0115, whole texts).

For a live status question, members call `team_status`. It reads the same team
revision as the board, state counts across all tasks, and a page of compact task
rows with unfinished tasks first. Rows include task history timestamps, PR and
review metadata, blocking reasons, and the owning or reviewing conversation's
current activity when applicable. Recent Updates contribute event kinds and
whether attention is still pending. The page defaults to 15 rows, caps at 20,
and returns `next_offset` when more remain. This read neither consumes Updates
nor starts a turn. Use `team_tasks` for criteria and history.

## Consequences

- The daemon, not the prompt, enforces every role rule; role instructions only explain.
- A paired phone reads and changes teams as ADR 0116 says: the daemon advertises
  `teams.remote/1`, answers sealed `team.*` mailbox commands through the same
  `TeamCoordinator` rules, and adds a `team` field to the sealed session metadata.
- An older client without `teams/1` shows the members as ordinary conversations, and
  unknown message kinds (`assignment`, `digest`, `decision`) as plain text.

## Alternatives considered

- **Teams in the desktop only.** Rejected: a team must survive a restart and every
  client must see the same one; the conversations it coordinates live in the daemon.
- **Status by agent messages.** Rejected: it is what a team replaces; every status
  message started a turn somewhere.

### Evidence-gated routing foundation (ADR 0129)

[ADR 0129](0129-evidence-gated-team-routing.md) adds a daemon policy model/API for
leader-only advice, verified low-risk developer-to-leader routing and conservative
developer-to-reviewer routing. It does not change the existing handoff/reviewer
engine or expose an agent/UI method yet; the default evidence adapter grants no
exception. Merge, completion and user approval remain separate.

### The agent each role starts on (28 December 2026)

New team and Add a developer or reviewer start each role on an agent chosen by role from the
models the computer lists, instead of each provider's default model. The leader and the
reviewer take a middle model, at effort `xhigh` and `high`; developers take one tier below, at
`medium`. A team's cost is mostly its developers, while planning and review decide its result.

| Provider | Middle | One below |
| --- | --- | --- |
| Claude | Opus | Sonnet |
| Codex | Sol | Terra |
| Antigravity | Hydrogen | Helium |
| Cursor, Copilot | Opus, Sol, Hydrogen, Grok, in that order | Sonnet, Terra, Helium, Composer |
| Grok Build | newest Grok | the same model at lower effort |

Cursor is retired (ADR 2026-12-25) and is never offered, so its row applies to Copilot today.

- **Model.** A line name matches a whole part of the model id (split at `-`, `.`, spaces and
  brackets). Hidden models are left out; a name without a version comes first, else the highest
  version compared as numbers (release dates do not count), then the plainest id. With no model
  of the role's lines, the provider's default model.
- **Effort.** The role's effort, else the highest the model has below it, else its lowest; empty
  when the model has none. `extra-high` is `xhigh`, and a `-fast` effort is never chosen.
- **Provider.** Claude leads and reviews. Developers take another ready provider (Codex, Cursor,
  Copilot, Antigravity, Grok Build), else the leader's. Without Claude the leader takes the
  first of Codex, Antigravity, Cursor, Grok Build and Copilot, and a reviewer exists only with
  Full access, on a provider that may review, other than the developers' where possible.
- A role the user has not chosen follows a newer model list and a change of permissions; a
  chosen one stays. Choosing another provider for a role fills that role's model and effort.
  Change provider, of a team or a conversation, still takes the provider's default.

The rules live in `apps/desktop/src/teams/TeamAgentRules.{h,cpp}`; other clients check theirs
against `tests/fixtures/team-role-agents-v1.json`.

### Related tests per task, the full suite once (28 December 2026)

Members and reviewers run only the tests related to their change. The full suite runs when the
user asks, or once when the team runs out of work (every task done, or the rest blocked on the
user): the leader runs it on the integration branch with every merge, hands new failures to
members and reruns only the failed and related tests afterwards. This is in every team's role
instructions and in the goal-reached notice, and it satisfies a repository rule that asks for
the suite on every change. The reason is cost: a full run per task takes long, competes for the
build machines across members and repeats on each review round, while related tests per task
and one run on the merged result check the same code. Affected builds, secret scans, required
pull request CI, release gates and P0/P1 findings are unchanged.

### The full suite on a promotion pull request (30 December 2026)

This amends the previous section. A repository may already run its full suite in CI on a
promotion pull request, from the integration branch into the next branch. When the
repository's own instructions say so, the leader of a team that runs out of work follows that
process and does not run the suite itself: it opens the pull request and waits for its checks.
If one fails, it closes the pull request, new failures become tasks fixed through the
integration branch, and a new promotion follows. The repository's instructions authorize opening
and closing that pull request; merging it stays with the user. In every other repository the
leader runs the suite once on the integration branch, as before.

The leader reads this from the repository's instructions; there is no team setting and the
daemon does not detect it. The role instructions and the goal-reached notice name both cases.
A second local run would repeat what the promotion checks on more systems.
