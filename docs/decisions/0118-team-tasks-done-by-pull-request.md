# ADR 0118: A team task is done when its pull request is merged

Status: accepted (2026-11-12). Amends ADR 0114 (open point 3 and §6).

Amended by [ADR 0134](0134-exact-head-task-completion.md): a merged PR now needs
exact-head acceptance and trusted repository/branch/base facts. A leader's URL
or hash requests verification and no longer closes a task by itself. The original
unconditional rules below describe the historical contract, not an exception to
the current review gates. Explicit user override is audited separately.

## Context

ADR 0114 decides that a task is done only when local git says the team repository's
integration branch contains the task's branch, and it rejects asking the hosting service.
Teams that merge through pull requests showed three faults:

- A merge through a pull request is invisible while the local integration branch lags the
  remote, so a whole team finished with no task done.
- When the work lives in another repository than the one the team is registered on, the team
  branch has no commit of its own: its head is its base, which every integration branch
  contains, so the task was done the moment it was ready while its pull request was open.
- A dependent task is refused with `dependencies_open` until its dependency is done, so with
  the first fault nothing that depends on merged work could start.

The leader had no way to close a task either.

## Decision

1. **A recorded pull request decides.** A task that records a pull request URL becomes done
   when that pull request is merged on the remote, from every state that is not done (To do,
   In progress, In review, Ready, Blocked), whatever repository it is in. A squash or rebase
   merge counts like a merge commit. The `state` history entry and a `merged` entry name the
   pull request and the merge commit (`data: {pull_request, merge_commit}`). The task's open
   merge decisions are withdrawn, it leaves the review queue, and a review of it in flight is
   forgotten, so the reviewer's late answer changes nothing.
2. **The probe.** The daemon asks with the GitHub command line tool, the tool the app's agents
   already sign in with. One `gh api graphql` request reads the pull requests of a repository
   on github.com, with every field `gh pr view` gives. What it does not answer for (another
   host, a pull request GitHub does not have, an error in the answer, more than 100 checks) is
   read by itself with `gh pr view <url> --json state,mergeCommit,...`, and only that read says
   that a pull request cannot be read, in other words when GitHub has no such pull request than
   when nothing is known of it. A review or comments GitHub failed to give are not read as
   "none". Both answers go through one parser and the same
   comparisons. A pull request has its checks and workflow runs only when its repository, head
   branch and base are a task's. The runs come from `actions/runs`, the only answer with a
   run's attempt, and are kept for up to 10 minutes while the batched answer names the same
   runs with the same states, conclusions and times of change. It runs on a worker of
   its own, apart from git's, so a slow network holds no merge check, review diff or
   worktree. Each request has 15 s and a check 45 s, of which the batched requests take at most
   15 s; the first single request that does not answer ends the requests, and the pull requests
   not asked wait for the next check (they are not errors). What a batched request said of
   those is still used, and marked as cut short while their checks or runs were not asked for.
   A daemon that stops ends the
   check at once. The origin each pull request is compared
   with is read on a worker as well, never on the event loop, and is kept for 30 s, so the
   checks of every team that fall together read a repository once. Prompts are disabled, it
   runs in the team repository's directory and never touches a checkout. It sits behind `TeamHostPort::askPullRequests`, which the tests
   fake. **Without it** (no `gh`, signed out, offline, an unknown URL) every pull request is
   unknown: no task moves, the task's history and Updates say why once, and say it again only
   when the reason changes. The leader then closes the task by hand (point 5). A closed,
   unmerged pull request is said once as well, actionable for the leader; the task stays.
3. **Bounds.** A check asks at most 20 distinct pull requests, each once however many tasks
   share it. The pull requests are taken in sorted order, wrapping around, and a check
   starts where the last one stopped asking: after its page, or at the first pull request
   its requests left out or cut short. A pull request that never answers ends them, so it is asked
   again only after every other one was; each check asks at least one, so every pull request
   is asked within as many checks as there are. A team is asked at most once a minute.
   Checks run when the team is checked for merges (a member's turn ends, a client reads the
   team), every 2 minutes on a timer, and once after the daemon loads, so work merged while
   the board lagged or the daemon was stopped is reconciled.
4. **Git's rule is narrowed.** The ancestor check of ADR 0114 still makes a Ready task done,
   now only for a task that records no pull request, and only when the task's branch has
   commits of its own (its head is not its base). A task with a pull request is the pull
   request's alone: its branch can be contained without its work being merged, after it took
   in the integration branch or when the work is in another repository. Before
   asking, the daemon fetches the integration branch from `origin` into
   `refs/remotes/origin/<integration>` (at most once a minute per repository, no tags, no
   `FETCH_HEAD`, prompts off and ssh in batch mode unless `GIT_SSH_COMMAND` is set), and
   accepts the local or the remote-tracking branch. The fetch
   changes no local branch, no checkout and no file.
5. **The leader closes a task by hand.** `team_task_close` takes the task, the evidence (a
   pull request URL or a commit of 7 to 40 hexadecimal characters) and a note. Every other
   role is refused with `role_forbidden`. A `closed` history entry records who closed it,
   the evidence and the note.
