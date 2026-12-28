#include "runtime/SessionHost.h"

#include "SidebarRepository.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/TeamWorktreeRemoval.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace faifocode::daemon {
namespace {

// Part of every plan. Raise it when what a removal deletes (conversations, teams or worktrees) is
// decided differently, so a plan confirmed under other rules is refused.
constexpr int removalRulesVersion = 2;

QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QString normalized(const QString& path) {
    if (!QDir::isAbsolutePath(path))
        return {};
    const auto canonical = QFileInfo(path).canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? path : canonical);
}

// What a path is matched by, so a junction and its folder are one. Git and the file system are
// still given the path as written.
QString identity(const QString& path) { return followJunctions(normalized(path)); }

bool within(const QString& path, const QString& root) {
    return !root.isEmpty() && (path == root || path.startsWith(root + QLatin1Char('/')));
}

QJsonObject kept(const QString& path, const QString& reason) {
    return {{"path", path}, {"reason", reason}};
}

// A repository whose folder is gone, or is on a disk that is not connected, can still leave the
// workspace. So can a plain folder, which the sidebar lists for a team that works in it. Git
// cannot list the worktrees of either, so none is deleted.
QList<team_git::Checkout> removalCheckouts(const QString& repository, QString* error) {
    if (!QFileInfo::exists(repository))
        return {{repository,
                 {},
                 QStringLiteral("The folder is not available, so no worktree of this repository "
                                "is deleted.")}};
    if (const auto root = discoverSidebarRepository(repository); root && root->isEmpty())
        return {
            {repository,
             {},
             QStringLiteral("The folder is not a Git repository, so nothing in it is deleted.")}};
    return team_git::repositoryCheckouts(repository, error);
}

} // namespace

bool SessionHost::workspaceWorktreeRemovalPending(const QString& path) const {
    if (workspaceWorktreesBeingRemoved_.isEmpty())
        return false;
    const auto key = identity(path);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    // The caller's spelling may survive canonicalization on a case-insensitive volume.
    return std::ranges::any_of(workspaceWorktreesBeingRemoved_, [&](const QString& worktree) {
        return within(key.toCaseFolded(), followJunctions(worktree).toCaseFolded());
    });
#else
    return std::ranges::any_of(workspaceWorktreesBeingRemoved_, [&](const QString& worktree) {
        return within(key, followJunctions(worktree));
    });
#endif
}

void SessionHost::workspaceRepositoryRemoval(const QString& type, const QJsonObject& payload,
                                             CommandCallback done) {
    const auto repository = normalized(payload.value("path").toString());
    if (repository.isEmpty()) {
        done(failure("invalid_repository", "Use an absolute repository path."));
        return;
    }
    if (workspaceRepositoryOperations_.contains(repository)) {
        done(failure("repository_busy",
                     "A removal check is already in progress for this repository."));
        return;
    }
    workspaceRepositoryOperations_.insert(repository);
    const bool preview = type == "workspace.repository.preview";
    const auto token = payload.value("plan").toString();
    // The reasons are part of the plan, so a plan previewed with this is applied only with it.
    const bool keepAll = payload.value("keep_worktrees").toBool();
    const QPointer<SessionHost> host(this);
    workspaceRepositoryGit_.start(
        [host, repository, preview, token, keepAll, done = std::move(done)]() mutable {
            QString error;
            auto checkouts = removalCheckouts(repository, &error);
            if (keepAll) {
                for (auto& checkout : checkouts)
                    if (checkout.keepReason.isEmpty())
                        checkout.keepReason =
                            QStringLiteral("Removing the repository leaves its files alone.");
            } else {
                team_git::checkWorktreeRemovals(checkouts);
            }
            QMetaObject::invokeMethod(
                host,
                [host, repository, preview, token, checkouts = std::move(checkouts), error,
                 done = std::move(done)]() mutable {
                    // An update may have taken its hold while Git was being asked.
                    if (!preview && host->heldForUpdate()) {
                        host->workspaceRepositoryOperations_.remove(repository);
                        done(SessionHost::heldForUpdateError());
                        return;
                    }
                    auto result = error.isEmpty() ? host->workspaceRepositoryRemovalPlan(
                                                        preview, repository, token, checkouts)
                                                  : failure("invalid_repository", error);
                    if (preview || !result.value("ok").toBool()) {
                        host->workspaceRepositoryOperations_.remove(repository);
                        done(result);
                        return;
                    }
                    host->removeWorkspaceWorktrees(repository, std::move(checkouts),
                                                   std::move(result), std::move(done));
                },
                Qt::QueuedConnection);
        });
}

