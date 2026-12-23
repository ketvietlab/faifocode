# team-acceptance-v1-*.json

Team documents with version 1 acceptances (ADR 0134), as the journal stored them. A daemon
before version 2 wrote them, so do not regenerate them with later code. All names, paths and
ids are synthetic: the team ran on `FakeHost` through the coordinator's own commands.

- `matching`: written by the unmodified daemon at `e9d544278`. T-1 is Done; T-2
  (`independent_review`, depends on T-1), T-3 (`developer_verified_fix`) and T-4
  (`owner_acceptance`) are Ready and hold.
- `lagging`: the same, and then the team was renamed. That daemon checked the acceptances before
  it stamped the new settings revision, so the last document it stored no longer matches them.
- `team-question`: the same daemon with the digest an earlier one sealed with, which that
  daemon still accepted: a question about the whole team was part of it.
