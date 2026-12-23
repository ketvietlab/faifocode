#include "LinkedWorktreeRemoval.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QProcessEnvironment>
#include <QThread>

#include <algorithm>
#include <optional>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace faifocode::git {
namespace {

struct GitAnswer {
    QByteArray output;
    QString error;
    QByteArray stderrOutput{};
    int exitCode = -1;
};

GitAnswer runGit(const QString& directory, const QStringList& arguments, int timeoutMs = 15000,
                 bool cLocale = false) {
    QProcess process;
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto& key : environment.keys())
        if (key.startsWith(QStringLiteral("GIT_"), Qt::CaseInsensitive))
            environment.remove(key);
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    if (cLocale)
        environment.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(directory);
    process.start(QStringLiteral("git"),
                  QStringList{QStringLiteral("--no-optional-locks"), QStringLiteral("-c"),
                              QStringLiteral("core.fsmonitor=false")} +
                      arguments);
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        return {{}, QStringLiteral("Git could not start or did not answer in time.")};
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        const auto stderrOutput = process.readAllStandardError();
        const auto error = QString::fromUtf8(stderrOutput).trimmed();
        return {{},
                error.isEmpty() ? QStringLiteral("Git failed.") : error,
                stderrOutput,
                process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1};
    }
    return {process.readAllStandardOutput(), {}};
}

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
bool inWorktree(const QString& folder, const QString& worktree) {
    const QString canonical = QFileInfo(folder).canonicalFilePath();
    return canonical == worktree || canonical.startsWith(worktree + QLatin1Char('/'));
}
#endif

struct WorktreeProcesses {
    QStringList named; // "name (PID n)", never a command line
    bool checked = true;
};

void addProcess(WorktreeProcesses& found, const QString& name, const QByteArray& pid) {
    QString shown;
    for (const QChar character : name.left(64))
        shown += character.isPrint() ? character : QLatin1Char('?');
    found.named.append(
        QStringLiteral("%1 (PID %2)")
            .arg(shown.isEmpty() ? QStringLiteral("unknown") : shown, QString::fromLatin1(pid)));
}

// The processes whose working directory is in `path`, by name and PID. Always none on Windows,
// which prevents removing a directory that a process holds as its working directory.
WorktreeProcesses processesIn(const QString& path) {
    WorktreeProcesses found;
#if defined(Q_OS_LINUX)
    const QDir proc(QStringLiteral("/proc"));
    if (!QFileInfo::exists(proc.filePath(QStringLiteral("self/cwd"))))
        return {.named = {}, .checked = false};
    const auto processes = proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const auto& process : processes) {
        if (!process.front().isDigit())
            continue;
        const auto cwd = QFileInfo(proc.filePath(process + QStringLiteral("/cwd"))).symLinkTarget();
        if (cwd.isEmpty() || !inWorktree(cwd, path))
            continue;
        QFile name(proc.filePath(process + QStringLiteral("/comm")));
        addProcess(found,
                   name.open(QIODevice::ReadOnly) ? QString::fromUtf8(name.readAll()).trimmed()
                                                  : QString{},
                   process.toLatin1());
    }
#elif defined(Q_OS_MACOS)
    QProcess process;
    process.start(QStringLiteral("/usr/sbin/lsof"),
                  {QStringLiteral("-nP"), QStringLiteral("+c"), QStringLiteral("0"),
                   QStringLiteral("-a"), QStringLiteral("-u"), QString::number(::geteuid()),
                   QStringLiteral("-d"), QStringLiteral("cwd"), QStringLiteral("-F0pcn")});
    if (!process.waitForFinished(10000) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0)
        return {.named = {}, .checked = false};
    QByteArray pid;
    QByteArray name;
    for (QByteArray field : process.readAllStandardOutput().split('\0')) {
        if (field.startsWith('\n')) // Ends the set of fields before it.
            field.remove(0, 1);
        if (field.startsWith('p')) {
            pid = field.mid(1);
            name.clear();
        } else if (field.startsWith('c')) {
            name = field.mid(1);
        } else if (field.startsWith('n') && inWorktree(QFile::decodeName(field.mid(1)), path)) {
            addProcess(found, QString::fromUtf8(name), pid);
        }
    }
