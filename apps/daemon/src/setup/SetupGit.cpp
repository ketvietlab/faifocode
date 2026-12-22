#include "setup/SetupGit.h"

#include "ToolLocations.h"
#include "setup/SetupConfig.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>

namespace faifocode::daemon::setup {
namespace {
constexpr int gitTimeoutMs = 5000;

QString line(const std::optional<QByteArray>& output) {
    return output ? QString::fromUtf8(*output).trimmed() : QString();
}

QString labelOf(const QString& ref) {
    for (const auto prefix : {QStringLiteral("refs/heads/"), QStringLiteral("refs/remotes/")})
        if (ref.startsWith(prefix))
            return ref.mid(prefix.size());
    return ref;
}

struct GitAnswer {
    int exitCode{-1};
    QByteArray output;
};

std::optional<GitAnswer> answerOf(const QString& directory, const QStringList& arguments,
                                  const QByteArray& input, const qsizetype maximumBytes) {
    const QString executable = tool_locations::findTool(QStringLiteral("git"));
    if (executable.isEmpty() || directory.isEmpty())
        return std::nullopt;
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const QString& key : environment.keys())
        if (key.startsWith(QStringLiteral("GIT_")))
            environment.remove(key);
    environment.insert(QStringLiteral("GIT_OPTIONAL_LOCKS"), QStringLiteral("0"));
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    environment.insert(QStringLiteral("GIT_NO_LAZY_FETCH"), QStringLiteral("1"));
    QProcess process;
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(directory);
    process.start(executable,
                  QStringList{QStringLiteral("-c"), QStringLiteral("core.fsmonitor=false")} +
                      arguments);
    if (!input.isEmpty())
        process.write(input);
    process.closeWriteChannel();
    if (!process.waitForFinished(gitTimeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        return std::nullopt;
    }
    if (process.exitStatus() != QProcess::NormalExit)
        return std::nullopt;
    GitAnswer answer{process.exitCode(), process.readAllStandardOutput()};
    if (answer.output.size() > maximumBytes)
        return std::nullopt;
    return answer;
}
} // namespace

std::optional<QByteArray> runSetupGit(const QString& directory, const QStringList& arguments,
                                      const qsizetype maximumBytes) {
    const auto answer = answerOf(directory, arguments, {}, maximumBytes);
    return answer && answer->exitCode == 0 ? std::optional(answer->output) : std::nullopt;
}

std::optional<WorktreeFacts> readWorktree(const QString& path) {
    WorktreeFacts facts;
    facts.root = path.isEmpty() ? QString() : QFileInfo(path).canonicalFilePath();
    if (facts.root.isEmpty() || !QFileInfo(facts.root).isDir())
        return std::nullopt;
    const auto output = runSetupGit(
        facts.root, {QStringLiteral("rev-parse"), QStringLiteral("--path-format=absolute"),
                     QStringLiteral("--show-toplevel"), QStringLiteral("--git-dir"),
                     QStringLiteral("--git-common-dir")});
    const QStringList lines = output ? QString::fromUtf8(*output).split(u'\n') : QStringList();
    if (lines.size() < 3 || QFileInfo(lines.at(0)).canonicalFilePath() != facts.root)
        return std::nullopt;
    const QFileInfo directory(lines.at(1));
    facts.gitDirectory = directory.canonicalFilePath();
    facts.repository = QFileInfo(lines.at(2)).canonicalFilePath();
    if (facts.gitDirectory.isEmpty() || facts.repository.isEmpty())
        return std::nullopt;
    const QDateTime born = directory.birthTime();
    facts.identity =
        facts.gitDirectory + u'|' +
        (born.isValid() ? QString::number(born.toMSecsSinceEpoch()) : QStringLiteral("0"));
    facts.branch =
        line(runSetupGit(facts.root, {QStringLiteral("symbolic-ref"), QStringLiteral("--quiet"),
                                      QStringLiteral("--short"), QStringLiteral("HEAD")}));
    return facts;
}

std::optional<BaseRef> resolveBaseRef(const WorktreeFacts& worktree, const QString& ref,
                                      const QString& reason) {
    if (!ref.startsWith(QStringLiteral("refs/heads/")) &&
        !ref.startsWith(QStringLiteral("refs/remotes/")))
        return std::nullopt;
    const QString commit =
        line(runSetupGit(worktree.root, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                         QStringLiteral("--quiet"),
                                         QStringLiteral("--end-of-options"), ref + "^{commit}"}));
    if (commit.isEmpty())
        return std::nullopt;
    return BaseRef{ref, labelOf(ref), reason, commit};
}

