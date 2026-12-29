// ADR 0114, open point 4: one JSON document per team, a session → team index that makes
// "one team per conversation" a constraint, and the append-only log of updates.
#include "storage/LocalJournal.h"

#include <QJsonDocument>
#include <QRandomGenerator>
#include <QSqlError>
#include <QSqlQuery>

#include <algorithm>

namespace faifocode::daemon {
namespace {

QString compact(const QJsonObject& value) {
    return QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact));
}

QJsonObject parsed(const QString& text) { return QJsonDocument::fromJson(text.toUtf8()).object(); }

} // namespace

bool LocalJournal::initializeTeams() {
    QSqlQuery query(database_);
    const QStringList statements{
        QStringLiteral("CREATE TABLE IF NOT EXISTS teams (id INTEGER PRIMARY KEY AUTOINCREMENT, "
                       "repository TEXT NOT NULL, document TEXT NOT NULL, revision INTEGER NOT "
                       "NULL, created_at TEXT NOT NULL, changed_at TEXT NOT NULL)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS team_members (session_id TEXT PRIMARY KEY, "
                       "team_id INTEGER NOT NULL)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS team_members_team ON team_members(team_id)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS team_conversation_deletions (session_id "
                       "TEXT PRIMARY KEY, generation INTEGER NOT NULL)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS team_updates (id INTEGER PRIMARY KEY "
                       "AUTOINCREMENT, team_id INTEGER NOT NULL, at TEXT NOT NULL, actor TEXT NOT "
                       "NULL, kind TEXT NOT NULL, task_id TEXT NOT NULL DEFAULT '', text TEXT NOT "
                       "NULL, data TEXT NOT NULL DEFAULT '{}', actionable INTEGER NOT NULL DEFAULT "
                       "0, digested INTEGER NOT NULL DEFAULT 0)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS team_updates_team ON team_updates(team_id, id)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS team_updates_task ON "
                       "team_updates(team_id, task_id, id)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS team_history_texts (team_id INTEGER NOT "
                       "NULL, task_id TEXT NOT NULL, entry INTEGER NOT NULL, text TEXT NOT NULL, "
                       "PRIMARY KEY (team_id, task_id, entry))"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS team_settings (singleton INTEGER PRIMARY KEY "
                       "CHECK(singleton=1), document TEXT NOT NULL)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS daemon_label (singleton INTEGER PRIMARY KEY "
                       "CHECK(singleton=1), label TEXT NOT NULL)")};
    for (const QString& statement : statements) {
        if (!query.exec(statement)) {
            setError(query.lastError().text());
            return false;
        }
    }
    return true;
}

QJsonObject LocalJournal::teamSettings(bool* read) const {
    QSqlQuery query(database_);
    const bool ok =
        query.exec(QStringLiteral("SELECT document FROM team_settings WHERE singleton = 1"));
    if (read)
        *read = ok;
    return ok && query.next() ? parsed(query.value(0).toString()) : QJsonObject{};
}

bool LocalJournal::saveTeamSettings(const QJsonObject& settings, QString* error) {
    QSqlQuery query(database_);
    query.prepare(
        QStringLiteral("INSERT INTO team_settings (singleton, document) VALUES (1, ?) "
                       "ON CONFLICT(singleton) DO UPDATE SET document = excluded.document"));
    query.addBindValue(compact(settings));
    if (query.exec())
        return true;
    if (error)
        *error = query.lastError().text();
    return false;
}

QString LocalJournal::daemonLabel() {
    const auto stored = [this] {
        QSqlQuery query(database_);
        return query.exec(QStringLiteral("SELECT label FROM daemon_label WHERE singleton = 1")) &&
                       query.next()
                   ? query.value(0).toString()
                   : QString{};
    };
    if (const QString label = stored(); !label.isEmpty())
        return label;
    // Without letters and digits that are read as one another.
    static constexpr QLatin1StringView characters("abcdefghjkmnpqrstuvwxyz23456789");
    QString label;
    for (int count = 0; count < 6; ++count)
        label +=
            characters.at(QRandomGenerator::system()->bounded(static_cast<int>(characters.size())));
    QSqlQuery insert(database_);
    insert.prepare(
        QStringLiteral("INSERT OR IGNORE INTO daemon_label (singleton, label) VALUES (1, ?)"));
    insert.addBindValue(label);
    // A label that is not stored would be another one after a restart.
    return insert.exec() ? stored() : QString{};
}

bool LocalJournal::writeTeamMembers(const qint64 teamId, const QStringList& sessions,
                                    QString* error) {
    QSqlQuery clear(database_);
    clear.prepare(QStringLiteral("DELETE FROM team_members WHERE team_id = ?"));
    clear.addBindValue(teamId);
    if (!clear.exec()) {
        *error = clear.lastError().text();
        return false;
    }
    for (const QString& session : sessions) {
        QSqlQuery insert(database_);
        insert.prepare(
            QStringLiteral("INSERT INTO team_members (session_id, team_id) VALUES (?, ?)"));
        insert.addBindValue(session);
        insert.addBindValue(teamId);
        if (!insert.exec()) {
            *error = insert.lastError().text();
            return false;
        }
    }
    return true;
}

std::optional<qint64> LocalJournal::insertTeam(const QString& repository, QJsonObject document,
                                               const QStringList& sessions, QString* error) {
    QString failure;
    if (!database_.transaction()) {
        if (error)
            *error = database_.lastError().text();
        return std::nullopt;
    }
    const QString now = document.value(QStringLiteral("created_at")).toString();
    QSqlQuery insert(database_);
    insert.prepare(QStringLiteral("INSERT INTO teams (repository, document, revision, created_at, "
                                  "changed_at) VALUES (?, '{}', 1, ?, ?)"));
    insert.addBindValue(repository);
    insert.addBindValue(now);
    insert.addBindValue(now);
    if (!insert.exec()) {
        failure = insert.lastError().text();
        database_.rollback();
        if (error)
            *error = failure;
        return std::nullopt;
    }
    const qint64 id = insert.lastInsertId().toLongLong();
    document.insert(QStringLiteral("id"), QString::number(id));
    document.insert(QStringLiteral("revision"), 1);
    QSqlQuery update(database_);
    update.prepare(QStringLiteral("UPDATE teams SET document = ? WHERE id = ?"));
    update.addBindValue(compact(document));
    update.addBindValue(id);
    if (!update.exec() || !writeTeamMembers(id, sessions, &failure)) {
        if (failure.isEmpty())
            failure = update.lastError().text();
        database_.rollback();
        if (error)
            *error = failure;
        return std::nullopt;
    }
    if (!database_.commit()) {
        if (error)
            *error = database_.lastError().text();
        database_.rollback();
        return std::nullopt;
    }
    return id;
}

bool LocalJournal::saveTeam(const qint64 teamId, const qint64 expectedRevision,
                            const QJsonObject& document, const QStringList& sessions,
                            QString* error, const QList<TeamUpdateRecord>& updates,
                            const std::function<bool(QString*)>& within) {
    QString failure;
    if (!database_.transaction()) {
        if (error)
            *error = database_.lastError().text();
        return false;
    }
    QSqlQuery update(database_);
    // T-90: the repository column follows the document, since a team can change repository.
    update.prepare(QStringLiteral("UPDATE teams SET document = ?, repository = ?, revision = ?, "
                                  "changed_at = ? WHERE id = ? AND revision = ?"));
    update.addBindValue(compact(document));
    update.addBindValue(document.value(QStringLiteral("repository")).toString());
    update.addBindValue(document.value(QStringLiteral("revision")).toInteger());
    update.addBindValue(document.value(QStringLiteral("changed_at")).toString());
    update.addBindValue(teamId);
    update.addBindValue(expectedRevision);
    if (!update.exec() || update.numRowsAffected() != 1) {
        failure = update.lastError().text();
        if (failure.isEmpty())
            failure = QStringLiteral("The team changed meanwhile.");
    } else if (!writeTeamMembers(teamId, sessions, &failure)) {
        // failure is set.
    } else {
        bool written = true;
        for (const auto& record : updates) {
            if (!appendTeamUpdate(record, &failure)) {
                written = false;
                break;
            }
        }
        if (written && (!within || within(&failure))) {
            if (database_.commit())
                return true;
            failure = database_.lastError().text();
        }
    }
    database_.rollback();
    if (error)
        *error = failure;
    return false;
}

bool LocalJournal::deleteTeam(const qint64 teamId, QString* error,
                              const QList<QPair<QString, qint64>>& conversations) {
    if (!database_.transaction()) {
        if (error)
            *error = database_.lastError().text();
        return false;
    }
    for (const QString& statement :
         {QStringLiteral("DELETE FROM team_updates WHERE team_id = ?"),
          QStringLiteral("DELETE FROM team_history_texts WHERE team_id = ?"),
          QStringLiteral("DELETE FROM team_rounds WHERE team_id = ?"),
          QStringLiteral("DELETE FROM team_round_items WHERE team_id = ?"),
          QStringLiteral("DELETE FROM team_round_handovers WHERE team_id = ?"),
          QStringLiteral("DELETE FROM team_round_notes WHERE team_id = ?"),
          QStringLiteral("DELETE FROM team_members WHERE team_id = ?"),
          QStringLiteral("DELETE FROM teams WHERE id = ?")}) {
        QSqlQuery query(database_);
        query.prepare(statement);
        query.addBindValue(teamId);
        if (!query.exec()) {
            if (error)
                *error = query.lastError().text();
            database_.rollback();
            return false;
        }
    }
    for (const auto& [sessionId, generation] : conversations) {
        QSqlQuery query(database_);
        query.prepare(QStringLiteral("INSERT OR REPLACE INTO team_conversation_deletions "
                                     "(session_id, generation) VALUES (?, ?)"));
        query.addBindValue(sessionId);
        query.addBindValue(generation);
        if (!query.exec()) {
            if (error)
                *error = query.lastError().text();
            database_.rollback();
            return false;
        }
    }
    // Team and team_start schedules belong to the team; their runs go with them.
    if (!removeSchedulesForTeam(QString::number(teamId), error)) {
        database_.rollback();
        return false;
    }
    if (database_.commit())
        return true;
    if (error)
        *error = database_.lastError().text();
    database_.rollback();
    return false;
}

QList<QPair<QString, qint64>> LocalJournal::pendingTeamConversationDeletions() const {
    QList<QPair<QString, qint64>> pending;
    QSqlQuery query(database_);
    if (query.exec(
            QStringLiteral("SELECT session_id, generation FROM team_conversation_deletions")))
        while (query.next())
            pending.append({query.value(0).toString(), query.value(1).toLongLong()});
    return pending;
}

void LocalJournal::forgetTeamConversationDeletion(const QString& sessionId) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("DELETE FROM team_conversation_deletions WHERE session_id = ?"));
    query.addBindValue(sessionId);
    if (!query.exec())
        qWarning("Unable to forget a finished team conversation deletion.");
}