#else
    Q_UNUSED(path);
#endif
    return found;
}

QString named(const QStringList& processes) {
    constexpr qsizetype shown = 3;
    QString text = processes.first(std::min(shown, processes.size())).join(QStringLiteral(", "));
    if (processes.size() > shown)
        text += QStringLiteral(" and %1 more").arg(processes.size() - shown);
    return text;
}

QString processBlocker(const QString& path) {
    auto found = processesIn(path);
    if (!found.named.isEmpty()) {
        // The helpers of a process that has just ended follow it within milliseconds.
        QThread::msleep(300);
        found = processesIn(path);
    }
    if (!found.checked)
        return QStringLiteral("The processes using this worktree could not be checked.");
    if (found.named.isEmpty())
        return {};
    return (found.named.size() == 1
                ? QStringLiteral("A process is using this worktree as its working directory: %1.")
                : QStringLiteral("Processes are using this worktree as their working directory: "
                                 "%1."))
        .arg(named(found.named));
}

QString markerLine(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 32768)
        return {};
    QByteArray line = file.readLine();
    if (line.endsWith('\n'))
        line.chop(1);
    if (line.endsWith('\r'))
        line.chop(1);
    return QFile::decodeName(line);
}

QString originRefusal(const QString& repository, const VerifiedMergedHead& merged) {
    if (!merged.matchesOrigin)
        return {};
    const auto origin = runGit(repository, {"remote", "get-url", "origin"}, 1000);
    if (!origin.error.isEmpty())
        return QStringLiteral("The repository origin could not be read: %1").arg(origin.error);
    if (origin.output.size() > 4096 ||
        !merged.matchesOrigin(QString::fromUtf8(origin.output).trimmed()))
        return QStringLiteral("The verified repository origin changed.");
    return {};
}

struct RegisteredCheckout {
    QByteArray head;
    QByteArray branch;
};

std::optional<RegisteredCheckout> registeredCheckout(const QByteArray& output,
                                                     const QString& worktree) {
    const auto entries = output.split('\0');
    // The first entry is the main checkout.
    for (qsizetype index = 1; index + 2 < entries.size(); ++index) {
        const auto& entry = entries.at(index);
        if (entry.startsWith("worktree ") &&
            QDir::cleanPath(QFile::decodeName(entry.mid(9))) == QDir::cleanPath(worktree))
            return RegisteredCheckout{entries.at(index + 1), entries.at(index + 2)};
    }
    return std::nullopt;
}

bool retainsMergedHead(const RegisteredCheckout& checkout, const VerifiedMergedHead& merged) {
    return checkout.head == "HEAD " + merged.commit.toUtf8() &&
           checkout.branch == "branch refs/heads/" + merged.branch.toUtf8();
}

// Git reads a snapshot in each child process. Re-read the files in this process
// so a change made after a child collected its output still vetoes removal.
class GitFileSnapshot {
  public:
    bool capture(const QString& path) {
        if (files_.contains(path))
            return true;
        const auto contents = fingerprint(path);
        if (!contents)
            return false;
        files_.insert(path, *contents);
        return true;
    }

    bool unchanged() const {
        for (auto it = files_.cbegin(); it != files_.cend(); ++it) {
            if (fingerprint(it.key()) != std::optional<QByteArray>(it.value()))
                return false;
        }
        return true;
    }

