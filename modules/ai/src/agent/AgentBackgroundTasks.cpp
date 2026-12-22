#include "agent/AgentSessionManager.h"
#include "agent/AgentSessionState.h"
#include "agent/CodexAppServer.h"

#include <QDateTime>
#include <QJsonArray>
#include <QPointer>
#include <QSet>

#include <algorithm>
#include <utility>

namespace faifocode {
namespace {
QString state(const QVariantMap& task) {
    return task.value("state", task.value("status")).toString();
}
bool live(const QVariantMap& task) {
    static const QSet<QString> states{"queued", "starting", "running", "stopping"};
    return states.contains(state(task));
}
bool terminal(const QVariantMap& task) {
    static const QSet<QString> states{"completed", "failed",    "cancelled",
                                      "stopped",   "timed_out", "interrupted"};
    return states.contains(state(task));
}
QVariantList merge(const QVariantList& base, const QVariantList& incoming) {
    QVariantList tasks = base;
    for (const auto& value : incoming) {
        auto task = value.toMap();
        task.insert("status", state(task));
        if (task.contains("revision"))
            task.insert("revisionToken", QString::number(task.value("revision").toLongLong()));
        auto found = std::find_if(tasks.begin(), tasks.end(), [&task](const auto& entry) {
            return entry.toMap().value("task_id") == task.value("task_id");
        });
        if (found == tasks.end())
            tasks.append(task);
        else if (found->toMap().value("revision").toLongLong() <=
                 task.value("revision").toLongLong()) {
            const auto previous = found->toMap().value("completion").toMap();
            const auto incomingStatus = task.value("completion").toMap().value("status");
            if ((previous.value("status") == "delivered" ||
                 previous.value("status") == "suppressed") &&
                (incomingStatus.toString().isEmpty() || incomingStatus == "pending"))
                task.insert("completion", previous);
            *found = task;
        }
    }
    std::stable_sort(tasks.begin(), tasks.end(), [](const auto& a, const auto& b) {
        return !terminal(a.toMap()) && terminal(b.toMap());
    });
    return tasks;
}
} // namespace

QVariantMap backgroundJobSummary(const QVariantList& tasks) {
    int count = 0, queued = 0, children = 0;
    QString title;
    for (const auto& value : tasks) {
        const auto task = value.toMap();
        // A job stopping toward cancellation has its completion wake suppressed.
        if (!live(task) ||
            (state(task) == "stopping" && task.value("terminal_target") == "cancelled"))
            continue;
        ++count;
        queued += state(task) == "queued";
        children += task.value("kind") == "agent";
        if (title.isEmpty())
            title = task.value("title").toString();
    }
    if (count == 0)
        return {};
    QVariantMap summary{{"liveJobs", count}, {"queuedJobs", queued}, {"jobTitle", title}};
    if (children > 0)
        summary.insert("liveChildren", children);
    return summary;
}

QVariantMap backgroundJobSummary(const QJsonObject& daemonSummary) {
    const int count = daemonSummary.value("live_jobs").toInt();
    if (count <= 0)
        return {};
    QVariantMap summary{{"liveJobs", count},
                        {"queuedJobs", daemonSummary.value("queued_jobs").toInt()},
                        {"jobTitle", daemonSummary.value("job_title").toString()}};
    if (const int children = daemonSummary.value("live_children").toInt(); children > 0)
        summary.insert("liveChildren", children);
    return summary;
}

QVariantList unresolvedFailedJobs(const QVariantList& tasks) {
    static const QSet<QString> failures{"failed", "timed_out", "interrupted"};
    const auto sameWork = [](const QVariantMap& earlier, const QVariantMap& later) {
        const auto before = earlier.value("execution").toMap();
        const auto after = later.value("execution").toMap();
        if (after.contains("continues_task_id") &&
            after.value("continues_task_id") == earlier.value("task_id"))
            return true;
        if (later.value("kind") != earlier.value("kind") ||
            before.value("cwd") != after.value("cwd"))
            return false;
        // What a job ran says whether another one replaces it. Two jobs can share a title, so a
        // title decides only when neither says what it ran.
        bool recorded = false;
        for (const auto* field : {"execution_digest", "run_id", "pull_request", "prompt"}) {
            if (!before.contains(field) && !after.contains(field))
                continue;
            if (before.value(field) != after.value(field))
                return false;
            recorded = true;
        }
        return recorded || earlier.value("title") == later.value("title");
    };
    // Only the ledger's records say when a job was made and what it ran.
    QList<QVariantMap> ended;
    for (const auto& value : tasks) {
        const auto task = value.toMap();
        if (task.contains("schema_version") &&
            (failures.contains(state(task)) || state(task) == "completed"))
            ended.append(task);
    }
    std::stable_sort(ended.begin(), ended.end(), [](const auto& a, const auto& b) {
        return a.value("created_at").toLongLong() < b.value("created_at").toLongLong();
    });
    QVariantList unresolved;
    for (auto task = ended.cbegin(); task != ended.cend(); ++task) {
        if (!failures.contains(state(*task)) ||
            std::any_of(std::next(task), ended.cend(), [&](const auto& later) {
                return later.value("created_at").toLongLong() >
                           task->value("created_at").toLongLong() &&
                       sameWork(*task, later);
            }))
            continue;
        QString detail = task->value("error").toString();
        if (detail.isEmpty())
            detail = task->value("reason").toString();
        QVariantMap job{{"taskId", task->value("task_id")},
                        {"title", task->value("title")},
                        {"kind", task->value("kind")},
                        {"state", state(*task)},
                        {"endedAt", task->value("ended_at").toLongLong()},
                        {"detail", detail}};
        if (const auto code = task->value("exit_code"); code.isValid() && !code.isNull())
            job.insert("exitCode", code.toInt());
        unresolved.append(job);
    }
    return unresolved;
}

bool AgentSessionManager::noteUserMessage(const SessionPtr& session, const QVariantMap& entry) {
    if (entry.value("kind") != "user")
        return false;
    const auto sent = QDateTime::fromString(entry.value("timestamp").toString(), Qt::ISODateWithMs);
    if (!sent.isValid() || sent.toMSecsSinceEpoch() <= session->turnStartedAt)
        return false;
    session->turnStartedAt = sent.toMSecsSinceEpoch();
    return true;
}

QVariantMap AgentSessionManager::backgroundTaskState(const QString& worktreePath) const {
    const auto session = sessions_.value(normalizedPath(worktreePath));
    auto result = server_->backgroundTaskAccess();
    if (session) {
        for (auto it = session->backgroundTaskPage.cbegin();
             it != session->backgroundTaskPage.cend(); ++it)
            result.insert(it.key(), it.value());
        result.insert("scope",
                      session->threadId + ":" + QString::number(session->daemonGeneration));
        result.insert("loading", session->backgroundTaskLoading);
        result.insert("turnStartedAt", session->turnStartedAt);
    }
    return result;
}

void AgentSessionManager::loadBackgroundTasks(const QString& worktreePath, bool more) {
    const auto path = normalizedPath(worktreePath);
    const auto session = sessions_.value(path);
    if (!session || session->threadId.isEmpty() || !server_->usesDaemon() || !server_->isReady())
        return;
    if (session->backgroundTaskLoading) {
        if (!more)
            session->backgroundTaskRefreshAgain = true;
        return;
    }
    const auto cursor =
        more ? session->backgroundTaskPage.value("nextCursor").toString() : QString{};
    if (more && cursor.isEmpty())
        return;
    session->backgroundTaskLoading = true;
    session->backgroundTaskPage.remove("error");
    emitBackgroundTasks(session);
    const auto owner = session->threadId;
    const auto generation = session->daemonGeneration;
    serverCall(
        "task/list", {{"threadId", owner}, {"cursor", cursor}, {"limit", 100}},
        [this, guard = QPointer<AgentSessionManager>(this), session, path, owner,
         generation](const QJsonObject& reply, const QString& error) {
            if (!guard || sessionForThread(owner) != session || session->threadId != owner ||
                session->daemonGeneration != generation)
                return;
            session->backgroundTaskLoading = false;
            QString message = error;
            if (message.isEmpty() && !reply.value("ok").toBool())
                message =
                    reply.value("error_message").toString("Unable to read the task registry.");
            if (!message.isEmpty()) {
                session->backgroundTaskPage.insert("error", message);
                if (reply.value("error_code") == "stale_cursor" &&
                    session->backgroundTaskCursorRetries++ < 2)
                    session->backgroundTaskRefreshAgain = true;
            } else {
                session->backgroundTaskCursorRetries = 0;
                session->backgroundTasks =
                    merge(merge(session->backgroundTasks, session->backgroundTaskProjection),
                          reply.value("tasks").toArray().toVariantList());
                session->backgroundTaskPage = {
                    {"nextCursor", reply.value("next_cursor").toString()},
                    {"revision", reply.value("revision").toVariant()},
                    {"activeCount", reply.value("active_count").toInt()}};
            }
            emitBackgroundTasks(session);
            if (isActiveSession(session) && message.isEmpty())
                refreshBackgroundTaskMetadata(session);
            if (std::exchange(session->backgroundTaskRefreshAgain, false) &&
                isActiveSession(session))
                loadBackgroundTasks(path, false);
        });
}

void AgentSessionManager::updateBackgroundTaskProjection(const SessionPtr& session,
                                                         const QVariantList& tasks) {
    session->backgroundTaskProjection = tasks;
    auto managed = session->backgroundTasks;
    managed.removeIf([](const auto& value) { return !value.toMap().contains("schema_version"); });
    session->backgroundTasks = merge(managed, tasks);
    emitBackgroundTasks(session);
    if (!isActiveSession(session))
        return;
    loadBackgroundTasks(session->path, false);
    refreshBackgroundTaskMetadata(session);
}

void AgentSessionManager::refreshBackgroundTaskMetadata(const SessionPtr& session) {
    QSet<QString> projected;
    for (const auto& value : session->backgroundTaskProjection)
        projected.insert(value.toMap().value("task_id").toString());
    // Absence from a 16-row projection is not deletion or a terminal result.
    // Reconcile known nonterminal records outside it with authoritative get.
    const auto known = session->backgroundTasks;
    for (const auto& value : known) {
        const auto task = value.toMap();
        const auto id = task.value("task_id").toString();
        if (terminal(task) || !task.contains("schema_version") || projected.contains(id) ||
            session->backgroundTaskMetadataReads.contains(id))
            continue;
        session->backgroundTaskMetadataReads.insert(id);
        const auto owner = session->threadId;
        const auto generation = session->daemonGeneration;
        serverCall(
            "task/get", {{"threadId", owner}, {"taskId", id}},
            [this, guard = QPointer<AgentSessionManager>(this), session, owner, generation,
             id](const QJsonObject& reply, const QString& error) {
                if (!guard || sessionForThread(owner) != session ||
                    session->daemonGeneration != generation)
                    return;
                session->backgroundTaskMetadataReads.remove(id);
                const auto record = reply.value("task").toObject();
                if (error.isEmpty() && reply.value("ok").toBool() && record.value("task_id") == id)
                    session->backgroundTasks =
                        merge(session->backgroundTasks, {record.toVariantMap()});
                else if (reply.value("error_code") == "task_not_found" ||
                         reply.value("error_code") == "task_expired")
                    session->backgroundTasks.removeIf([&id](const auto& value) {
                        return value.toMap().value("task_id").toString() == id;
                    });
                else if (!error.isEmpty() || !reply.value("ok").toBool())
                    session->backgroundTaskPage.insert(
                        "error", error.isEmpty() ? reply.value("error_message")
                                                       .toString("Unable to refresh task metadata.")
                                                 : error);
                emitBackgroundTasks(session);
            });
    }
}

void AgentSessionManager::stopBackgroundTask(const QString& path, const QString& id) {
    callBackgroundTask(path, id, "stop");
}
void AgentSessionManager::readBackgroundTaskOutput(const QString& path, const QString& id,
                                                   const QString& cursor, quint64 request) {
    callBackgroundTask(path, id, "output",
                       {{"cursor", cursor}, {"request", QString::number(request)}});
}

void AgentSessionManager::callBackgroundTask(const QString& worktreePath, const QString& taskId,
                                             const QString& action, const QJsonObject& parameters) {
    const auto path = normalizedPath(worktreePath);
    const auto session = sessions_.value(path);
    if (!session || session->threadId.isEmpty() || !server_->usesDaemon()) {
        emit backgroundTaskResult(
            path, taskId, action,
            {{"error", "This conversation has no background task connection."},
             {"request", parameters.value("request").toVariant()}});
        return;
    }
    const auto owner = session->threadId;
    const auto generation = session->daemonGeneration;
    auto params = parameters;
    params.insert("threadId", owner);
    params.insert("taskId", taskId);
    serverCall("task/" + action, params,
               [this, guard = QPointer<AgentSessionManager>(this), session, owner, generation, path,
                taskId, action, parameters](const QJsonObject& reply, const QString& error) {
                   if (!guard || sessionForThread(owner) != session || session->threadId != owner ||
                       session->daemonGeneration != generation)
                       return;
                   auto result = reply.toVariantMap();
                   QString message = error;
                   if (message.isEmpty() && !reply.value("ok").toBool(true))
                       message =
                           reply.value("error_message").toString("The task operation failed.");
                   if (!message.isEmpty())
                       result.insert("error", message);
                   result.insert("request", parameters.value("request").toVariant());
                   if (isActiveSession(session))
                       emit backgroundTaskResult(path, taskId, action, result);
                   if (action != "output" && isActiveSession(session))
                       loadBackgroundTasks(path, false);
               });
}
} // namespace faifocode
