#include "workspace/OwnerWorkspaceGit.h"

#include "core/PathLinks.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>

namespace faifocode::daemon {
namespace {

constexpr qsizetype maximumOutput = 512 * 1024;
constexpr int timeoutMilliseconds = 15'000;

QJsonObject failure(const char* code, const char* message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

struct Result {
    int exitCode{-1};
    QByteArray output;
    QByteArray error;
    QJsonObject failure;
};

Result run(const QString& executable, const QStringList& arguments,
           const QProcessEnvironment& environment, QElapsedTimer& deadline) {
    if (deadline.elapsed() >= timeoutMilliseconds)
        return {.failure = failure("git_timeout", "Git timed out on this machine.")};
    QProcess process;
    process.setProgram(executable);
    process.setArguments(arguments);
    process.setProcessEnvironment(environment);
    process.start(QIODevice::ReadOnly);
    Result result;
    if (!process.waitForStarted(2'000)) {
        result.failure = failure("git_unavailable", "Unable to start Git on this machine.");
        return result;
    }
    for (;;) {
        result.output += process.readAllStandardOutput();
        result.error += process.readAllStandardError();
        if (result.output.size() + result.error.size() > maximumOutput) {
            result.failure = failure("git_oversized", "Git output exceeded the machine limit.");
            break;
        }
        if (process.state() == QProcess::NotRunning) {
            if (process.exitStatus() == QProcess::NormalExit)
                result.exitCode = process.exitCode();
            else
                result.failure = failure("git_failed", "Git stopped unexpectedly on this machine.");
            break;
        }
        const auto remaining = timeoutMilliseconds - deadline.elapsed();
        if (remaining <= 0) {
            result.failure = failure("git_timeout", "Git timed out on this machine.");
            break;
        }
        process.waitForReadyRead(int(qMin<qint64>(remaining, 50)));
    }
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished();
    }
    return result;
}

QJsonObject response(const Result& result) {
    if (!result.failure.isEmpty())
        return result.failure;
    return {{"ok", true},
            {"exit_code", result.exitCode},
            {"stdout_base64", QString::fromLatin1(result.output.toBase64())},
            {"stderr_base64", QString::fromLatin1(result.error.toBase64())}};
}

bool checkoutMetadataMatches(const QFileInfo& marker, const QString& gitDirectory) {
    if (marker.isDir())
        return marker.absoluteFilePath() == gitDirectory;

    // Linked worktrees have a two-way pointer and their administrative directory is
    // immediately under the common Git directory's worktrees folder.
    const QDir administrative(gitDirectory);
    const QFileInfo container(QFileInfo(gitDirectory).path());
    if (container.fileName() != "worktrees")
        return false;
    const QString common = container.path();
    QFile commonFile(administrative.filePath("commondir"));
    QFile backlink(administrative.filePath("gitdir"));
    if (!commonFile.open(QIODevice::ReadOnly) || !backlink.open(QIODevice::ReadOnly) ||
        commonFile.size() > 4096 || backlink.size() > 4096)
        return false;
    auto commonPath = QString::fromUtf8(commonFile.readAll());
    auto markerPath = QString::fromUtf8(backlink.readAll());
    if (commonPath.endsWith(u'\n'))
        commonPath.chop(1);
    if (markerPath.endsWith(u'\n'))
        markerPath.chop(1);
    return QDir::cleanPath(administrative.absoluteFilePath(commonPath)) == common &&
           QDir::cleanPath(administrative.absoluteFilePath(markerPath)) ==
               marker.absoluteFilePath();
}

// A link Git does not know as one: it walks into a junction as into a folder.
bool isJunction(const QString& path) {
    return path_links::isLink(path) && !QFileInfo(path).isSymLink();
}

bool validPath(const QString& root, const QString& relative) {
    if (relative.isEmpty() || QDir::isAbsolutePath(relative) ||
        relative != QDir::cleanPath(relative))
        return false;
    for (const auto& part : relative.split(u'/')) {
        if (part == "." || part == ".." || part == ".git")
            return false;
    }
    const QString path = QDir(root).filePath(relative);
    // Keep the final symlink as a Git entry, but require its parents to be actual directories
    // inside the checkout. A deleted entry may also have deleted parents. A junction is no
    // symlink to Git, which would walk into it, so it is refused at the end of the path too.
    if (isJunction(path))
        return false;
    QString parent = QFileInfo(path).path();
    while (parent != root) {
        const QFileInfo info(parent);
        if (path_links::isLink(parent) || (info.exists() && !info.isDir()))
            return false;
        const QString next = info.path();
        if (next == parent)
            return false;
        parent = next;
    }
    return true;
}

bool literalPaths(const QString& root, const QStringList& paths) {
    if (paths.isEmpty() || paths.size() > 2)
        return false;
    for (const QString& path : paths) {
        if (!path.startsWith(":(literal)") || !validPath(root, path.mid(10)))
            return false;
    }
    return true;
}

bool allowed(const QString& root, const QStringList& args) {
    if (args ==
            QStringList{"status", "--porcelain=v2", "-z", "--branch", "--untracked-files=all"} ||
        args == QStringList{"worktree", "list", "--porcelain", "-z"})
        return true;
    if (args.size() == 2 && args.first() == "show" && args.last().startsWith(':'))
        return validPath(root, args.last().mid(1));
    if (args.size() == 3 && args.first() == "commit" && args.at(1) == "-m")
        return !args.last().trimmed().isEmpty();

    const auto separator = args.indexOf(QStringLiteral("--"));
    if (separator < 0)
        return false;
    const auto options = args.mid(0, separator);
    const auto paths = args.mid(separator + 1);
    if (options == QStringList{"add"} || options == QStringList{"restore", "--staged"} ||
        options == QStringList{"rm", "--cached", "--ignore-unmatch"})
        return literalPaths(root, paths);

    const QStringList diff{"diff", "--no-ext-diff", "--no-color", "--submodule=short"};
    if (options == diff + QStringList{"--no-index"}) {
        if (paths.size() != 2 || paths.first() != "/dev/null" ||
            !paths.last().startsWith(root + '/'))
            return false;
        const QString relative = paths.last().mid(root.size() + 1);
        const QFileInfo file(paths.last());
        return validPath(root, relative) && (file.isSymLink() || file.isFile());
    }
    const auto trackedDiff = diff + QStringList{"--find-renames"};
    return (options == trackedDiff || options == trackedDiff + QStringList{"--cached"} ||
            options == trackedDiff + QStringList{"HEAD"}) &&
           literalPaths(root, paths);
}

// Whether a junction stands between the checkout and any of the files in `listed`, as
// `ls-files -z` wrote them.
bool anyBehindJunction(const QString& root, const QByteArray& listed) {
    QSet<QString> seen;
    for (const auto& raw : listed.split('\0')) {
        for (QString path = QString::fromUtf8(raw); !path.isEmpty() && !seen.contains(path);
             path.truncate(qMax(qsizetype{0}, path.lastIndexOf(u'/')))) {
            if (isJunction(QDir(root).filePath(path)))
                return true;
            seen.insert(path);
        }
    }
    return false;
}

void disableFilters(QProcessEnvironment& environment, const QByteArray& keys, const bool staging) {
    QSet<QString> drivers;
    for (const auto& raw : keys.split('\0')) {
        const QString key = QString::fromUtf8(raw);
        const auto last = key.lastIndexOf(u'.');
        if (last > 7)
            drivers.insert(key.mid(7, last - 7));
    }
    int count = 0;
    for (const auto& driver : drivers) {
        for (const auto* setting : {"clean", "smudge", "process", "required"}) {
            // With no executable filter, Git must fail the entire add if a path
            // needs a required clean filter. Read operations can still show raw bytes.
            if (staging && QLatin1String(setting) == "required")
                continue;
            environment.insert(QStringLiteral("GIT_CONFIG_KEY_%1").arg(count),
                               QStringLiteral("filter.%1.%2").arg(driver, QLatin1String(setting)));
            environment.insert(QStringLiteral("GIT_CONFIG_VALUE_%1").arg(count),
                               QLatin1String(setting) == "required" ? QStringLiteral("false")
                                                                    : QString{});
            ++count;
        }
    }
    environment.insert(QStringLiteral("GIT_CONFIG_COUNT"), QString::number(count));
}

} // namespace

QJsonObject runOwnerWorkspaceGit(const QStringList& registered, const QJsonObject& request) {
    const QString supplied = request.value("path").toString();
    if (!QDir::isAbsolutePath(supplied) || supplied.contains(QChar(0)))
        return failure("invalid_worktree", "Choose an absolute checkout path on this machine.");
    const QString root = QFileInfo(supplied).canonicalFilePath();
    if (root.isEmpty() || !registered.contains(root) || QDir::cleanPath(supplied) != root)
        return failure("invalid_worktree", "Git requires a registered checkout on this machine.");

    const auto rawArguments = request.value("arguments").toArray();
    QStringList arguments;
    qsizetype argumentBytes = 0;
    for (const auto& value : rawArguments) {
        const auto argument = value.toString();
        argumentBytes += argument.toUtf8().size();
        if (!value.isString() || argument.contains(QChar(0)) || argumentBytes > 64 * 1024 ||
            arguments.size() >= 20)
            return failure("invalid_git_arguments", "Git arguments exceed the machine limit.");
        arguments.append(argument);
    }
    const QStringList discovery{"rev-parse", "--show-toplevel"};
    const QStringList discoveryWithMetadata = discovery + QStringList{"--absolute-git-dir"};
    const bool discovering = arguments == discovery || arguments == discoveryWithMetadata;
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (executable.isEmpty())
        return failure("git_unavailable", "Git is unavailable on this machine.");

    auto environment = ReadOnlyWorkspaceFiles::hardenedGitEnvironment();
    for (const auto& key : environment.keys()) {
        if (key.startsWith("GIT_") || key.startsWith("LD_") || key.startsWith("DYLD_"))
            environment.remove(key);
    }
    environment.insert("GIT_TERMINAL_PROMPT", "0");
    environment.insert("GIT_CONFIG_NOSYSTEM", "1");
    const QStringList prefix = ReadOnlyWorkspaceFiles::hardenedGitArguments(root) +
                               QStringList{"--no-pager",
                                           "-c",
                                           "core.hooksPath=/dev/null",
                                           "-c",
                                           "commit.gpgSign=false",
                                           "-c",
                                           "gc.auto=0",
                                           "-c",
                                           "maintenance.auto=false",
                                           "-c",
                                           "core.splitIndex=false",
                                           "-c",
                                           "protocol.allow=never",
                                           "-c",
                                           "core.alternateRefsCommand="};

    const QFileInfo metadata(QDir(root).filePath(".git"));
    if (metadata.isSymLink() || (!metadata.isFile() && !metadata.isDir()))
        return failure("invalid_worktree", "The registered checkout has no usable Git metadata.");
    QElapsedTimer deadline;
    deadline.start();
    const auto discovered = run(executable, prefix + discoveryWithMetadata, environment, deadline);
    if (!discovered.failure.isEmpty() || discovered.exitCode != 0)
        return response(discovered);
    const QByteArray rootLine = root.toUtf8() + '\n';
    if (!discovered.output.startsWith(rootLine) || !discovered.output.endsWith('\n'))
        return failure("invalid_worktree", "Git resolved a different checkout.");
    const QString gitDirectory = QString::fromUtf8(
        discovered.output.mid(rootLine.size(), discovered.output.size() - rootLine.size() - 1));
    if (!QDir::isAbsolutePath(gitDirectory) ||
        QFileInfo(gitDirectory).canonicalFilePath() != gitDirectory ||
        !checkoutMetadataMatches(metadata, gitDirectory))
        return failure("invalid_worktree", "Git resolved an invalid metadata path.");
    if (discovering) {
        if (arguments == discoveryWithMetadata)
            return response(discovered);
        Result result = discovered;
        result.output = rootLine;
        return response(result);
    }

    const QStringList pin{"--git-dir", gitDirectory, "--work-tree", root};
    const bool matchingPin = arguments.mid(0, pin.size()) == pin;
    arguments = arguments.mid(pin.size());
    if (!matchingPin || !allowed(root, arguments))
        return failure("invalid_git_arguments", "This Git command is unavailable on the machine.");

    const auto filters =
        run(executable,
            prefix + pin + QStringList{"config", "-z", "--name-only", "--get-regexp", "^filter\\."},
            environment, deadline);
    if (!filters.failure.isEmpty())
        return filters.failure;
    if (filters.exitCode > 1)
        return failure("git_config", "Unable to verify the checkout's Git filters.");
    const auto command = arguments.first();
    disableFilters(environment, filters.output, command == "add");
#ifdef Q_OS_WIN
    // Naming a folder above a junction would stage, or show, files from outside the checkout.
    // Ask Git which working files the command would reach and look at the way to each.
    if (command == "add" || (command == "diff" && !arguments.contains("--no-index") &&
                             !arguments.contains("--cached"))) {
        const auto listed = run(executable,
                                prefix + pin +
                                    QStringList{"ls-files", "-z", "--full-name", "--others",
                                                "--modified", "--exclude-standard"} +
                                    arguments.mid(arguments.indexOf(QStringLiteral("--"))),
                                environment, deadline);
        if (!listed.failure.isEmpty())
            return listed.failure;
        if (listed.exitCode != 0)
            return response(listed);
        if (anyBehindJunction(root, listed.output))
            return failure("outside_workspace",
                           "A junction below this folder would lead Git out of it. Choose the "
                           "files one by one.");
    }
#endif
    if (command == "diff" || command == "show")
        arguments.insert(1, QStringLiteral("--no-textconv"));
    if (command == "show")
        arguments.last().insert(1, QStringLiteral("0:"));
    if (command == "status")
        arguments.append(QStringLiteral("--ignore-submodules=dirty"));
    const auto result = run(executable, prefix + pin + arguments, environment, deadline);
    auto reply = response(result);
    if (result.exitCode == 0 &&
        (command == "add" || command == "restore" || command == "rm" || command == "commit"))
        reply.insert("changed", true);
    return reply;
}

} // namespace faifocode::daemon