bool LocalJournal::saveTeamHistoryText(const qint64 teamId, const QString& taskId,
                                       const qsizetype entry, const QString& text, QString* error) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("INSERT OR REPLACE INTO team_history_texts (team_id, task_id, "
                                 "entry, text) VALUES (?, ?, ?, ?)"));
    query.addBindValue(teamId);
    query.addBindValue(taskId);
    query.addBindValue(static_cast<qint64>(entry));
    query.addBindValue(text);
    if (query.exec())
        return true;
    if (error)
        *error = query.lastError().text();
    return false;
}

std::optional<QString> LocalJournal::teamHistoryText(const qint64 teamId, const QString& taskId,
                                                     const qsizetype entry) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT text FROM team_history_texts WHERE team_id = ? AND "
                                 "task_id = ? AND entry = ?"));
    query.addBindValue(teamId);
    query.addBindValue(taskId);
    query.addBindValue(static_cast<qint64>(entry));
    if (!query.exec() || !query.next())
        return std::nullopt;
    return query.value(0).toString();
}

QSet<qsizetype> LocalJournal::teamHistoryTextEntries(const qint64 teamId,
                                                     const QString& taskId) const {
    QSet<qsizetype> entries;
    QSqlQuery query(database_);
    query.prepare(
        QStringLiteral("SELECT entry FROM team_history_texts WHERE team_id = ? AND task_id = ?"));
    query.addBindValue(teamId);
    query.addBindValue(taskId);
    if (!query.exec())
        return entries;
    while (query.next())
        entries.insert(query.value(0).toLongLong());
    return entries;
}

