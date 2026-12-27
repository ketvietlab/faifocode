# Acceptance walkthrough

Run these cases in isolated fixtures with a local Git remote, a real
journal, a fake PR host and scripted providers. Use a build without the
Spec Kit CLI on PATH. Never dispatch to the live pilot team.

## 1. Select the workflow

Open Standard in a repository containing both layouts. Assert zero SDD
file access. Reopen a V1 round with an archive in progress and complete
the V1 path. Open a new V2 round on capable peers. Change the local
feature selector and verify the round keeps its declared feature.

## 2. Validate and approve

Load the approved pilot files at a fixed commit. The expected mapping
is A through E with 14 source items, five additional verification steps,
nine distinct FR/AS pairs and four outcomes. C and D can overlap only
after B. Compare this with the leader's actual assignments. Check a
second copy after reordering the source items before approval. For each
negative case start with a fresh copy.

- Remove an ID, insert an unresolved question, reference a nonexistent
  story, swap scenarios between stories or add a cycle. Check location,
  explanation and zero dispatch. Reject an over-limit group.
- Close without merge, cancel or end manually. Verify no approval.
  Merge a different head or change a pinned input between check and merge.
  Verify no handoff. A valid host merge with identical inputs is eligible.

## 3. Exercise partial delivery

Create a separate feature for filtering completed tasks. Use the same
profile with a single story and two scenarios for filtering and display.
Give the logic and its test IDs T001 and T002 in one deliverable. Put
T003 for the board in a second deliverable depending on the first.
Include a Verify line per group.

Disable leader-written requirements. Confirm leader dispatch fails
without mutation. Dispatch as owner, interrupt after the first task,
restart and replay ten times. Expect exactly two tasks, three work steps,
two verification steps and one dependency. Reset a developer and switch
a reviewer provider. Check paths, IDs and approved revision. Change an
assignment and retry. Expect a conflict without another task.

## 4. Compare with acceptance evidence

Leave the board PR open and tick all source items in an unrelated checkout.
Check that the round stays pending. Independently inject a wrong acceptance
head, a missing scenario result and an unrelated merge receipt. Each must
prevent verification. With complete evidence, verify every covered pair,
restart and read the same result. Confirm no tracked edits, extra tasks or
archive PR. Record the first failing stage, recovery action and evidence
for each case alongside the pilot comparison.
