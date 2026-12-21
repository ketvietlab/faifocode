// ADR 2026-12-21-manual-compaction: which ACP sessions offer a compaction the user can ask for. An
// agent publishes the commands of each session with available_commands_update, and every update
// replaces the last.
#include "providers/acp/AcpAdapter.h"

#include <QJsonArray>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace faifocode::daemon {

bool AcpAdapter::compactSupported(const QString& session, const QString& threadId) const {
    if (session.isEmpty() || threadId.isEmpty())
        return false;
    // The dedicated worker holds the conversation's session; its exit withdraws the command.
    if (const auto worker = sessionWorkers_.constFind(session); worker != sessionWorkers_.cend())
        return *worker && (*worker)->compactSupported(session, threadId);
    return acpSessionByFaifoCode_.value(session) == threadId && advertisesCompact_.value(threadId);
}

QString AcpAdapter::compactUnavailable() const {
    return QStringLiteral("%1 does not offer /compact in this conversation. Nothing was sent.")
        .arg(label_);
}

void AcpAdapter::noteAvailableCommands(const QString& acpSessionId, const QJsonObject& update) {
    const QString command = compactCommand();
    if (command.isEmpty() || acpSessionId.isEmpty())
        return;
    const QJsonArray commands = update.value(QStringLiteral("availableCommands")).toArray();
    const bool advertised =
        std::any_of(commands.cbegin(), commands.cend(), [&command](const QJsonValue& value) {
            return value.toObject().value(QStringLiteral("name")).toString() == command;
        });
    const bool before = advertisesCompact_.value(acpSessionId);
    advertisesCompact_.insert(acpSessionId, advertised);
    if (const QString session = faifocodeByAcp_.value(acpSessionId);
        before != advertised && !session.isEmpty())
        emit compactSupportChanged(session);
    // A loading session can publish its commands in more than one update, so a list without
    // the command leaves the wait to its deadline.
    if (advertised)
        settleCompactWaits(acpSessionId, {});
}

void AcpAdapter::awaitCompactCommand(const QString& acpSessionId,
                                     std::function<void(const QString&)> done) {
    if (advertisesCompact_.value(acpSessionId)) {
        done({});
        return;
    }
    const quint64 id = nextCompactWait_++;
    compactWaits_.insert(id, {acpSessionId, std::move(done)});
    QTimer::singleShot(compactCommandWaitMs_, this, [this, id] {
        if (const auto wait = compactWaits_.take(id); wait.done)
            wait.done(compactUnavailable());
    });
}

void AcpAdapter::settleCompactWaits(const QString& acpSessionId, const QString& reason) {
    QList<CompactWait> settled;
    for (auto it = compactWaits_.begin(); it != compactWaits_.end();) {
        if (!acpSessionId.isEmpty() && it->acpSessionId != acpSessionId) {
            ++it;
            continue;
        }
        settled.append(*it);
        it = compactWaits_.erase(it);
    }
    for (const CompactWait& wait : std::as_const(settled))
        wait.done(reason);
}

} // namespace faifocode::daemon
