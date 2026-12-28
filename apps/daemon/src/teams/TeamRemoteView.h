#pragma once

#include "teams/Team.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <optional>

namespace faifocode::daemon::teams::remote {

// ADR 0116 §6: what a paired phone reads of a team. Built from the documents the local
// protocol returns (TeamCoordinator::teamJson, updatesJson, taskPageJson), without side
// effects. Nothing here carries a local path or a tag: a repository and a worktree are named
// by the opaque catalog ids `Ids` gives.

// The plaintext of one result; sealed, it stays within the mailbox's 512 KiB.
inline constexpr qsizetype maximumResultBytes = 384 * 1024;
inline constexpr qsizetype maximumDirectoryEntries = 100;
// Every member a team may have: its leader, ten developers and three reviewers (T-23). A
// smaller cap cut the member who joined last, such as a second reviewer, off the phone.
inline constexpr qsizetype maximumMembers = 1 + maximumDevelopers + maximumReviewers;
inline constexpr qsizetype maximumTasks = 200;
inline constexpr qsizetype maximumOpenDecisions = 10;
inline constexpr qsizetype maximumClosedDecisions = 10;
inline constexpr int summaryUpdates = 20;
inline constexpr int maximumPage = 50;

struct Ids final {
    // A repository path to its catalog id.
    std::function<QString(const QString&)> repository;
    // A worktree path to its catalog id.
    std::function<QString(const QString&)> worktree;
    // Display identity can differ from the catalog id used by commands.
    std::function<QString(const QString&)> sidebarRepository = {};
};

// One team.list entry.
[[nodiscard]] QJsonObject directoryEntry(const QJsonObject& team, const Ids& ids);
// `json` with a turn budget a paired device can read. Devices refuse a budget outside the range,
// and with it the whole list, so a team or setting without a limit carries the largest budget
// and says "turn_budget_unlimited" beside it.
[[nodiscard]] QJsonObject withPhoneBudget(QJsonObject json);
// The summary of team.get, of a change's result and of a stale_team refusal.
[[nodiscard]] QJsonObject summary(const QJsonObject& team, const Ids& ids);
// Updates, newest first, as the local protocol returns them, for the phone.
[[nodiscard]] QJsonArray updates(const QJsonArray& local, const QJsonObject& team);
// Decisions as team.decision.list returns them, for the phone.
[[nodiscard]] QJsonArray decisions(const QJsonArray& local, const QJsonObject& team);
// The task rows of team.round.get, in the form a paired device reads the board's tasks.
[[nodiscard]] QJsonArray tasks(const QJsonArray& local, const QJsonObject& team, const Ids& ids);
// The task of team.task.get: the summary fields, the description, the criteria, the outside
// paths with the lane each belongs to, the criteria note and one page of history.
[[nodiscard]] QJsonObject taskDetail(const QJsonObject& task, const QJsonObject& team,
                                     const Ids& ids);
// The update kinds the phone marks as a warning; a task moved to blocked is one too.
[[nodiscard]] bool isWarning(const QJsonObject& update);
// A pull request's number from its URL or "#n", or nothing.
[[nodiscard]] std::optional<int> pullRequestNumber(const QString& pullRequest);

// The result within maximumResultBytes: answered decisions, then Updates, then done tasks
// are shed, each flagged "<part>_truncated". Nothing when even that does not fit.
[[nodiscard]] std::optional<QJsonObject> bounded(QJsonObject result);

} // namespace faifocode::daemon::teams::remote
