// SPDX-License-Identifier: MPL-2.0
#include "runtime/SessionHost.h"
#include "runtime/TeamPullRequestStreams.h"
#include "runtime/WorkspacePullRequests.h"

#include <QSet>
#include <algorithm>

#include <QJsonArray>
#include <QPointer>

namespace faifocode::daemon {
namespace {

constexpr int maxSnapshots = 32;
constexpr int maxPendingReads = 3;
constexpr int conversationRefreshMs = 30000;
constexpr int teamRefreshMs = 3 * 60 * 1000;

QJsonObject refused() {
    return {{"ok", false},
            {"error_code", "unknown_scope"},
            {"error_message", "The selected team or conversation is unavailable."}};
}

} // namespace

void SessionHost::updateWorkspaceTeamPullRequests(const teams::Team& team, const QStringList& urls,
                                                  const QJsonArray& rows) {
    const QString id = QString::number(team.id);
    const auto entry = workspacePullRequests_.find(QStringLiteral("team:") + id);
    if (entry == workspacePullRequests_.end() || entry->reading)
        return;
    const auto links = workspace_pull_requests::teamLinks(team);
    auto source = workspace_pull_requests::scopeKey({}, links);
    source.append(QStringLiteral("0"));
    if (entry->source != source)
        return;

    // Only a full scope read resets checkedAt. Monitor batches may cover a subset of PRs.
    const auto result = workspace_pull_requests::mergeTeamMonitor(entry->result, links, urls, rows);
    const bool changed = !workspace_pull_requests::sameFacts(result, entry->result);
    entry->result = result;
    if (changed)
        emit noticeReady(QStringLiteral("pull_requests.changed"), {{"scope", "team"}, {"id", id}});
}

void SessionHost::readWorkspacePullRequests(const QJsonObject& payload, CommandCallback done) {
    const QString scope = payload.value("scope").toString();
    const QString id = payload.value("id").toString();
    QList<workspace_pull_requests::Link> links;
    QString checkout;
    qint64 generation = 0;
    if (scope == QStringLiteral("team")) {
        const auto* team = teams_ ? teams_->team(id.toLongLong()) : nullptr;
        if (!team) {
            done(refused());
            return;
        }
        links = workspace_pull_requests::teamLinks(*team);
    } else if (scope == QStringLiteral("conversation")) {
        const auto session = sessions_.constFind(id);
        if (session == sessions_.cend()) {
            done(refused());
            return;
        }
        checkout = session->stored.worktreePath;
        generation = session->stored.generation;
        if (checkout.isEmpty()) {
            done({{"ok", true}, {"freshness", "current"}, {"rows", QJsonArray{}}});
            return;
        }
    } else {
        done(refused());
        return;
    }

    const QString key = scope + u':' + id;
    auto source = workspace_pull_requests::scopeKey(checkout, links);
    source.append(QString::number(generation));
    if (!workspacePullRequests_.contains(key) && workspacePullRequests_.size() >= maxSnapshots) {
        auto oldest = workspacePullRequests_.end();
        for (auto it = workspacePullRequests_.begin(); it != workspacePullRequests_.end(); ++it)
            if (!it->reading &&
                (oldest == workspacePullRequests_.end() || it->checkedAt < oldest->checkedAt))
                oldest = it;
        if (oldest != workspacePullRequests_.end())
            workspacePullRequests_.erase(oldest);
    }
    auto& entry = workspacePullRequests_[key];
    if (entry.source != source)
        entry = {.source = source};
    // A read cut short leaves the last pull requests out: ask those first next time, so every
    // pull request is read in turn and none waits behind the same first ones.
    QSet<QString> shown;
    for (const auto& value : entry.result.value("rows").toArray()) {
        const auto row = value.toObject();
        shown.insert(QStringLiteral("https://github.com/%1/pull/%2")
                         .arg(row.value("repository").toString())
                         .arg(row.value("number").toInteger())
                         .toLower());
    }
    std::stable_partition(links.begin(), links.end(), [&shown](const auto& link) {
        return !shown.contains(TeamPullRequestStreams::route(link.url));
    });
    const auto now = QDateTime::currentDateTimeUtc();
    const int refreshMs = checkout.isEmpty() ? teamRefreshMs : conversationRefreshMs;
    if (!entry.reading &&
        (!entry.checkedAt.isValid() || entry.checkedAt.msecsTo(now) >= refreshMs) &&
        workspacePullRequestReads_ < maxPendingReads) {
        entry.reading = true;
        entry.request = ++nextWorkspacePullRequestRead_;
        ++workspacePullRequestReads_;
        workspacePullRequestPool_.start([guard = QPointer<SessionHost>(this), key, scope, id,
                                         checkout, generation, request = entry.request,
                                         links = std::move(links), stopping = teamRemoteStopping_] {
            const auto result = workspace_pull_requests::read(checkout, links, stopping.get());
            QMetaObject::invokeMethod(
                guard,
                [guard, key, scope, id, checkout, generation, request, result] {
                    --guard->workspacePullRequestReads_;
                    const auto current = guard->workspacePullRequests_.find(key);
                    if (current == guard->workspacePullRequests_.end() ||
                        current->request != request)
                        return;
                    current->reading = false;
                    if (!checkout.isEmpty()) {
                        const auto session = guard->sessions_.constFind(id);
                        if (session == guard->sessions_.cend() ||
                            session->stored.worktreePath != checkout ||
                            session->stored.generation != generation) {
                            guard->workspacePullRequests_.erase(current);
                            return;
                        }
                    }
                    auto snapshot = result;
                    if (snapshot.contains("rows"))
                        snapshot.insert("rows", workspace_pull_requests::keepKnown(
                                                    current->result.value("rows").toArray(),
                                                    snapshot.value("rows").toArray()));
                    if (scope == QStringLiteral("team") &&
                        snapshot.value("freshness") == QStringLiteral("stale")) {
                        snapshot.insert("rows", workspace_pull_requests::mergeRows(
                                                    current->result.value("rows").toArray(),
                                                    snapshot.value("rows").toArray()));
                    } else if (snapshot.value("freshness") != QStringLiteral("current") &&
                               snapshot.value("rows").toArray().isEmpty() &&
                               !current->result.value("rows").toArray().isEmpty()) {
                        snapshot.insert("rows", current->result.value("rows"));
                        snapshot.insert("freshness", "stale");
                    }
                    const bool changed =
                        !workspace_pull_requests::sameFacts(snapshot, current->result);
                    current->result = snapshot;
                    current->checkedAt = QDateTime::currentDateTimeUtc();
                    if (changed)
                        emit guard->noticeReady(QStringLiteral("pull_requests.changed"),
                                                {{"scope", scope}, {"id", id}});
                },
                Qt::QueuedConnection);
        });
    }
    auto reply = entry.result;
    reply.insert("ok", true);
    if (entry.result.isEmpty())
        reply.insert("freshness", "loading");
    done(reply);
}

} // namespace faifocode::daemon
