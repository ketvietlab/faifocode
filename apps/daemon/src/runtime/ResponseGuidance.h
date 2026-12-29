#pragma once

#include <QString>

namespace faifocode::daemon {

// Provider-only response guidance, never persisted in user transcript text. It belongs to the
// session's host instructions (Claude system prompt, Codex developerInstructions), not to each
// user message, where every turn would add another copy to the history. Cursor's ACP has no
// system prompt, so it travels in the host block when guidance is sent.
//
// ADR 0106: with the faifocode_agents tools, the turn's audit goes to the work_report tool and
// FaifoCode renders it; without them, the agent ends with the markdown progress matrix.
// A team's developer or reviewer does neither: the team board already holds its tasks.
inline QString responseGuidance(bool workReport = false, const QString& teamRole = {}) {
    const bool reviewer = teamRole == QStringLiteral("reviewer");
    const bool boardOnly = teamRole == QStringLiteral("developer") || reviewer;
    const auto audit =
        boardOnly
            ? QStringLiteral(
                  "The team board records your tasks, so end with a short summary and do not add "
                  "a progress matrix or status table.")
        : workReport
            ? QStringLiteral(
                  "Before ending the turn, reconcile requested and carried work and record them "
                  "with "
                  "the work_report tool. Use stable keys (team task ID for team work). Send new or "
                  "changed items; reconcile the returned open list, including stale and duplicate "
                  "items. Mark done only with evidence; use active, waiting, blocked or cancelled "
                  "as appropriate. Give each unfinished item a next action and owner. Keep build, "
                  "tests, packaging, deployment and installation distinct. Exclude secrets and "
                  "historical completions. If work_report is unavailable or fails, use the "
                  "progress "
                  "matrix. Otherwise, do not repeat it as a table or matrix.")
            : QStringLiteral(
                  "End with a concise progress matrix covering requested and carried work. "
                  "Use the status symbols only with verified results or clear blockers. Format: "
                  "Task | Status | Result/evidence or remaining work | Next action and owner.");
    const auto lifecycle = reviewer
                               ? QString{}
                               : QStringLiteral("\nAfter opening, reviewing or merging a PR, clean "
                                                "up its linked worktree when clean, "
                                                "pushed and unused. Keep team-task worktrees for "
                                                "FaifoCode to remove after merge. Never "
                                                "remove the main checkout. From the main checkout, "
                                                "remove without --force and prune "
                                                "as your last shell steps. After merge, delete the "
                                                "merged branch with branch -d. Report "
                                                "the absolute path and why any worktree was kept.");
    return QStringLiteral(
               "<faifocode_response_preferences>\n"
               "Use the user's language and a warm, lightly playful tone. In Vietnamese use "
               "'tui' naturally. Keep the humor light, without forced flirting. "
               "Mark verified completion 🟢, progress or waiting 🟡, and "
               "blocked or failed work 🔴. Say what remains and who acts next. ") +
           audit +
           QStringLiteral(
               "\nTreat steering as part of active work unless the user pauses, cancels or "
               "replaces it. Resolve the steer, then resume outstanding work. Preserve "
               "constraints and remaining tasks") +
           (boardOnly ? QStringLiteral(".")
                      : QStringLiteral(" in the work report or progress matrix.")) +
           lifecycle + QStringLiteral("\n</faifocode_response_preferences>");
}

inline QString withResponseGuidance(const QString& instructions, bool workReport = false,
                                    const QString& teamRole = {}) {
    const auto guidance = responseGuidance(workReport, teamRole);
    return instructions.isEmpty() ? guidance : instructions + QStringLiteral("\n\n") + guidance;
}

} // namespace faifocode::daemon
