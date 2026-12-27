# Spec Kit pilot log

Baseline: integration at 94d9bec9f. The experiment used
[Spec Kit 1.5.1](https://github.com/github/spec-kit/releases/tag/v1.5.1)
with the generic integration and shell scripts in a disposable repository.
No upstream scripts, runtime, generated agent settings or local selectors
are shipped here. The leader authored the content using the upstream
stages. A script checking prerequisites does not perform semantic review.

## Before Planning

| Experiment | Observation | Impact on the design |
| --- | --- | --- |
| Start with a Team-style branch | Git retained the branch while the script returned the feature name in BRANCH_NAME | Obtain branch identity from Team and Git |
| Resolve a feature before and after creation | Initial resolution failed. The feature selector then supplied the directory | Persist an explicit feature ID per round |
| Omit plan.md, then make it empty | Both checks failed with distinct diagnostics | Identify the file and remedy |
| Supply nonempty drafts with an unresolved question, placeholder and unknown US9 | The prerequisite script passed. A separate cross-check exposed all three | Require Analyze and review before dispatch |
| Repeat plan setup on a copy | The existing plan stayed byte-identical | Cover retries in regression tests |
| Override the directory for a paths-only query | The requested path changed without replacing the saved selection | Bind source to the approved snapshot |
| Map the preliminary eight steps | Story tags alone did not identify PR boundaries or lanes | Refine the scope into explicit deliverables and criteria |

## Planning

The Standard round makes it possible to author a Spec Kit feature before
native V2 exists. A repository language check belongs
in the drafting step so that all project artifacts use English even when
the team discusses them in another language. The pilot also exposed a
distinction between source task IDs, Team task numbers and deliverable IDs. The final draft
has 14 source items in five groups. The [profile](contracts/profile.md)
states the additional metadata each group needs.

## During delivery

For each implementation PR, record the source IDs, first failed assumption,
recovery action, any owner intervention, evidence and remaining gap in the
Team task history. Include the result even when no intervention was needed.
Avoid multiple worktrees appending to this file. E compares the actual history
to the [acceptance walkthrough](quickstart.md) using a frozen fixture. Its
PR records findings and residual limitations. The leader records E's final
review and merge evidence in the closing report. These are future checks.
