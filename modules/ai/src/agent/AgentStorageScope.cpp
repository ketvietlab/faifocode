#include "agent/AgentStorageScope.h"

#include <QCryptographicHash>
#include <QSettings>

namespace faifocode::agent_storage {
namespace {

const QString kMachines = QStringLiteral("agent/machines");

// One group per machine. A digest, because the Windows registry ignores case (`Jay@host` and
// `jay@host` are two machines) and limits how long a name may be.
QString root(const QString& scope) {
    if (scope.isEmpty())
        return QStringLiteral("agent");
    return kMachines + QLatin1Char('/') +
           QString::fromLatin1(
               QCryptographicHash::hash(scope.toUtf8(), QCryptographicHash::Sha256).toHex());
}

} // namespace

QString key(const QString& scope, const QString& name) {
    return root(scope) + QLatin1Char('/') + name;
}

QStringList groups(const QString& name) {
    QSettings settings;
    settings.beginGroup(kMachines);
    QStringList result{key({}, name)};
    for (const QString& machine : settings.childGroups())
        result.append(kMachines + QLatin1Char('/') + machine + QLatin1Char('/') + name);
    return result;
}

void remove(const QString& scope) {
    if (!scope.isEmpty())
        QSettings().remove(root(scope));
}

} // namespace faifocode::agent_storage
