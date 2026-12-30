#include "agent/AgentStorageScope.h"

#include <QSettings>
#include <QUrl>

namespace faifocode::agent_storage {
namespace {

const QString kMachines = QStringLiteral("agent/machines");

// One group per machine, whatever its scope holds.
QString root(const QString& scope) {
    return scope.isEmpty()
               ? QStringLiteral("agent")
               : kMachines + QLatin1Char('/') + QString::fromLatin1(QUrl::toPercentEncoding(scope));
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
