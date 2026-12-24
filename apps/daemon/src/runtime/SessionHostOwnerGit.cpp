#include "cloud/WorktreeBranches.h"
#include "cloud/WorktreeRepositories.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "workspace/OwnerWorkspaceGit.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>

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

// The checkout whose commits move `base`: the one that has the branch out, which need not be the
// one the request names.
QString checkoutOfBase(const QString& checkout, const QString& base) {
    const QString heads = QStringLiteral("refs/heads/");
    if (checkout.isEmpty() || !base.startsWith(heads))
        return checkout;
    const QString branch = base.mid(heads.size());
    const QStringList checkouts =
        QStringList{checkout} + repositoryCheckouts(canonicalRepository(checkout));
    const auto found =
        std::find_if(checkouts.cbegin(), checkouts.cend(), [&branch](const QString& candidate) {
            return checkoutBranch(candidate) == branch;
        });
    return found == checkouts.cend() ? checkout : QFileInfo(*found).canonicalFilePath();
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
                                  CommandCallback done, const quint64 connection,
                                  const std::chrono::steady_clock::time_point arrived) {
    if (type == "git.run") {
        ownerWorkspaceGit_.run(connection, payload, std::move(done), arrived);
    } else if (type == "git.discard") {
        OwnerWorkspaceGitQueue::Operation discard;
        discard.path = payload.value("path").toString();
        discard.change = true;
        discard.prepare = [this, payload](const OwnerWorkspaceGitQueue::Release&) {
            return [roots = journal_->worktreePaths(), payload](const QDeadlineTimer answerBy) {
                return discardOwnerWorkspaceChange(roots, payload, answerBy);
            };
        };
        ownerWorkspaceGit_.run(connection, std::move(discard), payload.value("timeout_ms"),
                               std::move(done), arrived);
    } else if (type == "git.branches" || type == "git.worktree.add") {
        ownerWorktreeCommand(type, payload, std::move(done), connection, arrived);
    } else {
        done(failure("unknown_operation", "Unknown Git operation."));
    }
}

// The repository of a checkout the owner may use, or empty. The sidebar lists a repository by its
// main checkout, also when only a linked worktree of it is registered.
QString SessionHost::ownerRepository(const QString& checkout) const {
    const QString repository = checkout.isEmpty() ? QString() : canonicalRepository(checkout);
    if (repository.isEmpty() || worktreeGitDirectory(checkout).isEmpty())
        return {};
    const QStringList registered = journal_->worktreePaths();
    const bool known =
        registered.contains(checkout) ||
        std::any_of(registered.cbegin(), registered.cend(), [&](const QString& path) {
            return !worktreeGitDirectory(path).isEmpty() && canonicalRepository(path) == repository;
        });
    return known ? repository : QString();
}

// The branches of a repository on this machine, and a new worktree cut from one of them, for the
// window of the machine's owner. Phones have their own sealed commands for both (ADR 0111).
void SessionHost::ownerWorktreeCommand(const QString& type, const QJsonObject& payload,
                                       CommandCallback done, const quint64 connection,
                                       const std::chrono::steady_clock::time_point arrived) {
    const QString supplied = payload.value("path").toString();
    const QString checkout = QDir::isAbsolutePath(supplied) && !supplied.contains(QChar(0))
                                 ? QFileInfo(supplied).canonicalFilePath()
                                 : QString();
    const bool adding = type == "git.worktree.add";
    OwnerWorkspaceGitQueue::Operation operation;
    operation.path = checkout;
    if (adding) {
        // A commit sent later must not become part of the new worktree. It waits until the commit
        // to start from is read, not until the worktree is written.
        operation.path = checkoutOfBase(checkout, payload.value("base").toString());
        operation.change = true;
        operation.runMs = worktreeAdditionMs;
        operation.unstatedTimeoutMs = 45'000;
    }
    operation.prepare =
        [this, adding, checkout, branch = payload.value("branch").toString().trimmed(),
         base = payload.value("base").toString()](
            const OwnerWorkspaceGitQueue::Release& release) -> OwnerWorkspaceGitQueue::Work {
        const auto refuse = [](const char* code, const char* message) {
            return [refusal = failure(code, message)](QDeadlineTimer) { return refusal; };
        };
        const QString repository = ownerRepository(checkout);
        if (repository.isEmpty())
            return refuse("invalid_worktree", "Choose a repository added on this machine.");
        if (!adding)
            return
                [repository, checkout](QDeadlineTimer) { return branchList(repository, checkout); };
        if (workspaceRepositoryOperations_.contains(repository))
            return refuse("repository_busy", "This repository is being removed.");
        return [repository, checkout, branch, base, release](const QDeadlineTimer answerBy) {
            const AddedWorktree added =
                addWorktreeFromRef(repository, checkout, branch, base, answerBy, release);
            return added.errorCode.isEmpty() ? QJsonObject{{"ok", true},
                                                           {"path", added.path},
                                                           {"branch", branch},
                                                           {"repository_path", repository}}
                                             : failure(added.errorCode, added.message);
        };
    };
    if (!adding) {
        ownerWorkspaceGit_.run(connection, std::move(operation), payload.value("timeout_ms"),
                               std::move(done), arrived);
        return;
    }
    ownerWorkspaceGit_.run(
        connection, std::move(operation), payload.value("timeout_ms"),
        [this, done = std::move(done)](const QJsonObject& reply) {
            const QString path = reply.value("path").toString();
            const QString repository = reply.value("repository_path").toString();
            if (path.isEmpty()) {
                done(reply);
                return;
            }
            // Registered, so its files and Git open at once. The worktree stays on disk if the
            // catalog cannot be written: say where it is.
            if (!journal_->rememberWorktree(path) ||
                !journal_->rememberWorktreeRepository(path, repository)) {
                done(failure("storage_error",
                             QStringLiteral("The worktree was created at %1, but could not be "
                                            "added to the workspace.")
                                 .arg(path)));
                return;
            }
            done(reply);
            emit noticeReady("workspace.git.changed", {{"path", repository}});
        },
        arrived);
}

} // namespace faifocode::daemon