QList<QJsonObject> LocalJournal::teamDocuments(bool* read) const {
    QList<QJsonObject> documents;
    QSqlQuery query(database_);
    const bool ran = query.exec(QStringLiteral("SELECT document FROM teams ORDER BY id"));
    if (read)
        *read = ran;
    if (!ran)
        return documents;
    while (query.next())
        documents.append(parsed(query.value(0).toString()));
    // A read that stopped part way is not the whole list: report it and return nothing,
    // so the caller keeps what it had instead of a list with teams missing.
    if (query.lastError().isValid()) {
        if (read)
            *read = false;
        return {};
    }
    return documents;
}

std::optional<qint64> LocalJournal::teamOfSession(const QString& sessionId) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT team_id FROM team_members WHERE session_id = ?"));
    query.addBindValue(sessionId);
    if (!query.exec() || !query.next())
        return std::nullopt;
    return query.value(0).toLongLong();
}

std::optional<qint64> LocalJournal::appendTeamUpdate(const TeamUpdateRecord& update,
                                                     QString* error) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("INSERT INTO team_updates (team_id, at, actor, kind, task_id, "
                                 "text, data, actionable) VALUES (?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(update.teamId);
    query.addBindValue(update.at);
    query.addBindValue(update.actor.isNull() ? QStringLiteral("") : update.actor);
    query.addBindValue(update.kind.isNull() ? QStringLiteral("") : update.kind);
    query.addBindValue(update.taskId.isNull() ? QStringLiteral("") : update.taskId);
    query.addBindValue(update.text.isNull() ? QStringLiteral("") : update.text);
    query.addBindValue(compact(update.data));
    query.addBindValue(update.actionable ? 1 : 0);
    if (!query.exec()) {
        if (error)
            *error = query.lastError().text();
        return std::nullopt;
    }
    return query.lastInsertId().toLongLong();
}