  private:
    static std::optional<QByteArray> fingerprint(const QString& path) {
        const QFileInfo info(path);
        if (!info.exists() && !info.isSymLink())
            return QByteArray{};
        QFile file(path);
        if (!info.isFile() || info.size() > 64 * 1024 * 1024 || !file.open(QIODevice::ReadOnly))
            return std::nullopt;
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!hash.addData(&file))
            return std::nullopt;
        return hash.result();
    }

    QHash<QString, QByteArray> files_;
};

bool captureConfigPath(const QByteArray& bytes, GitFileSnapshot& files) {
    const auto path = QFile::decodeName(bytes);
    return !bytes.contains('\0') && QFile::encodeName(path) == bytes &&
           QDir::isAbsolutePath(path) && files.capture(path);
}

bool captureLegacyStandardConfig(const QString& root, GitFileSnapshot& files) {
    // Older Git exposes the system file through scoped config reads. An explicit missing-file
    // error also names it. Require that lexical path so a changed symlink can veto removal.
    const auto system =
        runGit(root, {"config", "--system", "--no-includes", "--null", "--show-origin", "--list"},
               1000, true);
    QByteArray systemPath;
    if (system.error.isEmpty()) {
        const auto fields = system.output.split('\0');
        if (fields.size() < 3 || !fields.front().startsWith("file:"))
            return false;
        systemPath = fields.front().mid(5);
    } else {
        const QByteArray prefix = "fatal: unable to read config file '";
        const QByteArray suffix = "': No such file or directory";
        const auto diagnostic = system.stderrOutput.trimmed();
        if (system.exitCode != 128 || !diagnostic.startsWith(prefix) ||
            !diagnostic.endsWith(suffix))
            return false;
        systemPath =
            diagnostic.mid(prefix.size(), diagnostic.size() - prefix.size() - suffix.size());
        if (systemPath.contains('\n') || systemPath.contains('\r'))
            return false;
    }
    // runGit clears Git-specific overrides. Git then reads both the XDG and home configs.
    const auto home = qgetenv("HOME");
    const auto xdg = qgetenv("XDG_CONFIG_HOME");
    return !home.isEmpty() && captureConfigPath(systemPath, files) &&
           captureConfigPath(home + "/.gitconfig", files) &&
           captureConfigPath((xdg.isEmpty() ? home + "/.config" : xdg) + "/git/config", files);
}

