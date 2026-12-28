#include "workspace/SidebarRepositoryOrder.h"

#include <QSettings>

namespace faifocode::sidebar_order {
namespace {

const auto kOrderSetting = QStringLiteral("sidebar/repositoryOrder");

} // namespace

QStringList paths() { return QSettings().value(kOrderSetting).toStringList(); }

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

void arrange(const QStringList& shown) {
    QSettings().setValue(kOrderSetting, rearranged(paths(), shown));
}

QStringList includeNew(const QStringList& keys) {
    QStringList stored = paths();
    if (stored.isEmpty())
        return stored;
    const qsizetype before = stored.size();
    for (const QString& key : keys)
        if (!stored.contains(key))
            stored.append(key);
    if (stored.size() != before)
        QSettings().setValue(kOrderSetting, stored);
    return stored;
}

} // namespace faifocode::sidebar_order