void SessionHost::removeWorkspaceWorktrees(const QString& repository,
                                           QList<team_git::Checkout> checkouts, QJsonObject result,
                                           CommandCallback done) {
    checkouts.removeIf([](const auto& checkout) { return !checkout.keepReason.isEmpty(); });
    // Reserve these paths before notifying other clients that the repository was removed.
    for (const auto& checkout : std::as_const(checkouts))
        workspaceWorktreesBeingRemoved_.insert(checkout.path);
    emit noticeReady("workspace.repository.changed",
                     {{"path", followJunctions(repository)}, {"removed", true}});
    const QPointer<SessionHost> host(this);
    workspaceWorktreeRemovals_.start([host, repository, checkouts = std::move(checkouts),
                                      result = std::move(result),
                                      done = std::move(done)]() mutable {
        auto toKeep = result.value("keep_worktrees").toArray();
        QJsonArray removedWorktrees;
        for (const auto& checkout : std::as_const(checkouts)) {
            const auto refusal = team_git::removeCheckedWorktree(repository, checkout);
            if (refusal.isEmpty())
                removedWorktrees.append(checkout.path);
            else
                toKeep.append(kept(checkout.path, refusal));
        }
        result.insert("removed_worktrees", removedWorktrees);
        result.insert("keep_worktrees", toKeep);
        result.insert("warning", removedWorktrees.isEmpty() ? QString{}
                                                            : team_git::pruneWorktrees(repository));
        QMetaObject::invokeMethod(
            host,
            [host, repository, checkouts = std::move(checkouts), result = std::move(result),
             done = std::move(done)] {
                for (const auto& checkout : checkouts)
                    host->workspaceWorktreesBeingRemoved_.remove(checkout.path);
                host->workspaceRepositoryOperations_.remove(repository);
                done(result);
            },
            Qt::QueuedConnection);
    });
}

