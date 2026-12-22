#include "workspace/WorktreeDirectories.h"

#include "core/PathLinks.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>

#include <optional>

namespace faifocode::daemon {
namespace {

constexpr qsizetype maximumOutput = 32 * 1024 * 1024;
constexpr int timeoutMilliseconds = 30'000;

std::optional<QByteArray> git(const QString& root, const QStringList& arguments) {
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (executable.isEmpty())
        return {};
    QProcess process;
    process.setProgram(executable);
    process.setArguments(ReadOnlyWorkspaceFiles::hardenedGitArguments(root) + arguments);
    process.setProcessEnvironment(ReadOnlyWorkspaceFiles::hardenedGitEnvironment());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(QIODevice::ReadOnly);
    if (!process.waitForStarted(2'000))
        return {};
    QElapsedTimer deadline;
    deadline.start();
    QByteArray output;
    while (process.state() != QProcess::NotRunning) {
        process.waitForReadyRead(50);
        output += process.readAllStandardOutput();
        if (output.size() > maximumOutput || deadline.elapsed() > timeoutMilliseconds) {
            process.kill();
            process.waitForFinished();
            return {};
        }
    }
    output += process.readAllStandardOutput();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return {};
    return output;
}

} // namespace

WorktreeDirectories worktreeDirectories(const QString& root, const int limit) {
    WorktreeDirectories result;
    // The checkout itself may have been replaced by a link since it was added.
    if (path_links::resolvedPath(root) != root)
        return result;
    auto directory = git(root, {QStringLiteral("rev-parse"), QStringLiteral("--absolute-git-dir")});
    if (!directory)
        return result;
    if (directory->endsWith('\n'))
        directory->chop(1);
    result.gitDirectory = QFileInfo(QFile::decodeName(*directory)).canonicalFilePath();
    // With --directory Git names an ignored folder once and does not descend into it.
    const auto listed =
        git(root, {QStringLiteral("ls-files"), QStringLiteral("--others"),
                   QStringLiteral("--ignored"), QStringLiteral("--exclude-standard"),
                   QStringLiteral("--directory"), QStringLiteral("-z")});
    if (result.gitDirectory.isEmpty() || !listed)
        return result;
    QSet<QString> ignored;
    const QString prefix = root.endsWith('/') ? root : root + '/';
    for (const auto& entry : listed->split('\0'))
        if (entry.endsWith('/'))
            ignored.insert(prefix + QFile::decodeName(entry.chopped(1)));

    QStringList pending{root};
    while (!pending.isEmpty()) {
        const QString current = pending.takeLast();
        if (result.directories.size() == limit) {
            result.tooMany = true;
            result.directories.clear();
            break;
        }
        result.directories.append(current);
        QDirIterator children(current,
                              QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks);
        while (children.hasNext()) {
            const QString child = children.next();
            if (children.fileName() == QStringLiteral(".git") || ignored.contains(child) ||
                path_links::isLink(child) || QFileInfo::exists(child + QStringLiteral("/.git")))
                continue;
            pending.append(child);
        }
    }
    result.ok = true;
    return result;
}

} // namespace faifocode::daemon
