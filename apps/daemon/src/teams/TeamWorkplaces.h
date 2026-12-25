#pragma once

#include "teams/Team.h"
#include "teams/TeamRules.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>

namespace faifocode::daemon::teams::workplaces {

// ADR 0140: where a task's members worked, so the leader knows what to clean once it is merged.
// Local data of the team: it goes into no repository, no pull request and to no paired phone.
//
// One place: `id` ("W-1", given here), `machine` ("local" for this daemon's, else the name
// members use for it), `path`, `kind`, `shared`, `reported_by`, `reported_at`, and `cleanup`
// {state, reason, at, by} once somebody tried to clean it.
inline constexpr int maximumPerReporter = 50;

// The machine and path as they are stored, or why they are not accepted. A path is absolute in
// the syntax of its own machine, which need not be this one's; a simulator is named by its UDID.
struct Location final {
    QString machine;
    QString path;
    QString error;
};
[[nodiscard]] Location location(const QString& machine, const QString& path, const QString& kind);

// Who changes a list, and the team's language for what is written to the task's history.
struct Reporter final {
    QString id;
    bool leader{false};
    QString language;
};
// Each returns why it is refused, having changed nothing.
[[nodiscard]] std::optional<TeamError> report(Task& task, const QJsonObject& place,
                                              const Reporter& by);
[[nodiscard]] std::optional<TeamError> withdraw(Task& task, const QString& id, const Reporter& by);
// The leader's record of what it cleaned itself, such as on another machine.
[[nodiscard]] std::optional<TeamError> mark(Task& task, const QJsonObject& mark,
                                            const Reporter& by);

// A folder FaifoCode made for the task, or made again: its id.
QString daemonPlace(Task& task, const QString& path, const QString& kind);
// What a cleanup came to: removed, or kept with the reason.
void cleaned(Task& task, const QString& id, bool removed, const QString& reason,
             const QString& actor);
// A place on this computer that is not removed yet, other than the task's worktree.
[[nodiscard]] bool isLeft(const QJsonObject& place);

// The worktree FaifoCode made for the task, and its removal.
void worktreeMade(Task& task, const QString& path);
void worktreeRemoved(Task& task, const QString& path, const QString& actor);

// The task's owner and reviewer who have not said that their list is complete. Empty for a task
// from before places were recorded.
[[nodiscard]] QStringList unconfirmed(const Task& task);

} // namespace faifocode::daemon::teams::workplaces
