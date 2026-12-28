# Spec Kit dependency advice during Planning

Status: proposed
Date: 2026-12-28

## Context

The Spec Kit check validates dependencies before approval. The leader and owner
also need to know where a valid dependency might delay parallel work. The
checked plan already supplies deliverable IDs, prerequisites and lane assignments.

## Decision

Compute structural advice in the Pro daemon from the prerequisite graph that
the V2 analyzer already validates and orders. The longest chain counts groups.
On a tie, report the lexicographically first chain by group ID. Count direct
dependents and additional reachable dependents separately. A group reached by
several paths counts once. Rank prerequisites by total reach, then ID. Initial
parallelism is the number of groups with no prerequisites, capped by the number
of distinct assigned lanes. That cap assumes one start per lane and describes
the draft graph before dispatch. Actual lane availability may further constrain it.

Store the optional `validation.dependency_advice` with the current check. The
round journal already associates validation with one revision and exact head.
The leader receives it from the existing check and status tools. The desktop
reads the same validation through the local owner detail command, requests the
exact revision and matches the returned head. The paired Planning contract and
team summaries are unchanged. Earlier checks without the field remain readable.

An invalid prerequisite graph yields `state: invalid`; the check's existing
diagnostics explain errors with their source locations. An available graph
suggests reviewing prerequisites if a chain has at least three groups or a
prerequisite reaches at least three groups. The analyzer keeps its existing
approval and dispatch checks. Advice adds no turn or approval action.

## Consequences

The graph calculation is iterative. It covers at most 1,000 groups, the
number of unique source task IDs in the current profile. Each visible list
contains up to eight examples alongside its full count. Capturing the advice
with validation allows a later check to show different results while old
revisions keep the advice computed from their own inputs.

## Alternatives considered

Agent review and estimated schedules require additional inputs. A second graph
parser would duplicate validation and could disagree about which plan is valid.
Use the checked graph and let the owner and leader decide whether to edit it.
