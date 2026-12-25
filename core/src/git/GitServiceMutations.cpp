#include "git/GitCommand.h"
#include "git/GitService.h"
#include <QDir>
#include <QFile>
#include <algorithm>
#include <utility>
namespace faifocode {
namespace {
// Tries after 1, 2 and 4 seconds, and none once a minute has passed since the change: a machine
// may take half a minute to answer that it cannot.
constexpr int maximumChangeStatusRetries = 3;
constexpr int firstChangeStatusRetryMs = 1000;
} // namespace

void GitService::refreshAfterChange() {
    ++changeGeneration_;
    changeStatusPending_ = true;
    changeStatusRetries_ = 0;
    changeStatusRetryTimer_->stop();
    changeStatusBudgetTimer_->start(changeStatusBudgetMs_);
    refresh();
}
void GitService::changeStatusFailed(const quint64 change) {
    if (!changeStatusPending_ || change != changeGeneration_)
        return;
    // A refresh for another reason, such as a change notice, can fail before the next try is due.
    // It does not use that try up.
    if (changeStatusRetryTimer_->isActive())
        return;
    const int delay = firstChangeStatusRetryMs << changeStatusRetries_;
    // remainingTime() is -1 once the time is up.
    if (changeStatusRetries_ >= maximumChangeStatusRetries ||
        changeStatusBudgetTimer_->remainingTime() <= delay) {
        giveUpOnChangeStatus();
        return;
    }
    ++changeStatusRetries_;
    changeStatusRetryTimer_->start(delay);
}
void GitService::giveUpOnChangeStatus() {
    // A status that never answers, or is always overtaken by the next one, ends here too.
    changeStatusRetryTimer_->stop();
    changeStatusBudgetTimer_->stop();
    if (!statusOutdated_) {
        statusOutdated_ = true;
        emit statusOutdatedChanged(true);
    }
}
void GitService::changeStatusSettled(const quint64 change) {
    if (change != changeGeneration_)
        return;
    changeStatusPending_ = false;
    changeStatusRetryTimer_->stop();
    changeStatusBudgetTimer_->stop();
    if (statusOutdated_) {
        statusOutdated_ = false;
        emit statusOutdatedChanged(false);
    }
}
void GitService::stageFile(const QString& path) { mutateFile(path, true); }
void GitService::unstageFile(const QString& path) { mutateFile(path, false); }
void GitService::mutateFile(const QString& path, bool stage) {
    const QString absolutePath = resolveEntryPath(path);
    const QString relative = QDir(repositoryRoot_).relativeFilePath(absolutePath);
    const auto found = std::find_if(
        snapshot_.files.cbegin(), snapshot_.files.cend(), [&](const GitFileStatus& file) {
            return file.path == relative &&
                   (stage ? file.hasUnstagedChange() : file.hasStagedChange());
        });
    const QString operation = stage ? QStringLiteral("stage") : QStringLiteral("unstage");
    if (repositoryRoot_.isEmpty() || absolutePath.isEmpty() || QDir::isAbsolutePath(relative) ||
        relative == ".." || relative.startsWith("../") || found == snapshot_.files.cend()) {
        emit mutationFinished(operation, false,
                              tr("Refresh Source Control before changing this file."));
        return;
    }
    const bool unborn = snapshot_.head.isEmpty() || snapshot_.head == QStringLiteral("(initial)");
    QStringList args = stage    ? QStringList{"add"}
                       : unborn ? QStringList{"rm", "--cached", "--ignore-unmatch"}
                                : QStringList{"restore", "--staged"};
    args << "--" << QStringLiteral(":(literal)%1").arg(relative);
    const QChar renameSide = stage ? found->worktreeCode : found->indexCode;
    if (renameSide == QLatin1Char('R') && !found->originalPath.isEmpty())
        args << QStringLiteral(":(literal)%1").arg(found->originalPath);
    runMutation(operation, args);
}
void GitService::setDiscarder(Discarder discarder) { discarder_ = std::move(discarder); }

void GitService::discardFile(const QString& path, const QString& revision) {
    const QString operation = QStringLiteral("discard");
    const QString absolutePath = resolveEntryPath(path);
    const QString relative = QDir(repositoryRoot_).relativeFilePath(absolutePath);
    const auto found = std::find_if(snapshot_.files.cbegin(), snapshot_.files.cend(),
                                    [&](const GitFileStatus& file) {
                                        return file.path == relative && file.hasUnstagedChange();
                                    });
    if (repositoryRoot_.isEmpty() || absolutePath.isEmpty() || QDir::isAbsolutePath(relative) ||
        relative == ".." || relative.startsWith("../") || found == snapshot_.files.cend()) {
        emit mutationFinished(operation, false,
                              tr("Refresh Source Control before changing this file."));
        return;
    }
    if (runner_) {
        discardOnMachine(relative, revision);
        return;
    }
    if (found->untracked) {
        // Git has no copy of a new file, so it goes to the Trash rather than away for good.
        const bool ok = QFile::moveToTrash(absolutePath);
        emit mutationFinished(operation, ok,
                              ok ? QString{} : tr("Unable to move this file to the Trash."));
        refreshAfterChange();
        return;
    }
    runMutation(operation, {QStringLiteral("restore"), QStringLiteral("--worktree"),
                            QStringLiteral("--"), QStringLiteral(":(literal)%1").arg(relative)});
}

void GitService::discardOnMachine(const QString& relative, const QString& revision) {
    const QString operation = QStringLiteral("discard");
    if (!discarder_ || revision.isEmpty()) {
        emit mutationFinished(operation, false,
                              tr("Discard Changes is unavailable for this file on the machine."));
        return;
    }
    if (mutationRunning_) {
        emit mutationFinished(operation, false, tr("Another Git action is running."));
        return;
    }
    const quint64 generation = workspaceGeneration_;
    mutationRunning_ = true;
    emit mutationRunningChanged(true);
    discarder_(repositoryRoot_, relative, revision,
               [this, generation, operation](const QString& error) {
                   mutationRunning_ = false;
                   emit mutationRunningChanged(false);
                   if (generation != workspaceGeneration_)
                       return;
                   emit mutationFinished(operation, error.isEmpty(), error);
                   // Also after an error: a late answer leaves open whether the file changed.
                   refreshAfterChange();
               });
}

void GitService::commitStaged(const QString& message) {
    const bool staged = std::any_of(snapshot_.files.cbegin(), snapshot_.files.cend(),
                                    [](const auto& file) { return file.hasStagedChange(); });
    if (message.trimmed().isEmpty() || !staged) {
        emit mutationFinished(QStringLiteral("commit"), false,
                              tr("Enter a commit message and stage at least one change."));
        return;
    }
    runMutation(QStringLiteral("commit"), {"commit", "-m", message.trimmed()});
}
void GitService::runMutation(const QString& operation, const QStringList& arguments) {
    if (mutationRunning_ || repositoryRoot_.isEmpty() || !isAvailable()) {
        emit mutationFinished(operation, false,
                              tr("Git is unavailable or another Git action is running."));
        return;
    }
    const quint64 generation = workspaceGeneration_;
    const QString root = repositoryRoot_;
    const QStringList args = repositoryArguments() + arguments;
    mutationRunning_ = true;
    emit mutationRunningChanged(true);
    runGitChange(
        args, root,
        [this, generation, operation](int exitCode, const QByteArray&, const QByteArray& error,
                                      bool completed) {
            mutationRunning_ = false;
            emit mutationRunningChanged(false);
            if (generation != workspaceGeneration_)
                return;
            const bool ok = completed && exitCode == 0;
            emit mutationFinished(
                operation, ok,
                ok                ? QString{}
                : error.isEmpty() ? tr("Git did not complete the action. Refresh and try again.")
                                  : QString::fromUtf8(error).trimmed());
            refreshAfterChange();
        },
        120000);
}
void GitService::runGitChange(const QStringList& arguments, const QString& workingDirectory,
                              CommandCallback callback, const int timeoutMilliseconds) {
    if (runner_)
        runner_(arguments, workingDirectory, std::move(callback));
    else
        startGitCommand(this, gitExecutable_, arguments, workingDirectory, timeoutMilliseconds,
                        std::move(callback));
}
} // namespace faifocode
