#include "app/MainWindow.h"

#include "DaemonClient.h"
#include "app/AgentWorktreeCreator.h"
#include "app/AgentWorktreeDialog.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QStatusBar>

#include <utility>

namespace faifocode {

// ADR 0144: the worktree dialogs of a machine window. Branches, paths and new worktrees are the
// machine's; a folder at the same path on This Mac is never read or changed.

QString MainWindow::machineWorktreesUnavailableReason() const {
    auto reason = machineGitUnavailableReason();
    if (reason.isEmpty() && machine_.isRemote() &&
        !machine_.daemon->hasFeature(QStringLiteral("git.worktrees/1")))
        reason = tr("Update FaifoEngine on this machine.");
    return reason;
}

QString MainWindow::machineRepositoryOf(const QString& worktree) const {
    return machineRepositoryByWorktree_.value(QDir::cleanPath(worktree));
}

AgentWorktreeDialog::BranchSource MainWindow::machineBranchSource() {
    if (!machine_.isRemote())
        return {};
    return [window = QPointer<MainWindow>(this)](
               const QString& root, std::function<void(const QByteArray&, bool)> done) {
        if (!window || !window->machineWorktreesUnavailableReason().isEmpty()) {
            done({}, false);
            return;
        }
        window->machine_.daemon->call(
            QStringLiteral("git.branches"), {{"path", root}}, {}, -1,
            [done = std::move(done)](const QJsonObject& reply, const QString& error) {
                const QString current = reply.value("current").toString();
                QByteArray lines;
                for (const auto& name : reply.value("local").toArray())
                    lines += "refs/heads/" + name.toString().toUtf8() + '\t' +
                             (name.toString() == current ? "*" : " ") + "\t\n";
                for (const auto& name : reply.value("remote").toArray())
                    lines += "refs/remotes/" + name.toString().toUtf8() + "\t \t\n";
                done(lines, error.isEmpty());
            });
    };
}

void MainWindow::setupMachineWorktrees() {
    if (!machine_.isRemote())
        return;
    agentWorktreeCreator_->setMachine(
        [window = QPointer<MainWindow>(this)](
            const QString& repository, const QString& branch, const QString& base,
            std::function<void(const QString&, const QString&)> done) {
            if (!window)
                return;
            const auto reason = window->machineWorktreesUnavailableReason();
            if (!reason.isEmpty()) {
                done({}, reason);
                return;
            }
            window->machine_.daemon->call(
                QStringLiteral("git.worktree.add"),
                {{"path", repository}, {"branch", branch}, {"base", base}}, {}, -1,
                [window, repository, done = std::move(done)](const QJsonObject& reply,
                                                             const QString& error) {
                    const QString path = reply.value("path").toString();
                    if (window && !path.isEmpty()) {
                        // Known at once: the window opens it before the list is read again.
                        const auto owner = window->machineRepositoryOf(repository);
                        window->machineRepositoryByWorktree_.insert(
                            path, owner.isEmpty() ? repository : owner);
                    }
                    done(path, error);
                });
        });
}

// Runs `then` with a worktree the machine's daemon accepts, adding one that was made outside
// FaifoCode first.
void MainWindow::withMachineWorktree(const QString& path, const QString& repository,
                                     std::function<void(const QString&)> then) {
    if (machineRepositoryByWorktree_.contains(path)) {
        then(path);
        return;
    }
    const auto reason = machineGitUnavailableReason();
    if (!reason.isEmpty()) {
        statusBar()->showMessage(reason, 6000);
        return;
    }
    machine_.daemon->call(QStringLiteral("workspace.register"), {{"path", path}}, {}, -1,
                          [window = QPointer<MainWindow>(this), root = workspaceRoot_, repository,
                           then = std::move(then)](const QJsonObject& reply, const QString& error) {
                              if (!window || window->workspaceRoot_ != root)
                                  return;
                              const QString registered =
                                  QDir::cleanPath(reply.value("path").toString());
                              if (!error.isEmpty()) {
                                  window->statusBar()->showMessage(error, 6000);
                                  return;
                              }
                              window->machineRepositoryByWorktree_.insert(registered, repository);
                              window->refreshMachineRepositories();
                              then(registered);
                          });
}

} // namespace faifocode
