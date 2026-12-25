#include "cloud/CloudControlClient.h"
#include "cloud/CloudControlSupport.h"
#include "storage/LocalJournal.h"
#include <QJsonDocument>
#include <algorithm>

namespace faifocode::daemon {
namespace {

// A relay that lost or revoked a key it accepted gets it again within this interval.
constexpr qint64 sessionKeyResendMilliseconds = 60 * 60 * 1000;

} // namespace

void CloudControlClient::noteSessionKeysDelivered(const QStringList& deliveries) {
    for (const QString& delivery : deliveries)
        deliveredSessionKeys_.insert(delivery, QDeadlineTimer(sessionKeyResendMilliseconds));
}

QJsonArray CloudControlClient::sessionKeyEnvelopes(const QJsonArray& devices,
                                                   const bool requirePins, const qsizetype limit,
                                                   QJsonArray* trusted, QString* error,
                                                   QStringList* deliveries) {
    auto sessions = journal_->sessions();
    // A limited batch carries the conversations a phone lists first; archived ones follow.
    std::stable_partition(sessions.begin(), sessions.end(), [](const StoredSession& session) {
        return session.archivedAt.isEmpty();
    });
    QJsonArray envelopes;
    QJsonArray eligible;
    QStringList listed;
    const bool ready = credentials_.batch(
        [&](CredentialStore& view, QString* failure) {
            CloudCrypto crypto(&view);
            eligible = requirePins ? DevicePins(&view).trusted(devices, failure) : devices;
            if (failure && !failure->isEmpty())
                return false;
            for (const auto& value : eligible) {
                const auto device = value.toObject();
                for (const auto& session : sessions) {
                    if (refusedSessions_.contains(session.id) ||
                        cloud_control::relayAdapter(session.adapter, relayTakesEveryAdapter_)
                            .isEmpty())
                        continue;
                    const auto account =
                        QStringLiteral("wrapped-%1-%2-%3-%4")
                            .arg(session.id)
                            .arg(session.generation)
                            .arg(device.value(QStringLiteral("id")).toString())
                            .arg(device.value(QStringLiteral("keyVersion")).toInt());
                    // The sender's id and key version are part of what the relay checks.
                    const auto delivery =
                        QStringLiteral("%1/%2/%3").arg(account, machineId_).arg(machineKeyVersion_);
                    if (deliveries) {
                        const auto delivered = deliveredSessionKeys_.constFind(delivery);
                        if (delivered != deliveredSessionKeys_.cend() && !delivered->hasExpired())
                            continue;
                    }
                    const auto cached = view.read(account, failure);
                    if (failure && !failure->isEmpty())
                        return false;
                    auto envelope = QJsonDocument::fromJson(cached).object();
                    // The account names the session, generation and recipient, not the sender,
                    // and enrolling again keeps the entry: a wrap naming another sender is made
                    // again in its place.
                    if (!CloudCrypto::validWrappedSessionKey(envelope) ||
                        envelope.value(QStringLiteral("senderDeviceId")).toString() != machineId_ ||
                        envelope.value(QStringLiteral("senderKeyVersion")).toInt() !=
                            machineKeyVersion_) {
                        envelope = crypto.wrapSessionKey(session.id, session.generation, 1, device,
                                                         machineId_, machineKeyVersion_, failure);
                        if (envelope.isEmpty() ||
                            !view.write(account,
                                        QJsonDocument(envelope).toJson(QJsonDocument::Compact),
                                        failure))
                            return false;
                    }
                    envelopes.append(envelope);
                    listed.append(delivery);
                    if (limit > 0 && envelopes.size() >= limit)
                        return true;
                }
            }
            return true;
        },
        error);
    // Neither keys nor device refreshes are published until the whole batch commits.
    if (!ready)
        return {};
    if (trusted)
        *trusted = eligible;
    if (deliveries)
        *deliveries = listed;
    return envelopes;
}
} // namespace faifocode::daemon
