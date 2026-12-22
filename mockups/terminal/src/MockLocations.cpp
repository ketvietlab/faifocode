// SPDX-License-Identifier: MPL-2.0
#include "MockLocations.h"

#include <QFileInfo>

namespace mock_locations {
namespace {

const QString repository = QStringLiteral("harbor");

// Long names keep both ends: branches often share a prefix and differ in their last word.
QString shortened(const QString& name, qsizetype limit) {
    if (name.size() <= limit)
        return name;
    const qsizetype tail = (limit - 1) / 2;
    return name.left(limit - 1 - tail) + QChar(0x2026) + name.right(tail);
}

} // namespace

QList<MockLocation> worktrees() {
    return {
        {QStringLiteral("/work/harbor"), repository, QStringLiteral("main"), {}, false, {}},
        {QStringLiteral("/work/harbor-checkout"),
         repository,
         QStringLiteral("feature/checkout"),
         QStringLiteral("harbor-checkout"),
         true,
         {}},
        {QStringLiteral("/work/harbor-search"),
         repository,
         QStringLiteral("fix/search-results-keep-their-order"),
         QStringLiteral("harbor-search"),
         false,
         {}},
    };
}

QList<MockLocation> tabs() {
    QList<MockLocation> all = worktrees();
    all.append({QStringLiteral("/work/Notes"), {}, {}, {}, false, {}});
    all.append({QStringLiteral("/work/harbor"),
                repository,
                QStringLiteral("main"),
                {},
                true,
                QStringLiteral("Dev server")});
    return all;
}

QString checkoutText(const MockLocation& location) {
    const QString branch = shortened(location.branch, 24);
    return location.worktree.isEmpty()
               ? branch
               : QStringLiteral("%1 (%2)").arg(branch, shortened(location.worktree, 24));
}

QString tabText(const MockLocation& location) {
    if (!location.customTitle.isEmpty())
        return location.customTitle;
    if (location.repository.isEmpty())
        return QFileInfo(location.path).fileName();
    return QStringLiteral("%1 · %2").arg(shortened(location.repository, 24),
                                         checkoutText(location));
}

QString toolTip(const MockLocation& location) {
    if (location.repository.isEmpty())
        return location.path;
    QString detail = QStringLiteral("%1 · %2").arg(location.repository, location.branch);
    if (!location.worktree.isEmpty())
        detail += QStringLiteral("\nLinked worktree %1").arg(location.worktree);
    if (location.dirty)
        detail += QStringLiteral("\nUncommitted changes");
    return location.path + QLatin1Char('\n') + detail;
}

} // namespace mock_locations
