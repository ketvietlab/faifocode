#include "SidebarRepository.h"
#include "storage/LocalJournal.h"
#include "storage/RecordedReadEvidence.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#if defined(Q_OS_WIN)
#include <QtCore/qt_windows.h>
#elif defined(Q_OS_UNIX)
#include <QFile>
#include <sys/stat.h>
#endif

namespace faifocode::daemon {
namespace {
QString checkoutIdentity(const QString& path) {
#if defined(Q_OS_WIN)
    const auto native = QDir::toNativeSeparators(path);
    const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION facts{};
        const bool read = GetFileInformationByHandle(handle, &facts);
        CloseHandle(handle);
        if (read && (facts.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            return QStringLiteral("%1:%2:%3:%4:%5")
                .arg(facts.dwVolumeSerialNumber)
                .arg(facts.nFileIndexHigh)
                .arg(facts.nFileIndexLow)
                .arg(facts.ftCreationTime.dwHighDateTime)
                .arg(facts.ftCreationTime.dwLowDateTime);
    }
#elif defined(Q_OS_UNIX)
    struct stat facts{};
    if (::stat(QFile::encodeName(path).constData(), &facts) == 0 && S_ISDIR(facts.st_mode)) {
        return QStringLiteral("%1:%2:%3")
            .arg(quint64(facts.st_dev))
            .arg(quint64(facts.st_ino))
            .arg(QFileInfo(path).birthTime().toMSecsSinceEpoch());
    }
#endif
    // Empty is a failed capture, distinct from a pre-migration NULL.
    return QStringLiteral("");
}
} // namespace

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
    if (!query.exec("PRAGMA table_info(session_contexts)")) {
        setError(query.lastError().text());
        return false;
    }
    QSet<QString> columns;
    while (query.next())
        columns.insert(query.value(1).toString());
    for (const auto& column : {QStringLiteral("checkout_identity TEXT"),
                               QStringLiteral("identity_from_cursor INTEGER")}) {
        if (!columns.contains(column.section(u' ', 0, 0)) &&
            !query.exec("ALTER TABLE session_contexts ADD COLUMN " + column)) {
            setError(query.lastError().text());
            return false;
        }
    }
    if (!query.exec(
            "CREATE TABLE IF NOT EXISTS transcript_turn_checkouts (session_id TEXT NOT NULL, "
            "generation INTEGER NOT NULL, cursor INTEGER NOT NULL, context_revision INTEGER "
            "NOT NULL, path TEXT NOT NULL, checkout_identity TEXT NOT NULL, "
            "PRIMARY KEY(session_id,generation,cursor), "
            "FOREIGN KEY(session_id,generation,cursor) REFERENCES "
            "replay_events(session_id,generation,cursor) ON DELETE CASCADE) WITHOUT ROWID")) {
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

bool LocalJournal::rememberWorktreeRepository(const QString& worktreePath,
                                              const QString& repositoryPath) {
    QSqlQuery saved(database_);
    saved.prepare(QStringLiteral("SELECT repository_path FROM worktree_catalog WHERE path=?"));
    saved.addBindValue(worktreePath);
    if (saved.exec() && saved.next()) {
        // A path saved before the repository moved reaches it through a junction. It is followed
        // where it is read and is never rewritten.
        const auto written = saved.value(0).toString();
        const auto followed = followJunctions(written);
        if (followed != written &&
            followed.compare(followJunctions(repositoryPath), Qt::CaseInsensitive) == 0)
            return true;
    }
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("UPDATE worktree_catalog SET repository_path=? WHERE path=?"));
    query.addBindValue(repositoryPath);
    query.addBindValue(worktreePath);
    if (!query.exec()) {
        setError(query.lastError().text());
        return false;
    }
    return true;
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
        "SELECT json_extract(payload, '$.context_revision') FROM replay_events "
        "WHERE session_id = ? AND generation = ? AND event_type = 'turn.started' "
        "AND json_extract(payload, '$.turn_id') = ? "
        "AND json_extract(payload, '$.provenance') = 'turn_context' ORDER BY cursor LIMIT 1"));
    query.addBindValue(sessionId);
    query.addBindValue(generation);
    query.addBindValue(turnId);
    return query.exec() && query.next() ? query.value(0).toLongLong() : 0;
}

