// ADR "Pairing without a second approval": a pairing this daemon created is approved as soon as
// it is claimed. Holding the QR code or link is the consent; the claim is still checked against
// its keys before approval.
#include "cloud/CloudControlClient.h"

#include <QDateTime>
#include <QTimeZone>

namespace faifocode::daemon {

namespace {
// A watch never outlives the ticket, and never runs longer than this without an expiry.
constexpr qint64 longestWatchMilliseconds = 15 * 60 * 1000;

qint64 watchDeadline(const QJsonValue& expiresAt) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QDateTime at = expiresAt.isDouble()
                             ? QDateTime::fromMSecsSinceEpoch(
                                   static_cast<qint64>(expiresAt.toDouble()), QTimeZone::UTC)
                             : QDateTime::fromString(expiresAt.toString(), Qt::ISODateWithMs);
    const qint64 latest = now + longestWatchMilliseconds;
    return at.isValid() ? std::min(at.toMSecsSinceEpoch(), latest) : latest;
}
} // namespace

void CloudControlClient::watchPairing(const QString& ticketId, const QJsonValue& expiresAt) {
    if (ticketId.isEmpty())
        return;
    pairingWatches_.insert(ticketId, watchDeadline(expiresAt));
    if (!pairingWatchTimer_) {
        pairingWatchTimer_ = new QTimer(this);
        connect(pairingWatchTimer_, &QTimer::timeout, this,
                &CloudControlClient::pollPairingWatches);
    }
    pairingWatchTimer_->setInterval(pairingWatchMilliseconds_);
    if (!pairingWatchTimer_->isActive())
        pairingWatchTimer_->start();
}

void CloudControlClient::pollPairingWatches() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = pairingWatches_.begin(); it != pairingWatches_.end();) {
        if (it.value() > now) {
            ++it;
            continue;
        }
        pairingApprovalErrors_.remove(it.key());
        it = pairingWatches_.erase(it);
    }
    if (pairingWatches_.isEmpty()) {
        pairingWatchTimer_->stop();
        return;
    }
    const auto tickets = pairingWatches_.keys();
    for (const QString& ticketId : tickets) {
        if (pairingWatchesBusy_.contains(ticketId))
            continue;
        pairingWatchesBusy_.insert(ticketId);
        pairingStatus({{QStringLiteral("ticket_id"), ticketId}}, [this, ticketId](
                                                                     const QJsonObject& status,
                                                                     const QString& error) {
            if (!error.isEmpty()) {
                // Offline or refused: the next tick asks again until the deadline.
                pairingWatchesBusy_.remove(ticketId);
                return;
            }
            const QString state = status.value(QStringLiteral("ticket"))
                                      .toObject()
                                      .value(QStringLiteral("status"))
                                      .toString();
            if (state == QStringLiteral("open")) {
                pairingWatchesBusy_.remove(ticketId);
                return;
            }
            // A claim whose keys do not reproduce its digest is never approved; the
            // ticket ends here and the user creates a new code.
            if (state != QStringLiteral("claimed") ||
                !status.value(QStringLiteral("claim_verified")).toBool()) {
                pairingWatches_.remove(ticketId);
                pairingWatchesBusy_.remove(ticketId);
                return;
            }
            approvePairing(
                {{QStringLiteral("ticket_id"), ticketId},
                 {QStringLiteral("claim_digest"), status.value(QStringLiteral("claim_digest"))}},
                [this, ticketId](const QJsonObject&, const QString& approveError) {
                    pairingWatchesBusy_.remove(ticketId);
                    if (approveError.isEmpty()) {
                        pairingWatches_.remove(ticketId);
                        pairingApprovalErrors_.remove(ticketId);
                        return;
                    }
                    // Cancelled or expired while the approval was on its way.
                    if (!pairingWatches_.contains(ticketId))
                        return;
                    // The next tick tries again; the pairing dialog says why the
                    // phone still waits. Each reason is logged once.
                    if (pairingApprovalErrors_.value(ticketId) != approveError)
                        qWarning("pairing approval failed: %s", qUtf8Printable(approveError));
                    pairingApprovalErrors_.insert(ticketId, approveError);
                });
        });
    }
}

} // namespace faifocode::daemon
