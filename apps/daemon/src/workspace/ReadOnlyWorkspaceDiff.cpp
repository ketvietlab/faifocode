#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

namespace faifocode::daemon {

namespace {

// Copies what the open file holds, keeping the executable bit Git records. Returns an error code.
QString copyOpened(QFile& source, const QString& path, const qint64 maximumBytes) {
    QFile target(path);
    if (!target.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return QStringLiteral("unavailable");
    qint64 copied = 0;
    for (;;) {
        const QByteArray chunk = source.read(64 * 1024);
        if (chunk.isEmpty())
            break;
        copied += chunk.size();
        if (copied > maximumBytes)
            return QStringLiteral("oversized");
        if (target.write(chunk) != chunk.size())
            return QStringLiteral("unavailable");
    }
    if (source.error() != QFileDevice::NoError || !target.flush())
        return QStringLiteral("unavailable");
    if ((source.permissions() & QFileDevice::ExeOwner) &&
        !target.setPermissions(target.permissions() | QFileDevice::ExeOwner))
        return QStringLiteral("unavailable");
    return {};
}

} // namespace

QByteArray ReadOnlyWorkspaceFiles::patchAgainstHead(const QString& relativePath, QFile* checked,
                                                    QString* errorCode) const {
    const QByteArray location =
        git({QStringLiteral("rev-parse"), QStringLiteral("--absolute-git-dir"),
             QStringLiteral("--show-prefix")},
            64 * 1024, errorCode);
    if (!errorCode->isEmpty())
        return {};
    // The git directory, then where this root sits below the top of the worktree.
    const QStringList lines = QString::fromUtf8(location).split(u'\n');
    // Git would open a worktree path on its own, so its worktree here is a private folder that
    // holds the bytes of the checked file, or nothing when the file is deleted.
    const QTemporaryDir copy;
    if (lines.size() < 2 || !copy.isValid()) {
        *errorCode = QStringLiteral("unavailable");
        return {};
    }
    const QString folder = QDir(copy.path()).filePath(lines.at(1));
    const QString target = QDir(folder).filePath(relativePath);
    if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
        *errorCode = QStringLiteral("unavailable");
        return {};
    }
    if (checked) {
        *errorCode = copyOpened(*checked, target, maximumDiffSourceBytes);
        if (!errorCode->isEmpty())
            return {};
    }
    // diff-index, unlike porcelain `git diff`, never rewrites the index for stat-only changes.
    // --relative keeps the folders above the root out of the patch headers.
    return git({QStringLiteral("--git-dir=") + lines.at(0),
                QStringLiteral("--work-tree=") + copy.path(), QStringLiteral("-C"), folder,
                QStringLiteral("diff-index"), QStringLiteral("-p"), QStringLiteral("--relative"),
                QStringLiteral("--no-ext-diff"), QStringLiteral("--no-textconv"),
                QStringLiteral("--unified=3"), QStringLiteral("HEAD"), QStringLiteral("--"),
                QStringLiteral(":(literal)") + relativePath},
               maximumDiffBytes, errorCode);
}

} // namespace faifocode::daemon
