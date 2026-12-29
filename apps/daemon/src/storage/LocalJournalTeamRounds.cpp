// ADR 2026-12-28 (team refresh): closed rounds, their archived tasks and decisions, and the
// note a member's next turn carries. None of it is in the team's document, so an older engine
// that rewrites the document cannot lose it.
#include "storage/LocalJournal.h"

#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>

namespace faifocode::daemon {
namespace {

const QString roundColumns =
    QStringLiteral("team_id, round, started_at, closed_at, actor, team_revision, "
                   "updates_through, tasks, decisions, history_deleted");
const QString itemColumns =
    QStringLiteral("team_id, round, kind, number, item_id, document, places_left");

QString compact(const QJsonObject& value) {
    return QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact));
}

TeamRoundRecord roundFrom(const QSqlQuery& query) {
    return {.teamId = query.value(0).toLongLong(),
            .round = query.value(1).toLongLong(),
            .startedAt = query.value(2).toString(),
            .closedAt = query.value(3).toString(),
            .actor = query.value(4).toString(),
            .teamRevision = query.value(5).toLongLong(),
            .updatesThrough = query.value(6).toLongLong(),
            .tasks = query.value(7).toInt(),
            .decisions = query.value(8).toInt(),
            .historyDeleted = query.value(9).toBool()};
}

TeamRoundItem itemFrom(const QSqlQuery& query) {
    return {.teamId = query.value(0).toLongLong(),
            .round = query.value(1).toLongLong(),
            .kind = query.value(2).toString(),
            .number = query.value(3).toLongLong(),
            .itemId = query.value(4).toString(),
            .document = QJsonDocument::fromJson(query.value(5).toString().toUtf8()).object(),
            .placesLeft = query.value(6).toBool()};
}

} // namespace

bool LocalJournal::initializeTeamRounds() {
    const QStringList statements{
        QStringLiteral("CREATE TABLE IF NOT EXISTS team_rounds (team_id INTEGER NOT NULL, round "
                       "INTEGER NOT NULL, started_at TEXT NOT NULL, closed_at TEXT NOT NULL, "
                       "actor TEXT NOT NULL, team_revision INTEGER NOT NULL, updates_through "
                       "INTEGER NOT NULL, tasks INTEGER NOT NULL, decisions INTEGER NOT NULL, "
                       "history_deleted INTEGER NOT NULL, PRIMARY KEY (team_id, round))"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS team_round_items (team_id INTEGER NOT NULL, "
                       "round INTEGER NOT NULL, kind TEXT NOT NULL, number INTEGER NOT NULL, "
                       "item_id TEXT NOT NULL, document TEXT NOT NULL, places_left INTEGER NOT "
                       "NULL DEFAULT 0, PRIMARY KEY (team_id, kind, number))"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS team_round_items_round ON "
                       "team_round_items(team_id, round, kind, number)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS team_round_handovers (team_id INTEGER NOT "
                       "NULL, round INTEGER NOT NULL, document TEXT NOT NULL, PRIMARY KEY "
                       "(team_id, round))"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS team_round_notes (session_id TEXT PRIMARY "
                       "KEY, team_id INTEGER NOT NULL, note TEXT NOT NULL)")};
    QSqlQuery query(database_);
    for (const QString& statement : statements)
        if (!query.exec(statement)) {
            setError(query.lastError().text());
            return false;
        }
    return true;
}

bool LocalJournal::writeTeamRound(const TeamRoundRecord& round, const QList<TeamRoundItem>& items,
                                  QString* error) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("INSERT INTO team_rounds (%1) VALUES (?, ?, ?, ?, ?, ?, ?, ?, "
                                 "?, ?)")
                      .arg(roundColumns));
    query.addBindValue(round.teamId);
    query.addBindValue(round.round);
    query.addBindValue(round.startedAt);
    query.addBindValue(round.closedAt);
    query.addBindValue(round.actor);
    query.addBindValue(round.teamRevision);
    query.addBindValue(round.updatesThrough);
    query.addBindValue(round.tasks);
    query.addBindValue(round.decisions);
    query.addBindValue(round.historyDeleted ? 1 : 0);
    if (!query.exec()) {
        *error = query.lastError().text();
        return false;
    }
    query.prepare(QStringLiteral("INSERT INTO team_round_items (%1) VALUES (?, ?, ?, ?, ?, ?, ?)")
                      .arg(itemColumns));
    for (const TeamRoundItem& item : items) {
        query.addBindValue(item.teamId);
        query.addBindValue(item.round);
        query.addBindValue(item.kind);
        query.addBindValue(item.number);
        query.addBindValue(item.itemId);
        query.addBindValue(compact(item.document));
        query.addBindValue(item.placesLeft ? 1 : 0);
        if (!query.exec()) {
            *error = query.lastError().text();
            return false;
        }
    }
    return true;
}

bool LocalJournal::writeTeamRoundHandover(const qint64 teamId, const qint64 round,
                                          const QJsonObject& document, QString* error) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("INSERT OR REPLACE INTO team_round_handovers (team_id, round, "
                                 "document) VALUES (?, ?, ?)"));
    query.addBindValue(teamId);
    query.addBindValue(round);
    query.addBindValue(compact(document));
    if (query.exec())
        return true;
    *error = query.lastError().text();
    return false;
}