QList<TeamUpdateRecord> LocalJournal::teamUpdates(const qint64 teamId, const bool undigestedOnly,
                                                  const int limit, const qint64 beforeId,
                                                  const QString& planningRound,
                                                  const qint64 fromId) const {
    QList<TeamUpdateRecord> updates;
    QSqlQuery query(database_);
    query.prepare(
        QStringLiteral("SELECT id, at, actor, kind, task_id, text, data, actionable, digested "
                       "FROM team_updates WHERE team_id = ? %1 %3 %4 %5 ORDER BY id %2 LIMIT ?")
            .arg(undigestedOnly ? QStringLiteral("AND digested = 0") : QString{},
                 undigestedOnly ? QStringLiteral("ASC") : QStringLiteral("DESC"),
                 beforeId > 0 ? QStringLiteral("AND id < ?") : QString{},
                 planningRound.isEmpty()
                     ? QString{}
                     : QStringLiteral(
                           "AND kind GLOB 'planning_*' AND json_extract(data, '$.round_id') = ?"),
                 fromId > 0 ? QStringLiteral("AND id >= ?") : QString{}));
    query.addBindValue(teamId);
    if (beforeId > 0)
        query.addBindValue(beforeId);
    if (!planningRound.isEmpty())
        query.addBindValue(planningRound);
    if (fromId > 0)
        query.addBindValue(fromId);
    query.addBindValue(limit);
    if (!query.exec())
        return updates;
    while (query.next())
        updates.append({.id = query.value(0).toLongLong(),
                        .teamId = teamId,
                        .at = query.value(1).toString(),
                        .actor = query.value(2).toString(),
                        .kind = query.value(3).toString(),
                        .taskId = query.value(4).toString(),
                        .text = query.value(5).toString(),
                        .data = parsed(query.value(6).toString()),
                        .actionable = query.value(7).toInt() != 0,
                        .digested = query.value(8).toInt() != 0});
    return updates;
}

