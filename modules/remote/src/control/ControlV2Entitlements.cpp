#include "control/ControlV2Client.h"
#include "control/RelayAccess.h"
#include <QJsonArray>
#include <QJsonDocument>

// What the account may use, as its session names it and as the relay enforces it (ADR 0119
// "Entitlement"), and the commands that ended with the access.
namespace faifocode::remote {
namespace {
const auto endedAccount = QStringLiteral("ended-commands");
} // namespace

std::optional<QStringList> ControlV2Client::entitlements() const {
    const QJsonValue value = credential_.value("entitlements");
    if (!value.isArray())
        return std::nullopt;
    QStringList names;
    for (const QJsonValue& name : value.toArray())
        if (name.isString())
            names.append(name.toString());
    return names;
}

void ControlV2Client::refreshEntitlements() {
    if (!signedIn())
        return;
    rotateNow();
}

void ControlV2Client::rotateNow() {
    rotationDue_ = true;
    accessToken([](const QString&, const QString&) {});
}

void ControlV2Client::entitlementRefused(const QString& token) {
    // The relay reads the account's grants on every request, while the session names them as of
    // its last rotation: rotate it once. Requests refused together were sent with the same access
    // token and share that rotation; one that arrives after it says nothing about the new session.
    if (token != credential_.value("accessToken").toString())
        return;
    // The session already says what the relay says.
    const auto names = entitlements();
    if (names && !names->contains(QLatin1String(relayEntitlementName)))
        return;
    relayRefused_ = true;
    if (!refreshing_)
        rotateNow();
}

QJsonArray ControlV2Client::keptEntitlements() const {
    auto names = credential_.value("entitlements").toArray();
    if (relayRefused_)
        for (qsizetype index = names.size(); index-- > 0;)
            if (names.at(index).toString() == QLatin1String(relayEntitlementName))
                names.removeAt(index);
    return names;
}

bool ControlV2Client::dropRefusedEntitlement() {
    const auto kept = keptEntitlements();
    relayRefused_ = false;
    if (!credential_.value("entitlements").isArray() ||
        kept == credential_.value("entitlements").toArray())
        return false;
    credential_.insert("entitlements", kept);
    // A rotated session that is not stored yet is written with its refresh operation, on the
    // next access.
    if (!credentialUnsaved_)
        (void)credentials_.write("user-session",
                                 QJsonDocument(credential_).toJson(QJsonDocument::Compact));
    return true;
}

std::optional<QStringList> ControlV2Client::endedCommands(const QString& machineId) const {
    QString error;
    const auto stored = credentials_.read(endedAccount, &error);
    if (!error.isEmpty())
        return std::nullopt;
    QStringList ids;
    for (const auto& id : QJsonDocument::fromJson(stored).object().value(machineId).toArray())
        ids.append(id.toString());
    return ids;
}

bool ControlV2Client::storeEndedCommands(const QString& machineId, const QStringList& ids,
                                         QString* error) {
    QString failure;
    const auto stored = credentials_.read(endedAccount, &failure);
    if (!failure.isEmpty()) {
        if (error)
            *error = failure;
        return false;
    }
    auto machines = QJsonDocument::fromJson(stored).object();
    if (ids.isEmpty())
        machines.remove(machineId);
    else
        machines.insert(machineId, QJsonArray::fromStringList(ids));
    if (machines.isEmpty())
        return stored.isEmpty() || credentials_.remove(endedAccount, error);
    return credentials_.write(endedAccount, QJsonDocument(machines).toJson(QJsonDocument::Compact),
                              error);
}

} // namespace faifocode::remote
