# Team pull request monitoring via GitHub Event Streams

Status: proposed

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
attaches or reconnects. GitHub event payloads and URLs are discarded. The PR
check rollup reflects PR checks and legacy status contexts. The Actions runs
snapshot reads up to 100 recent runs for the observed head. Team updates record
workflow run ID, attempt, status and conclusion per head, with deduplication
within the daemon lifetime. A PR state change uses the existing verified
completion path in [ADR 0134](0134-exact-head-task-completion.md).

References

- [GitHub Event Streams](https://docs.github.com/en/integrations/how-tos/using-github-event-streams)
- [GitHub CLI event listen](https://cli.github.com/manual/gh_event_listen)
