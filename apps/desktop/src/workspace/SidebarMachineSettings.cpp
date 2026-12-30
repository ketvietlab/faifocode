#include "workspace/SidebarMachineSettings.h"

#include <QSettings>
#include <QUrl>

namespace faifocode::sidebar_machine {
namespace {

// One group per machine, whatever its id holds.
QString group(const QString& machineId) {
    return QStringLiteral("sidebar/machines/") +
           QString::fromLatin1(QUrl::toPercentEncoding(machineId));
}

} // namespace

QString settingKey(const QString& machineId, const QString& name) {
    return machineId == kThisComputer ? QStringLiteral("sidebar/") + name
                                      : group(machineId) + QLatin1Char('/') + name;
}

void moveSettings(const QString& from, const QString& to) {
    if (from == to || from == kThisComputer || to == kThisComputer)
        return;
    QSettings settings;
    settings.beginGroup(group(from));
    QVariantMap values;
    for (const QString& key : settings.allKeys())
        values.insert(key, settings.value(key));
    settings.endGroup();
    if (values.isEmpty())
        return;
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        settings.setValue(group(to) + QLatin1Char('/') + it.key(), it.value());
    settings.remove(group(from));
}

void removeSettings(const QString& machineId) {
    if (machineId != kThisComputer)
        QSettings().remove(group(machineId));
}

} // namespace faifocode::sidebar_machine
