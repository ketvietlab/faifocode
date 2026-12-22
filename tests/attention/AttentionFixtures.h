// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "attention/AttentionModel.h"

#include <QJsonArray>
#include <QJsonObject>

// Rows as the sidebar gets them and team documents as the daemon sends them.
namespace faifocode::attention::fixtures {

inline QVariantMap conversation(const QString& session, const QString& title,
                                const QVariantMap& more = {}) {
    QVariantMap row{{"id", "c-" + session}, {"sessionId", session},
                    {"title", title},       {"number", "10" + session.right(1)},
                    {"started", true},      {"seen", true},
                    {"status", "Ready"},    {"lastTurnStartedAt", 1000},
                    {"path", "/work/shop"}, {"executionPath", "/work/shop"}};
    row.insert(more);
    return row;
}

inline SidebarRepository repository(const QString& path, const QVariantList& conversations,
                                    const QVector<SidebarTeam>& teams = {}) {
    return {.path = path,
            .name = path.section(u'/', -1),
            .conversations = conversations,
            .teams = teams};
}

inline QJsonObject decision(const QString& id, const QString& question,
                            const QString& state = QStringLiteral("open")) {
    return {{"id", id},
            {"question", question},
            {"state", state},
            {"task_id", "T-2"},
            {"raised_at", "2026-12-20T09:00:00.000Z"}};
}

inline QJsonObject task(const QString& id, const QString& owner, const QString& pullRequest = {}) {
    return {{"id", id}, {"owner", owner}, {"pull_request", pullRequest}};
}

inline QJsonObject team(const QString& id, const QJsonArray& tasks,
                        const QJsonArray& decisions = {}) {
    return {{"id", id},
            {"name", "Checkout"},
            {"members", QJsonArray{QJsonObject{{"session_id", "lead"}, {"role", "leader"}},
                                   QJsonObject{{"session_id", "dev1"}, {"role", "developer"}},
                                   QJsonObject{{"session_id", "dev2"}, {"role", "developer"}}}},
            {"tasks", tasks},
            {"decisions", decisions}};
}

inline WorkspacePullRequest pullRequest(const int number, const QString& head,
                                        const QStringList& tasks = {}) {
    WorkspacePullRequest request;
    request.repository = QStringLiteral("Acme/Shop");
    request.number = number;
    request.title = QStringLiteral("Pull request %1").arg(number);
    request.state = WorkspacePullRequest::State::Open;
    request.head = head;
    request.tasks = tasks;
    return request;
}

inline QVariantMap failedJob(const QString& id, const QString& title, const qint64 endedAt) {
    return {{"taskId", id},      {"title", title}, {"kind", "process"},
            {"state", "failed"}, {"exitCode", 2},  {"endedAt", endedAt}};
}

} // namespace faifocode::attention::fixtures