QString captureOriginFiles(const QString& root, const QDir& common, GitFileSnapshot& files) {
    const auto unavailable = QStringLiteral("The repository origin files could not be read.");
    if (!files.capture(common.filePath("config")))
        return unavailable;
    const auto worktreeConfig = runGit(
        root, {"rev-parse", "--path-format=absolute", "--git-path", "config.worktree"}, 1000);
    if (!worktreeConfig.error.isEmpty())
        return QStringLiteral("The repository origin files could not be read: %1")
            .arg(worktreeConfig.error);
    if (!files.capture(QFile::decodeName(worktreeConfig.output.chopped(1))))
        return unavailable;
    // A standard config file can start empty or missing, just like an included file.
    for (const auto& name :
         {QStringLiteral("GIT_CONFIG_SYSTEM"), QStringLiteral("GIT_CONFIG_GLOBAL")}) {
        const auto paths = runGit(root, {"var", name}, 1000);
        if (paths.exitCode == 129) {
            if (!captureLegacyStandardConfig(root, files))
                return unavailable;
            break;
        }
        if (!paths.error.isEmpty())
            return QStringLiteral("The repository origin files could not be read: %1")
                .arg(paths.error);
        for (const auto& path : paths.output.split('\n')) {
            if (!path.isEmpty() && !captureConfigPath(path, files))
                return unavailable;
        }
    }
    const QStringList listConfig{"config", "--includes", "--null", "--show-origin", "--list"};
    const auto config = runGit(root, listConfig, 1000);
    if (!config.error.isEmpty())
        return QStringLiteral("The repository origin files could not be read: %1")
            .arg(config.error);
    const auto fields = config.output.split('\0');
    if (fields.size() % 2 != 1 || !fields.last().isEmpty())
        return unavailable;
    for (qsizetype index = 0; index + 1 < fields.size(); index += 2) {
        const auto& origin = fields.at(index);
        const auto& entry = fields.at(index + 1);
        // runGit supplies this one override. It cannot affect the origin.
        if (origin == "command line:" && entry == "core.fsmonitor\nfalse")
            continue;
        if (!origin.startsWith("file:"))
            return unavailable;
        const auto source = QDir(root).absoluteFilePath(QFile::decodeName(origin.mid(5)));
        if (!files.capture(source))
            return unavailable;
        const auto separator = entry.indexOf('\n');
        const auto key = entry.left(separator);
        // Conditional includes can become active through inputs outside this snapshot.
        if (key.startsWith("includeif."))
            return QStringLiteral("The repository origin depends on a conditional Git include.");
        if (key != "include.path")
            continue;
        if (separator < 0)
            return unavailable;
        auto path = QFile::decodeName(entry.mid(separator + 1));
        if (path.startsWith("~/"))
            path = QDir::home().absoluteFilePath(path.mid(2));
        if (path.isEmpty() || path.startsWith('~') || path.startsWith("%("))
            return QStringLiteral("The repository origin has an unresolved Git include path.");
        if (!files.capture(QFileInfo(source).dir().absoluteFilePath(path)))
            return unavailable;
    }
    // Ensure the include graph did not change while gathering the file fingerprints.
    const auto current = runGit(root, listConfig, 1000);
    if (!current.error.isEmpty())
        return QStringLiteral("The repository origin files could not be read: %1")
            .arg(current.error);
    if (current.output != config.output || !files.unchanged())
        return QStringLiteral("The verified repository origin changed during cleanup.");
    return {};
}

} // namespace

QString linkedWorktreeIdentity(const QString& worktree) {
    const QFileInfo checkout(worktree);
    const QFileInfo marker(QDir(worktree).filePath(QStringLiteral(".git")));
    if (!checkout.isAbsolute() || !checkout.isDir() || checkout.isSymLink() || !marker.isFile() ||
        marker.isSymLink())
        return {};
    const auto pointer = markerLine(marker.absoluteFilePath());
    if (!pointer.startsWith(QStringLiteral("gitdir: ")))
        return {};
    const QFileInfo registration(QDir(worktree).filePath(pointer.mid(8)));
    const QString directory = registration.canonicalFilePath();
    if (directory.isEmpty() || !registration.isDir() ||
        !QFileInfo(QDir(directory).filePath(QStringLiteral("commondir"))).isFile())
        return {};
    const auto backlink = markerLine(QDir(directory).filePath(QStringLiteral("gitdir")));
    if (backlink.isEmpty() || QFileInfo(QDir(directory).filePath(backlink)).canonicalFilePath() !=
                                  marker.canonicalFilePath())
        return {};
    const auto created = registration.birthTime();
    if (!created.isValid())
        return {};
    return directory + QLatin1Char('|') + QString::number(created.toMSecsSinceEpoch());
}

