#pragma once
#include "cloud/CredentialBackend.h"
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusObjectPath>
namespace faifocode::daemon {
struct SecretServiceValue {
    QDBusObjectPath session;
    QByteArray parameters;
    QByteArray value;
    QString contentType;
};
QDBusArgument& operator<<(QDBusArgument&, const SecretServiceValue&);
const QDBusArgument& operator>>(const QDBusArgument&, SecretServiceValue&);
std::shared_ptr<CredentialBackend>
secretServiceCredentialBackend(const QDBusConnection& connection);
} // namespace faifocode::daemon
Q_DECLARE_METATYPE(faifocode::daemon::SecretServiceValue)