6. **Dependencies.** A task done by any of these ways satisfies its dependents at once; the
   leader does nothing more.
7. **Contract.** The new entries are ordinary history entries `{at, actor, kind, text}` of
   ADR 0116, with new `kind` values `merged`, `closed` and `pull_request`, and an Updates kind
   `pull_request_unchecked`. No field is added; clients that show history as text show them.

## Consequences

- Teams that merge through pull requests reach done, and their dependents start, with no
  action by the leader. A task with an open pull request and an untouched team branch stays
  where it is.
- The daemon now calls a hosting service when a task records a pull request URL. It uses the
  user's own `gh` sign-in; it stores no credential.
- A daemon without `gh` behaves as before for local merges, says once why it cannot check a
  pull request, and relies on the leader's tool.

## Amendment (T-3): pull requests a workflow opens

8. **Linking.** A task that has work (In progress, In review, Ready or Blocked), a branch and
   no recorded pull request is looked up at each pull request check. GitHub is asked for the
   open pull requests of that branch in the task's `origin` repository
   (`gh api repos/<owner>/<name>/pulls?state=open&head=<owner>:<branch>`), on the same worker
   and bounds as the probe. When a repository has several such branches, one GraphQL request
   asks for all of them, without the pull requests of a fork's branch, and a branch it does not
   answer for whole is asked by itself. A pull request is recorded on the task when it is the only one that
   - is open (a closed or merged one may come from an earlier use of the branch name),
   - is in the task's repository and comes from the task's branch in that same repository,
   - goes into the task's integration branch, and
   - has a head commit on the branch as it is here: the branch's tip, one before it (commits not
     pushed yet) or one after it (the branch was brought up to date elsewhere).

   It then gets a `pull_request` history entry and an actionable `pull_request_linked` update
   that wakes the leader. The daemon does not choose between several, and does not link one it
   lacks the facts to check: an actionable `pull_request_unchecked` update says once why and what
   to do. One whose repository, branches or head commit are not known may be the branch's too, so
   beside it no other one is linked either. Pull requests from forks are passed over without a
   word, whatever their branch is called. A branch with no pull request yet is not a problem and
   is not told. An answer that comes after the task's repository, its `origin`, its branch or the
   integration branch changed is dropped, and the next check asks again. When GitHub does not
   answer, the task's history says so once, nobody is woken, and the next check asks again.
   Without `gh`, or with an `origin` that is not the address of a repository on a host, such as
   an alias from an SSH configuration, nothing can be looked up: the leader is woken once, not
   for each task, and told to repair it or to record the pull request by hand. A repository
   without any `origin` is meant to be local: the task's history says so and nobody is woken. A
   pull request someone recorded is never replaced. From then on the task is checked like any
   recorded pull request.
9. **State changes.** A pull request open again after it was closed without merging adds a
   `pull_request` history entry and an actionable `pull_request_changed` update. Merged and
   closed already wake the leader (points 1 and 2).

## Amendment (T-29): the check before a merge is offered

11. **The pull request carries the accepted work.** A Ready task that records a pull request is
    offered for merging, to the leader or as the user's decision, only after an answer about that
    pull request that was asked for once the task was Ready. It must meet what a merge has to
    meet to make the task done: open, not from a fork, in the repository the task was accepted
    in, from the task's branch, into the integration branch and at the accepted commit.
    Otherwise, or when it cannot be read (no `gh`, signed out, offline), the task stays Ready
    without an offer, an actionable `pull_request_unchecked` update says once why and what to do,
    and the next check asks again. Work that belongs in another repository or on another branch
    is for the user to merge; they are then asked whether to close the task, as before.
12. **It stays true.** An offer, and a permission given with it, is withdrawn when a later check
    reads the pull request closed or no longer as in point 11, and when another pull request is
    recorded on the task. Open again or replaced, it is offered again, and the user is asked
    again. A check that gets no answer withdraws nothing. When the user lets the leader merge,
    their answer alone permits nothing: the leader is told to wait, the pull request is read
    again, and only an answer that meets point 11 gives the permission, with a `merge_ready`
    update. Until GitHub answers the permission waits, also over a restart. The message that
    offers the merge names the command with the accepted commit, `gh pr merge <url>
    --match-head-commit <commit>`, so that GitHub refuses the merge if the branch moved after the
    last check.

## Amendment (ADR 0140): the worktree after the merge

10. **Worktree.** A task done by a merged pull request has its worktree removed by the daemon,
    through the checks of ADR 0114 §10; a pull request closed without merging keeps the task and
    its worktree. ADR 0140 has the rule.

## Alternatives considered

- *Git against the remote only*: fetch the pull request's base and test ancestry. It sees
  neither a squash merge nor a pull request in another repository than the team's.
- *GitHub's REST API from the daemon*: needs its own token storage; `gh` already has one.
- *Leave done to the leader*: every team would need a manual close per task, and a lagging
  board would still block dependents.
