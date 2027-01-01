// ADR 2026-12-28: team.refresh and the reads of the rounds it closed, for trusted local
// clients. The developers' and reviewers' conversations leave their native threads here.
#include "agents/AgentBroker.h"
#include "runtime/ProviderHandoff.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "teams/LeaderHandover.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>

#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>

namespace faifocode::daemon {
namespace {

QJsonObject refused(const QString& code, const QString& message) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), code},
            {QStringLiteral("error_message"), message}};
}

QJsonObject invalid(const QString& message) {
    return refused(QStringLiteral("invalid_payload"), message);
}

// An optional page number of a request: 0 when absent, nothing when it is not one.
std::optional<qint64> pageNumber(const QJsonObject& payload, const QString& key) {
    const QJsonValue value = payload.value(key);
    if (value.isUndefined())
        return 0;
    const qint64 number = value.toInteger(-1);
    if (number < 0)
        return std::nullopt;
    return number;
}

// The conversation as it is stored once it left its thread. The old thread stays listed for
// scoped deletion, as after any context reset.
StoredSession withoutThread(StoredSession stored) {
    QJsonObject threads = QJsonDocument::fromJson(stored.providerThreads.toUtf8()).object();
    provider_handoff::rememberThread(threads, stored.adapter, stored.threadId);
    stored.providerThreads =
        QString::fromUtf8(QJsonDocument(threads).toJson(QJsonDocument::Compact));
    stored.threadId.clear();
    return stored;
}

// Takes every provider thread the conversation holds, so that it can be deleted: after this
// nothing of the conversation refers to one.
QList<HistoryCutThread> takeThreads(StoredSession& stored) {
    stored = withoutThread(stored);
    const QJsonObject threads = QJsonDocument::fromJson(stored.providerThreads.toUtf8()).object();
    QList<HistoryCutThread> taken;
    for (const auto& value : provider_handoff::threadReferences(stored.adapter, {}, threads)) {
        const QJsonObject target = value.toObject();
        taken.append({.provider = target.value(QStringLiteral("provider")).toString(),
                      .threadId = target.value(QStringLiteral("thread_id")).toString()});
    }
    stored.providerThreads = QStringLiteral("{}");
    return taken;
}

} // namespace

bool SessionHost::planMergeRunning(const qint64 teamId) const {
    return planningOperations_.contains(teamId);
}

// What refuses a refresh, asked without changing anything; empty when nothing does.
QJsonObject SessionHost::refreshRefusal(const QJsonObject& payload) const {
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    const qint64 expected = payload.value(QStringLiteral("expected_revision")).toInteger(-1);
    if (expected < 0)
        return invalid(QStringLiteral("team.refresh needs the team's expected_revision."));
    if (const QJsonValue value = payload.value(QStringLiteral("delete_history"));
        !value.isUndefined() && !value.isBool())
        return invalid(QStringLiteral("delete_history is true or false."));
    const QJsonValue chosen = payload.value(QStringLiteral("handover"));
    if (!chosen.isUndefined() && !chosen.isObject())
        return invalid(QStringLiteral("handover names a draft_id and a revision."));
    if (const auto* team = teams_->team(teamId); chosen.isObject() && team) {
        const auto session = team->leaderHandover.value(QStringLiteral("session_id")).toString();
        if (const auto leader = sessions_.constFind(session); leader != sessions_.cend()) {
            if (const auto restricted = checkRepositoryTransfer(leader->stored);
                !restricted.isEmpty())
                return refused(QStringLiteral("restricted_repository_history"), restricted);
        }
    }
    return refreshFailure(teamId, teams_->refreshRefusal(teamId, expected, chosen.toObject()));
}

QJsonObject SessionHost::refreshFailure(const qint64 teamId,
                                        const teams::TeamCoordinator::Refreshed& refreshed) const {
    if (refreshed.result.ok())
        return {};
    QJsonObject failure = refused(refreshed.result.error->code, refreshed.result.error->message);
    if (const teams::Team* team = teams_->team(teamId))
        failure.insert(QStringLiteral("team"), teams_->teamJson(*team));
    if (!refreshed.blockers.isEmpty())
        failure.insert(QStringLiteral("blockers"), refreshed.blockers);
    return failure;
}