static QString worktreeRefusal(const QString& path, const IgnoredFiles ignored,
                               const VerifiedMergedHead& merged) {
    const bool keepIgnored = ignored == IgnoredFiles::Keep;
    // Listing ignored files can take long in a large build directory.
    const int timeoutMs = keepIgnored ? 15000 : 30000;
    QStringList statusArguments{QStringLiteral("status"),
                                QStringLiteral("--porcelain=v1"),
                                QStringLiteral("-z"),
                                QStringLiteral("--no-renames"),
                                QStringLiteral("--untracked-files=all"),
                                QStringLiteral("--ignore-submodules=none")};
    if (keepIgnored)
        statusArguments.append(QStringLiteral("--ignored=matching"));
    const auto status = runGit(path, statusArguments, timeoutMs);
    if (!status.error.isEmpty())
        return QStringLiteral("The worktree could not be read: %1").arg(status.error);
    const auto entries = status.output.split('\0');
    qsizetype changed = 0;
    for (const auto& entry : entries) {
        if (entry.startsWith("!! "))
            return QStringLiteral("The worktree contains ignored files.");
        if (!entry.isEmpty())
            ++changed;
    }
    if (changed > 0)
        return QStringLiteral("The worktree has uncommitted or untracked changes (%1). Commit or "
                              "discard them, then remove it again.")
            .arg(changed == 1 ? QStringLiteral("1 file") : QStringLiteral("%1 files").arg(changed));

    const auto index = runGit(
        path, {QStringLiteral("ls-files"), QStringLiteral("-v"), QStringLiteral("-z")}, timeoutMs);
    if (!index.error.isEmpty())
        return QStringLiteral("The worktree index could not be read: %1").arg(index.error);
    for (const auto& entry : index.output.split('\0')) {
        if (!entry.isEmpty() &&
            (entry.front() == 'S' || (entry.front() >= 'a' && entry.front() <= 'z')))
            return QStringLiteral("The worktree index excludes files from change detection.");
    }

    const auto unpushed =
        runGit(path,
               {QStringLiteral("rev-list"), QStringLiteral("--count"), QStringLiteral("HEAD"),
                QStringLiteral("--not"), QStringLiteral("--remotes"), QStringLiteral("--")},
               timeoutMs);
    bool validCount = false;
    const auto commits = unpushed.output.trimmed().toULongLong(&validCount);
    if (!unpushed.error.isEmpty() || !validCount)
        return QStringLiteral("Its commits could not be compared with the remote branches: %1")
            .arg(unpushed.error);
    if (commits != 0 && merged.commit.isEmpty())
        return QStringLiteral("The worktree has %1 on no remote branch. Push them, then remove it "
                              "again.")
            .arg(commits == 1 ? QStringLiteral("1 commit")
                              : QStringLiteral("%1 commits").arg(commits));
    return {};
}

QString linkedWorktreeProcesses(const QString& worktree) {
    const auto found = processesIn(QFileInfo(worktree).canonicalFilePath());
    return found.named.isEmpty() ? QString{} : named(found.named);
}

QString linkedWorktreeRefusal(const QString& path, const IgnoredFiles ignored) {
    const auto refusal = worktreeRefusal(path, ignored, {});
    return refusal.isEmpty() ? processBlocker(path) : refusal;
}

QString reconcileMissingLinkedWorktree(const QString& repository, const QString& worktree,
                                       const QString& expectedIdentity,
                                       const VerifiedMergedHead& merged) {
    const QFileInfo checkout(worktree);
    if (!checkout.isAbsolute() || checkout.exists() || checkout.isSymLink() ||
        expectedIdentity.isEmpty() || merged.branch.isEmpty() || merged.commit.isEmpty())
        return QStringLiteral("The previously selected checkout cannot be reconciled.");

    const auto list = runGit(repository, {"worktree", "list", "--porcelain", "-z"});
    if (!list.error.isEmpty())
        return QStringLiteral("The repository's worktrees could not be read: %1").arg(list.error);
    const auto registered = registeredCheckout(list.output, worktree);
    if (!registered)
        return originRefusal(repository, merged);
    const qsizetype split = expectedIdentity.lastIndexOf(QLatin1Char('|'));
    if (split <= 0 || !retainsMergedHead(*registered, merged))
        return QStringLiteral("The missing checkout's Git registration changed.");
    const QFileInfo registration(expectedIdentity.left(split));
    const auto common =
        runGit(repository, {"rev-parse", "--path-format=absolute", "--git-common-dir"}, 1000);
    if (!common.error.isEmpty())
        return QStringLiteral("The repository's Git common directory could not be read: %1")
            .arg(common.error);
    const QFileInfo checkoutBacklink(
        QDir(registration.filePath())
            .filePath(
                markerLine(QDir(registration.filePath()).filePath(QStringLiteral("gitdir")))));
    if (!registration.isDir() || registration.isSymLink() || !registration.birthTime().isValid() ||
        QString::number(registration.birthTime().toMSecsSinceEpoch()) !=
            expectedIdentity.mid(split + 1) ||
        registration.canonicalPath() !=
            QFileInfo(QDir(QFile::decodeName(common.output.trimmed())).filePath("worktrees"))
                .canonicalFilePath() ||
        QDir::cleanPath(checkoutBacklink.absoluteFilePath()) !=
            QDir::cleanPath(QDir(worktree).absoluteFilePath(".git")))
        return QStringLiteral("The missing checkout's Git registration changed.");

    if (const auto refusal = originRefusal(repository, merged); !refusal.isEmpty())
        return refusal;
    const QFileInfo latest(worktree);
    if (latest.exists() || latest.isSymLink())
        return QStringLiteral("The previously selected path is in use again.");
    const auto removed = runGit(repository, {"worktree", "remove", "--", worktree}, 120000);
    if (!removed.error.isEmpty())
        return QStringLiteral("git worktree remove failed: %1").arg(removed.error);
    return {};
}

