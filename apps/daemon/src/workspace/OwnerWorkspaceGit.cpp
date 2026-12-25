#include "workspace/OwnerWorkspaceGit.h"

#include "core/GitInspection.h"
#include "core/PathLinks.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>

#if defined(Q_OS_UNIX)
#include <cerrno>
#include <sys/stat.h>
#endif

namespace faifocode::daemon {
namespace {

constexpr qsizetype maximumOutput = 512 * 1024;
// --git-dir <directory> --work-tree <root>, ahead of every command but discovery.
constexpr qsizetype pinnedArguments = 4;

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
           const QProcessEnvironment& environment, const QDeadlineTimer& deadline,
           const qsizetype limit = maximumOutput) {
    if (deadline.hasExpired())
        return {.output = {},
                .error = {},
                .failure = failure("git_timeout", "Git timed out on this machine.")};
    QProcess process;
    process.setProgram(executable);
    process.setArguments(arguments);
    process.setProcessEnvironment(environment);
    process.start(QIODevice::ReadOnly);
    Result result;
    if (!process.waitForStarted(int(std::min<qint64>(deadline.remainingTime(), 2'000)))) {
        result.failure = failure("git_unavailable", "Unable to start Git on this machine.");
        return result;
    }
    for (;;) {
        result.output += process.readAllStandardOutput();
        result.error += process.readAllStandardError();
        if (result.output.size() + result.error.size() > limit) {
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
        const qint64 remaining = deadline.remainingTime();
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

#ifdef Q_OS_WIN
// A listing read here and never sent: every new file below a folder, far more than a reply holds.
constexpr qsizetype maximumListing = 32 * 1024 * 1024;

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
#endif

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

// Which state of a file on disk the owner was shown: any write, replacement or removal since
// gives another value. Empty for what Discard does not handle, such as a folder.
QByteArray fileRevision(const QString& path) {
#if defined(Q_OS_UNIX)
    struct stat status{};
    if (::lstat(QFile::encodeName(path).constData(), &status) != 0)
        return errno == ENOENT || errno == ENOTDIR ? QByteArrayLiteral("absent") : QByteArray{};
    if (!S_ISREG(status.st_mode) && !S_ISLNK(status.st_mode))
        return {};
#if defined(Q_OS_DARWIN)
    const auto modified = status.st_mtimespec;
    const auto changed = status.st_ctimespec;
#else
    const auto modified = status.st_mtim;
    const auto changed = status.st_ctim;
#endif
    return QStringLiteral("%1-%2-%3.%4-%5.%6-%7")
        .arg(quint64(status.st_mode), 0, 8)
        .arg(qint64(status.st_size))
        .arg(qint64(modified.tv_sec))
        .arg(qint64(modified.tv_nsec))
        .arg(qint64(changed.tv_sec))
        .arg(qint64(changed.tv_nsec))
        .arg(quint64(status.st_ino))
        .toLatin1();
#else
    const QFileInfo entry(path);
    if (!entry.exists() && !entry.isSymLink())
        return QByteArrayLiteral("absent");
    if (!entry.isFile() && !entry.isSymLink())
        return {};
    return QStringLiteral("%1-%2")
        .arg(entry.size())
        .arg(entry.lastModified().toMSecsSinceEpoch())
        .toLatin1();
#endif
}

struct StatusEntry {
    QByteArray path;
    // What Discard would do and bring back: the kind of change, and the staged mode and object.
    QByteArray change;
    char worktree{'.'};
    bool untracked{false};
    bool unmerged{false};
};

QList<StatusEntry> statusEntries(const QByteArray& porcelain) {
    QList<StatusEntry> entries;
    const auto records = porcelain.split('\0');
    for (qsizetype index = 0; index < records.size(); ++index) {
        const auto& record = records.at(index);
        if (record.startsWith("? ")) {
            entries.append(
                {.path = record.mid(2), .change = "?", .worktree = '?', .untracked = true});
            continue;
        }
        const int fields = record.startsWith("1 ")   ? 8
                           : record.startsWith("2 ") ? 9
                           : record.startsWith("u ") ? 10
                                                     : 0;
        if (fields == 0 || record.size() < 4)
            continue;
        qsizetype position = 0;
        for (int field = 0; field < fields && position >= 0; ++field) {
            position = record.indexOf(' ', position);
            position = position < 0 ? -1 : position + 1;
        }
        if (position > 0) {
            // `1 XY <sub> <mH> <mI> <mW> <hH> <hI> <path>`; a renamed entry starts the same way.
            const auto values = record.first(position).split(' ');
            const QByteArray change =
                fields == 10 ? QByteArray("u")
                             : record.mid(3, 1) + '-' + values.value(4) + '-' + values.value(7);
            entries.append({.path = record.mid(position),
                            .change = change,
                            .worktree = record.at(3),
                            .unmerged = fields == 10});
        }
        // The path a renamed entry had follows as a record of its own.
        if (fields == 9)
            ++index;
    }
    return entries;
}

// The revision of one entry: the change Git reports and the file on disk. The file alone is not
// enough. Unstaging a deletion turns a new file, which goes to the Trash, into a tracked one,
// which is overwritten, without touching the file.
QByteArray entryRevision(const QString& root, const StatusEntry& entry) {
    const auto file = fileRevision(QDir(root).filePath(QString::fromUtf8(entry.path)));
    return file.isEmpty() ? QByteArray{} : entry.change + '-' + file;
}

// Adds one header record per discardable entry to a status reply. Porcelain v2 tells readers to
// ignore headers they do not know, so an older window shows the same status.
void appendRevisions(const QString& root, QByteArray& porcelain) {
    QByteArray headers;
    for (const auto& entry : statusEntries(porcelain)) {
        if (entry.worktree == '.')
            continue;
        const auto revision = entryRevision(root, entry);
        if (revision.isEmpty())
            continue;
        const QByteArray header = "# faifocode.revision " + revision + ' ' + entry.path + '\0';
        if (porcelain.size() + headers.size() + header.size() > maximumOutput)
            break;
        headers += header;
    }
    porcelain += headers;
}

struct Checkout {
    QString root;
    QString executable;
    QProcessEnvironment environment;
    QStringList prefix;
    QStringList pin;
    QDeadlineTimer deadline;
    // `rev-parse --show-toplevel --absolute-git-dir`, for a window that is discovering.
    Result discovered;
};

const QStringList discovery{"rev-parse", "--show-toplevel"};
const QStringList discoveryWithMetadata = discovery + QStringList{"--absolute-git-dir"};

// The checks every operation shares: a registered checkout, and a Git directory that is its own.
// Returns the refusal, or nothing.
QJsonObject openCheckout(const QStringList& registered, const QString& supplied,
                         const QDeadlineTimer answerBy, Checkout& checkout) {
    if (!QDir::isAbsolutePath(supplied) || supplied.contains(QChar(0)))
        return failure("invalid_worktree", "Choose an absolute checkout path on this machine.");
    const QString root = QFileInfo(supplied).canonicalFilePath();
    if (root.isEmpty() || !registered.contains(root) || QDir::cleanPath(supplied) != root)
        return failure("invalid_worktree", "Git requires a registered checkout on this machine.");
    checkout.root = root;
    checkout.executable = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (checkout.executable.isEmpty())
        return failure("git_unavailable", "Git is unavailable on this machine.");

    auto& environment = checkout.environment;
    environment = ReadOnlyWorkspaceFiles::hardenedGitEnvironment();
    for (const auto& key : environment.keys()) {
        if (key.startsWith("GIT_") || key.startsWith("LD_") || key.startsWith("DYLD_"))
            environment.remove(key);
    }
    // Again, since the loop above took every GIT_ variable out.
    git_inspection::blockDownloads(environment);
    environment.insert("GIT_CONFIG_NOSYSTEM", "1");
    checkout.prefix = ReadOnlyWorkspaceFiles::hardenedGitArguments(root) +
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
    checkout.deadline = std::min(answerBy, QDeadlineTimer(ownerWorkspaceGitTimeoutMs));
    checkout.discovered = run(checkout.executable, checkout.prefix + discoveryWithMetadata,
                              environment, checkout.deadline);
    const auto& discovered = checkout.discovered;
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
    checkout.pin = {"--git-dir", gitDirectory, "--work-tree", root};
    return {};
}

Result runIn(Checkout& checkout, const QStringList& arguments,
             const qsizetype limit = maximumOutput) {
    return run(checkout.executable, checkout.prefix + checkout.pin + arguments,
               checkout.environment, checkout.deadline, limit);
}

// The filter keys the checkout's configuration sets, as `git config -z --name-only` prints them.
QJsonObject readFilters(Checkout& checkout, QByteArray& keys) {
    const auto filters =
        runIn(checkout, {"config", "-z", "--name-only", "--get-regexp", "^filter\\."});
    if (!filters.failure.isEmpty())
        return filters.failure;
    if (filters.exitCode > 1)
        return failure("git_config", "Unable to verify the checkout's Git filters.");
    keys = filters.output;
    return {};
}

QJsonObject gitFailure(const Result& result, const char* message) {
    if (!result.failure.isEmpty())
        return result.failure;
    const QString detail = QString::fromUtf8(result.error).trimmed().left(500);
    return {{"ok", false},
            {"error_code", "git_failed"},
            {"error_message", detail.isEmpty() ? QString::fromLatin1(message) : detail}};
}

bool changesRepository(const QString& command) {
    return command == "add" || command == "restore" || command == "rm" || command == "commit";
}

bool tooLateToChange(const Checkout& checkout) {
    return checkout.deadline.remainingTime() < ownerWorkspaceGitChangeMs;
}

QJsonObject expired() {
    return failure("git_expired", "Too little time was left for this Git command on this machine, "
                                  "so it did not run. Try again.");
}

} // namespace

bool changesOwnerWorkspace(const QJsonObject& request) {
    return changesRepository(request.value("arguments").toArray().at(pinnedArguments).toString());
}

QJsonObject runOwnerWorkspaceGit(const QStringList& registered, const QJsonObject& request,
                                 const QDeadlineTimer answerBy) {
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
    Checkout checkout;
    if (const auto refused =
            openCheckout(registered, request.value("path").toString(), answerBy, checkout);
        !refused.isEmpty())
        return refused;
    if (arguments == discoveryWithMetadata)
        return response(checkout.discovered);
    if (arguments == discovery) {
        Result result = checkout.discovered;
        result.output = checkout.root.toUtf8() + '\n';
        return response(result);
    }

    const bool matchingPin = arguments.mid(0, checkout.pin.size()) == checkout.pin;
    arguments = arguments.mid(checkout.pin.size());
    if (!matchingPin || !allowed(checkout.root, arguments))
        return failure("invalid_git_arguments", "This Git command is unavailable on the machine.");

    QByteArray filters;
    if (const auto refused = readFilters(checkout, filters); !refused.isEmpty())
        return refused;
    const auto command = arguments.first();
    disableFilters(checkout.environment, filters, command == "add");
#ifdef Q_OS_WIN
    // Naming a folder above a junction would stage, or show, files from outside the checkout.
    // Ask Git which working files the command would reach and look at the way to each.
    if (command == "add" || (command == "diff" && !arguments.contains("--no-index") &&
                             !arguments.contains("--cached"))) {
        QStringList listing{"ls-files", "-z", "--full-name", "--modified"};
        // A comparison reads tracked files only. Staging takes new ones too, except ignored ones.
        if (command == "add")
            listing += QStringList{"--others", "--exclude-standard"};
        const auto listed =
            runIn(checkout, listing + arguments.mid(arguments.indexOf("--")), maximumListing);
        if (!listed.failure.isEmpty() || listed.exitCode != 0)
            return response(listed);
        if (anyBehindJunction(checkout.root, listed.output))
            return failure("outside_workspace",
                           "A junction below this folder would lead Git out of it. Choose the "
                           "files one by one.");
    }
#endif
    if (command == "show")
        arguments.last().insert(1, QStringLiteral("0:"));
    // Leaves the commands that change something as they are.
    arguments = git_inspection::withoutPrograms(arguments);
    if (changesRepository(command) && tooLateToChange(checkout))
        return expired();
    auto result = runIn(checkout, arguments);
    if (command == "status" && result.failure.isEmpty() && result.exitCode == 0)
        appendRevisions(checkout.root, result.output);
    auto reply = response(result);
    if (result.exitCode == 0 && changesRepository(command))
        reply.insert("changed", true);
    return reply;
}

QJsonObject discardOwnerWorkspaceChange(const QStringList& registered, const QJsonObject& request,
                                        const QDeadlineTimer answerBy,
                                        const FileToTrash& moveToTrash) {
    const QString file = request.value("file").toString();
    const QByteArray expected = request.value("revision").toString().toLatin1();
    Checkout checkout;
    if (const auto refused =
            openCheckout(registered, request.value("path").toString(), answerBy, checkout);
        !refused.isEmpty())
        return refused;
    if (file.contains(QChar(0)) || file.toUtf8().size() > 4096 || !validPath(checkout.root, file))
        return failure("invalid_path", "Choose a changed file inside this checkout.");
    if (expected.isEmpty())
        return failure("revision_required", "Refresh Source Control before discarding this file.");
    QByteArray filters;
    if (const auto refused = readFilters(checkout, filters); !refused.isEmpty())
        return refused;
    disableFilters(checkout.environment, filters, false);

    // Read before the status, so only the checks below stand between the status and the change.
    const auto attribute = runIn(checkout, {"check-attr", "-z", "filter", "--", file});
    if (!attribute.failure.isEmpty() || attribute.exitCode != 0)
        return gitFailure(attribute, "Git could not read this file's attributes.");
    const auto filter = attribute.output.split('\0').value(2);

    // Git says what the change is now; the window only names the file and what it was shown.
    const QString pathspec = ":(literal)" + file;
    const auto status = runIn(checkout, {"status", "--porcelain=v2", "-z", "--untracked-files=all",
                                         "--ignore-submodules=dirty", "--", pathspec});
    if (!status.failure.isEmpty() || status.exitCode != 0)
        return gitFailure(status, "Git could not read this file's state.");
    const auto entries = statusEntries(status.output);
    // A staged deletion and a new file of the same name are two entries. Discard is about the one
    // in the working tree.
    const auto entry = std::find_if(entries.cbegin(), entries.cend(), [&](const auto& candidate) {
        return candidate.path == file.toUtf8() && candidate.worktree != '.';
    });
    const auto conflict = [] {
        return failure("conflict", "The file changed on the machine after it was shown. Review it "
                                   "again before discarding.");
    };
    const auto unchanged = [&] { return entryRevision(checkout.root, *entry) == expected; };
    if (entry == entries.cend() || !unchanged())
        return conflict();
    if (tooLateToChange(checkout))
        return expired();
    if (entry->untracked) {
        // Git has no copy of a new file, so it goes to the account's Trash on this machine. A copy
        // to another disk can outlast the client, which then reports that Discard failed.
        bool late = false;
        const auto mayRemove = [&] {
            const bool same = unchanged();
            late = answerBy.hasExpired();
            return same && !late;
        };
        if (!moveToTrash(QDir(checkout.root).filePath(file), mayRemove))
            return late ? expired()
                        : failure("trash_failed",
                                  "The file could not be moved to this machine's Trash.");
        return {{"ok", true}, {"changed", true}, {"trashed", true}};
    }
    // Restoring an added-later or unmerged entry would not bring back a version of the file.
    if (entry->unmerged || !QByteArrayView("MTD").contains(entry->worktree))
        return failure("unsupported_change",
                       "Use a terminal on this machine to discard this kind of change.");
    // Filters never run here, so a file that needs one would come back as its stored form, such as
    // a Git LFS pointer. The attribute decides: its driver may be set where this cannot see it.
    if (filter != "unspecified" && filter != "unset")
        return failure("filter_required", "This file uses a Git filter, such as Git LFS. Discard "
                                          "it from a terminal on this machine.");
    const auto restored = runIn(checkout, {"restore", "--worktree", "--", pathspec});
    if (!restored.failure.isEmpty() || restored.exitCode != 0)
        return gitFailure(restored, "Git could not restore this file.");
    return {{"ok", true}, {"changed", true}, {"trashed", false}};
}

} // namespace faifocode::daemon
