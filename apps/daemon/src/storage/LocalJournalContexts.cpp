#include "storage/LocalJournal.h"

#include <QDateTime>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace ketplus::daemon {

bool LocalJournal::initializeContexts() {
    QSqlQuery query(database_);
    if (!query.exec(
            QStringLiteral("CREATE TABLE IF NOT EXISTS session_contexts (session_id TEXT NOT NULL, "
                           "generation INTEGER NOT NULL, context_revision INTEGER NOT NULL, "
                           "worktree_path TEXT NOT NULL, first_cursor INTEGER NOT NULL, "
                           "PRIMARY KEY(session_id, generation, context_revision))"))) {
        setError(query.lastError().text());
        return false;
    }
    if (!query.exec(
            "CREATE TABLE IF NOT EXISTS conversation_worktree_activity (session_id TEXT NOT NULL, "
            "generation INTEGER NOT NULL, worktree_path TEXT NOT NULL, last_cursor INTEGER NOT "
            "NULL, PRIMARY KEY(session_id,generation,worktree_path))")) {
        setError(query.lastError().text());
        return false;
    }
    if (!query.exec("CREATE TABLE IF NOT EXISTS conversation_navigation (session_id TEXT NOT NULL, "
                    "generation INTEGER NOT NULL, path TEXT NOT NULL, PRIMARY "
                    "KEY(session_id,generation))")) {
        setError(query.lastError().text());
        return false;
    }
    // Additive only: old rows stay NULL rather than inventing a repository from their current cwd.
    if (!query.exec("PRAGMA table_info(conversation_navigation)")) {
        setError(query.lastError().text());
        return false;
    }
    bool hasRepository = false;
    while (query.next())
        hasRepository = hasRepository || query.value(1).toString() == "repository_path";
    if (!hasRepository &&
        !query.exec("ALTER TABLE conversation_navigation ADD COLUMN repository_path TEXT")) {
        setError(query.lastError().text());
        return false;
    }
    return true;
}

QString LocalJournal::conversationPath(const StoredSession& session) const {
    QSqlQuery q(database_);
    q.prepare("SELECT path FROM conversation_navigation WHERE session_id=? AND generation=?");
    q.addBindValue(session.id);
    q.addBindValue(session.generation);
    return q.exec() && q.next() ? q.value(0).toString() : session.worktreePath;
}
bool LocalJournal::recordConversationPath(const StoredSession& session) {
    QSqlQuery q(database_);
    q.prepare("INSERT OR IGNORE INTO conversation_navigation "
              "(session_id,generation,path,repository_path) VALUES (?,?,?,?)");
    q.addBindValue(session.id);
    q.addBindValue(session.generation);
    q.addBindValue(session.worktreePath);
    // A null QString is also SQL NULL; normalize known-no-repository to a non-null empty string.
    q.addBindValue(session.sidebarRepository
                       ? QVariant(session.sidebarRepository->isEmpty() ? QStringLiteral("")
                                                                       : *session.sidebarRepository)
                       : QVariant(QMetaType::fromType<QString>()));
    return q.exec();
}

std::optional<QString>
LocalJournal::conversationSidebarRepository(const StoredSession& session) const {
    QSqlQuery q(database_);
    q.prepare("SELECT repository_path FROM conversation_navigation WHERE session_id=? AND "
              "generation=?");
    q.addBindValue(session.id);
    q.addBindValue(session.generation);
    if (!q.exec() || !q.next() || q.value(0).isNull())
        return std::nullopt;
    return q.value(0).toString();
}

bool LocalJournal::rememberWorktree(const QString& path) {
    QSqlQuery q(database_);
    q.prepare(
        "INSERT OR IGNORE INTO "
        "worktree_catalog(path,catalog_revision,lifecycle_revision,updated_at) VALUES (?,0,0,?)");
    q.addBindValue(path);
    q.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    return q.exec();
}