QString removeLinkedWorktree(const QString& repository, const QString& worktree,
                             const QString& expectedIdentity, const IgnoredFiles ignored,
                             const VerifiedMergedHead& merged, const LocalChanges changes) {
    const bool discard = changes == LocalChanges::Discard;
    // A verified merged head is a cleanup's check; discarding work never comes with one.
    if (discard && !merged.commit.isEmpty())
        return QStringLiteral("A merged-head cleanup never discards local changes.");
    const QFileInfo candidate(worktree);
    const QString path = candidate.canonicalFilePath();
    const QFileInfo source(repository);
    const QString root = source.canonicalFilePath();
    if (!candidate.isAbsolute() || !candidate.isDir() || candidate.isSymLink() ||
        !source.isAbsolute() || !source.isDir() || root.isEmpty() || path.isEmpty())
        return QStringLiteral("Only an existing linked worktree can be removed.");
    const QFileInfo gitFile(QDir(path).filePath(QStringLiteral(".git")));
    if (path == root || gitFile.isDir())
        return QStringLiteral("%1 is a repository's main checkout, which is never removed.")
            .arg(path);
    if (!gitFile.isFile() || gitFile.isSymLink())
        return QStringLiteral("Only an existing linked worktree can be removed.");

    const auto list = runGit(root, {QStringLiteral("worktree"), QStringLiteral("list"),
                                    QStringLiteral("--porcelain"), QStringLiteral("-z")});
    if (!list.error.isEmpty())
        return QStringLiteral("The repository's worktrees could not be read: %1").arg(list.error);
    const auto entries = list.output.split('\0');
    // Git emits the main checkout first, including when its .git is a file.
    bool main = true;
    QString registeredPath;
    for (const auto& entry : entries) {
        if (!entry.startsWith("worktree "))
            continue;
        const auto entryPath = QFile::decodeName(entry.mid(9));
        if (QFileInfo(entryPath).canonicalFilePath() == path) {
            if (main)
                return QStringLiteral("%1 is a repository's main checkout, which is never removed.")
                    .arg(path);
            registeredPath = entryPath;
            break;
        }
        main = false;
    }
    if (registeredPath.isEmpty())
        return QStringLiteral("The path is not a linked worktree of this repository.");

    const auto worktreeCommon =
        runGit(path, {QStringLiteral("rev-parse"), QStringLiteral("--path-format=absolute"),
                      QStringLiteral("--git-common-dir")});
    const auto sourceCommon =
        runGit(root, {QStringLiteral("rev-parse"), QStringLiteral("--path-format=absolute"),
                      QStringLiteral("--git-common-dir")});
    if (!worktreeCommon.error.isEmpty() || !sourceCommon.error.isEmpty())
        return QStringLiteral("The worktree repository could not be read: %1")
            .arg(worktreeCommon.error.isEmpty() ? sourceCommon.error : worktreeCommon.error);
    if (worktreeCommon.output != sourceCommon.output)
        return QStringLiteral("The path no longer belongs to the selected repository.");

    if (!discard)
        if (const auto refusal = worktreeRefusal(path, ignored, merged); !refusal.isEmpty())
            return refusal;
    GitFileSnapshot headFiles;
    GitFileSnapshot originFiles;
    if (!merged.commit.isEmpty()) {
        const QString ref = QStringLiteral("refs/heads/") + merged.branch;
        const auto branch = runGit(path, {"symbolic-ref", "HEAD"});
        if (!branch.error.isEmpty())
            return QStringLiteral("The worktree branch could not be read: %1").arg(branch.error);
        if (expectedIdentity.isEmpty() || branch.output.trimmed() != ref.toUtf8())
            return QStringLiteral(
                "The worktree no longer retains the verified merged source head.");
        const QDir common(QFile::decodeName(sourceCommon.output.trimmed()));
        const QDir registration(expectedIdentity.section(QLatin1Char('|'), 0, -2));
        if (linkedWorktreeIdentity(worktree) != expectedIdentity)
            return QStringLiteral("The worktree changed since it was selected.");
        if (!headFiles.capture(registration.filePath("HEAD")) ||
            !headFiles.capture(registration.filePath("reftable/tables.list")) ||
            !headFiles.capture(common.filePath(ref)) ||
            !headFiles.capture(common.filePath("packed-refs")) ||
            !headFiles.capture(common.filePath("reftable/tables.list")))
            return QStringLiteral("The worktree head files could not be read.");
        if (merged.matchesOrigin) {
            if (const auto refusal = captureOriginFiles(root, common, originFiles);
                !refusal.isEmpty())
                return refusal;
        }
    }
    if (const auto refusal = originRefusal(root, merged); !refusal.isEmpty())
        return refusal;
    if (!merged.commit.isEmpty()) {
        // Read the registered branch and actual HEAD together after the origin probe.
        const auto current = runGit(root, {"worktree", "list", "--porcelain", "-z"}, 1000);
        if (!current.error.isEmpty())
            return QStringLiteral("The worktree head could not be read: %1").arg(current.error);
        const auto checkout = registeredCheckout(current.output, registeredPath);
        if (!checkout || !retainsMergedHead(*checkout, merged))
            return QStringLiteral(
                "The worktree no longer retains the verified merged source head.");
    }
    if (!expectedIdentity.isEmpty() && linkedWorktreeIdentity(worktree) != expectedIdentity)
        return QStringLiteral("The worktree changed since it was selected.");
    if (const auto blocker = processBlocker(path); !blocker.isEmpty())
        return blocker;
    if (!originFiles.unchanged())
        return QStringLiteral("The verified repository origin changed during cleanup.");
    if (!headFiles.unchanged())
        return QStringLiteral("The worktree no longer retains the verified merged source head.");
    QStringList remove{QStringLiteral("worktree"), QStringLiteral("remove")};
    if (discard)
        remove << QStringLiteral("--force");
    remove << QStringLiteral("--") << registeredPath;
    const auto removed = runGit(root, remove, 120000);
    if (!removed.error.isEmpty())
        return QStringLiteral("git worktree remove failed: %1").arg(removed.error);
    const auto pruned = runGit(root, {QStringLiteral("worktree"), QStringLiteral("prune")}, 30000);
    // The directory is gone even if Git could not prune other stale registrations.
    if (!pruned.error.isEmpty())
        qWarning().noquote() << QStringLiteral(
                                    "The worktree was removed, but git worktree prune failed:")
                             << pruned.error;
    return {};
}

} // namespace faifocode::git