QJsonObject SessionHost::workspaceRepositoryRemovalPlan(const bool preview,
                                                        const QString& repository,
                                                        const QString& confirmedPlan,
                                                        QList<team_git::Checkout>& checkouts) {
    const auto removed = journal_->removedWorkspaceRepositories();
    if (!removed)
        return failure("storage_error", "Removed repositories could not be read.");
    const auto wanted = followJunctions(repository);
    if (followJunctions(*removed).contains(wanted))
        return failure("repository_removed", "This repository has already been removed.");

    const auto catalog = journal_->worktreeRepositories();
    const auto inRepository = [&](const QString& path) {
        const auto written = normalized(path);
        if (written.isEmpty())
            return false;
        const auto key = followJunctions(written);
        if (const auto current = sidebarRepositoryAtCreation(key))
            // Outside Git a folder is its own group in the sidebar, whatever folder holds it.
            return (current->isEmpty() ? key : identity(*current)) == wanted;
        return identity(catalog.value(path, catalog.value(written))) == wanted ||
               std::ranges::any_of(checkouts, [&](const auto& worktree) {
                   return within(key, followJunctions(worktree.path));
               });
    };
    const auto stored = journal_->readSessions();
    if (!stored)
        return failure("storage_error", "The repository's conversations could not be read.");

    QList<qint64> teamIds;
    QSet<QString> members;
    // Members of the teams that stay. Each is listed under its team, wherever its conversation
    // was created, so it stays too.
    QSet<QString> keptMembers;
    QStringList otherWorktreeUsers;
    for (const auto* team : teams_->teams()) {
        // A removal takes the teams the sidebar lists under the repository, by the sidebar's key:
        // a placement inside a linked worktree belongs to the main checkout.
        const bool owned = sidebarRepositoryKey(teamSidebarRepository(team->sidebarRepository,
                                                                      team->repository)) == wanted;
        const bool usesRepository =
            owned || identity(team->repository) == wanted ||
            std::ranges::any_of(team->tasks, [&](const auto& task) {
                return identity(task.repository) == wanted || inRepository(task.worktree);
            });
        if (usesRepository && !team->paused &&
            (team->leaderStarted || std::ranges::any_of(team->tasks, [](const auto& task) {
                 return task.state == teams::state::inProgress ||
                        task.state == teams::state::inReview;
             })))
            return failure("repository_busy",
                           QStringLiteral("Pause team “%1” (#%2) before removing this repository.")
                               .arg(team->name, QString::number(team->id)));
        if (owned) {
            teamIds.append(team->id);
            for (const auto& member : team->memberSessions())
                members.insert(member);
        } else {
            otherWorktreeUsers.append(identity(team->repository));
            for (const auto& task : team->tasks)
                otherWorktreeUsers.append(identity(task.worktree));
            for (const auto& member : team->memberSessions())
                keptMembers.insert(member);
        }
    }

    QList<StoredSession> conversations;
    QSet<QString> affectedSessions;
    for (const auto& row : *stored) {
        const bool owned = members.contains(row.id) ||
                           (!keptMembers.contains(row.id) &&
                            (row.sidebarRepository ? identity(*row.sidebarRepository) == wanted
                                                   : inRepository(row.conversationPath)));
        const bool usesRepository = inRepository(row.worktreePath);
        if (!owned && !usesRepository)
            continue;
        affectedSessions.insert(row.id);
        const auto session = sessions_.constFind(row.id);
        const auto state = session == sessions_.cend() ? row.state : session->stored.state;
        const auto name = row.title.isEmpty() ? row.id : row.title;
        if ((session != sessions_.cend() && session->startingTurn) || state == "starting" ||
            state == "running" || state == "waiting_for_input" || state == "stopping")
            return failure("repository_busy",
                           QStringLiteral("Stop the active turn in “%1” before removing this "
                                          "repository.")
                               .arg(name));
        if (session != sessions_.cend() && hasLiveBackgroundTasks(*session))
            return failure("repository_busy",
                           QStringLiteral("Stop background tasks in “%1” before removing this "
                                          "repository.")
                               .arg(name));
        if (owned)
            conversations.append(row);
        else
            otherWorktreeUsers.append(identity(row.worktreePath));
    }
    if (managedTasks_) {
        const auto blocker = managedTasks_->removalBlocker(affectedSessions, inRepository);
        if (!blocker.isEmpty())
            return failure("repository_busy", blocker);
    }

    QJsonArray toRemove;
    QJsonArray toKeep;
    QJsonArray checkoutIdentities;
    for (auto& checkout : checkouts) {
        if (checkout.keepReason.isEmpty()) {
            if (std::ranges::any_of(otherWorktreeUsers,
                                    [&, folder = followJunctions(checkout.path)](const auto& path) {
                                        return within(path, folder);
                                    }))
                checkout.keepReason =
                    QStringLiteral("Used by a conversation or team in another repository.");
        }
        if (checkout.keepReason.isEmpty()) {
            toRemove.append(checkout.path);
            checkoutIdentities.append(QJsonArray{checkout.path, checkout.head});
        } else {
            toKeep.append(kept(checkout.path, checkout.keepReason));
        }
    }
    QJsonArray conversationIdentities;
    for (const auto& row : conversations)
        conversationIdentities.append(QJsonArray{row.id, row.generation});
    QJsonArray teamIdentities;
    for (const auto id : teamIds)
        teamIdentities.append(QString::number(id));
    const QJsonArray identity{removalRulesVersion, repository,         conversationIdentities,
                              teamIdentities,      checkoutIdentities, toKeep};
    const auto token = QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                 QCryptographicHash::Sha256)
            .toHex());
    if (preview)
        return {{"ok", true},
                {"plan", token},
                {"conversation_count", conversations.size()},
                {"team_count", teamIds.size()},
                {"team_ids", teamIdentities},
                {"remove_worktrees", toRemove},
                {"keep_worktrees", toKeep}};
    if (confirmedPlan != token)
        return failure("repository_plan_changed",
                       "The repository changed. Review the removal again.");

    // Recheck live activity after the Git scan and commit metadata on the same host turn.
    // Use the standard deletion paths to preserve schedules, tombstones and notifications.
    qsizetype deletedTeams = 0;
    qsizetype deletedConversations = 0;
    const auto incomplete = [&](QJsonObject result) {
        if (deletedTeams != 0 || deletedConversations != 0)
            result.insert("error_message",
                          result.value("error_message").toString() +
                              QStringLiteral(" Removal stopped after deleting %1 team(s) and %2 "
                                             "conversation(s). Review the remaining items before "
                                             "trying again.")
                                  .arg(deletedTeams)
                                  .arg(deletedConversations));
        return result;
    };
    // Unreadable ownership is left to the first deletion, which refuses and says so.
    auto ownership = readThreadOwnership();
    // Preserve team ownership of the remaining conversations if a deletion fails.
    for (const auto& conversation : conversations) {
        const auto result = deleteSession({{"session_id", conversation.id},
                                           {"session_generation", conversation.generation},
                                           {"message_id", QUuid::createUuid().toString()}},
                                          ownership ? &*ownership : nullptr);
        if (!result.value("ok").toBool())
            return incomplete(result);
        ++deletedConversations;
    }
    for (const auto id : teamIds) {
        if (const auto refusal = teams_->remove(id))
            return incomplete(failure(refusal->code, refusal->message));
        ++deletedTeams;
    }
    QStringList catalogPaths;
    for (auto it = catalog.cbegin(); it != catalog.cend(); ++it)
        if (inRepository(it.key()))
            catalogPaths.append(it.key());
    if (!journal_->forgetWorkspaceRepository(wanted, catalogPaths))
        return incomplete(
            failure("storage_error", "The repository could not be removed from the workspace."));
    return {{"ok", true}, {"path", repository}, {"keep_worktrees", toKeep}};
}

} // namespace faifocode::daemon
