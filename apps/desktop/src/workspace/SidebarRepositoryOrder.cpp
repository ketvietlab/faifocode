#include "workspace/SidebarRepositoryOrder.h"

#include "workspace/SidebarMachineSettings.h"

#include <QSettings>

namespace faifocode::sidebar_order {
namespace {

QString orderKey(const QString& machineId) {
    return sidebar_machine::settingKey(machineId, QStringLiteral("repositoryOrder"));
}

} // namespace

QStringList paths(const QString& machineId) {
    return QSettings().value(orderKey(machineId)).toStringList();
}

QStringList rearranged(QStringList stored, const QStringList& shown) {
    QStringList wanted = shown;
    wanted.removeDuplicates();
    for (const QString& path : std::as_const(wanted))
        if (!stored.contains(path))
            stored.append(path);
    qsizetype next = 0;
    for (QString& path : stored)
        if (next < wanted.size() && wanted.contains(path))
            path = wanted.at(next++);
    return stored;
}

void arrange(const QStringList& shown, const QString& machineId) {
    QSettings().setValue(orderKey(machineId), rearranged(paths(machineId), shown));
}

QStringList includeNew(const QStringList& keys, const QString& machineId) {
    QStringList stored = paths(machineId);
    if (stored.isEmpty())
        return stored;
    const qsizetype before = stored.size();
    for (const QString& key : keys)
        if (!stored.contains(key))
            stored.append(key);
    if (stored.size() != before)
        QSettings().setValue(orderKey(machineId), stored);
    return stored;
}

} // namespace faifocode::sidebar_order
