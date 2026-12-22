// What a paired device may see: secrets, .git and Git-ignored files stay on this machine. A file
// system can accept several spellings for one stored name, so a path is judged as requested and
// again by the stored name of whatever was actually opened.
#include "core/PathLinks.h"
#include "workspace/ReadOnlyWorkspaceFileAccess.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"
#include "workspace/WorkspaceExposure.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcess>

#ifdef Q_OS_MACOS
#include <fcntl.h>
#include <sys/param.h>
#include <unistd.h>
#endif

namespace faifocode::daemon {

#ifdef Q_OS_MACOS
namespace workspace_file_access {
namespace {

QString descriptorPath(const int descriptor) {
    char path[MAXPATHLEN] = {};
    if (descriptor < 0 || ::fcntl(descriptor, F_GETPATH, path) < 0)
        return {};
    // Not QFile::decodeName(): it composes the name, and the stored form is what counts.
    return QString::fromUtf8(path);
}

} // namespace

QString openedPath(const QFile& file) { return descriptorPath(file.handle()); }

QString storedPath(const QString& path) {
    // Names the entry without reading it, and a link rather than what it leads to.
    const int descriptor =
        ::open(QFile::encodeName(path).constData(), O_EVTONLY | O_SYMLINK | O_NONBLOCK | O_CLOEXEC);
    if (descriptor < 0)
        return {};
    const QString stored = descriptorPath(descriptor);
    ::close(descriptor);
    return stored;
}

} // namespace workspace_file_access
#endif

#ifdef Q_OS_WIN
namespace workspace_file_access {

QString openedPath(const QFile& file) { return path_links::openedPath(file); }

QString storedPath(const QString& path) { return path_links::entryPath(path); }

} // namespace workspace_file_access
#endif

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

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
QString ReadOnlyWorkspaceFiles::storedRelativePath(const QString& systemPath) const {
    // The root goes through the same system answer, so both sides are spelled alike.
#ifdef Q_OS_WIN
    // canonicalFilePath() keeps a junction in the root; open files are named behind it.
    QString root = path_links::resolvedPath(canonicalRoot_);
#else
    QString root = workspace_file_access::storedPath(canonicalRoot_);
#endif
    if (root.isEmpty())
        return {};
    if (!root.endsWith(u'/'))
        root += u'/';
    return systemPath.startsWith(root) ? systemPath.mid(root.size()) : QString{};
}
#endif

bool ReadOnlyWorkspaceFiles::opensWithheldName(const QFile& source, QString* storedName) const {
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    // Empty when the system cannot name the file, it is not below the root, or it is in .git.
    const QString stored = storedRelativePath(workspace_file_access::openedPath(source));
    if (workspace_file_access::relativeClean(stored).isEmpty() ||
        workspace_exposure::isSecretPath(stored))
        return true;
    *storedName = stored;
#else
    Q_UNUSED(source);
    Q_UNUSED(storedName);
#endif
    return false;
}

QString ReadOnlyWorkspaceFiles::openedExposureError(const QFile& source,
                                                    const QString& relativePath) const {
    QString stored = relativePath;
    if (opensWithheldName(source, &stored))
        return QStringLiteral("permission_denied");
    return stored == relativePath ? QString{} : exposureError(stored);
}

QString ReadOnlyWorkspaceFiles::listedName(const QFileInfo& info) const {
    const QString listed = QDir(canonicalRoot_).relativeFilePath(info.absoluteFilePath());
#ifdef Q_OS_WIN
    // A name a request could not spell is not offered either.
    if (workspace_file_access::relativeClean(listed).isEmpty())
        return {};
#endif
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    const QString stored = workspace_file_access::storedPath(info.absoluteFilePath());
    if (!stored.isEmpty()) {
        const QString name = storedRelativePath(stored);
#ifdef Q_OS_WIN
        // A short name can list the inside of .git, which the entry's own name does not show.
        if (workspace_file_access::relativeClean(name).isEmpty())
            return {};
#endif
        return name;
    }
    // Only an entry that is gone (a deletion) has no stored name to read.
    if (info.exists() || info.isSymLink())
        return {};
#endif
    return listed;
}

} // namespace faifocode::daemon
