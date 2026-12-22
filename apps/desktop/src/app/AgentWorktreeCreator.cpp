#include "app/AgentWorktreeCreator.h"

#include "LinkedWorktreeRemoval.h"

#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QPointer>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QtConcurrentRun>

#include <utility>

namespace faifocode {
namespace {
constexpr qsizetype maximumOutputBytes = 64 * 1024;
constexpr int creationTimeoutMs = 30'000;
constexpr int baseTimeoutMs = 5'000;

// The output of one quick git call; empty when it failed. Blocking: off the GUI thread only.
QString gitLine(const QString& program, const QProcessEnvironment& environment,
                const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(directory);
    process.start(program, arguments);
    if (!process.waitForFinished(baseTimeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        return {};
    }
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0
               ? QString::fromUtf8(process.readAllStandardOutput()).trimmed()
               : QString();
}
} // namespace

AgentWorktreeCreator::AgentWorktreeCreator(QObject* parent) : QObject(parent) {
    setObjectName(QStringLiteral("agentWorktreeCreator"));
    process_.setProcessChannelMode(QProcess::MergedChannels);
    timeout_.setSingleShot(true);

    connect(&process_, &QProcess::readyReadStandardOutput, this,
            &AgentWorktreeCreator::appendOutput);
    connect(&process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](const int exitCode, const QProcess::ExitStatus exitStatus) {
                appendOutput();
                finish(exitStatus == QProcess::NormalExit && exitCode == 0);
            });
    connect(&process_, &QProcess::errorOccurred, this, [this](const QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finish(false, QStringLiteral("Could not start Git."));
        }
    });
    connect(&timeout_, &QTimer::timeout, this, [this] {
        if (!active_) {
            return;
        }
        timedOut_ = true;
        process_.kill();
    });
}

QString AgentWorktreeCreator::directoryNameForBranch(const QString& branchName) {
    QString name = branchName.trimmed();
    name.replace(QLatin1Char('/'), QLatin1Char('-'));
    name.replace(QLatin1Char('\\'), QLatin1Char('-'));
    return name;
}

QString AgentWorktreeCreator::worktreePath(const QString& primaryWorktreePath,
                                           const QString& branchName) {
    const QFileInfo primary(QDir::cleanPath(primaryWorktreePath));
    const QString directoryName =
        primary.fileName() + QLatin1Char('-') + directoryNameForBranch(branchName);
    return QDir::cleanPath(primary.dir().filePath(directoryName));
}

bool AgentWorktreeCreator::isRunning() const noexcept { return active_; }

void AgentWorktreeCreator::setMachine(MachineCreate create) { machineCreate_ = std::move(create); }

void AgentWorktreeCreator::create(const QString& repositoryPath, const QString& primaryWorktreePath,
                                  const QString& branchName, const QString& baseBranch) {
    if (active_) {
        emit failed(QStringLiteral("A worktree is already being created."));
        return;
    }

    branchName_ = branchName.trimmed();
    const QString base = baseBranch.trimmed();
    if (base.isEmpty() || base.startsWith('-')) {
        emit failed(QStringLiteral("Select a valid base branch."));
        return;
    }
    if (branchName_.isEmpty()) {
        emit failed(QStringLiteral("Enter a branch name."));
        return;
    }
    if (machineCreate_) {
        active_ = true;
        machineCreate_(repositoryPath, branchName_, base,
                       [creator = QPointer<AgentWorktreeCreator>(this)](const QString& path,
                                                                        const QString& error) {
                           if (!creator)
                               return;
                           creator->active_ = false;
                           if (path.isEmpty())
                               emit creator->failed(error);
                           else
                               emit creator->created(path, creator->branchName_);
                       });
        return;
    }

    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty()) {
        emit failed(QStringLiteral("Git was not found on PATH."));
        return;
    }

    const QFileInfo primary(primaryWorktreePath);
    const QFileInfo repository(repositoryPath);
    if (!primary.isAbsolute() || !primary.isDir() || !repository.isAbsolute() ||
        !repository.isDir()) {
        emit failed(QStringLiteral("The repository or primary worktree is unavailable."));
        return;
    }
    targetPath_ = worktreePath(primary.canonicalFilePath(), branchName_);
    const QFileInfo target(targetPath_);
    if (target.absolutePath() != primary.canonicalPath() ||
        branchName_.contains(QLatin1Char('\\')) || branchName_.contains(QChar(u'\0'))) {
        emit failed(QStringLiteral("Enter a valid branch name."));
        return;
    }
    if (target.exists() || target.isSymLink()) {
        emit failed(QStringLiteral("The inferred worktree path already exists:\n%1")
                        .arg(QDir::toNativeSeparators(targetPath_)));
        return;
    }

    repositoryPath_ = repositoryPath;
    baseBranch_ = base;
    output_.clear();
    pruning_ = false;
    timedOut_ = false;
    active_ = true;

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (const auto& key : environment.keys())
        if (key.startsWith(QStringLiteral("GIT_"), Qt::CaseInsensitive))
            environment.remove(key);
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    environment.insert(QStringLiteral("GIT_PAGER"), QStringLiteral("cat"));
    process_.setProcessEnvironment(environment);
    process_.setWorkingDirectory(repositoryPath);
    process_.setProgram(git);
    process_.setArguments({QStringLiteral("-c"), QStringLiteral("color.ui=false"),
                           QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-b"),
                           branchName_, QStringLiteral("--"), targetPath_, base});
    process_.start();
    timeout_.start(creationTimeoutMs);
}