QSet<QString> LocalJournal::tasksCreatedAfterPlanningMerge(const qint64 teamId,
                                                           const QString& roundId) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral(
        "SELECT task_id FROM team_updates WHERE team_id = ? AND kind = 'task_created' "
        "AND id > (SELECT MAX(id) FROM team_updates WHERE team_id = ? AND kind = 'planning_merged' "
        "AND json_extract(data, '$.round_id') = ?)"));
    query.addBindValue(teamId);
    query.addBindValue(teamId);
    query.addBindValue(roundId);
    QSet<QString> tasks;
    if (query.exec())
        while (query.next())
            tasks.insert(query.value(0).toString());
    return tasks;
}

bool LocalJournal::teamQuestionWasDigested(const qint64 teamId, const QString& taskId,
                                           const QString& leader, const QString& key) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral(
        "SELECT 1 FROM team_updates WHERE team_id = ? AND task_id = ? "
        "AND kind = 'state' AND actionable = 1 AND digested = 1 AND actor <> ? "
        "AND json_extract(data, '$.question_key') = ? "
        "AND id > COALESCE((SELECT MAX(id) FROM team_updates WHERE team_id = ? AND task_id = ? "
        "AND (actor = ? OR actor = 'user') AND kind IN "
        "('task_assigned','task_handover','criteria','met','decision_raised','decision_answered',"
        "'decision_withdrawn','state')), 0) LIMIT 1"));
    query.addBindValue(teamId);
    query.addBindValue(taskId);
    query.addBindValue(leader);
    query.addBindValue(key);
    query.addBindValue(teamId);
    query.addBindValue(taskId);
    query.addBindValue(leader);
    return query.exec() && query.next();
}

bool LocalJournal::teamDigestIsDue(const qint64 teamId, const QString& leader) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT 1 FROM team_updates WHERE team_id = ? AND digested = 0 "
                                 "AND actionable = 1 AND actor <> ? AND kind <> 'wait' LIMIT 1"));
    query.addBindValue(teamId);
    query.addBindValue(leader);
    return query.exec() && query.next();
}

bool LocalJournal::markTeamUpdatesDigested(const qint64 teamId, const qint64 throughId) {
    QSqlQuery query(database_);
    query.prepare(
        QStringLiteral("UPDATE team_updates SET digested = 1 WHERE team_id = ? AND id <= ?"));
    query.addBindValue(teamId);
    query.addBindValue(throughId);
    return query.exec();
}

