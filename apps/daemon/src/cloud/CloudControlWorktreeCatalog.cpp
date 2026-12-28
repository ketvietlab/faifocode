#include "cloud/CloudControlClient.h"
#include "cloud/CloudControlSupport.h"

#include "FaifoCodeProductVersion.h"

#include <algorithm>

// Publishing the worktree catalogue with its names sealed only, and giving paired devices the key
// that opens them. Every heartbeat that names worktrees comes through here: the relay drops the
// sealed names of a row that arrives without them.

namespace faifocode::daemon {
using cloud_control::responseCode;

WorktreeCatalogKey::Enrollment CloudControlClient::catalogEnrollment() const {
    return {baseUrl_.toString(), workspaceId_, machineId_, machineKeyVersion_};
}

std::optional<QJsonArray> CloudControlClient::publishedWorktrees(const QString& required) {
    QJsonArray worktrees = worktreeSnapshots();
    if (!required.isEmpty()) {
        const QJsonObject entry = worktreeSnapshot(required);
        const QString id = entry.value(QStringLiteral("worktreeId")).toString();
        if (std::ranges::none_of(worktrees, [&id](const QJsonValue& listed) {
                return listed.toObject().value(QStringLiteral("worktreeId")).toString() == id;
            })) {
            while (worktrees.size() >= cloud_control::maximumCatalogWorktrees)
                worktrees.removeLast();
            worktrees.prepend(entry);
        }
    }
    QString error;
    if (!worktreeCatalogKey_.seal(catalogEnrollment(), &worktrees, &error)) {
        lastError_ = error;
        return std::nullopt;
    }
    // The readable names stay here, whether or not a row could be sealed.
    for (qsizetype i = 0; i < worktrees.size(); ++i) {
        QJsonObject row = worktrees.at(i).toObject();
        row.remove(QStringLiteral("repositoryLabel"));
        row.remove(QStringLiteral("worktreeLabel"));
        worktrees.replace(i, row);
    }
    return worktrees;
}

void CloudControlClient::postHeartbeat(const QJsonObject& body, HeartbeatCallback callback,
                                       const std::optional<quint64> attempt) {
    static const QString worktreesField = QStringLiteral("worktrees");
    const QHash<QByteArray, QByteArray> headers{
        {QByteArray("X-KetPlus-Daemon-Version"), QByteArray(FAIFOCODE_PRODUCT_VERSION)}};
    const QJsonArray worktrees = body.value(worktreesField).toArray();
    const auto account = accountFence();
    QNetworkReply* const reply = request(
        "POST", QStringLiteral("/v2/daemon/heartbeat"), body, daemonToken_, headers,
        [this, attempt, body, headers, worktrees, account, callback = std::move(callback)](
            const int status, const QJsonValue& value, const QString& transportError) {
            const QString code = responseCode(value, {});
            const bool givenUp = attempt && *attempt != heartbeatRun_.attempt;
            if (givenUp || !accountCurrent(account) || !transportError.isEmpty() ||
                (status != 400 && status != 422) || !WorktreeCatalogKey::isSealed(worktrees) ||
                code == QStringLiteral("invalid_session_metadata")) {
                callback(status, value, transportError, worktrees);
                return;
            }
            // A refused heartbeat records nothing, which would show this machine as
            // offline. Any other refusal may have another cause: the names are at fault
            // only if the same heartbeat is accepted without them.
            const bool named = code == QStringLiteral("invalid_worktree_metadata");
            if (named)
                worktreeCatalogKey_.pauseSealing();
            const QJsonArray plain = WorktreeCatalogKey::withoutSealed(worktrees);
            QJsonObject retry = body;
            retry.insert(worktreesField, plain);
            QNetworkReply* const again = request(
                "POST", QStringLiteral("/v2/daemon/heartbeat"), retry, daemonToken_, headers,
                [this, plain, account, named, callback](const int retryStatus,
                                                        const QJsonValue& retryValue,
                                                        const QString& retryError) {
                    if (accountCurrent(account) && !named && retryStatus == 202 &&
                        retryError.isEmpty())
                        worktreeCatalogKey_.pauseSealing();
                    callback(retryStatus, retryValue, retryError, plain);
                });
            if (attempt)
                heartbeatRun_.reply = again;
        });
    if (attempt)
        heartbeatRun_.reply = reply;
}

void CloudControlClient::distributeWorktreeKey(const QJsonArray& devices) {
    QString error;
    const auto delivery = worktreeCatalogKey_.nextDelivery(catalogEnrollment(), devices, &error);
    if (!error.isEmpty())
        lastError_ = error;
    if (!delivery)
        return;
    const auto account = accountFence();
    request("POST", QStringLiteral("/v2/worktree-keys:append"),
            QJsonObject{{QStringLiteral("machineId"), machineId_},
                        {QStringLiteral("envelopes"), delivery->envelopes}},
            daemonToken_, {},
            [this, account, delivery = *delivery](const int status, const QJsonValue& value,
                                                  const QString& transportError) {
                if (!accountCurrent(account)) {
                    // Its delivery must not stay unanswered.
                    (void)worktreeCatalogKey_.delivered(delivery, 0, {});
                    return;
                }
                if (status == 401)
                    daemonToken_.clear();
                // Devices drop names sealed with an earlier key, so publish the new ones now.
                if (worktreeCatalogKey_.delivered(delivery, transportError.isEmpty() ? status : 0,
                                                  value))
                    stateSyncTimer_.start(0);
            });
}

void CloudControlClient::retireWorktreeKey(const QString& deviceId) {
    // The next heartbeat reads the device list and replaces the key.
    if (!machineId_.isEmpty() && worktreeCatalogKey_.retire(deviceId))
        stateSyncTimer_.start(0);
}

} // namespace faifocode::daemon