QStringList LocalJournal::worktreePathsAfter(const QString& after, const int limit,
                                             const bool conversationsOnly) const {
    QSqlQuery query(database_);
    if (conversationsOnly) {
        query.prepare(QStringLiteral("SELECT DISTINCT s.worktree_path FROM sessions s "
                                     "JOIN worktree_catalog c ON c.path = s.worktree_path "
                                     "WHERE s.worktree_path > ? ORDER BY s.worktree_path LIMIT ?"));
    } else {
        query.prepare(QStringLiteral(
            "SELECT path FROM worktree_catalog WHERE path > ? ORDER BY path LIMIT ?"));
    }
    query.addBindValue(after);
    query.addBindValue(limit);
    if (!query.exec()) {
        setError(query.lastError().text());
        return {};
    }
    QStringList paths;
    while (query.next())
        paths.append(query.value(0).toString());
    return paths;
}

bool LocalJournal::recordWorktreeActivity(const StoredSession& session, const QString& path,
                                          qint64 cursor) {
    QSqlQuery q(database_);
    q.prepare("INSERT INTO conversation_worktree_activity VALUES (?,?,?,?) ON "
              "CONFLICT(session_id,generation,worktree_path) DO UPDATE SET "
              "last_cursor=MAX(last_cursor,excluded.last_cursor)");
    q.addBindValue(session.id);
    q.addBindValue(session.generation);
    q.addBindValue(path);
    q.addBindValue(cursor);
    return q.exec() && rememberWorktree(path);
}

QSet<QString> LocalJournal::touchedWorktreePaths(const QString& id, qint64 generation) const {
    QSqlQuery q(database_);
    q.prepare("SELECT worktree_path FROM conversation_worktree_activity WHERE session_id=? AND "
              "generation=?");
    q.addBindValue(id);
    q.addBindValue(generation);
    QSet<QString> paths;
    if (q.exec())
        while (q.next())
            paths.insert(q.value(0).toString());
    return paths;
}

qint64 LocalJournal::turnContextRevision(const QString& sessionId, qint64 generation,
                                         const QString& turnId) const {
    if (turnId.isEmpty())
        return 0;
    QSqlQuery query(database_);
    query.prepare(QStringLiteral(
        "SELECT json_extract(payload, '$.context_revision') FROM events "
        "WHERE session_id = ? AND generation = ? AND event_type = 'turn.started' "
        "AND json_extract(payload, '$.turn_id') = ? "
        "AND json_extract(payload, '$.provenance') = 'turn_context' ORDER BY cursor LIMIT 1"));
    query.addBindValue(sessionId);
    query.addBindValue(generation);
    query.addBindValue(turnId);
    return query.exec() && query.next() ? query.value(0).toLongLong() : 0;
}

bool LocalJournal::recordSessionContext(const StoredSession& session) {
    if (!recordConversationPath(session))
        return false;
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("INSERT OR IGNORE INTO session_contexts VALUES (?, ?, ?, ?, ?)"));
    query.addBindValue(session.id);
    query.addBindValue(session.generation);
    query.addBindValue(session.contextRevision);
    query.addBindValue(session.worktreePath);
    query.addBindValue(session.lastCursor + 1);
    if (!query.exec()) {
        setError(query.lastError().text());
        return false;
    }
    return true;
}

QJsonArray LocalJournal::sessionContexts(const QString& sessionId, qint64 generation) const {
    QSqlQuery query(database_);
    query.prepare(
        QStringLiteral("SELECT context_revision, worktree_path, first_cursor FROM session_contexts "
                       "WHERE session_id = ? AND generation = ? ORDER BY context_revision"));
    query.addBindValue(sessionId);
    query.addBindValue(generation);
    if (!query.exec()) {
        setError(query.lastError().text());
        return {};
    }
    QJsonArray result;
    while (query.next()) {
        result.append(QJsonObject{{"context_revision", query.value(0).toLongLong()},
                                  {"worktree_path", query.value(1).toString()},
                                  {"first_event_cursor", query.value(2).toLongLong()}});
    }
    return result;
}