std::optional<QJsonObject> LocalJournal::teamRoundHandover(const qint64 teamId,
                                                           const qint64 round) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT document FROM team_round_handovers WHERE team_id = ? AND "
                                 "round = ?"));
    query.addBindValue(teamId);
    query.addBindValue(round);
    if (!query.exec() || !query.next())
        return std::nullopt;
    return QJsonDocument::fromJson(query.value(0).toString().toUtf8()).object();
}

bool LocalJournal::saveTeamRoundItem(const TeamRoundItem& item, QString* error) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("UPDATE team_round_items SET document = ?, places_left = ? WHERE "
                                 "team_id = ? AND kind = ? AND number = ?"));
    query.addBindValue(compact(item.document));
    query.addBindValue(item.placesLeft ? 1 : 0);
    query.addBindValue(item.teamId);
    query.addBindValue(item.kind);
    query.addBindValue(item.number);
    if (query.exec() && query.numRowsAffected() == 1)
        return true;
    if (error)
        *error = query.lastError().text();
    return false;
}

QList<TeamRoundRecord> LocalJournal::teamRounds(const qint64 teamId, const qint64 before,
                                                const int limit) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT %1 FROM team_rounds WHERE team_id = ? AND (? <= 0 OR "
                                 "round < ?) ORDER BY round DESC LIMIT ?")
                      .arg(roundColumns));
    query.addBindValue(teamId);
    query.addBindValue(before);
    query.addBindValue(before);
    query.addBindValue(limit);
    QList<TeamRoundRecord> rounds;
    if (!query.exec()) {
        setError(query.lastError().text());
        return rounds;
    }
    while (query.next())
        rounds.append(roundFrom(query));
    return rounds;
}

std::optional<TeamRoundRecord> LocalJournal::teamRound(const qint64 teamId,
                                                       const qint64 round) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT %1 FROM team_rounds WHERE team_id = ? AND round = ?")
                      .arg(roundColumns));
    query.addBindValue(teamId);
    query.addBindValue(round);
    if (!query.exec() || !query.next())
        return std::nullopt;
    return roundFrom(query);
}

QList<TeamRoundItem> LocalJournal::teamRoundItems(const qint64 teamId, const qint64 round,
                                                  const QString& kind, const qint64 before,
                                                  const int limit) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT %1 FROM team_round_items WHERE team_id = ? AND round = ? "
                                 "AND kind = ? AND (? <= 0 OR number < ?) ORDER BY number DESC "
                                 "LIMIT ?")
                      .arg(itemColumns));
    query.addBindValue(teamId);
    query.addBindValue(round);
    query.addBindValue(kind);
    query.addBindValue(before);
    query.addBindValue(before);
    query.addBindValue(limit);
    QList<TeamRoundItem> items;
    if (!query.exec()) {
        setError(query.lastError().text());
        return items;
    }
    while (query.next())
        items.append(itemFrom(query));
    return items;
}

std::optional<TeamRoundItem> LocalJournal::teamRoundItem(const qint64 teamId, const QString& kind,
                                                         const QString& itemId) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT %1 FROM team_round_items WHERE team_id = ? AND kind = ? "
                                 "AND item_id = ?")
                      .arg(itemColumns));
    query.addBindValue(teamId);
    query.addBindValue(kind);
    query.addBindValue(itemId);
    if (!query.exec() || !query.next())
        return std::nullopt;
    return itemFrom(query);
}

QList<TeamRoundItem> LocalJournal::teamRoundItemsOfKind(const qint64 teamId,
                                                        const QString& kind) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT %1 FROM team_round_items WHERE team_id = ? AND kind = ? "
                                 "ORDER BY number")
                      .arg(itemColumns));
    query.addBindValue(teamId);
    query.addBindValue(kind);
    QList<TeamRoundItem> items;
    if (!query.exec()) {
        setError(query.lastError().text());
        return items;
    }
    while (query.next())
        items.append(itemFrom(query));
    return items;
}

QList<TeamRoundItem> LocalJournal::teamRoundItemsWithPlaces() const {
    QSqlQuery query(database_);
    QList<TeamRoundItem> items;
    if (!query.exec(QStringLiteral("SELECT %1 FROM team_round_items WHERE places_left = 1")
                        .arg(itemColumns))) {
        setError(query.lastError().text());
        return items;
    }
    while (query.next())
        items.append(itemFrom(query));
    return items;
}

qint64 LocalJournal::newestTeamUpdate(const qint64 teamId) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT MAX(id) FROM team_updates WHERE team_id = ?"));
    query.addBindValue(teamId);
    return query.exec() && query.next() ? query.value(0).toLongLong() : 0;
}

bool LocalJournal::writeTeamRoundNote(const qint64 teamId, const QString& sessionId,
                                      const QString& note, QString* error) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("INSERT OR REPLACE INTO team_round_notes (session_id, team_id, "
                                 "note) VALUES (?, ?, ?)"));
    query.addBindValue(sessionId);
    query.addBindValue(teamId);
    query.addBindValue(note);
    if (query.exec())
        return true;
    *error = query.lastError().text();
    return false;
}

QString LocalJournal::teamRoundNote(const QString& sessionId) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT note FROM team_round_notes WHERE session_id = ?"));
    query.addBindValue(sessionId);
    return query.exec() && query.next() ? query.value(0).toString() : QString{};
}

void LocalJournal::forgetTeamRoundNote(const QString& sessionId) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("DELETE FROM team_round_notes WHERE session_id = ?"));
    query.addBindValue(sessionId);
    if (!query.exec())
        setError(query.lastError().text());
}

} // namespace faifocode::daemon