bool LocalJournal::recordTurnCheckout(const StoredSession& session, qint64 cursor,
                                      const QString& path) {
    const auto root = path.isEmpty() ? QString{} : QFileInfo(path).canonicalFilePath();
    const auto identity = root.isEmpty() ? QStringLiteral("") : checkoutIdentity(root);
    QSqlQuery query(database_);
    query.prepare("INSERT INTO transcript_turn_checkouts VALUES (?,?,?,?,?,?)");
    query.addBindValue(session.id);
    query.addBindValue(session.generation);
    query.addBindValue(cursor);
    query.addBindValue(session.contextRevision);
    query.addBindValue(root.isEmpty() ? QStringLiteral("") : root);
    query.addBindValue(identity);
    if (!query.exec() || query.numRowsAffected() != 1) {
        setError(query.lastError().text());
        return false;
    }
    return true;
}

bool LocalJournal::recordSessionContext(const StoredSession& session) {
    if (!recordConversationPath(session))
        return false;
    QSqlQuery query(database_);
    // On upgrade, do not vouch for events already written at this path. Keep the
    // original context start for replay, and fence newly captured evidence separately.
    query.prepare(QStringLiteral(
        "INSERT INTO session_contexts "
        "(session_id, generation, context_revision, worktree_path, first_cursor, "
        "checkout_identity) "
        "SELECT id, generation, context_revision, worktree_path, last_cursor + 1, ? "
        "FROM sessions WHERE id=? AND generation=? AND context_revision=? AND worktree_path=? "
        "ON CONFLICT(session_id, generation, context_revision) DO UPDATE SET "
        "checkout_identity=excluded.checkout_identity, identity_from_cursor=excluded.first_cursor "
        "WHERE coalesce(session_contexts.checkout_identity, '')='' "
        "AND excluded.checkout_identity<>'' "
        "AND session_contexts.worktree_path=excluded.worktree_path"));
    query.addBindValue(checkoutIdentity(session.worktreePath));
    query.addBindValue(session.id);
    query.addBindValue(session.generation);
    query.addBindValue(session.contextRevision);
    query.addBindValue(session.worktreePath);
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

QString LocalJournal::recordedTurnCheckoutRoot(const StoredSession& session, qint64 revision,
                                               qint64 acceptedCursor) const {
    QSqlQuery query(database_);
    query.prepare("SELECT path, checkout_identity FROM transcript_turn_checkouts "
                  "WHERE session_id=? AND generation=? AND cursor=? "
                  "AND context_revision=?");
    query.addBindValue(session.id);
    query.addBindValue(session.generation);
    query.addBindValue(acceptedCursor);
    query.addBindValue(revision);
    if (!query.exec() || !query.next())
        return {};
    const auto root = QFileInfo(query.value(0).toString()).canonicalFilePath();
    const auto identity = query.value(1).toString();
    return !root.isEmpty() && !identity.isEmpty() && checkoutIdentity(root) == identity ? root
                                                                                        : QString{};
}

QString LocalJournal::transcriptCheckoutRoot(const StoredSession& session, qint64 revision,
                                             qint64 cursor, const QString& turnId,
                                             bool requireTurnReceipt) const {
    QSqlQuery query(database_);
    qint64 turnStart = 0;
    if (!turnId.isEmpty()) {
        query.prepare("SELECT r.cursor, json_extract(payload, '$.source_turn_cursor'), "
                      "s.inherited_resource_cursor FROM replay_events r JOIN sessions s "
                      "ON s.id=r.session_id AND s.generation=r.generation "
                      "WHERE r.session_id = ? AND r.generation = ? "
                      "AND (r.cursor <= s.inherited_resource_cursor) = "
                      "(? <= s.inherited_resource_cursor) "
                      "AND event_type = 'turn.started' "
                      "AND json_extract(payload, '$.turn_id') = ? "
                      "AND json_extract(payload, '$.context_revision') = ? "
                      "AND json_extract(payload, '$.provenance') = 'turn_context' "
                      "ORDER BY cursor LIMIT 1");
        query.addBindValue(session.id);
        query.addBindValue(session.generation);
        query.addBindValue(cursor);
        query.addBindValue(turnId);
        query.addBindValue(revision);
        if (!query.exec())
            return {};
        if (query.next()) {
            turnStart = query.value(0).toLongLong();
            if (turnStart > cursor)
                return {};
            if (!query.value(1).isNull()) {
                const auto accepted = query.value(1).toLongLong();
                const auto inherited = query.value(2).toLongLong();
                if (accepted < 1 || accepted >= turnStart ||
                    (accepted <= inherited) != (cursor <= inherited))
                    return {};
                query.finish();
                return recordedTurnCheckoutRoot(session, revision, accepted);
            }
        }
    }
    if (requireTurnReceipt)
        return {};
    // The fork's current context belongs to the fork, not to any of the copied events.
    query.prepare("SELECT c.worktree_path, c.checkout_identity, c.first_cursor, "
                  "c.identity_from_cursor FROM session_contexts c JOIN sessions s "
                  "ON s.id=c.session_id AND s.generation=c.generation "
                  "WHERE c.session_id = ? AND c.generation = ? "
                  "AND c.context_revision = ? AND ? > s.inherited_resource_cursor");
    query.addBindValue(session.id);
    query.addBindValue(session.generation);
    query.addBindValue(revision);
    query.addBindValue(cursor);
    if (!query.exec() || !query.next())
        return {};
    const auto recorded = query.value(0).toString();
    const auto identity = query.value(1).toString();
    const auto firstCursor = query.value(2).toLongLong();
    const auto upgradedFrom = query.value(3).toLongLong();
    if (identity.isEmpty() || cursor < qMax(firstCursor, upgradedFrom))
        return {};

    // A late notification may be written after the upgrade even though its turn
    // ran before it. Only an accepted turn from the verified interval can use
    // the newly captured identity.
    if (upgradedFrom > 0 && turnStart < upgradedFrom)
        return {};
    const auto root = QFileInfo(recorded).canonicalFilePath();
    return !root.isEmpty() && checkoutIdentity(root) == identity ? root : QString{};
}

bool LocalJournal::initializeRecordedFileAccess() {
    QSqlQuery schema(database_);
    if (!schema.exec("SELECT 1 FROM sqlite_schema WHERE name='recorded_file_access'")) {
        setError(schema.lastError().text());
        return false;
    }
    const bool initialized = schema.next();
    schema.finish();
    if (initialized)
        return true;
    if (!database_.transaction()) {
        setError(database_.lastError().text());
        return false;
    }
    QSqlQuery history(database_);
    history.setForwardOnly(true);
    // The schema doubles as the migration marker. The index and the historical rows are
    // published together, so a failed upgrade retries on the next start.
    if (!schema.exec(
            "CREATE TABLE recorded_file_access (session_id TEXT NOT NULL, generation INTEGER "
            "NOT NULL, path TEXT NOT NULL, cursor INTEGER NOT NULL, "
            "PRIMARY KEY(session_id,generation,path,cursor), "
            "FOREIGN KEY(session_id,generation,cursor) REFERENCES "
            "replay_events(session_id,generation,cursor) ON DELETE CASCADE) WITHOUT ROWID") ||
        !schema.exec("CREATE INDEX recorded_file_access_event ON "
                     "recorded_file_access(session_id,generation,cursor)") ||
        !history.exec(R"sql(
            WITH forks AS (
                SELECT session_id, generation, max(cursor) AS cursor FROM replay_events
                WHERE event_type='session.forked' GROUP BY session_id, generation
            )
            SELECT r.session_id, r.generation, r.cursor, r.payload FROM replay_events r
            JOIN sessions s ON s.id=r.session_id AND s.generation=r.generation
            LEFT JOIN forks f ON f.session_id=r.session_id AND f.generation=r.generation
            WHERE r.event_type='item.completed'
              AND r.cursor > max(s.inherited_resource_cursor, coalesce(f.cursor, 0))
        )sql")) {
        setError(schema.lastError().isValid() ? schema.lastError().text()
                                              : history.lastError().text());
        database_.rollback();
        return false;
    }
    QString error;
    while (history.next()) {
        if (!indexRecordedFileAccess(
                history.value(0).toString(), history.value(1).toLongLong(),
                history.value(2).toLongLong(), "item.completed",
                QJsonDocument::fromJson(history.value(3).toByteArray()).object(), &error, true))
            break;
    }
    if (history.lastError().isValid())
        error = history.lastError().text();
    history.finish();
    if (error.isEmpty() && database_.commit())
        return true;
    setError(error.isEmpty() ? database_.lastError().text() : error);
    database_.rollback();
    return false;
}

bool LocalJournal::indexRecordedFileAccess(const QString& sessionId, qint64 generation,
                                           qint64 cursor, const QString& type,
                                           const QJsonObject& payload, QString* error,
                                           bool historical) {
    if (type != "item.completed")
        return true;
    const auto item = payload.value("item").toObject();
    if (item.value("status") != "completed")
        return true;

    // Structured tool fields are evidence. Free-form output and assistant text are not.
    QSet<QString> paths;
    const auto add = [&](const QString& path) {
        const auto canonical = historical ? ReadOnlyWorkspaceFiles::recordedFileSelector(path)
                                          : ReadOnlyWorkspaceFiles::canonicalRecordedFile(path);
        if (!canonical.isEmpty())
            paths.insert(canonical);
    };
    const auto itemType = item.value("type").toString();
    if (itemType == "fileChange") {
        for (const auto& change : item.value("changes").toArray())
            add(change.toObject().value("path").toString());
    } else if (itemType == "commandExecution" || recorded_read::isFileReadTool(item)) {
        for (const auto& path : recorded_read::completedPaths(item))
            add(path);
    } else if (itemType == "dynamicToolCall" || itemType == "mcpToolCall") {
        static const QSet<QString> fileTools{"write",     "write_file", "edit",
                                             "edit_file", "multiedit",  "notebookedit"};
        const auto tool = item.value("tool").toString(item.value("name").toString()).toLower();
        const auto isError = item.value("result").toObject().value("isError");
        if (fileTools.contains(tool) && !isError.toBool() && isError.toInt() == 0) {
            const auto arguments = item.value("arguments").toObject();
            add(item.value("path").toString());
            for (const auto* key : {"path", "file_path", "notebook_path"})
                add(arguments.value(QLatin1String(key)).toString());
        }
    }
    if (paths.isEmpty())
        return true;

    QSqlQuery insert(database_);
    insert.prepare("INSERT INTO recorded_file_access(session_id,generation,path,cursor) "
                   "VALUES(?,?,?,?)");
    for (const auto& path : paths) {
        insert.bindValue(0, sessionId);
        insert.bindValue(1, generation);
        insert.bindValue(2, path);
        insert.bindValue(3, cursor);
        if (!insert.exec() || insert.numRowsAffected() != 1) {
            if (error)
                *error = insert.lastError().isValid()
                             ? insert.lastError().text()
                             : QStringLiteral("Recorded file access was not stored.");
            return false;
        }
    }
    return true;
}

bool LocalJournal::recordsCompletedFileAccess(const QString& sessionId, qint64 generation,
                                              const QString& absolutePath) const {
    QSqlQuery query(database_);
    query.prepare("SELECT 1 FROM recorded_file_access AS access "
                  "JOIN sessions AS s ON s.id=access.session_id AND s.generation=access.generation "
                  "WHERE access.session_id=? AND access.generation=? AND access.path=? "
                  "AND access.cursor > s.inherited_resource_cursor LIMIT 1");
    query.addBindValue(sessionId);
    query.addBindValue(generation);
    query.addBindValue(absolutePath);
    if (!query.exec()) {
        setError(query.lastError().text());
        return false;
    }
    return query.next();
}

bool LocalJournal::ownsResourceEvent(const QString& sessionId, qint64 generation,
                                     qint64 cursor) const {
    QSqlQuery query(database_);
    query.prepare("SELECT 1 FROM sessions WHERE id=? AND generation=? "
                  "AND ? > inherited_resource_cursor LIMIT 1");
    query.addBindValue(sessionId);
    query.addBindValue(generation);
    query.addBindValue(cursor);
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

std::optional<QStringList> LocalJournal::removedWorkspaceRepositories() const {
    QSqlQuery query(database_);
    if (!query.exec("SELECT path FROM removed_workspace_repositories ORDER BY path")) {
        setError(query.lastError().text());
        return std::nullopt;
    }
    QStringList paths;
    while (query.next())
        paths.append(query.value(0).toString());
    if (query.lastError().isValid()) {
        setError(query.lastError().text());
        return std::nullopt;
    }
    return paths;
}

bool LocalJournal::forgetWorkspaceRepository(const QString& repository,
                                             const QStringList& worktrees) {
    if (!database_.transaction())
        return false;
    for (const auto& path : worktrees) {
        if (forgetWorktree(path))
            continue;
        database_.rollback();
        return false;
    }
    QSqlQuery query(database_);
    query.prepare("INSERT OR IGNORE INTO removed_workspace_repositories(path) VALUES (?)");
    query.addBindValue(repository);
    if (query.exec() && database_.commit())
        return true;
    database_.rollback();
    return false;
}

bool LocalJournal::restoreWorkspaceRepository(const QString& repository) {
    QSqlQuery query(database_);
    query.prepare("DELETE FROM removed_workspace_repositories WHERE path = ?");
    query.addBindValue(repository);
    return query.exec();
}

} // namespace faifocode::daemon