QJsonObject SessionHost::refreshTeam(const QString& messageId, const QJsonObject& payload,
                                     const RefreshPresenter& present) {
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    // Only the run that removes them may close this round; it sends none of them on.
    if (payload.contains(QStringLiteral("worktrees")))
        return invalid(QStringLiteral("Worktrees are chosen on the computer that has them."));
    if (refreshRuns_.contains(teamId))
        return refused(QStringLiteral("team_busy"), QStringLiteral("The team is being refreshed."));
    if (const QJsonObject failure = refreshRefusal(payload); !failure.isEmpty())
        return failure;
    const qint64 expected = payload.value(QStringLiteral("expected_revision")).toInteger(-1);
    const bool deleteHistory = payload.value(QStringLiteral("delete_history")).toBool();
    const QJsonValue chosen = payload.value(QStringLiteral("handover"));
    // The leader whose draft this refresh uses, and leaves its context for.
    QString reviewed;
    const QString cutAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QJsonObject answer;
    const auto writes = [&](const teams::Team& next, const qint64 round, const int tasks,
                            const QStringList& members, QString* error) {
        for (const QString& member : members) {
            const auto it = sessions_.constFind(member);
            if (it == sessions_.cend())
                continue;
            StoredSession stored = withoutThread(it->stored);
            if (!journal_->writeContextFloor(
                    member, stored.generation,
                    {.cursor = stored.lastCursor, .adapter = stored.adapter}, error))
                return false;
            if (deleteHistory && !journal_->writeHistoryCut({.sessionId = member,
                                                             .generation = stored.generation,
                                                             .teamId = teamId,
                                                             .cursor = stored.lastCursor,
                                                             .cutAt = cutAt},
                                                            takeThreads(stored), error))
                return false;
            if (!journal_->upsertSession(stored)) {
                *error = journal_->errorString();
                return false;
            }
        }
        const QJsonObject& record = next.leaderHandover;
        reviewed.clear();
        if (record.value(QStringLiteral("source")).toString() ==
                teams::handover::fromRefreshDraft &&
            record.value(QStringLiteral("state")).toString() == teams::handover::deliver) {
            reviewed = record.value(QStringLiteral("session_id")).toString();
            if (const auto it = sessions_.constFind(reviewed); it != sessions_.cend()) {
                const StoredSession stored = withoutThread(it->stored);
                if (!journal_->writeContextFloor(
                        reviewed, stored.generation,
                        {.cursor = stored.lastCursor, .adapter = stored.adapter}, error))
                    return false;
                if (!journal_->upsertSession(stored)) {
                    *error = journal_->errorString();
                    return false;
                }
            }
        }
        answer = {{QStringLiteral("ok"), true},
                  {QStringLiteral("team"), teams_->teamJson(next)},
                  {QStringLiteral("round"), round},
                  {QStringLiteral("archived_tasks"), tasks},
                  {QStringLiteral("refreshed_members"), QJsonArray::fromStringList(members)}};
        if (present)
            answer = present(next, answer);
        // With the refresh itself: an engine that stops before answering repeats this answer.
        if (!messageId.isEmpty() && !journal_->storeCommandResult(messageId, answer)) {
            *error = journal_->errorString();
            return false;
        }
        return true;
    };
    const auto refreshed = teams_->refresh(teamId, expected, QStringLiteral("user"), deleteHistory,
                                           writes, chosen.toObject());
    if (!refreshed.result.ok())
        return refreshFailure(teamId, refreshed);
    for (const QString& member : refreshed.members)
        closeMemberContext(member, deleteHistory, QStringLiteral("team_refresh"));
    if (!reviewed.isEmpty()) {
        closeMemberContext(reviewed, false, QStringLiteral("leader_handover"), refreshed.round);
        // What the draft kept queued is for the new round.
        QTimer::singleShot(0, agents_, &AgentBroker::resume);
    }
    scheduleLeaderHandover();
    if (deleteHistory) {
        scheduleHistoryPurge(0);
        scheduleDeletionWork();
    }
    return answer;
}

