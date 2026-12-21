#include "storage/LocalJournal.h"

#include <QFileInfo>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <limits>

namespace faifocode::daemon {

QString LocalJournal::turnProviderInCheckout(const QString& sessionId, qint64 generation,
                                             const QString& path, const QString& before,
                                             const QString& currentProvider) const {
    const auto canonical = QFileInfo(path).canonicalFilePath();
    if (canonical.isEmpty())
        return {};
    QSqlQuery query(database_);
    // The first provider switch after a recorded turn names the adapter that ran it.
    query.prepare(QStringLiteral(
        "SELECT (SELECT json_extract(s.payload, '$.from') FROM replay_events s "
        "WHERE s.session_id=c.session_id AND s.generation=c.generation AND s.cursor>c.cursor "
        "AND s.event_type='session.provider_changed' ORDER BY s.cursor LIMIT 1), "
        "c.context_revision,c.cursor "
        "FROM transcript_turn_checkouts c JOIN replay_events p ON p.session_id=c.session_id "
        "AND p.generation=c.generation AND p.cursor=c.cursor "
        "WHERE c.session_id=? AND c.generation=? AND c.path=? AND c.checkout_identity<>'' "
        "AND julianday(p.sent_at)<=julianday(?) AND EXISTS (SELECT 1 FROM replay_events t "
        "WHERE t.session_id=p.session_id AND t.generation=p.generation "
        "AND t.turn_sequence=p.turn_sequence AND t.event_type='turn.started' AND t.cursor>p.cursor "
        "AND julianday(t.sent_at)<=julianday(?)) ORDER BY c.cursor DESC LIMIT 1"));
    query.addBindValue(sessionId);
    query.addBindValue(generation);
    query.addBindValue(canonical);
    query.addBindValue(before);
    query.addBindValue(before);
    if (!query.exec() || !query.next())
        return {};
    const auto provider = query.value(0).isNull() ? currentProvider : query.value(0).toString();
    const auto revision = query.value(1).toLongLong();
    const auto cursor = query.value(2).toLongLong();
    query.finish();
    StoredSession owner;
    owner.id = sessionId;
    owner.generation = generation;
    return recordedTurnCheckoutRoot(owner, revision, cursor) == canonical ? provider : QString{};
}

QJsonObject LocalJournal::decisionTurnEvent(const QString& sessionId, qint64 generation,
                                            qint64 turn, const QString& type) const {
    QSqlQuery query(database_);
    query.prepare(
        QStringLiteral("SELECT payload, sent_at, cursor FROM replay_events WHERE session_id = ? "
                       "AND generation = ? AND turn_sequence = ? AND event_type = ? "
                       "AND (event_type != 'turn.completed' OR COALESCE(json_extract(payload, "
                       "'$.compaction'), '') "
                       "NOT IN ('idle', 'post_turn', 'manual')) ORDER BY cursor DESC LIMIT 1"));
    query.addBindValue(sessionId);
    query.addBindValue(generation);
    query.addBindValue(turn);
    query.addBindValue(type);
    if (!query.exec() || !query.next())
        return {};
    return {{"payload", QJsonDocument::fromJson(query.value(0).toByteArray()).object()},
            {"sent_at", query.value(1).toString()},
            {"cursor", query.value(2).toLongLong()}};
}

QJsonArray LocalJournal::appendTurnStart(const StoredSession& session, const QJsonObject& prompt,
                                         const QJsonObject& configuration, QString* error,
                                         const std::optional<QString>& executionSource,
                                         const QJsonObject& decisionLaunch) {
    const qint64 count = configuration.isEmpty() ? 2 : 3;
    if (session.lastCursor < 0 || session.lastCursor > std::numeric_limits<qint64>::max() - count) {
        if (error)
            *error = QStringLiteral("Journal counters are unsupported or exhausted.");
        return {};
    }
    if (!database_.transaction()) {
        if (error)
            *error = database_.lastError().text();
        return {};
    }
    const auto fail = [&](QString message) {
        if (message.isEmpty())
            message = QStringLiteral("The local journal rejected turn acceptance.");
        database_.rollback();
        setError(message);
        if (error)
            *error = message;
        return QJsonArray{};
    };
    if (!upsertSession(session) || !recordSessionContext(session))
        return fail(errorString());
    auto contextualPrompt = prompt;
    contextualPrompt.insert(QStringLiteral("context_revision"), session.contextRevision);
    QString appendError;
    const auto first =
        appendEventWithMutation(session.id, session.generation, QStringLiteral("user.message"),
                                contextualPrompt, &appendError, {}, false);
    if (first < 0)
        return fail(appendError);
    if (executionSource && !recordTurnCheckout(session, first, *executionSource))
        return fail(errorString());
    if (appendEventWithMutation(session.id, session.generation, QStringLiteral("turn.queued"),
                                {{QStringLiteral("context_revision"), session.contextRevision}},
                                &appendError, {}, false) < 0)
        return fail(appendError);
    if (!decisionLaunch.isEmpty()) {
        QSqlQuery launch(database_);
        launch.prepare("INSERT OR REPLACE INTO decision_launches VALUES (?, ?, ?, ?)");
        launch.addBindValue(session.id);
        launch.addBindValue(session.generation);
        launch.addBindValue(session.currentTurnSequence + 1);
        auto payload = decisionLaunch;
        if (executionSource)
            payload.insert("source_turn_cursor", first);
        launch.addBindValue(QJsonDocument(payload).toJson(QJsonDocument::Compact));
        if (!launch.exec())
            return fail(launch.lastError().text());
    }
    if (!configuration.isEmpty() &&
        appendEventWithMutation(session.id, session.generation,
                                QStringLiteral("session.configuration_changed"), configuration,
                                &appendError, {}, false) < 0)
        return fail(appendError);
    // Read the bounded receipt before commit: a read failure must not become a
    // rejected command whose prompt has already been persisted.
    const auto events = eventsAfter(session.id, session.generation, first - 1, int(count));
    if (events.size() != count)
        return fail(QStringLiteral("The turn acceptance receipt is incomplete."));
    if (!database_.commit())
        return fail(database_.lastError().text());
    return events;
}

QJsonObject LocalJournal::pendingDecisionLaunch(const StoredSession& session) const {
    QSqlQuery query(database_);
    query.prepare("SELECT launch FROM decision_launches WHERE session_id = ? "
                  "AND generation = ? AND turn_sequence = ?");
    query.addBindValue(session.id);
    query.addBindValue(session.generation);
    query.addBindValue(session.currentTurnSequence);
    if (!query.exec() || !query.next())
        return {};
    return QJsonDocument::fromJson(query.value(0).toByteArray()).object();
}

bool LocalJournal::claimDecisionLaunch(const StoredSession& session) {
    QSqlQuery query(database_);
    query.prepare("DELETE FROM decision_launches WHERE session_id = ? "
                  "AND generation = ? AND turn_sequence = ?");
    query.addBindValue(session.id);
    query.addBindValue(session.generation);
    query.addBindValue(session.currentTurnSequence);
    return query.exec() && query.numRowsAffected() == 1;
}

} // namespace faifocode::daemon
