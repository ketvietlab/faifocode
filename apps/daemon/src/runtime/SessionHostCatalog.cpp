#include "SidebarRepository.h"
#include "protocol/DaemonProtocol.h"
#include "runtime/BackgroundTaskSummary.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"
#include "teams/TeamCoordinator.h"

#include <QJsonDocument>
#include <algorithm>
#include <optional>

namespace faifocode::daemon {
namespace {
// A live page leaves room in the 1 MiB frame for the first deletion page (64 KiB) and the
// catalog's capability fields.
constexpr qsizetype maximumLiveSessionPageBytes = 512 * 1024;
constexpr qsizetype maximumLiveSessionPageRows = 512;

QJsonObject error(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}
} // namespace

QJsonObject SessionHost::ownerTaskSummary(const Session& session,
                                          const QJsonObject& taskSnapshot) const {
    return taskSnapshot.isEmpty() ? backgroundTaskSummary({}, session.backgroundTasks)
                                  : taskSnapshot.value(QStringLiteral("summary")).toObject();
}

QHash<QString, int> SessionHost::liveJobCounts() const {
    // Every heartbeat asks for all conversations, so the registry is read once for all of them.
    const auto jobs = managedTasks_ ? managedTasks_->liveJobs() : std::nullopt;
    QHash<QString, int> counts;
    for (const Session& session : sessions_) {
        const auto managed = jobs ? ManagedTaskBridge::jobsOf(
                                        *jobs, {session.stored.id, session.stored.generation, {}})
                                  : QList<QJsonObject>{};
        counts.insert(session.stored.id, backgroundTaskSummary(managed, session.backgroundTasks)
                                             .value(QStringLiteral("live_jobs"))
                                             .toInt());
    }
    return counts;
}

QHash<QString, QString> SessionHost::agentSpawnOwners() const {
    QHash<QString, QString> owners;
    if (!managedTasks_)
        return owners;
    const auto origins = managedTasks_->agentOrigins();
    for (const Session& session : sessions_) {
        const auto origin = origins.constFind(session.stored.id);
        if (origin != origins.cend() &&
            origin->value(QStringLiteral("child_generation")).toInteger() ==
                session.stored.generation)
            owners.insert(session.stored.id,
                          origin->value(QStringLiteral("session_id")).toString());
    }
    return owners;
}

QJsonObject SessionHost::listSessions(const QJsonObject& request) const {
    const auto payload = request.value("payload").toObject();
    const bool paged = payload.contains("deleted_sessions_page_version");
    const bool liveOnly = payload.value("session_catalog_live_only").toBool();
    // Live session pages (session.catalog_pages/1): a keyset walk by session id, so a catalog of
    // thousands of conversations is never one frame over the wire limit. Continuations are
    // live-only; the first page may come with the deletion walk's first page.
    const bool livePaged = payload.contains("live_sessions_page_version");
    const auto liveAfter = payload.value("live_sessions_after");
    if ((livePaged && payload.value("live_sessions_page_version").toInteger(-1) != 1) ||
        (!liveAfter.isUndefined() &&
         (!livePaged || !liveOnly || !liveAfter.isString() || liveAfter.toString().isEmpty() ||
          liveAfter.toString().toUtf8().size() > 1024)))
        return error("invalid_session_catalog", "Invalid live session page request.");
    if ((payload.contains("session_catalog_live_only") &&
         !payload.value("session_catalog_live_only").isBool()) ||
        (liveOnly && (!paged || payload.contains("deleted_sessions_after") ||
                      payload.contains("deleted_sessions_snapshot") ||
                      payload.contains("deleted_sessions_only"))))
        return error("invalid_session_catalog", "Invalid live-only catalog request.");
    if ((paged && payload.value("deleted_sessions_page_version").toInteger(-1) != 1) ||
        (payload.contains("deleted_sessions_only") &&
         !payload.value("deleted_sessions_only").isBool()) ||
        (payload.contains("deleted_sessions_after") &&
         (!paged || !payload.value("deleted_sessions_after").isObject() ||
          payload.value("deleted_sessions_after").toObject().isEmpty())))
        return error("invalid_tombstone_page", "Unsupported tombstone page or cursor.");
    std::optional<QString> snapshot;
    QJsonObject catalog{{"ok", true}};
    if (liveOnly) {
        // Discovery does not reconcile deletion history. Do not read either the
        // tombstone rows or their revision, and never label this a complete walk.
        catalog.insert("session_catalog_live_only", true);
    } else {
        snapshot = journal_->sessionTombstoneSnapshot();
        if (!snapshot)
            return error("journal_error", journal_->errorString());
        const auto supplied = payload.value("deleted_sessions_snapshot");
        if ((payload.contains("deleted_sessions_after") && !supplied.isString()) ||
            (!supplied.isUndefined() &&
             (!paged || !supplied.isString() || supplied.toString().isEmpty() ||
              supplied.toString().size() > 128)))
            return error("invalid_tombstone_page", "Invalid tombstone snapshot token.");
        if (!supplied.isUndefined() && supplied.toString() != *snapshot)
            return error("session_catalog_changed",
                         "The deletion catalog changed; restart the walk.");
        const auto page =
            journal_->sessionTombstones(payload.value("deleted_sessions_after").toObject(), !paged);
        if (!page)
            return error("journal_error", journal_->errorString());
        const auto afterRead = journal_->sessionTombstoneSnapshot();
        if (!afterRead)
            return error("journal_error", journal_->errorString());
        if (*snapshot != *afterRead)
            return error("session_catalog_changed",
                         "The deletion catalog changed; restart the walk.");
        if (!paged && !page->next.isEmpty())
            return error("session_catalog_upgrade_required",
                         "This deletion catalog requires a client with tombstone pagination.");
        catalog.insert("deleted_sessions", page->tombstones);
        if (paged) {
            catalog.insert("deleted_sessions_page_version", 1);
            catalog.insert("deleted_sessions_snapshot", *snapshot);
            catalog.insert("deleted_sessions_next", page->next);
        }
    }
    const auto finish = [&](const QJsonObject& catalog) {
        if (snapshot) {
            const auto finalSnapshot = journal_->sessionTombstoneSnapshot();
            if (!finalSnapshot)
                return error("journal_error", journal_->errorString());
            if (*snapshot != *finalSnapshot)
                return error("session_catalog_changed",
                             "The deletion catalog changed; restart the walk.");
        }
        const auto wireBytes = [&](const QJsonObject& value) {
            return QJsonDocument(protocol::response(request, value))
                .toJson(QJsonDocument::Compact)
                .size();
        };
        if (wireBytes(catalog) <= protocol::maximumFrameBytes)
            return catalog;
        auto withoutDeletions = catalog;
        withoutDeletions.insert("deleted_sessions", QJsonArray{});
        if (!paged && wireBytes(withoutDeletions) <= protocol::maximumFrameBytes)
            return error("session_catalog_upgrade_required",
                         "This deletion catalog requires a client with tombstone pagination.");
        return error("session_catalog_too_large",
                     "The live session catalog exceeds its byte limit.");
    };
    if (!liveOnly && paged &&
        (payload.contains("deleted_sessions_after") ||
         payload.value("deleted_sessions_only").toBool()))
        return finish(catalog); // A continuation never reloads the live session catalog.

    QJsonArray values;
    const QHash<QString, QString> numbers = journal_->conversationNumbers();
    const QHash<QString, QJsonObject> agentTurns = agentTurnSenders();
    const auto jobs = managedTasks_ ? managedTasks_->liveJobs() : std::nullopt;
    QStringList ids = sessions_.keys();
    if (livePaged) {
        // UTF-8 byte order, as the client checks it; ids are ASCII in practice.
        std::sort(ids.begin(), ids.end(), [](const QString& left, const QString& right) {
            return left.toUtf8() < right.toUtf8();
        });
        if (!liveAfter.isUndefined()) {
            const QByteArray after = liveAfter.toString().toUtf8();
            ids.erase(ids.begin(), std::upper_bound(ids.begin(), ids.end(), after,
                                                    [](const QByteArray& value, const QString& id) {
                                                        return value < id.toUtf8();
                                                    }));
        }
    }
    qsizetype pageBytes = 0;
    QString next;
    const auto recordedRepositories = journal_->worktreeRepositories();
    const auto agentOrigins =
        managedTasks_ ? managedTasks_->agentOrigins() : QHash<QString, QJsonObject>{};
    QHash<QString, QString> navigationRoots;
    const auto navigationRoot = [&navigationRoots](const QString& path) {
        auto it = navigationRoots.constFind(path);
        return it == navigationRoots.cend()
                   ? *navigationRoots.insert(path, sidebarRepositoryKey(path))
                   : *it;
    };
    const QHash<QString, qint64> floors = journal_->historyFloors();
    for (const QString& id : std::as_const(ids)) {
        const Session& session = *sessions_.constFind(id);
        const StoredSession& stored = session.stored;
        QJsonObject value{{QStringLiteral("session_id"), stored.id},
                          {QStringLiteral("session_generation"), stored.generation},
                          {QStringLiteral("worktree_path"), stored.worktreePath},
                          {QStringLiteral("context_revision"), stored.contextRevision},
                          {"configuration_revision", stored.configurationRevision},
                          {"effective", configurationOf(stored, {}).value("effective")},
                          {QStringLiteral("conversation_path"), journal_->conversationPath(stored)},
                          {QStringLiteral("adapter"), stored.adapter},
                          {QStringLiteral("title"), stored.title},
                          {QStringLiteral("state"), stored.state},
                          {QStringLiteral("current_turn_sequence"), stored.currentTurnSequence},
                          {QStringLiteral("last_event_cursor"), stored.lastCursor},
                          {QStringLiteral("last_seen_cursor"), stored.lastSeenCursor},
                          {QStringLiteral("last_turn_started_at"), stored.lastTurnStartedAt}};
        // ADR 2026-12-28: a client drops what it kept at or before this, and keeps dropping it.
        if (const qint64 floor = floors.value(stored.id); floor > 0)
            value.insert(QStringLiteral("history_floor"),
                         QJsonObject{{QStringLiteral("cursor"), floor}});
        if (stored.sidebarRepository)
            value.insert(QStringLiteral("sidebar_repository_path"),
                         navigationRoot(*stored.sidebarRepository));
        else {
            const auto navigation = journal_->conversationPath(stored);
            const auto recorded = recordedRepositories.value(navigation);
            value.insert(QStringLiteral("sidebar_repository_fallback_path"),
                         navigationRoot(recorded.isEmpty() ? navigation : recorded));
        }
        if (const auto* team = teams_ ? teams_->teamOf(stored.id) : nullptr) {
            value.insert(
                QStringLiteral("sidebar_team_repository_path"),
                navigationRoot(teamSidebarRepository(team->sidebarRepository, team->repository)));
        }
        if (const QString number = numbers.value(stored.id); !number.isEmpty())
            value.insert(QStringLiteral("number"), number);
        if (!stored.archivedAt.isEmpty())
            value.insert(QStringLiteral("archived_at"), stored.archivedAt);
        value.insert(QStringLiteral("tags"), QJsonArray::fromStringList(stored.tags));
        if (stored.awaitingReply)
            value.insert(QStringLiteral("awaiting_reply"), true);
        if (const auto question = openQuestion(session); !question.isEmpty())
            value.insert(QStringLiteral("open_question"), question);
        if (sessionCompactSupport(stored).value_or(false))
            value.insert(QStringLiteral("compact_supported"), true);
        if (const auto sender = agentTurns.constFind(stored.id); sender != agentTurns.cend())
            value.insert(QStringLiteral("agent_turn"), *sender);
        const auto taskSnapshot =
            jobs ? managedTasks_->snapshot({stored.id, stored.generation, {}}, *jobs)
                 : QJsonObject{};
        const auto tasks = taskSnapshot.isEmpty() ? session.backgroundTasks
                                                  : taskSnapshot.value("tasks").toArray();
        if (!tasks.isEmpty())
            value.insert(QStringLiteral("background_tasks"), tasks);
        // What the conversation's ended turn still waits on, beyond the bounded rows above.
        const QJsonObject summary = ownerTaskSummary(session, taskSnapshot);
        // Always sent, so a zero tells a client that its cached live rows have ended.
        value.insert(QStringLiteral("background_task_summary"), summary);
        // ADR 0143 §6: the agent job that started this conversation, never changed, and how
        // many of its own agent children have not ended.
        if (const auto origin = agentOrigins.constFind(stored.id);
            origin != agentOrigins.cend() &&
            origin->value(QStringLiteral("child_generation")).toInteger() == stored.generation)
            value.insert(
                QStringLiteral("spawned_by"),
                QJsonObject{
                    {QStringLiteral("session_id"), origin->value(QStringLiteral("session_id"))},
                    {QStringLiteral("task_id"), origin->value(QStringLiteral("task_id"))},
                    {QStringLiteral("context"), origin->value(QStringLiteral("context"))},
                    {QStringLiteral("depth"), origin->value(QStringLiteral("depth"))}});
        value.insert(QStringLiteral("live_children"),
                     summary.value(QStringLiteral("live_children")).toInteger());
        if (livePaged) {
            const qsizetype bytes = QJsonDocument(value).toJson(QJsonDocument::Compact).size() + 1;
            if (!values.isEmpty() && (values.size() >= maximumLiveSessionPageRows ||
                                      pageBytes + bytes > maximumLiveSessionPageBytes)) {
                next = values.last().toObject().value(QStringLiteral("session_id")).toString();
                break;
            }
            pageBytes += bytes;
        }
        values.append(value);
    }
    if (livePaged) {
        catalog.insert(QStringLiteral("live_sessions_page_version"), 1);
        catalog.insert(QStringLiteral("live_sessions_next"), next);
    }
    const QJsonObject live{
        {QStringLiteral("sessions"), values},
        {QStringLiteral("worktree_context_version"), 1},
        {QStringLiteral("transcript_window_version"), 1},
        {QStringLiteral("transcript_large_event_version"), 1},
        {QStringLiteral("transcript_large_event_max_bytes"), 32 * 1024 * 1024},
        {QStringLiteral("transcript_large_event_fragment_bytes"), 128 * 1024},
        {QStringLiteral("transcript_window_max_events"), 128},
        {QStringLiteral("transcript_window_max_bytes"), 512 * 1024},
        {QStringLiteral("transcript_window_max_turns"), LocalJournal::maximumTranscriptWindowTurns},
        {QStringLiteral("transcript_window_after_cursor"), true},
        {QStringLiteral("replay_page_max_events"), protocol::maximumReplayEvents},
        {QStringLiteral("replay_page_max_bytes"),
         static_cast<qint64>(protocol::maximumReplayPayloadBytes)}};
    for (auto it = live.begin(); it != live.end(); ++it)
        catalog.insert(it.key(), it.value());
    // Remote clients cannot read storage.*; they get the sidebar's warning state (ADR 0108).
    if (const auto storage = storageStatus(); !storage.isEmpty())
        catalog.insert(QStringLiteral("journal_storage"), storage);
    return finish(catalog);
}

} // namespace faifocode::daemon
