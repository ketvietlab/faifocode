#include "memory/RepositoryFactsGit.h"

#include "workspace/PinnedWorktree.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

#if defined(Q_OS_UNIX)
#include <sys/stat.h>
#if defined(Q_OS_LINUX)
#include <fcntl.h>
#endif
#endif

namespace faifocode::daemon::repository_facts {
namespace {

std::optional<QByteArray> git(const QString& root, const QStringList& arguments,
                              const qsizetype limit) {
    const QString executable = QStandardPaths::findExecutable("git");
    if (executable.isEmpty())
        return {};
    QProcess process;
    process.setProgram(executable);
    process.setArguments(ReadOnlyWorkspaceFiles::hardenedGitArguments(root) + arguments);
    auto environment = ReadOnlyWorkspaceFiles::hardenedGitEnvironment();
    // Remove inherited repository selectors and config overrides, including
    // GIT_COMMON_DIR, GIT_OBJECT_DIRECTORY, and pathspec interpretation flags.
    const QStringList allowed{"GIT_OPTIONAL_LOCKS", "GIT_TERMINAL_PROMPT",
                              "GIT_PAGER",          "GIT_NO_LAZY_FETCH",
                              "GIT_ALLOW_PROTOCOL", "GIT_PROTOCOL_FROM_USER"};
    for (const auto& key : environment.keys())
        if (key.startsWith("GIT_") && !allowed.contains(key))
            environment.remove(key);
    environment.insert("GIT_CONFIG_NOSYSTEM", "1");
    environment.insert("GIT_CONFIG_GLOBAL", QProcess::nullDevice());
    environment.insert("GIT_NO_REPLACE_OBJECTS", "1");
    process.setProcessEnvironment(environment);
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(QIODevice::ReadOnly);
    if (!process.waitForStarted(500))
        return {};
    QElapsedTimer timer;
    timer.start();
    QByteArray bytes;
    while (process.state() != QProcess::NotRunning) {
        process.waitForReadyRead(25);
        bytes += process.readAllStandardOutput();
        if (bytes.size() > limit || timer.elapsed() > 2'000) {
            process.kill();
            process.waitForFinished();
            return {};
        }
    }
    bytes += process.readAllStandardOutput();
    if (bytes.size() > limit || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0)
        return {};
    return bytes;
}

bool canonical(const QString& directory) {
    const QFileInfo info(directory);
    return info.isDir() && !info.isSymLink() && info.canonicalFilePath() == directory;
}

QByteArray identity(const QString& path, const bool directory) {
#if defined(Q_OS_UNIX)
    struct stat info{};
    if (::lstat(QFile::encodeName(path).constData(), &info) != 0 ||
        (directory ? !S_ISDIR(info.st_mode) : !S_ISREG(info.st_mode)) ||
        (!directory && info.st_nlink != 1))
        return {};
    QByteArray value =
        QByteArray::number(quint64(info.st_dev)) + ':' + QByteArray::number(quint64(info.st_ino));
    if (directory) {
#if defined(Q_OS_MACOS)
        const auto birth = info.st_birthtimespec;
        value += ':' + QByteArray::number(qint64(birth.tv_sec)) + ':' +
                 QByteArray::number(qint64(birth.tv_nsec));
#elif defined(Q_OS_LINUX)
        struct statx extended{};
        if (::statx(AT_FDCWD, QFile::encodeName(path).constData(), AT_SYMLINK_NOFOLLOW,
                    STATX_INO | STATX_BTIME, &extended) != 0 ||
            !(extended.stx_mask & STATX_BTIME) || extended.stx_ino != info.st_ino)
            return {};
        value += ':' + QByteArray::number(qint64(extended.stx_btime.tv_sec)) + ':' +
                 QByteArray::number(qint64(extended.stx_btime.tv_nsec));
#endif
    } else {
#if defined(Q_OS_MACOS)
        const auto changed = info.st_ctimespec;
#else
        const auto changed = info.st_ctim;
#endif
        value += ':' + QByteArray::number(qint64(changed.tv_sec)) + ':' +
                 QByteArray::number(qint64(changed.tv_nsec));
    }
    return value;
#else
    Q_UNUSED(path);
    Q_UNUSED(directory);
    return {};
#endif
}

bool hexadecimal(const QByteArray& value) {
    static const QRegularExpression hex(QStringLiteral("^(?:[0-9a-f]{40}|[0-9a-f]{64})\\z"));
    return hex.match(QString::fromLatin1(value)).hasMatch();
}

bool registration(const Checkout& checkout) {
    if (checkout.gitDirectory == checkout.commonDirectory)
        return checkout.commonDirectory == checkout.root + "/.git";
    const QString registrations = checkout.commonDirectory + "/worktrees";
    if (!canonical(registrations) ||
        QFileInfo(checkout.gitDirectory).absolutePath() != registrations)
        return false;
    const auto registration = PinnedWorktree::open(checkout.gitDirectory);
    QByteArray backlink;
    QByteArray stamp;
    if (!registration || !registration->readSingleLink("gitdir", 4096, &backlink, &stamp))
        return false;
    return backlink == QFile::encodeName(checkout.root + "/.git") + '\n';
}

std::optional<QByteArray> indexObject(const Checkout& checkout, const QString& path) {
    const auto listing =
        git(checkout.root, {"ls-files", "--stage", "-z", "--", ":(literal)" + path}, 4096);
    if (!listing || !listing->endsWith('\0') || listing->count('\0') != 1)
        return {};
    const auto tab = listing->indexOf('\t');
    if (tab < 0 || listing->mid(tab + 1).chopped(1) != QFile::encodeName(path))
        return {};
    const auto fields = listing->left(tab).split(' ');
    if (fields.size() != 3 || (fields[0] != "100644" && fields[0] != "100755") ||
        !hexadecimal(fields[1]) || fields[2] != "0")
        return {};
    return fields[1];
}

bool referencesAreLocal(const QString& root, const QJsonArray& facts) {
    for (const auto& item : facts) {
        const QString line = item.toObject().value("bytes").toString();
        const bool isReference = line.startsWith("reference: ");
        const bool isDirectory = line.startsWith("directory: ");
        if (!isReference && !isDirectory)
            continue;
        const QString relative = line.mid(line.indexOf(": ") + 2).chopped(1);
        const QString path = root + '/' + relative;
        const QFileInfo named(path);
        if (named.canonicalFilePath() != path || named.isSymLink() ||
            (isReference && (!named.isFile() || !named.isReadable())) ||
            (isDirectory && !named.isDir()))
            return false;
    }
    return true;
}

} // namespace

std::optional<Checkout> inspectCheckout(const QString& executionRoot) {
    if (!canonical(executionRoot) || executionRoot.contains(u'\n'))
        return {};
    Checkout checkout;
    checkout.root = executionRoot;
    checkout.rootIdentity = identity(executionRoot, true);
    if (checkout.rootIdentity.isEmpty())
        return {};
    const auto locations = git(executionRoot,
                               {"rev-parse", "--path-format=absolute", "--show-toplevel",
                                "--absolute-git-dir", "--git-common-dir"},
                               16'384);
    if (!locations)
        return {};
    const auto lines = locations->split('\n');
    if (lines.size() != 4 || !lines.last().isEmpty() ||
        QFile::decodeName(lines[0]) != executionRoot)
        return {};
    checkout.gitDirectory = QFile::decodeName(lines[1]);
    checkout.commonDirectory = QFile::decodeName(lines[2]);
    if (!canonical(checkout.gitDirectory) || !canonical(checkout.commonDirectory))
        return {};
    checkout.gitIdentity = identity(checkout.gitDirectory, true);
    checkout.commonIdentity = identity(checkout.commonDirectory, true);
    if (checkout.gitIdentity.isEmpty() || checkout.commonIdentity.isEmpty() ||
        !registration(checkout))
        return {};

    const QString gitEntry = executionRoot + "/.git";
    const bool primary = checkout.gitDirectory == checkout.commonDirectory;
    const QByteArray gitLink = identity(gitEntry, primary);
    const QByteArray index = identity(checkout.gitDirectory + "/index", false);
    if (gitLink.isEmpty() ||
        (index.isEmpty() && QFileInfo::exists(checkout.gitDirectory + "/index")))
        return {};
    const auto directory = PinnedWorktree::open(checkout.gitDirectory);
    QByteArray head;
    QByteArray headStamp;
    if (!directory || !directory->readSingleLink("HEAD", 4096, &head, &headStamp))
        return {};
    auto resolved = git(executionRoot, {"rev-parse", "--verify", "HEAD"}, 128);
    if (resolved) {
        if (!resolved->endsWith('\n') || !hexadecimal(resolved->chopped(1)))
            return {};
    } else {
        // An absent branch is legitimate only when HEAD refers to an unborn branch.
        const auto symbolic = git(executionRoot, {"symbolic-ref", "-q", "HEAD"}, 4096);
        if (!symbolic || !symbolic->startsWith("refs/heads/") || head != "ref: " + *symbolic)
            return {};
        resolved = QByteArray("unborn");
    }
    if (checkout.rootIdentity != identity(executionRoot, true) ||
        checkout.gitIdentity != identity(checkout.gitDirectory, true) ||
        checkout.commonIdentity != identity(checkout.commonDirectory, true) ||
        gitLink != identity(gitEntry, primary) ||
        index != identity(checkout.gitDirectory + "/index", false))
        return {};
    checkout.revision =
        digest(gitLink + '\0' + index + '\0' + headStamp + '\0' + head + '\0' + *resolved);
    if (resolved->endsWith('\n'))
        checkout.head = QString::fromLatin1(resolved->chopped(1));
    return checkout;
}

std::optional<QByteArray> readTrackedWorkingFile(const Checkout& checkout,
                                                 const QString& relativePath, bool* missing) {
    *missing = false;
    const auto pinned = PinnedWorktree::open(checkout.root);
    QByteArray bytes;
    QByteArray stamp;
    if (!pinned ||
        !pinned->readSingleLink(relativePath, maximumFileBytes, &bytes, &stamp, nullptr, missing) ||
        !indexObject(checkout, relativePath) || !pinned->inPlace())
        return {};
    return bytes;
}

std::optional<Rendered> renderCheckout(const Checkout& checkout, const QList<Source>& sources,
                                       SourceError* error) {
    if (inspectCheckout(checkout.root) != std::optional<Checkout>(checkout))
        return {};
    const auto pinned = PinnedWorktree::open(checkout.root);
    if (!pinned)
        return {};
    const auto rendered = render(
        sources,
        [&](const QString& path) -> std::optional<ReadSource> {
            ReadSource input;
            const auto object = indexObject(checkout, path);
            if (!object)
                return {};
            bool oversized = false;
            if (!pinned->readSingleLink(path, maximumFileBytes, &input.bytes, &input.identity,
                                        &oversized)) {
                if (oversized && error)
                    *error = SourceError::TooLarge;
                return {};
            }
            const auto blob = git(checkout.root, {"cat-file", "blob", QString::fromLatin1(*object)},
                                  maximumFileBytes);
            if (!blob)
                return {};
            input.indexedDigest = digest(*blob);
            return input;
        },
        error);
    if (!rendered || !pinned->inPlace() || !referencesAreLocal(checkout.root, rendered->facts) ||
        inspectCheckout(checkout.root) != std::optional<Checkout>(checkout))
        return {};
    return rendered;
}

} // namespace faifocode::daemon::repository_facts
