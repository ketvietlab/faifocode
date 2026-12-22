#include "workspace/ReadOnlyWorkspaceFiles.h"

#include "workspace/ReadOnlyWorkspaceFileAccess.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

namespace faifocode::daemon {

using workspace_file_access::openBeneath;
using workspace_file_access::OpenResult;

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

// Git takes attributes from the worktree it is given, so the private one gets the checkout's
// `.gitattributes` files from the top down to `file`, a path from the top. Returns an error code.
QString copyAttributes(const QString& top, const QString& file, const QString& copy,
                       const qint64 maximumBytes) {
    QString folder;
    for (const QString& segment : file.split(u'/', Qt::SkipEmptyParts)) {
        const QString attributes = folder + QStringLiteral(".gitattributes");
        folder += segment + u'/';
        // The requested file itself is only ever the copy of the checked handle.
        if (attributes.compare(file, Qt::CaseInsensitive) == 0)
            continue;
        // As Git does, pass over one that is a link or cannot be read.
        QFile source;
        qint64 size = 0;
        if (openBeneath(top, attributes, &source, &size) != OpenResult::Opened)
            continue;
        const QString error = copyOpened(source, copy + u'/' + attributes, maximumBytes);
        if (!error.isEmpty())
            return error;
    }
    return {};
}

} // namespace

QByteArray ReadOnlyWorkspaceFiles::patchAgainstHead(const QString& relativePath, QFile* checked,
                                                    QString* errorCode) const {
    // One value per call: a folder name may itself hold line breaks.
    const auto ask = [this, errorCode](const QString& option) {
        QByteArray value = git({QStringLiteral("rev-parse"), option}, 64 * 1024, errorCode);
        if (value.endsWith('\n'))
            value.chop(1);
        return QString::fromUtf8(value);
    };
    const QString gitDirectory = ask(QStringLiteral("--absolute-git-dir"));
    if (!errorCode->isEmpty())
        return {};
    // Where this root sits below the top of the worktree.
    const QString prefix = ask(QStringLiteral("--show-prefix"));
    if (!errorCode->isEmpty())
        return {};
    // Git would open a worktree path on its own, so its worktree here is a private folder that
    // holds the bytes of the checked file, or nothing when the file is deleted.
    const QTemporaryDir copy;
    const QString base = QDir::cleanPath(copy.path());
    const QString folder = QDir::cleanPath(base + u'/' + prefix);
    if (!copy.isValid() || (folder != base && !folder.startsWith(base + u'/'))) {
        *errorCode = QStringLiteral("unavailable");
        return {};
    }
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
    const QString top =
        QDir::cleanPath(canonicalRoot_ + u'/' + QStringLiteral("../").repeated(prefix.count(u'/')));
    *errorCode = copyAttributes(top, prefix + relativePath, base, maximumDiffSourceBytes);
    if (!errorCode->isEmpty())
        return {};
    // diff-index, unlike porcelain `git diff`, never rewrites the index for stat-only changes.
    return git({QStringLiteral("--git-dir=") + gitDirectory, QStringLiteral("--work-tree=") + base,
                QStringLiteral("-C"), folder, QStringLiteral("diff-index"), QStringLiteral("-p"),
                QStringLiteral("--no-ext-diff"), QStringLiteral("--no-textconv"),
                QStringLiteral("--unified=3"), QStringLiteral("HEAD"), QStringLiteral("--"),
                QStringLiteral(":(literal)") + relativePath},
               maximumDiffBytes, errorCode);
}

} // namespace faifocode::daemon