void AgentWorktreeCreator::appendOutput() {
    const QByteArray chunk = process_.readAllStandardOutput();
    const qsizetype remaining = maximumOutputBytes - output_.size();
    if (remaining > 0) {
        output_.append(chunk.first(qMin(remaining, chunk.size())));
    }
}

void AgentWorktreeCreator::finish(const bool succeeded, const QString& fallbackError) {
    if (!active_) {
        return;
    }

    timeout_.stop();
    if (succeeded && !pruning_) {
        recordBase();
        return;
    }
    active_ = false;
    if (succeeded) {
        emit pruned();
        return;
    }

    QString error = QString::fromLocal8Bit(output_).trimmed();
    if (timedOut_) {
        error = QStringLiteral("Git timed out while updating the worktree.");
    } else if (error.isEmpty()) {
        error = fallbackError.isEmpty() ? QStringLiteral("Git could not update the worktree.")
                                        : fallbackError;
    }
    emit failed(error);
}

void AgentWorktreeCreator::recordBase() {
    auto* watcher = new QFutureWatcher<void>(this);
    connect(watcher, &QFutureWatcher<void>::finished, this, [this, watcher] {
        watcher->deleteLater();
        active_ = false;
        emit created(targetPath_, branchName_);
    });
    watcher->setFuture(
        QtConcurrent::run([git = process_.program(), environment = process_.processEnvironment(),
                           repository = repositoryPath_, base = baseBranch_, branch = branchName_] {
            // HEAD names the branch checked out where the worktree was asked for; a commit or a
            // tag names no branch and is not recorded.
            const QString ref = gitLine(
                git, environment, repository,
                {QStringLiteral("rev-parse"), QStringLiteral("--symbolic-full-name"), base});
            if (ref.startsWith(QStringLiteral("refs/heads/")) ||
                ref.startsWith(QStringLiteral("refs/remotes/")))
                gitLine(git, environment, repository,
                        {QStringLiteral("config"), QStringLiteral("--local"),
                         QStringLiteral("branch.%1.faifocode-base").arg(branch), ref});
        }));
}

void AgentWorktreeCreator::remove(const QString& repositoryPath, const QString& worktreePath,
                                  const QString& expectedIdentity) {
    if (machineCreate_) {
        emit failed(QStringLiteral("Worktrees on this machine are not removed from here."));
        return;
    }
    if (active_) {
        emit failed(QStringLiteral("A worktree operation is already running."));
        return;
    }
    active_ = true;
    auto* watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, worktreePath] {
        const QString error = watcher->result();
        watcher->deleteLater();
        active_ = false;
        if (error.isEmpty())
            emit removed(worktreePath);
        else
            emit failed(error);
    });
    watcher->setFuture(QtConcurrent::run([repositoryPath, worktreePath, expectedIdentity] {
        return git::removeLinkedWorktree(repositoryPath, worktreePath, expectedIdentity);
    }));
}

void AgentWorktreeCreator::prune(const QString& repositoryPath) {
    if (machineCreate_) {
        emit failed(QStringLiteral("Worktrees on this machine are not removed from here."));
        return;
    }
    if (active_) {
        emit failed(QStringLiteral("A worktree operation is already running."));
        return;
    }
    if (!QFileInfo(repositoryPath).isDir()) {
        emit failed(QStringLiteral("The repository folder is unavailable."));
        return;
    }
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty()) {
        emit failed(QStringLiteral("Git was not found on PATH."));
        return;
    }

    output_.clear();
    targetPath_.clear();
    timedOut_ = false;
    pruning_ = true;
    active_ = true;
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto& key : environment.keys())
        if (key.startsWith(QStringLiteral("GIT_"), Qt::CaseInsensitive))
            environment.remove(key);
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    environment.insert(QStringLiteral("GIT_PAGER"), QStringLiteral("cat"));
    process_.setProcessEnvironment(environment);
    process_.setWorkingDirectory(repositoryPath);
    process_.setProgram(git);
    process_.setArguments({QStringLiteral("-c"), QStringLiteral("color.ui=false"),
                           QStringLiteral("worktree"), QStringLiteral("prune"),
                           QStringLiteral("--verbose")});
    process_.start();
    timeout_.start(creationTimeoutMs);
}

} // namespace faifocode
