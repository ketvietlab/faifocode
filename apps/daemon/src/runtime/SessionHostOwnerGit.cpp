#include "cloud/WorktreeBranches.h"
#include "cloud/WorktreeRepositories.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "workspace/OwnerWorkspaceGit.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>

#include <algorithm>
#include <utility>

namespace faifocode::daemon {
namespace {

QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

// One local frame is 1 MiB; a repository with more names than fit lists its local branches
// first and says the list was cut.
constexpr qsizetype maximumNameBytes = 512 * 1024;

QJsonArray boundedNames(const QStringList& names, qsizetype* budget, bool* truncated) {
    QJsonArray bounded;
    for (const QString& name : names) {
        const qsizetype size = name.toUtf8().size() + 4;
        if (size > *budget) {
            *truncated = true;
            break;
        }
        *budget -= size;
        bounded.append(name);
    }
    return bounded;
}

QString canonicalRepository(const QString& worktree) {
    return QFileInfo(worktreeRepository(worktree)).canonicalFilePath();
}

QJsonObject branchList(const QString& repository, const QString& checkout) {
    const RepositoryBranches branches = readRepositoryBranches(repository);
    if (!branches.ok)
        return failure("branches_unavailable", "Could not read the repository's branches.");
    qsizetype budget = maximumNameBytes;
    bool truncated = false;
    const QJsonArray local = boundedNames(branches.local, &budget, &truncated);
    const QJsonArray remote = boundedNames(branches.remote, &budget, &truncated);
    return {
        {"ok", true},       {"repository_path", repository}, {"local", local},
        {"remote", remote}, {"truncated", truncated},        {"current", checkoutBranch(checkout)}};
}

} // namespace

void SessionHost::ownerGitCommand(const QString& type, const QJsonObject& payload,
                                  CommandCallback done) {
    if (type == "git.branches" || type == "git.worktree.add") {
        ownerWorktreeCommand(type, payload, std::move(done));
        return;
    }
    if (type != "git.run" && type != "git.discard") {
        done(failure("unknown_operation", "Unknown Git operation."));
        return;
    }
    const QPointer<SessionHost> host(this);
    const auto roots = journal_->worktreePaths();
    const auto operation = type == "git.run" ? runOwnerWorkspaceGit : discardOwnerWorkspaceChange;
    const bool started = ownerWorkspaceGit_.tryStart([host, roots, operation, payload, done] {
        const auto reply = operation(roots, payload);
        if (host)
            QMetaObject::invokeMethod(
                host.data(),
                [host, done, reply, payload] {
                    if (!host)
                        return;
                    done(reply);
                    if (reply.value("changed").toBool())
                        emit host->noticeReady("workspace.git.changed",
                                               {{"path", payload.value("path")}});
                },
                Qt::QueuedConnection);
    });
    if (!started)
        done(failure("git_busy", "Git is busy on this machine. Refresh and try again."));
}

// The branches of a repository on this machine, and a new worktree cut from one of them, for the
// window of the machine's owner. Phones have their own sealed commands for both (ADR 0111).
void SessionHost::ownerWorktreeCommand(const QString& type, const QJsonObject& payload,
                                       CommandCallback done) {
    const QString supplied = payload.value("path").toString();
    const QString checkout = QDir::isAbsolutePath(supplied) && !supplied.contains(QChar(0))
                                 ? QFileInfo(supplied).canonicalFilePath()
                                 : QString();
    const QString repository = checkout.isEmpty() ? QString() : canonicalRepository(checkout);
    const QStringList registered = journal_->worktreePaths();
    // The sidebar lists a repository by its main checkout, also when only a linked worktree of it
    // is registered.
    const bool known =
        !repository.isEmpty() && !worktreeGitDirectory(checkout).isEmpty() &&
        (registered.contains(checkout) ||
         std::any_of(registered.cbegin(), registered.cend(), [&](const QString& path) {
             return !worktreeGitDirectory(path).isEmpty() &&
                    canonicalRepository(path) == repository;
         }));
    if (!known) {
        done(failure("invalid_worktree", "Choose a repository added on this machine."));
        return;
    }
    const bool adding = type == "git.worktree.add";
    if (adding && workspaceRepositoryOperations_.contains(repository)) {
        done(failure("repository_busy", "This repository is being removed."));
        return;
    }
    const QString branch = payload.value("branch").toString().trimmed();
    const QString base = payload.value("base").toString();
    const QPointer<SessionHost> host(this);
    const bool started = ownerWorkspaceGit_.tryStart([host, adding, repository, checkout, branch,
                                                      base, done] {
        QJsonObject reply;
        if (!adding) {
            reply = branchList(repository, checkout);
        } else {
            const AddedWorktree added = addWorktreeFromRef(repository, checkout, branch, base);
            reply = added.errorCode.isEmpty()
                        ? QJsonObject{{"ok", true}, {"path", added.path}, {"branch", branch}}
                        : failure(added.errorCode, added.message);
        }
        if (!host)
            return;
        QMetaObject::invokeMethod(
            host.data(),
            [host, adding, repository, done, reply] {
                if (!host)
                    return;
                const QString path = reply.value("path").toString();
                if (!adding || path.isEmpty()) {
                    done(reply);
                    return;
                }
                // Registered, so its files and Git open at once. The worktree stays on disk if
                // the catalog cannot be written: say where it is.
                if (!host->journal_->rememberWorktree(path) ||
                    !host->journal_->rememberWorktreeRepository(path, repository)) {
                    done(failure("storage_error",
                                 QStringLiteral("The worktree was created at %1, but could not be "
                                                "added to the workspace.")
                                     .arg(path)));
                    return;
                }
                done(reply);
                emit host->noticeReady("workspace.git.changed", {{"path", repository}});
            },
            Qt::QueuedConnection);
    });
    if (!started)
        done(failure("git_busy", "Git is busy on this machine. Refresh and try again."));
}

} // namespace faifocode::daemon
