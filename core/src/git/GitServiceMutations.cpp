#include "git/GitCommand.h"
#include "git/GitService.h"
#include <QDir>
#include <QFile>
#include <algorithm>
#include <utility>
namespace faifocode {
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
        refresh();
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
                   refresh();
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
            refresh();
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
