# A team's Members line and its folded state marks

Status: accepted.

## Context

A team lists its leader, developers and reviewers in the sidebar. With several teams
the members push the other rows out of view, and a folded team showed only a running
spinner: a failed reply or a member waiting for the user stayed invisible.

## Decision

- The leader stands directly under the team's name. Developers and reviewers are folded
  under `Members (n)`, a line at the leader's level, not a child of the leader: they
  belong to the team. A team without them has no such line.
- Members starts folded. The user's choice is stored in `sidebar/expandedTeamMembers`,
  keyed by repository and team. It is pruned only against a complete team list, never
  while the list loads, fails or is out of reach.
- What the app opens to show a conversation, a match or a dropped conversation is open for
  the session only. A restart follows the stored choice, even for the selected member.
- A folded line takes each state from the hidden row's own status and the kit's recipe.
  From heaviest: error; waiting for the user (a question or a reply); working; waiting on
  a job; completed, stopped, not started.
- Members and Agents lines show the first three with their counts, else one mark of the
  state at rest. A line too narrow for its whole label and all three drops the lightest
  first (running, then waiting for the user); the heaviest and its number always stay, and
  the hint and the accessible description still say all three. The gap between label and
  marks closes to 2 pixels before the label is cut; a line nested too deep for its label
  and one mark keeps the mark.
- Only the working mark turns.
- A team shows exactly one mark. An open decision counts as waiting for the
  user and uses the kit's decision mark; under an error the decision mark is withheld and
  the hint still says that decisions are open.
- A member's agents report on their own Agents line, not on the Members or team line.
- A team line with tasks shows how many are done, both numbers from one copy of the team.
  The word `done` shows while every line keeps 104 design pixels for its name beside it,
  and otherwise goes on every line together. On a narrower sidebar the name shrinks
  further; the numbers and the mark are never cut, and the word never widens the sidebar.

## Consequences

- With Members open, a folded Agents line still reports its own failures.
- A failed agent of a member does not reach a folded Members or team line.
- While an error replaces the decision mark, the team's name loses its semibold weight.