QList<BaseRef> baseRefs(const WorktreeFacts& worktree) {
    QList<BaseRef> found;
    const auto add = [&](const QString& ref, const QString& reason) {
        for (const BaseRef& existing : std::as_const(found))
            if (existing.ref == ref)
                return;
        if (const auto base = resolveBaseRef(worktree, ref, reason))
            found.append(*base);
    };
    if (!worktree.branch.isEmpty()) {
        // What the worktree was created from, recorded by whoever made it: the
        // worktree dialog, a team for its tasks, or the daemon for a phone.
        const QString recorded = line(runSetupGit(
            worktree.root,
            {QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("--get"),
             QStringLiteral("branch.%1.faifocode-base").arg(worktree.branch)}));
        if (!recorded.isEmpty() && !recorded.startsWith(u'-'))
            add(recorded.startsWith(QStringLiteral("refs/"))
                    ? recorded
                    : line(runSetupGit(worktree.root,
                                       {QStringLiteral("rev-parse"),
                                        QStringLiteral("--symbolic-full-name"), recorded})),
                QStringLiteral("recorded"));
    }
    add(line(runSetupGit(worktree.root, {QStringLiteral("symbolic-ref"), QStringLiteral("--quiet"),
                                         QStringLiteral("refs/remotes/origin/HEAD")})),
        QStringLiteral("remote_default"));
    add(line(runSetupGit(worktree.root, {QStringLiteral("--git-dir=") + worktree.repository,
                                         QStringLiteral("symbolic-ref"), QStringLiteral("--quiet"),
                                         QStringLiteral("HEAD")})),
        QStringLiteral("main_checkout"));
    return found;
}

ConfigFile readConfigFile(const WorktreeFacts& worktree, const BaseRef& base) {
    ConfigFile file;
    const auto refuse = [&](const QString& error) {
        file.state = ConfigFile::State::Refused;
        file.error = error;
        return file;
    };
    const auto listed =
        runSetupGit(worktree.root,
                    {QStringLiteral("ls-tree"), QStringLiteral("-z"), QStringLiteral("--full-tree"),
                     base.commit, QStringLiteral("--"), QString::fromLatin1(configPath)});
    if (!listed)
        return refuse(QStringLiteral("Git could not read %1.").arg(base.label));
    if (listed->isEmpty())
        return file;
    // <mode> SP <type> SP <object> TAB <path>
    const QList<QByteArray> fields = listed->left(listed->indexOf('\t')).split(' ');
    if (fields.size() != 3 || fields.at(1) != "blob" || !fields.at(0).startsWith("100"))
        return refuse(QStringLiteral("It is not a regular file."));
    file.blob = QString::fromLatin1(fields.at(2));
    bool number = false;
    const qint64 size = line(runSetupGit(worktree.root, {QStringLiteral("cat-file"),
                                                         QStringLiteral("-s"), file.blob}))
                            .toLongLong(&number);
    if (!number)
        return refuse(QStringLiteral("Git could not read the file."));
    if (size > maximumConfigBytes)
        return refuse(QStringLiteral("The file is larger than 64 KiB."));
    const auto bytes =
        runSetupGit(worktree.root, {QStringLiteral("cat-file"), QStringLiteral("blob"), file.blob});
    if (!bytes)
        return refuse(QStringLiteral("Git could not read the file."));
    file.state = ConfigFile::State::Found;
    file.bytes = *bytes;
    return file;
}

std::optional<QStringList> ignoredPaths(const WorktreeFacts& worktree, const QStringList& paths) {
    if (paths.isEmpty())
        return QStringList();
    QByteArray input;
    for (const QString& path : paths)
        input += path.toUtf8() + '\0';
    const auto answer =
        answerOf(worktree.root,
                 {QStringLiteral("check-ignore"), QStringLiteral("-z"), QStringLiteral("--stdin")},
                 input, 256 * 1024);
    // 1 when no path is ignored.
    if (!answer || answer->exitCode < 0 || answer->exitCode > 1)
        return std::nullopt;
    QStringList ignored;
    for (const QByteArray& path : answer->output.split('\0'))
        if (!path.isEmpty())
            ignored.append(QString::fromUtf8(path));
    return ignored;
}

