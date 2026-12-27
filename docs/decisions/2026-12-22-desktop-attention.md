# Attention: one list of what waits for the user

Status: accepted
Date: 2026-12-22

## Context

A question, a team decision, a failed job, a pull request with conflicts and a finished answer
each show where they happened. A user with several repositories, teams and machines has to look
in each place. The sidebar's repository dot said that something waits, not what, and the Dock
badge ([ADR 0112](0112-waiting-for-you-state.md)) counts only conversations that asked something.

Every one of these facts already reaches the desktop. What was missing is one list of them.

## Decision

### An entry is a conversation

Attention lists conversations, not events. An entry's key is the machine and the session, so an
event that arrives twice, a reconnect, a second window or a second pull request changes an entry
and never adds one. A count is a number of entries.

An entry keeps every fact that waits and stands in the group of its most urgent one:

| Group | Facts, most urgent first |
| --- | --- |
| Needs reply | a question or approval, a reply the agent asked for, a team decision |
| Needs review | a failed turn, a pull request, a failed background job |
| Unread results | a finished turn that was not opened |

A new job or pull request therefore never moves an unanswered question out of its group.

Three entries have no single conversation: a pull request that several tasks of a team name with
different owners, or with an owner that is not known for each of them, which opens the team; a pull
request of a checkout that several conversations share without one owning
it, which asks which conversation to open; and a decision of a team whose leader is not listed.

### It projects, it does not store

`AttentionModel` is a pure function of what the sidebar rows, the team documents, the managed
jobs and the pull request snapshots already say. Team decisions keep the daemon's IDs. There is no
second notification source: another feature that runs its work as a managed job of the
conversation appears here without code of its own.

Only two things are remembered, in the desktop's settings: failures the user dismissed, and the
time of the last comment read on a pull request. Both are bounded. Failures of jobs that ended
before Attention first ran are history and are not listed.

### Attention only notifies and navigates

Opening an entry goes to the surface that handles it. It wakes no agent, writes nothing to GitHub
and changes no team state. Only an unread result is read by opening, through the conversation's
existing seen cursor. A turn that ends is read at once only when its conversation is the one on
screen: every worktree keeps a current conversation, and one in another worktree, or behind
Attention, a team or another page, stays unread until the user is back in it. Questions, decisions
and pull requests stay until their source says otherwise. Dismiss puts away one failure, on this
computer.

The sidebar follows: it unfolds the repository and the team that list what was opened, scrolls to
the conversation, or to the team's row for a decision and a team's pull request, and clears a filter
that hides it. The folds it opens are kept, as if the user had opened them.

A pull request a team recorded opens on the team's page, which lists it whatever branch its owner
has checked out now. One found at a conversation's checkout opens in that conversation's list. New
comments count as read when that list shows the pull request, not when it is asked for. A pull
request closed since is listed too, although the list shows open ones by default.

### Pull requests

The daemon's snapshot (`pull_requests.get`) also carries `review`, `conflict` and `comment_times`,
each only when GitHub's answer had it. An open pull request waits when its CI failed, it conflicts,
changes were requested, or it has comments newer than the last ones read; the comments it has when
first seen are not news.

Teams that recorded a pull request and the most recent checkouts are followed, at most 12 of each.
One request starts every 5 seconds at most; a team is read every 3 minutes, a checkout every 5, and
`pull_requests.changed` asks again at once. An answer to an older request is dropped. Each row says
when GitHub was asked (`read_at`). When a team and a checkout name one pull request at different
heads, the later reading decides; at one head a verified reading comes before a stale one. So it is
between two checkouts, and the entry stands with the conversation whose checkout has the head that
was chosen. A read that fails keeps the last verified rows and marks them as last known. So does a
read that got the checks but not the review, the conflict or the comments: its snapshot is `stale`,
and the team monitor turns it `current` only once it read those itself. GitHub works a conflict out
in the background, so an open pull request with an unknown one is such a read. `checks_verified`
says that the state and checks were read all the same, which is all the pull request list shows.
A pull request that a read could not get keeps its last row, as stale, while it is still linked: a
checkout's while GitHub lists it for the checkout's commit, a team's while a task records it. A
`stale` snapshot names the linked ones it has no row of as `unanswered`, and a checkout's snapshot
says which commit it is at (`head_commit`), also when GitHub could not be asked. So an empty answer
that was verified is not taken for one that read nothing: the page drops what is no longer linked
and every row of a commit the checkout has left, also after the Engine started again.

The same holds for each fact of a row. An Engine that started again no longer has the review, the
conflict and the comments it once read, so the page fills in the ones a row came without: from its
own last row, or from another scope that read the pull request. A review and a conflict count for
their commit alone. An answer that has the fact replaces it, also when it says there is none.

The team monitor asks for the review, the conflict and the comments in one batch with the checks, and
an answer that has them for every row makes the snapshot `current`, also before the first full read. A
pull request the batch left out is read by itself, with its checks alone. Those make a snapshot
`current` only when an earlier read got the other facts of every row, at the commit the monitor saw.
It stays `stale` before the first such read, after one that failed or got no row of a pull request,
and when the monitor is the first to see a new commit. While a snapshot is `stale` for missing facts,
a monitor answer that was asked for before the row it would replace is not used and verifies nothing.

### A failed job is answered by its replacement only

A failed, timed out or interrupted job stops counting when a later job of the same work ended;
what the later one ended with then counts. The same work is a job of the same conversation, kind
and working directory that ran the same command, workflow run, pull request or prompt, or one that
continues the failed job. Titles are compared only when neither job recorded what it ran. Another
job, also one with the same title, the same job in another worktree, and a job that still runs or
was cancelled clear nothing. The rule lives in `modules/ai` beside the job
snapshots.

### Machines

The list belongs to the app. It holds This Mac, every machine that has a window, and a machine
picked in a window's sidebar. A machine that is not connected keeps its last verified entries with
the time they were read; its failures cannot be dismissed until it is read again. Pull requests and
teams of other machines are not listed, as in their windows
([ADR 0144](0144-machine-windows.md)).

### In the window

The sidebar's top band has an Attention bell right of the Agent Workspace | Connections switch,
with the total beside it ("99+" from 100) in a chip filled with the accent. The bell replaced an
Attention row under the filter on 2026-12-27, as on the phone; it is lit while the page is open,
and the switch then selects neither. Repository names carry no count and no waiting dot: the
badges beside them were removed the same day, and "Show in Attention" in a repository's menu
opens the page at that repository. The page replaces the workspace like the team page does.

## Consequences

- The Dock badge and "Waiting for you" keep their meaning. Attention's total is larger, because it
  also counts failures and unread results.
- A dismissed failure is still listed on the user's other computers.
- A machine that has no window and is not picked is not listed.
- A relay machine that does not report what was read lists no unread results.
