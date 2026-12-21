// ADR 2026-12-21-manual-compaction: /compact through FaifoEngine, for every provider it drives.
#include "agent/CodexAppServer.h"

#include "DaemonClient.h"

#include <utility>

namespace faifocode {

void CodexAppServer::daemonCompact(const QJsonObject& params, ResponseCallback callback) {
    const QString sessionId = params.value(QStringLiteral("threadId")).toString();
    auto found = daemonSessions_.find(sessionId);
    if (!daemon_ || found == daemonSessions_.end()) {
        callback({}, QStringLiteral("Unknown FaifoEngine session."));
        return;
    }
    // An engine without the operation would have to be sent "/compact" as a prompt.
    if (!daemon_->hasFeature(QStringLiteral("session.compact/1"))) {
        callback({}, QStringLiteral("This FaifoEngine cannot compact a conversation on request. "
                                    "Update it and try again."));
        return;
    }
    QJsonObject payload{{"expected_context_revision", found->contextRevision}};
    if (const auto provider = params.value("provider").toString(); !provider.isEmpty())
        payload.insert("provider", provider);
    found->turnStartInFlight = true;
    daemon_->call(
        QStringLiteral("session.compact"), payload, sessionId, found->generation,
        [this, sessionId, callback = std::move(callback)](const QJsonObject& result,
                                                          const QString& error) {
            auto found = daemonSessions_.find(sessionId);
            if (found == daemonSessions_.end()) {
                callback({}, error.isEmpty() ? QStringLiteral("FaifoEngine session disappeared.")
                                             : error);
                return;
            }
            found->turnStartInFlight = false;
            const bool stop = std::exchange(found->interruptRequested, false);
            if (!error.isEmpty()) {
                callback(result, error);
                return;
            }
            if (stop)
                daemon_->call(QStringLiteral("session.interrupt"), {}, sessionId, found->generation,
                              [](const QJsonObject&, const QString&) {});
            found->cursor =
                qMax(found->cursor, result.value(QStringLiteral("last_event_cursor")).toInteger());
            callback(result, {});
        });
}

} // namespace faifocode
