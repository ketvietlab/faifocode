#pragma once

#include <QObject>
#include <QProcess>
#include <QTimer>

#include <functional>

namespace faifocode {

class AgentWorktreeCreator final : public QObject {
    Q_OBJECT

  public:
    explicit AgentWorktreeCreator(QObject* parent = nullptr);

    [[nodiscard]] static QString directoryNameForBranch(const QString& branchName);
    [[nodiscard]] static QString worktreePath(const QString& primaryWorktreePath,
                                              const QString& branchName);
    [[nodiscard]] bool isRunning() const noexcept;

    // A machine window's worktrees are created by the machine: with this set nothing here reads
    // or changes this computer's disk, and removing or pruning is refused. Answers with the new
    // worktree's path, or an empty path and the error.
    using MachineCreate = std::function<void(
        const QString& repositoryPath, const QString& branchName, const QString& baseBranch,
        std::function<void(const QString& path, const QString& error)>)>;
    void setMachine(MachineCreate create);

    void create(const QString& repositoryPath, const QString& primaryWorktreePath,
                const QString& branchName, const QString& baseBranch = QStringLiteral("HEAD"));
    void remove(const QString& repositoryPath, const QString& worktreePath,
                const QString& expectedIdentity = {});
    void prune(const QString& repositoryPath);

  signals:
    void created(const QString& path, const QString& branchName);
    void failed(const QString& error);
    void removed(const QString& path);
    void pruned();

  private:
    void appendOutput();
    void finish(bool succeeded, const QString& fallbackError = {});
    // Keeps the branch the worktree starts from in the repository's own configuration, where a
    // setup reads its commands from; `created` follows whether or not Git could.
    void recordBase();

    MachineCreate machineCreate_;
    QProcess process_;
    QTimer timeout_;
    QByteArray output_;
    QString targetPath_;
    QString branchName_;
    QString repositoryPath_;
    QString baseBranch_;
    bool active_{false};
    bool timedOut_{false};
    bool pruning_{false};
};

} // namespace faifocode
