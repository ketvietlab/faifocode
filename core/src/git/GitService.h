#pragma once

#include "git/GitTypes.h"

#include <QFileSystemWatcher>
#include <QObject>
#include <QStringList>
#include <QTimer>

#include <functional>

namespace faifocode {

class GitService final : public QObject {
    Q_OBJECT

  public:
    explicit GitService(QObject* parent = nullptr);
    ~GitService() override;

    [[nodiscard]] bool isAvailable() const noexcept;
    [[nodiscard]] const GitSnapshot& snapshot() const noexcept;
    [[nodiscard]] const QVector<GitWorktree>& worktrees() const noexcept;
    [[nodiscard]] static QString canonicalEntryPath(const QString& path);

    using CommandCallback = std::function<void(int exitCode, const QByteArray& output,
                                               const QByteArray& error, bool completedNormally)>;

    // A foreign runner owns filesystem resolution and never falls back to local Git.
    using Runner = std::function<void(const QStringList&, const QString&, CommandCallback)>;
    void setRunner(Runner runner);
    // Discards on the runner's machine: the root, the file relative to it, the revision the user
    // was shown, and a callback that takes the error or nothing.
    using Discarder = std::function<void(const QString&, const QString&, const QString&,
                                         std::function<void(const QString&)>)>;
    void setDiscarder(Discarder discarder);

    void setWorkspacePath(const QString& path);
    void refresh();
    void scheduleRefresh(int delayMilliseconds = 400);
    void stageFile(const QString& filePath);
    void unstageFile(const QString& filePath);
    // Drops the working tree changes of a file: a tracked one is restored from the index, a new
    // one moves to the Trash. Finishes with mutationFinished("discard", ...).
    // On a machine `revision` says which state of the file the user chose to drop.
    void discardFile(const QString& filePath, const QString& revision = {});
    void commitStaged(const QString& message);
    [[nodiscard]] bool mutationRunning() const { return mutationRunning_; }
    // The status after a change could not be read, so the snapshot may still show the old state.
    [[nodiscard]] bool statusOutdated() const { return statusOutdated_; }
    // How long after a change its status is tried for. For tests; a minute by default.
    void setChangeStatusBudget(int milliseconds) { changeStatusBudgetMs_ = milliseconds; }
    void requestDiff(const QString& filePath, GitDiffMode mode = GitDiffMode::Combined);
    // The staged copy of a file, which the editor's change bars compare with. Answers with
    // baseContentReady: a new file Git does not track yet has an empty base, and a file outside
    // the repository or ignored has none.
    void requestBaseContent(const QString& filePath);

  signals:
    void snapshotChanged(const faifocode::GitSnapshot& snapshot);
    void worktreesChanged(const QVector<faifocode::GitWorktree>& worktrees);
    void diffReady(const QString& filePath, faifocode::GitDiffMode mode, const QString& diff,
                   const QString& error);
    void baseContentReady(const QString& filePath, bool hasBase, const QByteArray& content);
    void mutationRunningChanged(bool running);
    void mutationFinished(const QString& operation, bool ok, const QString& error);
    void statusOutdatedChanged(bool outdated);
    void errorOccurred(const QString& message);
    // The workspace path was looked up and is in no Git worktree.
    void repositoryMissing();

  private:
    // For commands that only look. On this computer they run no program the repository's
    // configuration names (core/GitInspection.h); a machine applies the same rule itself.
    void runGit(const QStringList& arguments, const QString& workingDirectory,
                CommandCallback callback, int timeoutMilliseconds = 10000);
    // For a change the user asked for, with the repository's hooks and filters.
    void runGitChange(const QStringList& arguments, const QString& workingDirectory,
                      CommandCallback callback, int timeoutMilliseconds);
    [[nodiscard]] QString resolveEntryPath(const QString& path) const;
    [[nodiscard]] QString resolveWorkspacePath(const QString& path) const;
    [[nodiscard]] QStringList repositoryArguments() const;
    [[nodiscard]] bool isUntracked(const QString& relativePath) const;
    void discoverRepository();
    void watchGitState();
    void mutateFile(const QString& filePath, bool stage);
    void runMutation(const QString& operation, const QStringList& arguments);
    void discardOnMachine(const QString& relativePath, const QString& revision);
    // Reads the status a change leaves behind. A failed read is tried again a few times, then
    // statusOutdated() stays set until a refresh succeeds.
    void refreshAfterChange();
    // `change` is changeGeneration_ when that status started: one that started before the newest
    // change says nothing about it.
    void changeStatusFailed(quint64 change);
    void changeStatusSettled(quint64 change);
    void giveUpOnChangeStatus();
    bool mutationRunning_{false};
    quint64 changeGeneration_{0};
    bool changeStatusPending_{false};
    int changeStatusRetries_{0};
    int changeStatusBudgetMs_{60'000};
    // Apart from refreshTimer_, which every change notice starts again.
    QTimer* changeStatusRetryTimer_{new QTimer(this)};
    // Runs from the change until its status is read or given up on.
    QTimer* changeStatusBudgetTimer_{new QTimer(this)};
    bool statusOutdated_{false};

    Runner runner_;
    Discarder discarder_;
    QString gitExecutable_;
    QString workspacePath_;
    bool discoveringRepository_{false};
    QString repositoryRoot_;
    GitSnapshot snapshot_;
    QVector<GitWorktree> worktrees_;
    quint64 workspaceGeneration_{0};
    quint64 refreshGeneration_{0};
    // On a machine, commands of the running refresh not answered yet, and whether to refresh
    // again after them. A steady stream of changes would otherwise drop every slow answer.
    int refreshCommands_{0};
    bool refreshAgain_{false};
    void refreshCommandFinished();
    // Only the newest diff request is answered; an older reply would replace it.
    quint64 diffGeneration_{0};
    // Two, so that one slow diff does not hold up the next.
    static constexpr int maximumMachineDiffs = 2;
    int diffsRunning_{0};
    std::function<void()> nextDiff_;
    // Git commands run outside FaifoCode (terminal, agents) change the index, HEAD and reflog
    // in the repository's git dir; watching it keeps Source Control current.
    QString gitDirectory_;
    QFileSystemWatcher gitStateWatcher_;
    QTimer* refreshTimer_{nullptr};
};

} // namespace faifocode
