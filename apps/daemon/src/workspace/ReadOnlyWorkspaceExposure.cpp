// What a paired device may see: secrets, .git and Git-ignored files stay on this machine. A file
// system can accept several spellings for one stored name, so a path is judged as requested and
// again by the stored name of whatever was actually opened.
#include "core/PathLinks.h"
#include "workspace/ReadOnlyWorkspaceFileAccess.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"
#include "workspace/WorkspaceExposure.h"

#include <QFile>
#include <QHash>
#include <QProcess>

namespace faifocode::daemon {

std::optional<QStringList>
ReadOnlyWorkspaceFiles::ignoredPaths(const QStringList& relativePaths) const {
    // Outside a repository nothing is ignored. Inside one, a Git failure (corrupt index, bad
    // config, timeout) leaves the policy unknown, and callers must not share anything.
    if (relativePaths.isEmpty() || !insideRepository())
        return QStringList{};
    const std::optional<QProcessEnvironment> environment = readEnvironment();
    if (!environment)
        return std::nullopt;
    QProcess process;
    process.setProgram(QStringLiteral("git"));
    process.setArguments(hardenedGitArguments(canonicalRoot_) +
                         QStringList{QStringLiteral("check-ignore"), QStringLiteral("-z"),
                                     QStringLiteral("--stdin")});
    process.setProcessEnvironment(*environment);
    process.start();
    if (!process.waitForStarted(2'000))
        return std::nullopt;
    // Each spelling asked about, with the path it stands for. Git on macOS matches names in
    // composed form (core.precomposeunicode) but takes --stdin paths as they come, while the
    // disk may hold them decomposed, so both forms are asked.
    QHash<QString, QString> asked;
    for (const QString& path : relativePaths) {
        asked.insert(path, path);
#ifdef Q_OS_MACOS
        asked.insert(path.normalized(QString::NormalizationForm_C), path);
#endif
    }
    for (auto it = asked.keyBegin(); it != asked.keyEnd(); ++it) {
        process.write(it->toUtf8());
        process.write("\0", 1);
    }
    process.closeWriteChannel();
    if (!process.waitForFinished(10'000)) {
        process.kill();
        process.waitForFinished();
        return std::nullopt;
    }
    // Exit 1 means nothing is ignored.
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() > 1)
        return std::nullopt;
    QStringList ignored;
    for (const QByteArray& path : process.readAllStandardOutput().split('\0')) {
        if (!path.isEmpty())
            ignored.append(asked.value(QString::fromUtf8(path)));
    }
    return ignored;
}

QString ReadOnlyWorkspaceFiles::exposureError(const QString& relativePath) const {
    if (workspace_exposure::isSecretPath(relativePath))
        return QStringLiteral("permission_denied");
    const std::optional<QStringList> ignored = ignoredPaths({relativePath});
    if (!ignored)
        return QStringLiteral("unavailable");
    return ignored->isEmpty() ? QString{} : QStringLiteral("permission_denied");
}

QString ReadOnlyWorkspaceFiles::storedRelativePath(const QString& systemPath) const {
    // The root goes through the same system answer, so both sides are spelled alike.
    QString root = path_links::resolvedPath(canonicalRoot_);
    if (root.isEmpty())
        return {};
    if (!root.endsWith(u'/'))
        root += u'/';
    return systemPath.startsWith(root) ? systemPath.mid(root.size()) : QString{};
}

QString ReadOnlyWorkspaceFiles::openedExposureError(const QFile& source,
                                                    const QString& relativePath) const {
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    // Empty when the system cannot name the file, it is not below the root, or it is in .git.
    const QString stored = storedRelativePath(path_links::openedPath(source));
    if (workspace_file_access::relativeClean(stored).isEmpty())
        return QStringLiteral("permission_denied");
    return stored == relativePath ? QString{} : exposureError(stored);
#else
    Q_UNUSED(source);
    Q_UNUSED(relativePath);
    return {};
#endif
}

bool ReadOnlyWorkspaceFiles::opensWithheldName(const QFile& source) const {
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    const QString stored = storedRelativePath(path_links::openedPath(source));
    return workspace_file_access::relativeClean(stored).isEmpty() ||
           workspace_exposure::isSecretPath(stored);
#else
    Q_UNUSED(source);
    return false;
#endif
}

} // namespace faifocode::daemon
