#include "setup/SetupApprovals.h"

#include <QSqlError>
#include <QSqlQuery>

namespace faifocode::daemon::setup {
namespace {
bool run(QSqlQuery& query, const char* action) {
    if (query.exec())
        return true;
    qWarning("The worktree setup approval could not be %s: %s", action,
             qPrintable(query.lastError().text()));
    return false;
}
// The three that say where; never NULL, as an empty target is this computer.
void bindPlace(QSqlQuery& query, const SetupApproval& approval) {
    query.addBindValue(approval.repository);
    query.addBindValue(approval.machine);
    query.addBindValue(approval.target.isNull() ? QStringLiteral("") : approval.target);
}
} // namespace

bool SetupApprovals::initialize(QString* error) {
    QSqlQuery query(database_);
    for (const char* statement :
         {"CREATE TABLE IF NOT EXISTS worktree_setup_approvals(digest TEXT PRIMARY KEY,"
          "repository TEXT NOT NULL,machine TEXT NOT NULL,target TEXT NOT NULL,"
          "content TEXT NOT NULL,approved_at INTEGER NOT NULL)",
          "CREATE TABLE IF NOT EXISTS worktree_setup_notices(repository TEXT NOT NULL,"
          "content TEXT NOT NULL,told_at INTEGER NOT NULL,PRIMARY KEY(repository,content))"})
        if (!query.exec(QLatin1String(statement))) {
            if (error)
                *error = query.lastError().text();
            return false;
        }
    return true;
}

bool SetupApprovals::holds(const QString& digest) const {
    if (digest.isEmpty())
        return false;
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT 1 FROM worktree_setup_approvals WHERE digest=?"));
    query.addBindValue(digest);
    return run(query, "read") && query.next();
}

bool SetupApprovals::holdsOther(const SetupApproval& approval) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT 1 FROM worktree_setup_approvals WHERE repository=? AND "
                                 "machine=? AND target=? AND content<>? LIMIT 1"));
    bindPlace(query, approval);
    query.addBindValue(approval.content.isNull() ? QStringLiteral("") : approval.content);
    return run(query, "read") && query.next();
}

QStringList SetupApprovals::targets(const SetupApproval& approval) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT DISTINCT target FROM worktree_setup_approvals WHERE "
                                 "repository=? AND machine=? ORDER BY target"));
    query.addBindValue(approval.repository);
    query.addBindValue(approval.machine);
    QStringList found;
    if (run(query, "read"))
        while (query.next())
            found.append(query.value(0).toString());
    return found;
}

bool SetupApprovals::grant(const SetupApproval& approval, const qint64 nowMs) {
    const QString digest = approval.digest();
    if (digest.isEmpty())
        return false;
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("INSERT OR IGNORE INTO worktree_setup_approvals("
                                 "digest,repository,machine,target,content,approved_at) "
                                 "VALUES(?,?,?,?,?,?)"));
    query.addBindValue(digest);
    bindPlace(query, approval);
    query.addBindValue(approval.content);
    query.addBindValue(nowMs);
    return run(query, "stored");
}

bool SetupApprovals::withdraw(const SetupApproval& approval) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("DELETE FROM worktree_setup_approvals WHERE repository=? AND "
                                 "machine=? AND target=?"));
    bindPlace(query, approval);
    return run(query, "withdrawn");
}

bool SetupApprovals::tellOnce(const SetupApproval& approval, const qint64 nowMs) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("INSERT OR IGNORE INTO worktree_setup_notices("
                                 "repository,content,told_at) VALUES(?,?,?)"));
    query.addBindValue(approval.repository);
    query.addBindValue(approval.content);
    query.addBindValue(nowMs);
    return run(query, "recorded") && query.numRowsAffected() == 1;
}

} // namespace faifocode::daemon::setup
