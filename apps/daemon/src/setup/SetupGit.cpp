#include "setup/SetupGit.h"

#include "ProcessEnvironment.h"
#include "ToolLocations.h"
#include "setup/SetupConfig.h"

#include <QDateTime>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>

namespace faifocode::daemon::setup {
namespace {
// These calls never run on the event loop, so a large worktree or a busy disk may take its time.
// A status that is cut short counts as a changed worktree, and the user is asked needlessly.
constexpr int gitTimeoutMs = 20000;

QString line(const std::optional<QByteArray>& output) {
    return output ? QString::fromUtf8(*output).trimmed() : QString();
}

QString labelOf(const QString& ref) {
    for (const auto prefix : {QStringLiteral("refs/heads/"), QStringLiteral("refs/remotes/")})
        if (ref.startsWith(prefix))
            return ref.mid(prefix.size());
    return ref;
}

} // namespace

std::optional<QByteArray> runSetupGit(const QString& directory, const QStringList& arguments,
                                      const qsizetype maximumBytes,
                                      const git_inspection::Filters filters) {
    const QString executable = tool_locations::findTool(QStringLiteral("git"));
    if (executable.isEmpty() || directory.isEmpty())
        return std::nullopt;
    auto environment = tool_locations::processEnvironment();
    for (const QString& key : environment.keys())
        if (key.startsWith(QStringLiteral("GIT_")))
            environment.remove(key);
    environment.insert(QStringLiteral("GIT_OPTIONAL_LOCKS"), QStringLiteral("0"));
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    environment.insert(QStringLiteral("GIT_NO_LAZY_FETCH"), QStringLiteral("1"));
    const auto command =
        git_inspection::prepare(executable, directory, environment, arguments, filters);
    if (!command)
        return std::nullopt;
    QProcess process;
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(directory);
    process.start(executable, *command);
    process.closeWriteChannel();
    if (!process.waitForFinished(gitTimeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        return std::nullopt;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return std::nullopt;
    const QByteArray output = process.readAllStandardOutput();
    return output.size() <= maximumBytes ? std::optional(output) : std::nullopt;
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
    facts.identity = worktreeIdentity(facts.gitDirectory);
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

bool holds(const WorktreeFacts& worktree, const QString& path) {
    const QString place = QFileInfo(path).canonicalFilePath();
    return place == worktree.root ||
           (place.startsWith(worktree.root + u'/') &&
            !(place + u'/').startsWith(worktree.root + QStringLiteral("/.git/")));
}

QString worktreeIdentity(const QString& gitDirectory) {
    const QDateTime born = QFileInfo(gitDirectory).birthTime();
    return gitDirectory + u'|' +
           (born.isValid() ? QString::number(born.toMSecsSinceEpoch()) : QStringLiteral("0"));
}

bool untouchedSince(const QString& worktree, const QString& commit) {
    if (commit.isEmpty() ||
        line(runSetupGit(worktree, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                    QStringLiteral("--quiet"), QStringLiteral("HEAD")})) != commit)
        return false;
    // One changed file is enough to know, so a long answer is not read: it fails as too large.
    const auto status = runSetupGit(worktree,
                                    {QStringLiteral("status"), QStringLiteral("--porcelain"),
                                     QStringLiteral("--untracked-files=normal"),
                                     QStringLiteral("--ignore-submodules=none")},
                                    256 * 1024, git_inspection::Filters::KeptForCleanCheck);
    return status && status->isEmpty();
}

} // namespace faifocode::daemon::setup