std::optional<bool> hasOwnFiles(const WorktreeFacts& worktree, const QString& path) {
    const auto answer =
        answerOf(worktree.root,
                 {QStringLiteral("--literal-pathspecs"), QStringLiteral("ls-files"),
                  QStringLiteral("-z"), QStringLiteral("--cached"), QStringLiteral("--others"),
                  QStringLiteral("--exclude-standard"), QStringLiteral("--"), path},
                 {}, 16 * 1024 * 1024);
    if (!answer || answer->exitCode != 0)
        return std::nullopt;
    return !answer->output.isEmpty();
}

WorktreeContent worktreeContent(const WorktreeFacts& worktree, const QStringList& outputs) {
    constexpr qsizetype maximumListing = 64 * 1024 * 1024;
    constexpr int maximumChanged = 4096;
    constexpr qint64 maximumBytes = 256 * 1024 * 1024;
    const auto index =
        runSetupGit(worktree.root,
                    {QStringLiteral("ls-files"), QStringLiteral("--stage"), QStringLiteral("-z")},
                    maximumListing);
    const auto status =
        runSetupGit(worktree.root,
                    {QStringLiteral("status"), QStringLiteral("--porcelain=v1"),
                     QStringLiteral("-z"), QStringLiteral("--untracked-files=all"),
                     QStringLiteral("--no-renames"), QStringLiteral("--ignore-submodules=none")},
                    maximumListing);
    const QString head =
        line(runSetupGit(worktree.root, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                         QStringLiteral("--quiet"), QStringLiteral("HEAD")}));
    if (!index || !status)
        return {{}, {}, QStringLiteral("Git could not list this worktree's files.")};
    QList<QByteArray> made;
    for (const QString& output : outputs)
        made.append(output.toUtf8());
    const auto isMade = [&](const QByteArray& path) {
        return std::any_of(made.cbegin(), made.cend(), [&](const QByteArray& output) {
            return path == output || path.startsWith(output + '/');
        });
    };
    QCryptographicHash all(QCryptographicHash::Sha256);
    QCryptographicHash inputs(QCryptographicHash::Sha256);
    all.addData(*index);
    inputs.addData(head.toUtf8());
    // <mode> SP <object> SP <stage> TAB <path>
    for (const QByteArray& entry : index->split('\0'))
        if (!isMade(entry.sliced(entry.indexOf('\t') + 1)))
            inputs.addData(entry + '\0');
    int changed = 0;
    qint64 bytes = 0;
    const QDir root(worktree.root);
    for (const QByteArray& entry : status->split('\0')) {
        // "XY path": Y says how the file differs from the index, ?? that Git does not track it.
        if (entry.size() < 4 || (entry.at(1) == ' ' && !entry.startsWith("??")))
            continue;
        const QByteArray name = entry.sliced(3);
        if (++changed > maximumChanged)
            return {{},
                    {},
                    QStringLiteral("More than %1 files of this worktree are not committed. Commit "
                                   "them, or let Git ignore what a build makes.")
                        .arg(maximumChanged)};
        const QFileInfo file(root.filePath(QString::fromUtf8(name)));
        QByteArray found;
        if (file.isSymLink()) {
            found = "link " + file.symLinkTarget().toUtf8();
        } else if (file.isFile()) {
            bytes += file.size();
            QFile content(file.filePath());
            QCryptographicHash hash(QCryptographicHash::Sha256);
            if (bytes > maximumBytes)
                return {{},
                        {},
                        QStringLiteral("The files of this worktree that are not committed are "
                                       "too large to check before every run.")};
            if (!content.open(QIODevice::ReadOnly) || !hash.addData(&content))
                return {{}, {}, QStringLiteral("%1 could not be read.").arg(file.filePath())};
            found = "file " + hash.result();
        } else if (!file.exists()) {
            found = "absent";
        } else {
            return {{},
                    {},
                    QStringLiteral("%1 has changes that Git does not list file by file, such as a "
                                   "submodule or another repository. Commit them, or remove it.")
                        .arg(QString::fromUtf8(name))};
        }
        const QByteArray fact = QByteArray::number(name.size()) + ' ' + name + '\0' +
                                QByteArray::number(found.size()) + ' ' + found;
        all.addData(fact);
        if (!isMade(name))
            inputs.addData(fact);
    }
    return {QString::fromLatin1(all.result().toHex()),
            QString::fromLatin1(inputs.result().toHex()),
            {}};
}

} // namespace faifocode::daemon::setup
