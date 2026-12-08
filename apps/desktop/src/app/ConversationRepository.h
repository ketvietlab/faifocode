#pragma once
#include "SidebarRepository.h"

#include <QDir>
#include <QFileInfo>

namespace faifocode {
inline bool isSidebarRepository(const QString& root) {
    if (root.isEmpty())
        return false;
    return QFileInfo(QDir(root).filePath(QStringLiteral(".git"))).exists() ||
           (QFileInfo(QDir(root).filePath(QStringLiteral("HEAD"))).isFile() &&
            QFileInfo(QDir(root).filePath(QStringLiteral("objects"))).isDir());
}
inline QString conversationRepositoryRoot(const QString& path) {
    return sidebarRepositoryKey(path);
}
} // namespace faifocode
