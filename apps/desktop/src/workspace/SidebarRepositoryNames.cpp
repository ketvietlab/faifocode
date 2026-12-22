#include "workspace/SidebarRepositoryNames.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QSet>

#include <algorithm>

namespace faifocode {
namespace {

// The folders above the repository's own, nearest first.
QStringList foldersAbove(const QString& path) {
    QStringList folders = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (!folders.isEmpty())
        folders.removeLast();
    std::reverse(folders.begin(), folders.end());
    return folders;
}

} // namespace

void distinguishSidebarRepositoryNames(QVector<SidebarRepository>& repositories) {
    QHash<QString, QList<qsizetype>> byName;
    for (qsizetype index = 0; index < repositories.size(); ++index)
        if (!repositories.at(index).path.isEmpty())
            byName[repositories.at(index).name.toCaseFolded()].append(index);
    for (const QList<qsizetype>& same : std::as_const(byName)) {
        if (same.size() < 2)
            continue;
        QList<QStringList> folders;
        qsizetype depth = 0;
        for (const qsizetype index : same) {
            folders.append(foldersAbove(repositories.at(index).path));
            depth = std::max(depth, folders.last().size());
        }
        // The nearest level at which every path has a different folder.
        QStringList labels;
        for (qsizetype level = 0; level < depth && labels.isEmpty(); ++level) {
            QSet<QString> distinct;
            for (const QStringList& above : std::as_const(folders)) {
                labels.append(above.value(level));
                distinct.insert(above.value(level));
            }
            if (distinct.size() != same.size() || distinct.contains(QString{}))
                labels.clear();
        }
        // No single level tells them all apart: say the whole path above.
        for (qsizetype position = 0; position < same.size(); ++position) {
            SidebarRepository& repository = repositories[same.at(position)];
            const QString label =
                labels.isEmpty() ? QFileInfo(repository.path).path() : labels.at(position);
            repository.name += QStringLiteral(" · ") + label;
        }
    }
}

void markMissingSidebarRepositories(QVector<SidebarRepository>& repositories) {
    for (SidebarRepository& repository : repositories)
        if (!repository.path.isEmpty() && !QFileInfo::exists(repository.path))
            repository.name = QCoreApplication::translate("SidebarRepositoryList", "%1 (missing)")
                                  .arg(repository.name);
}

} // namespace faifocode
