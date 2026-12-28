# Team pull request monitoring via GitHub Event Streams

Status: implemented (GitHub Event Streams remains in preview)

FaifoEngine listens on GitHub.com for check-suite, head and PR state changes on
a team's recorded pull request. The task must have a branch and its execution
repository's origin must match the PR repository. One connection is shared by
teams that track the same PR. The daemon runs up to four listeners.

The daemon uses the installed GitHub CLI and its existing sign-in. GitHub CLI
2.105.0 or later and account access to the GitHub preview are required for the
stream. The CLI maintains and renews the subscription. The daemon closes its
listener when tracking ends and GitHub expires the reusable subscription.
Periodic reconciliation covers hosts and accounts without Event Streams, PRs
over the concurrency limit, and delivery gaps. Backoff applies when a listener
fails. The remaining configuration is the team's repository, branch and
integration target already used for PR tracking.

Events trigger a fresh read of the pinned PR. This also happens when the stream
attaches, reconnects or renews its subscription. GitHub event payloads and URLs
are discarded. The verified PR state is read independently of CI so a failed
check query cannot hide a merge. The PR check rollup reflects PR checks and
legacy status contexts. The Actions runs
snapshot reads up to 100 recent runs for the observed head. Team updates record
workflow run ID, attempt, status and conclusion per head, with deduplication
within the daemon lifetime. A PR state change uses the existing verified
completion path in [ADR 0134](0134-exact-head-task-completion.md).

## Managed wait jobs

Agents use `background_task_start` with kind `github` for a GitHub wait. The
execution spec contains either a decimal string `run_id` and optional
`attempt`, or an integer `pull_request` and the full `head_commit` SHA. The
optional `cwd` must be within the owner's authorized workspace. The Engine
derives the host and repository from its Git origin. The existing task timeout
applies from admission and has a 24-hour upper bound for these waits.

A run wait reads the pinned attempt, choosing the current attempt from the first
successful read if the caller omitted it. A PR wait shares the team's stream
when available and reconciles with the PR check rollup for the selected head.
A head change ends that wait with a distinct result. Periodic reads cover
events unavailable on the preview, reconnect gaps, and known runs without a
PR stream. A run wait has no stream, so it reads every 10 seconds; a PR wait
reads every 30 seconds, and within 3 seconds of a stream event. The desktop
labels these waits as GitHub runs or pull requests and links each to GitHub
instead of showing an output it does not have. An empty rollup waits for checks to appear. The wait reads classic
branch protection and active branch rulesets for required status-check contexts
on the base branch. Missing required contexts are pending. Where GitHub requires
a specific app, the wait verifies the check run's app ID and resolves the commit
status creator's bot account against GitHub App metadata. Commit status contexts
are case-insensitive and the REST status list is newest first. The first
verified record for a context and app determines that
app's state within the bounded read (up to ten pages and the shared request
deadline). GitHub documents the expected-source requirement without promising
that protection falls back to an older app success when a different source
reports the same context more recently. The wait therefore keeps that success
pending. A check run and commit status with the same required name must each
pass. Ruleset-required workflows stay
pending until an Actions run on the pinned head matches the configured source
repository, workflow path and any pinned ref or SHA and lists the pinned PR.
The CI result is independent of mergeability, draft state and review requirements.
Unavailable rule reads use the existing read-failure retry path. The result records the
run and attempt or the PR and head, and distinguishes success, failure, remote
cancellation, deadline, manual Stop and repeated read failure. It is available
through the existing managed job reply and output tool.

Permission, retry identity, ownership, and completion delivery use the managed
job ledger. Engine restart interrupts an outstanding wait, while its recorded
completion stays available for retries and duplicate wake suppression.

References

- [GitHub Event Streams](https://docs.github.com/en/integrations/how-tos/using-github-event-streams)
- [GitHub CLI event listen](https://cli.github.com/manual/gh_event_listen)
- [GitHub Actions workflow runs REST API](https://docs.github.com/en/rest/actions/workflow-runs)
- [GitHub protected branches and expected status sources](https://docs.github.com/en/repositories/configuring-branches-and-merges-in-your-repository/managing-protected-branches/about-protected-branches#require-status-checks-before-merging)
- [GitHub required status check troubleshooting](https://docs.github.com/en/pull-requests/how-tos/merge-and-close-pull-requests/troubleshooting-required-status-checks)
- [GitHub REST commit status ordering](https://docs.github.com/en/rest/commits/statuses#list-commit-statuses-for-a-reference)
- [GitHub REST commit status context matching](https://docs.github.com/en/rest/commits/statuses#create-a-commit-status)

A wait that ends with failures names them in `failed_jobs`, at most 10, with
`failed_jobs_omitted` counting the rest. Each has the job's name and conclusion.
A GitHub Actions job of the pinned repository also has its `run_id` and `job_id`,
and the first failed step when GitHub gives one, so the agent can open that job's
log without looking the run up again. A commit status or another app's check has
only its name and conclusion. Names come from GitHub: each is put on one line,
stripped of invisible characters and cut to 200 characters. The jobs are read
only once the outcome is known, within 5 seconds, and a read that fails leaves
the outcome as it is. They come from the GraphQL API, which returns only the
failed ones: the REST list of a 79-job run took about 11 seconds and often
answered 502 (measured 2026-12-28). GraphQL knows only a run's latest attempt, so
a wait on an older attempt gets no `failed_jobs`.
