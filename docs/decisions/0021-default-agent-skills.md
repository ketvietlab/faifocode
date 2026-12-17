# 0021: Default agent skills shipped with FaifoCode

Status: accepted
Date: 2026-10-08

## Context

Mockups, Atlas bundles and UI work in FaifoCode should follow the same standards
without the user mentioning a skill every turn: KetAtlas for mocks and the Atlas
screen, the enterprise-grade bar for UI work, and consistent design-system
selection for each workspace. User skill folders differ between
machines and providers (the Claude sidecar loads no setting sources, so Claude
sessions never see `~/.claude/skills`), and phone-started turns bypass the
desktop's skill wrapping.

## Decision

- FaifoCode ships `ket-atlas`, `enterprise-grade`, `frontend-design` and
  `faifo-design` in `FaifoCode.app/Contents/Resources/agent-skills`. Desktop (`Contents/MacOS`) and
  the daemon (`Contents/Helpers`) both resolve `../Resources/agent-skills`.
  `VerifyBundle.cmake` rejects a bundle missing one of them.
- `hostAgentInstructions` appends a `[FaifoCode default skills]` block naming each
  shipped skill, its `SKILL.md` path and when to read it. Every provider and
  transport that already receives the host policy (Codex developer instructions,
  Claude system prompt append, Cursor context block) therefore gets it, whether
  the turn starts on the desktop or the phone.
- The block tells the agent to read a skill only when the task matches, so
  unrelated turns pay for a few lines, not the skill text. For UI and mockup
  work, the user's design-system choice comes first, followed by the project's
  system or established style. For new visual work without either, ask for a
  direction unless the user delegated the choice.
- The host offers the same bundled skills to leaders, developers, reviewers and
  ordinary conversations. Each skill applies when it matches the task. Claude
  Team's SDK allowlist includes the bundled skill names and discovered project
  skill names for all three roles. Team tool restrictions are applied separately.
- A project or user skill with the same name takes precedence. The skill picker
  lists the shipped skills as `Built-in`, below project and user skills, so they
  can also be mentioned (`$ket-atlas`) or enabled.

## Consequences

- The bundled `faifo-design` skill and its references come from the
  [Faifo Design 0.7.1 release](https://github.com/ketvietlab/faifo-design/tree/v0.7.1/skills/faifo-design).
  Its MIT license ships alongside it. Links to source files outside the skill
  resolve to that release. Update the vendored files and release reference together.
- Updating a shipped skill is a FaifoCode release and advances the product version.
- The policy is model guidance, not enforcement.

## Alternatives considered

- Auto-enable the skills in the picker: every turn would carry about 40 KB of
  skill text, and phone turns would still miss them.
- Install into the user's `~/.claude/skills` or `~/.codex/skills`: changes user
  configuration outside the app and still misses Claude sidecar sessions.
