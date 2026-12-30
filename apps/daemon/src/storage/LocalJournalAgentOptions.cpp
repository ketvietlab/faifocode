#include "storage/LocalJournal.h"

#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace faifocode::daemon {

std::optional<LocalJournal::AgentOptions> LocalJournal::agentOptions() const {
    setError({});
    QSqlQuery query(database_);
    if (!query.exec("SELECT revision,idle_compaction,handover_tokens FROM agent_options WHERE "
                    "singleton=1")) {
        setError(query.lastError().text());
        return std::nullopt;
    }
    if (!query.next()) {
        if (query.lastError().isValid()) {
            setError(query.lastError().text());
            return std::nullopt;
        }
        return AgentOptions{};
    }
    return AgentOptions{.idleCompaction = query.value(1).toInt() == 1,
                        .handoverTokens = query.value(2).toLongLong(),
                        .revision = query.value(0).toLongLong()};
}

bool LocalJournal::setAgentOptions(const AgentOptions& options, const qint64 expectedRevision) {
    setError({});
    if (expectedRevision < 0 || expectedRevision >= 9007199254740991LL) {
        setError("Invalid agent options revision.");
        return false;
    }
    // Revision zero means no row yet; any other revision must match the stored one.
    QSqlQuery query(database_);
    query.prepare(
        expectedRevision == 0
            ? QStringLiteral("INSERT OR IGNORE INTO agent_options"
                             "(singleton,revision,idle_compaction,handover_tokens) "
                             "VALUES(1,?,?,?)")
            : QStringLiteral(
                  "UPDATE agent_options SET revision=?,idle_compaction=?,handover_tokens=? "
                  "WHERE singleton=1 AND revision=?"));
    query.addBindValue(expectedRevision + 1);
    query.addBindValue(options.idleCompaction ? 1 : 0);
    query.addBindValue(options.handoverTokens);
    if (expectedRevision != 0)
        query.addBindValue(expectedRevision);
    if (!query.exec()) {
        setError(query.lastError().text());
        return false;
    }
    if (query.numRowsAffected() != 1) {
        setError("Agent options changed; reload before saving.");
        return false;
    }
    return true;
}

} // namespace faifocode::daemon
