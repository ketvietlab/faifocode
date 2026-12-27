// SPDX-License-Identifier: MPL-2.0
#include "runtime/TeamWorkflowRuns.h"

#include "teams/TeamCoordinator.h"

#include <QDeadlineTimer>
#include <QJsonObject>
#include <QMutexLocker>

namespace faifocode::daemon::team_pull_requests {
namespace {

qint64 now() { return QDeadlineTimer::current().deadline(); }

// Each run in the words both answers have, by its ID.
QHash<QString, QString> states(const QJsonArray& runs) {
    QHash<QString, QString> found;
    for (const auto& value : runs) {
        const auto run = value.toObject();
        found.insert(run.value("run_id").toString(), run.value("status").toString() + u' ' +
                                                         run.value("conclusion").toString() + u' ' +
                                                         run.value("updated_at").toString());
    }
    return found;
}

} // namespace

std::optional<QJsonArray> WorkflowRunMemory::find(const QString& route,
                                                  const teams::PullRequestFact& fact) {
    if (!fact.runStates)
        return std::nullopt;
    const QMutexLocker lock(&mutex_);
    const auto entry = entries_.constFind(route);
    if (entry == entries_.cend() || now() - entry->readAt >= keepMs_ ||
        entry->head != fact.headCommit || entry->state != fact.state ||
        entry->base != fact.baseBranch || states(entry->runs) != states(*fact.runStates))
        return std::nullopt;
    return entry->runs;
}

void WorkflowRunMemory::keep(const QString& route, const teams::PullRequestFact& fact) {
    const QMutexLocker lock(&mutex_);
    const qint64 at = now();
    entries_.removeIf([&](const auto& entry) { return at - entry.value().readAt >= keepMs_; });
    entries_.insert(route, {.head = fact.headCommit,
                            .state = fact.state,
                            .base = fact.baseBranch,
                            .runs = fact.workflowRuns,
                            .readAt = at});
}

} // namespace faifocode::daemon::team_pull_requests