LocalJournal::ThreadActivityRecord LocalJournal::threadActivity(const QString& sessionId,
                                                                const qint64 generation) const {
    ThreadActivityRecord result;
    qint64 turnCursor = -1;
    qint64 usageCursor = -1;
    // The compacted projection is the durable history; the raw table may hold newer events
    // that are not projected yet. The newest of the two wins.
    for (const QString& table : {QStringLiteral("replay_events"), QStringLiteral("events")}) {
        const QString scope =
            QStringLiteral("FROM %1 WHERE session_id = ? AND generation = ? AND cursor > "
                           "COALESCE((SELECT MAX(cursor) FROM %1 WHERE session_id = ? AND "
                           "generation = ? AND event_type IN ('session.context_reset',"
                           "'session.context_resumed','session.provider_changed')), 0) ")
                .arg(table);
        const auto run = [&](const QString& sql) {
            QSqlQuery query(database_);
            query.prepare(sql);
            for (int pass = 0; pass < 2; ++pass) {
                query.addBindValue(sessionId);
                query.addBindValue(generation);
            }
            return query;
        };
        QSqlQuery ended = run(QStringLiteral("SELECT cursor, sent_at ") + scope +
                              QStringLiteral("AND event_type IN ('turn.completed',"
                                             "'runtime.stopped') ORDER BY cursor DESC LIMIT 1"));
        if (ended.exec() && ended.next() && ended.value(0).toLongLong() > turnCursor) {
            turnCursor = ended.value(0).toLongLong();
            result.lastTurnEndedAt = ended.value(1).toString();
        }
        QSqlQuery usage =
            run(QStringLiteral("SELECT cursor, json_extract(payload, "
                               "'$.tokenUsage.last.totalTokens') ") +
                scope +
                QStringLiteral("AND event_type = 'usage.context' ORDER BY cursor DESC LIMIT 1"));
        if (usage.exec() && usage.next() && usage.value(0).toLongLong() > usageCursor &&
            !usage.value(1).isNull()) {
            usageCursor = usage.value(0).toLongLong();
            result.contextTokens = usage.value(1).toLongLong();
        }
    }
    return result;
}

// Nothing indexes the event type, so the read is bounded by cursor: without the bound a
// conversation that never journaled one of these types would be walked from end to end.
QJsonObject LocalJournal::latestCheckoutNotice(const QString& sessionId,
                                               const qint64 generation) const {
    qint64 latest = -1;
    qint64 fetched = -1;
    QJsonObject result;
    for (const QString& table : {QStringLiteral("replay_events"), QStringLiteral("events")}) {
        QSqlQuery last(database_);
        last.prepare(
            QStringLiteral("SELECT MAX(cursor) FROM %1 WHERE session_id = ? AND generation = ?")
                .arg(table));
        last.addBindValue(sessionId);
        last.addBindValue(generation);
        if (!last.exec() || !last.next() || last.value(0).isNull())
            continue;
        const qint64 after = last.value(0).toLongLong() - checkoutNoticeCursorWindow;
        const auto newest = [&](const QString& types) {
            QSqlQuery query(database_);
            query.prepare(QStringLiteral("SELECT cursor, event_type, payload FROM %1 WHERE "
                                         "session_id = ? AND generation = ? AND cursor > ? AND "
                                         "event_type IN (%2) ORDER BY cursor DESC LIMIT 1")
                              .arg(table, types));
            query.addBindValue(sessionId);
            query.addBindValue(generation);
            query.addBindValue(after);
            query.exec();
            query.next();
            return query;
        };
        const auto shown = newest(QStringLiteral("'conversation.checkout_blocked',"
                                                 "'conversation.checkout_ready'"));
        if (shown.isValid() && shown.value(0).toLongLong() > latest) {
            latest = shown.value(0).toLongLong();
            result = shown.value(1).toString() == QStringLiteral("conversation.checkout_blocked")
                         ? QJsonDocument::fromJson(shown.value(2).toByteArray()).object()
                         : QJsonObject{};
        }
        const auto worked = newest(QStringLiteral("'conversation.checkout_fetched'"));
        if (worked.isValid())
            fetched = std::max(fetched, worked.value(0).toLongLong());
    }
    if (fetched > latest)
        result.remove(QStringLiteral("fetch_told"));
    return result;
}

} // namespace faifocode::daemon
