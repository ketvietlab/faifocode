#include "providers/downloads/ToolVerify.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

#include <algorithm>

namespace faifocode::daemon::downloads {

QByteArray fileDigest(const QString& path, const QCryptographicHash::Algorithm algorithm) {
    QFile file(path);
    QCryptographicHash hash(algorithm);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
        return {};
    return hash.result().toHex();
}

QByteArray treeDigest(const QString& directory) {
    const QDir root(directory);
    if (!root.exists() || QFileInfo(directory).isSymLink())
        return {};
    QList<QByteArray> paths;
    QDirIterator it(directory,
                    QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        if (info.isSymLink())
            return {};
        if (info.isDir())
            continue;
        paths.append(root.relativeFilePath(info.filePath()).toUtf8());
    }
    std::sort(paths.begin(), paths.end());
    QCryptographicHash tree(QCryptographicHash::Sha256);
    for (const QByteArray& path : std::as_const(paths)) {
        const QString full = root.filePath(QString::fromUtf8(path));
        const QByteArray digest = fileDigest(full, QCryptographicHash::Sha256);
        if (digest.isEmpty())
            return {};
        QByteArray line = path;
        line += '\0';
        line += QByteArray::number(QFileInfo(full).size());
        line += '\0';
        line += digest;
        line += '\n';
        tree.addData(line);
    }
    return tree.result().toHex();
}

bool signaturesAccepted(const QString& root, const Package& package, QString* error) {
    if (package.signers.isEmpty())
        return true;
    QStringList pinned;
    for (const PinnedFile& file : package.pinnedFiles)
        pinned.append(file.path);
    const QDir directory(root);
    QDirIterator it(root, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QString relative = directory.relativeFilePath(it.filePath());
        const bool main = relative == package.executable;
        if (it.fileInfo().isSymLink() || pinned.contains(relative) || !isNativeCode(it.filePath()))
            continue;
        if (!signedByAny(it.filePath(), package.signers)) {
            *error = main ? QStringLiteral("the program is not signed by its vendor")
                          : QStringLiteral("%1 is not signed and not listed").arg(relative);
            return false;
        }
    }
    return true;
}

bool digestsAccepted(const QString& root, const Package& package, QString* error) {
    const QDir directory(root);
    if (!package.executable.isEmpty() &&
        fileDigest(directory.filePath(package.executable), QCryptographicHash::Sha256) !=
            package.executableSha256) {
        *error = QStringLiteral("the program does not match the list");
        return false;
    }
    for (const PinnedFile& file : package.pinnedFiles) {
        if (fileDigest(directory.filePath(file.path), QCryptographicHash::Sha256) != file.sha256) {
            *error = QStringLiteral("%1 does not match the list").arg(file.path);
            return false;
        }
    }
    if (!package.treeSha256.isEmpty() && treeDigest(root) != package.treeSha256) {
        *error = QStringLiteral("the unpacked files do not match the list");
        return false;
    }
    return true;
}

} // namespace faifocode::daemon::downloads
