#include "teams/TeamRounds.h"

#include "teams/TeamRules.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QSet>

#include <algorithm>

namespace faifocode::daemon::teams::rounds {
namespace {

QString canonical(const QString& path) {
    const QString found = QFileInfo(path).canonicalFilePath();
    return found.isEmpty() ? QDir::cleanPath(path) : found;
}

bool exists(const QString& path) {
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

bool isRemoved(const QJsonObject& place) {
    return place.value(QStringLiteral("cleanup"))[QStringLiteral("state")].toString() ==
           QStringLiteral("removed");
}

// The task's own worktree, or a place that is still to be cleaned. A log on this computer is
// kept for its 14 days and a shared folder is nobody's to remove: neither holds the task.
bool holdsWorktree(const Team& team, const Task& task) {
    if (!task.worktree.isEmpty() && exists(task.worktree) &&
        canonical(task.worktree) != canonical(taskScope(team, task).repository))
        return true;
    return std::ranges::any_of(task.workplaces, [&task](const QJsonValue& value) {
        const QJsonObject place = value.toObject();
        if (isRemoved(place) || place.value(QStringLiteral("shared")).toBool())
            return false;
        const bool local =
            place.value(QStringLiteral("machine")).toString() == QStringLiteral("local");
        const QString kind = place.value(QStringLiteral("kind")).toString();
        const QString path = place.value(QStringLiteral("path")).toString();
        if (local && kind == QStringLiteral("log"))
            return false;
        // The worktree was answered above.
        if (local && !task.worktree.isEmpty() && path == task.worktree)
            return false;
        // A folder on this computer that is gone needs no cleaning, recorded or not.
        return !local || kind == QStringLiteral("simulator") || exists(path);
    });
}

// An approved Spec Kit round reads its tasks until it is verified, and an OpenSpec change also
// until it is archived.
bool holdsSpecRound(const Team& team, const Task& task) {
    const auto holds = [&task](const QJsonObject& round) {
        if (round.value(QStringLiteral("state")).toString() != QStringLiteral("approved"))
            return false;
        const bool pending =
            round.value(QStringLiteral("convergence"))[QStringLiteral("state")].toString() !=
                QStringLiteral("verified") ||
            !round.value(QStringLiteral("change_id")).toString().isEmpty();
        if (!pending)
            return false;
        if (round.value(QStringLiteral("archive"))[QStringLiteral("task_id")].toString() == task.id)
            return true;
        const QJsonObject links = round.value(QStringLiteral("task_links")).toObject();
        return std::any_of(links.begin(), links.end(), [&task](const QJsonValue& link) {
            return link[QStringLiteral("task")].toString() == task.id;
        });
    };
    return holds(team.planSdd) ||
           std::ranges::any_of(team.planSddHistory, [&holds](const QJsonValue& round) {
               return holds(round.toObject());
           });
}

} // namespace

QString stayReason(const Team& team, const Task& task) {
    if (task.state != state::done)
        return QStringLiteral("open");
    if (holdsWorktree(team, task))
        return QStringLiteral("worktree");
    if (std::ranges::any_of(team.decisions, [&task](const Decision& decision) {
            return decision.state == QStringLiteral("open") && decision.taskId == task.id;
        }))
        return QStringLiteral("decision");
    if (holdsSpecRound(team, task))
        return QStringLiteral("spec_convergence");
    if (std::ranges::any_of(team.tasks, [&task](const Task& other) {
            return other.state != state::done && other.dependsOn.contains(task.id);
        }))
        return QStringLiteral("dependency");
    return {};
}

bool placesLeft(const Task& task) {
    return std::ranges::any_of(task.workplaces, [&task](const QJsonValue& value) {
        const QJsonObject place = value.toObject();
        if (isRemoved(place))
            return false;
        if (place.value(QStringLiteral("shared")).toBool())
            return true;
        return place.value(QStringLiteral("machine")).toString() == QStringLiteral("local") &&
               place.value(QStringLiteral("kind")).toString() == QStringLiteral("log") &&
               exists(place.value(QStringLiteral("path")).toString());
    });
}

Split split(const Team& team) {
    Split result{.next = team, .tasks = {}, .decisions = {}, .stayingTasks = {}};
    QSet<QString> staying;
    result.next.tasks.clear();
    for (const Task& task : team.tasks) {
        const QString reason = stayReason(team, task);
        if (reason.isEmpty()) {
            result.tasks.append(task);
            continue;
        }
        staying.insert(task.id);
        result.stayingTasks.append({task.id, reason});
        result.next.tasks.append(task);
    }
    result.next.decisions.clear();
    for (const Decision& decision : team.decisions) {
        // Merge offers, review passes and "asked once" rules read the closed decisions of a task.
        if (decision.state == QStringLiteral("open") || staying.contains(decision.taskId))
            result.next.decisions.append(decision);
        else
            result.decisions.append(decision);
    }
    return result;
}

qint64 number(const QString& id) { return id.mid(id.indexOf(QLatin1Char('-')) + 1).toLongLong(); }

} // namespace faifocode::daemon::teams::rounds