// The next turn of this member starts a new native thread with nothing from before.
void SessionHost::closeMemberContext(const QString& sessionId, const bool historyDeleted,
                                     const QString& reason, const qint64 round) {
    const auto it = sessions_.find(sessionId);
    if (it == sessions_.end())
        return;
    Session& session = *it;
    if (!session.stored.threadId.isEmpty())
        sessionsByThread_.remove(session.stored.threadId);
    session.stored = withoutThread(session.stored);
    if (historyDeleted)
        session.stored.providerThreads = QStringLiteral("{}");
    session.attachedToProvider = false;
    session.handoffFrom.clear();
    session.contextResetNote.clear();
    session.contextWorktreePending = false;
    session.toldContextKey.clear();
    session.postTurnCompactionCursor = 0;
    session.turnContextTokens = -1;
    session.lastTurnEnded = {};
    session.contextTokens = -1;
    session.threadActivityRestored = true;
    teamWakeTasks_.removeIf(
        [&](const auto& entry) { return entry.value().sessionId == sessionId; });
    QString failure;
    QJsonObject mark{{QStringLiteral("reason"), reason},
                     {QStringLiteral("provider"), session.stored.adapter}};
    // Where a client draws the round's line and reads its handover.
    if (round > 0)
        mark.insert(QStringLiteral("round"), round);
    if (!appendEvent(session, QStringLiteral("session.context_reset"), mark, &failure))
        qWarning("Unable to mark the new context in %s: %s", qUtf8Printable(sessionId),
                 qUtf8Printable(failure));
}

QJsonObject SessionHost::teamRoundsCommand(const QString& type, const QJsonObject& payload) {
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    if (!teams_->team(teamId))
        return refused(QStringLiteral("team_not_found"),
                       QStringLiteral("The team no longer exists."));
    const auto before = pageNumber(payload, QStringLiteral("before"));
    const auto limit = pageNumber(payload, QStringLiteral("limit"));
    if (!before || !limit)
        return invalid(QStringLiteral("before and limit are whole numbers, 0 or more."));
    const int size = static_cast<int>(std::min<qint64>(*limit, teams::maximumPage));
    QJsonObject answer;
    if (type == QStringLiteral("team.rounds.list")) {
        answer = teams_->roundsJson(teamId, *before, size);
    } else {
        const QString section =
            payload.value(QStringLiteral("section")).toString(QStringLiteral("tasks"));
        if (section != QStringLiteral("tasks") && section != QStringLiteral("decisions") &&
            section != QStringLiteral("updates"))
            return invalid(QStringLiteral("section is tasks, decisions or updates."));
        const auto round = teams_->roundJson(
            teamId, payload.value(QStringLiteral("round")).toInteger(), section, *before, size);
        if (!round)
            return refused(QStringLiteral("round_not_found"),
                           QStringLiteral("The team has no such round."));
        answer = *round;
    }
    answer.insert(QStringLiteral("ok"), true);
    return answer;
}

// What a cut leaves outside the journal: stored media no remaining message names, and the
// handoff transcripts written before it.
bool SessionHost::dropCutFiles(const HistoryCut& cut) {
    auto kept = journal_->mediaReferences(cut.sessionId);
    if (!kept)
        return false; // Nothing is released on a guess.
    for (const auto& [sessionId, images] : std::as_const(unjournalledImages_))
        if (sessionId == cut.sessionId)
            for (const QJsonValue& image : images)
                kept->insert(image.toObject().value(QStringLiteral("media_ref")).toString());
    if (!mediaStore_.retainReferences(cut.sessionId, *kept))
        return false;
    const QString directory = handoffDirectory(cut.sessionId);
    // QDir("") is the current folder: nothing may be removed through an empty path.
    if (directory.isEmpty() || !QDir::isAbsolutePath(directory))
        return true;
    const QFileInfo info(directory);
    if (!info.exists())
        return true;
    // An unreadable folder lists as empty.
    if (!info.isReadable() || !info.isExecutable())
        return false;
    const QDateTime cutAt = QDateTime::fromString(cut.cutAt, Qt::ISODateWithMs);
    bool removed = true;
    for (const QFileInfo& file :
         QDir(directory).entryInfoList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot))
        if (file.lastModified() <= cutAt)
            removed = QFile::remove(file.absoluteFilePath()) && removed;
    return removed;
}

} // namespace faifocode::daemon