bool LocalJournal::recordsCompletedFileAccess(const QString& sessionId, qint64 generation,
                                              const QString& absolutePath) const {
    QSqlQuery query(database_);
    // Inspect structured, successful tool events only. An assistant message or a command's
    // free-form text can name any file and provides no evidence of access.
    query.prepare(QStringLiteral(R"sql(
        WITH inherited AS (
            SELECT max(
                inherited_resource_cursor,
                coalesce((SELECT max(cursor) FROM replay_events
                          WHERE session_id = :session AND generation = :generation
                            AND event_type = 'session.forked'), 0)
            ) AS cursor
            FROM sessions WHERE id = :session AND generation = :generation
        ), items AS (
            SELECT payload -> '$.item' AS item
            FROM replay_events
            WHERE session_id = :session AND generation = :generation
              AND event_type = 'item.completed' AND json_valid(payload)
              AND cursor > (SELECT cursor FROM inherited)
        )
        SELECT 1 FROM items
        WHERE json_extract(item, '$.status') = 'completed'
          AND (
            (json_extract(item, '$.type') = 'fileChange'
             AND EXISTS (
                 SELECT 1 FROM json_each(item, '$.changes') AS change
                 WHERE (CASE WHEN change.type = 'object' THEN
                              json_extract(change.value, '$.path') END) = :path))
            OR
            (json_extract(item, '$.type') IN ('dynamicToolCall', 'mcpToolCall')
             AND lower(coalesce(json_extract(item, '$.tool'), json_extract(item, '$.name')))
                 IN ('read', 'read_file', 'write', 'write_file', 'edit', 'edit_file',
                     'multiedit', 'notebookedit')
             AND coalesce(json_extract(item, '$.result.isError'), 0) = 0
             AND :path IN (json_extract(item, '$.path'),
                           json_extract(item, '$.arguments.path'),
                           json_extract(item, '$.arguments.file_path'),
                           json_extract(item, '$.arguments.notebook_path')))
            OR
            (json_extract(item, '$.type') = 'commandExecution'
             AND json_extract(item, '$.exitCode') = 0
             AND json_array_length(item, '$.commandActions') = 1
             AND json_extract(item, '$.commandActions[0].type') = 'read'
             AND :path IN (json_extract(item, '$.commandActions[0].path'),
                           rtrim(json_extract(item, '$.cwd'), '/') || '/' ||
                           json_extract(item, '$.commandActions[0].path')))
          )
        LIMIT 1
    )sql"));
    query.bindValue(QStringLiteral(":session"), sessionId);
    query.bindValue(QStringLiteral(":generation"), generation);
    query.bindValue(QStringLiteral(":path"), absolutePath);
    if (!query.exec()) {
        setError(query.lastError().text());
        return false;
    }
    return query.next();
}

qint64 LocalJournal::switchSessionWorktree(const StoredSession& previous, const QString& target,
                                           const QString& messageId, const QJsonObject& result,
                                           QString* error) {
    const qint64 revision = previous.contextRevision + 1;
    // The branch and the folder's name say where the agent went; the path itself stays on this
    // Mac, in session_contexts.
    QJsonObject changed{{"from_context_revision", previous.contextRevision},
                        {"context_revision", revision}};
    if (const auto branch = result.value("current_branch").toString(); !branch.isEmpty())
        changed.insert("branch", branch);
    if (const auto name = QFileInfo(target).fileName(); !name.isEmpty())
        changed.insert("worktree_name", name);
    return appendEventWithMutation(
        previous.id, previous.generation, QStringLiteral("conversation.context_changed"), changed,
        error, [&] {
            QSqlQuery current(database_);
            current.prepare(
                QStringLiteral("SELECT context_revision, worktree_path, last_cursor FROM sessions "
                               "WHERE id = ? AND generation = ?"));
            current.addBindValue(previous.id);
            current.addBindValue(previous.generation);
            if (!current.exec() || !current.next() ||
                current.value(0).toLongLong() != previous.contextRevision ||
                current.value(1).toString() != previous.worktreePath) {
                setError(QStringLiteral("Stale session context."));
                return false;
            }
            if (!recordConversationPath(previous))
                return false;
            StoredSession next = previous;
            next.worktreePath = target;
            next.contextRevision = revision;
            next.lastCursor = current.value(2).toLongLong();
            return upsertSession(next) && recordSessionContext(next) &&
                   storeCommandResult(messageId, result);
        });
}

bool LocalJournal::forgetWorktree(const QString& path) {
    QSqlQuery query(database_);
    query.prepare("DELETE FROM worktree_catalog WHERE path = ?");
    query.addBindValue(path);
    return query.exec();
}

} // namespace ketplus::daemon
