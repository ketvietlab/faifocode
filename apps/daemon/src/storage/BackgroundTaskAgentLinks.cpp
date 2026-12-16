#include "storage/BackgroundTaskLedger.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>

namespace faifocode::daemon {
namespace {
QJsonObject originOf(const QSqlQuery& query) {
    return {{"session_id", query.value(1).toString()},
            {"owner_generation", query.value(2).toLongLong()},
            {"task_id", query.value(3).toString()},
            {"context", query.value(4).toString()},
            {"depth", query.value(5).toInt()}};
}
} // namespace

bool BackgroundTaskLedger::initializeAgentLinks(QString* error) {
    QSqlQuery query(database_);
    for (const auto* statement :
         {"CREATE TABLE IF NOT EXISTS managed_agent_origins(child_session_id TEXT NOT NULL,"
          "child_generation INTEGER NOT NULL,owner_session_id TEXT NOT NULL,"
          "owner_generation INTEGER NOT NULL,task_id TEXT NOT NULL,context TEXT NOT NULL,"
          "depth INTEGER NOT NULL,recorded_at INTEGER NOT NULL,"
          "PRIMARY KEY(child_session_id,child_generation))",
          "CREATE TABLE IF NOT EXISTS managed_agent_worktrees(child_session_id TEXT PRIMARY KEY,"
          "record BLOB NOT NULL)"}) {
        if (!query.exec(QLatin1String(statement))) {
            if (error)
                *error = query.lastError().text();
            return false;
        }
    }
    return true;
}

bool BackgroundTaskLedger::recordAgentOrigin(const QString& child, qint64 generation,
                                             const QJsonObject& origin) {
    QSqlQuery query(database_);
    // The first record wins: a child's origin never changes (ADR 0143 §6).
    query.prepare("INSERT OR IGNORE INTO managed_agent_origins(child_session_id,"
                  "child_generation,owner_session_id,owner_generation,task_id,context,depth,"
                  "recorded_at) VALUES(?,?,?,?,?,?,?,?)");
    query.addBindValue(child);
    query.addBindValue(generation);
    query.addBindValue(origin.value("session_id").toString());
    query.addBindValue(origin.value("owner_generation").toInteger());
    query.addBindValue(origin.value("task_id").toString());
    query.addBindValue(origin.value("context").toString("fresh"));
    query.addBindValue(origin.value("depth").toInt(1));
    query.addBindValue(QDateTime::currentMSecsSinceEpoch());
    return query.exec();
}

std::optional<QJsonObject> BackgroundTaskLedger::agentOrigin(const QString& child,
                                                             qint64 generation) const {
    QSqlQuery query(database_);
    query.prepare("SELECT child_session_id,owner_session_id,owner_generation,task_id,context,"
                  "depth FROM managed_agent_origins WHERE child_session_id=? AND "
                  "child_generation=?");
    query.addBindValue(child);
    query.addBindValue(generation);
    if (!query.exec())
        return std::nullopt;
    return query.next() ? originOf(query) : QJsonObject{};
}

QHash<QString, QJsonObject> BackgroundTaskLedger::agentOrigins() const {
    QHash<QString, QJsonObject> origins;
    QSqlQuery query(database_);
    if (!query.exec("SELECT child_session_id,owner_session_id,owner_generation,task_id,context,"
                    "depth,child_generation FROM managed_agent_origins"))
        return origins;
    while (query.next()) {
        auto origin = originOf(query);
        origin.insert("child_generation", query.value(6).toLongLong());
        origins.insert(query.value(0).toString(), origin);
    }
    return origins;
}

bool BackgroundTaskLedger::recordAgentWorktree(const QString& child, const QJsonObject& worktree) {
    QSqlQuery query(database_);
    query.prepare("INSERT OR REPLACE INTO managed_agent_worktrees(child_session_id,record) "
                  "VALUES(?,?)");
    query.addBindValue(child);
    query.addBindValue(QJsonDocument(worktree).toJson(QJsonDocument::Compact));
    return query.exec();
}

QJsonObject BackgroundTaskLedger::agentWorktree(const QString& child) const {
    QSqlQuery query(database_);
    query.prepare("SELECT record FROM managed_agent_worktrees WHERE child_session_id=?");
    query.addBindValue(child);
    if (!query.exec() || !query.next())
        return {};
    return QJsonDocument::fromJson(query.value(0).toByteArray()).object();
}

bool BackgroundTaskLedger::forgetAgentWorktree(const QString& child) {
    QSqlQuery query(database_);
    query.prepare("DELETE FROM managed_agent_worktrees WHERE child_session_id=?");
    query.addBindValue(child);
    return query.exec();
}
} // namespace faifocode::daemon
