#include "runtime/SessionHost.h"

#include "runtime/ManagedTaskBridge.h"
#include "runtime/TeamWorktreeRemoval.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QUuid>

#include <algorithm>

namespace ketplus::daemon {
namespace {

QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QString normalized(const QString& path) {
    if (!QDir::isAbsolutePath(path))
        return {};
    const auto canonical = QFileInfo(path).canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? path : canonical);
}

bool within(const QString& path, const QString& root) {
    return !root.isEmpty() && (path == root || path.startsWith(root + QLatin1Char('/')));
}

QJsonObject kept(const QString& path, const QString& reason) {
    return {{"path", path}, {"reason", reason}};
}

} // namespace

QJsonObject SessionHost::removeWorkspaceRepository(const QString& type,
                                                   const QJsonObject& payload) {
    const auto repository = normalized(payload.value("path").toString());
    if (repository.isEmpty())
        return failure("invalid_repository", "Use an absolute repository path.");
    const auto removed = journal_->removedWorkspaceRepositories();
    if (!removed)
        return failure("storage_error", "Removed repositories could not be read.");
    if (removed->contains(repository))
        return failure("repository_removed", "This repository has already been removed.");

    QString error;
    auto checkouts = team_git::repositoryCheckouts(repository, &error);
    if (!error.isEmpty())
        return failure("invalid_repository", error);
    const auto catalog = journal_->worktreeRepositories();
    const auto inRepository = [&](const QString& path) {
        const auto key = normalized(path);
        if (key.isEmpty())
            return false;
        if (const auto current = sidebarRepositoryAtCreation(key))
            return normalized(*current) == repository;
        return normalized(catalog.value(path, catalog.value(key))) == repository ||
               std::ranges::any_of(
                   checkouts, [&](const auto& worktree) { return within(key, worktree.path); });
    };
    const auto stored = journal_->readSessions();
    if (!stored)
        return failure("storage_error", "The repository's conversations could not be read.");

    QList<qint64> teamIds;
    QSet<QString> members;
    QStringList otherWorktreeUsers;
    for (const auto* team : teams_->teams()) {
        const bool owned =
            normalized(team->sidebarRepository.value_or(team->repository)) == repository;
        const bool usesRepository =
            owned || normalized(team->repository) == repository ||
            std::ranges::any_of(team->tasks, [&](const auto& task) {
                return normalized(task.repository) == repository || inRepository(task.worktree);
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
            for (const auto& task : team->tasks)
                otherWorktreeUsers.append(normalized(task.worktree));
        }
    }

    QList<StoredSession> conversations;
    QSet<QString> affectedSessions;
    for (const auto& row : *stored) {
        const bool owned = members.contains(row.id) ||
                           (row.sidebarRepository ? normalized(*row.sidebarRepository) == repository
                                                  : inRepository(row.conversationPath));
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
            otherWorktreeUsers.append(normalized(row.worktreePath));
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
                                    [&](const auto& path) { return within(path, checkout.path); }))
                checkout.keepReason =
                    QStringLiteral("Used by a conversation or team in another repository.");
            else
                checkout.keepReason = team_git::worktreeRemovalRefusal(checkout.path);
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
        teamIdentities.append(id);
    const QJsonArray identity{repository, conversationIdentities, teamIdentities,
                              checkoutIdentities, toKeep};
    const auto token = QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                 QCryptographicHash::Sha256)
            .toHex());
    if (type == "workspace.repository.preview")
        return {{"ok", true},
                {"plan", token},
                {"conversation_count", conversations.size()},
                {"team_count", teamIds.size()},
                {"remove_worktrees", toRemove},
                {"keep_worktrees", toKeep}};
    if (payload.value("plan").toString() != token)
        return failure("repository_plan_changed",
                       "The repository changed. Review the removal again.");

    // All activity checks and mutations run on the host thread without pumping events.
    // Use the standard deletion paths to preserve schedules, tombstones and notifications.
    for (const auto id : teamIds) {
        if (const auto refusal = teams_->remove(id))
            return failure(refusal->code, refusal->message);
    }
    for (const auto& conversation : conversations) {
        const auto result = deleteSession({{"session_id", conversation.id},
                                           {"session_generation", conversation.generation},
                                           {"message_id", QUuid::createUuid().toString()}});
        if (!result.value("ok").toBool())
            return result;
    }
    QStringList catalogPaths;
    for (auto it = catalog.cbegin(); it != catalog.cend(); ++it)
        if (inRepository(it.key()))
            catalogPaths.append(it.key());
    if (!journal_->forgetWorkspaceRepository(repository, catalogPaths))
        return failure("storage_error", "The repository could not be removed from the workspace.");
    emit noticeReady("workspace.repository.changed", {{"path", repository}, {"removed", true}});

    QJsonArray removedWorktrees;
    for (const auto& checkout : checkouts) {
        if (!checkout.keepReason.isEmpty())
            continue;
        const QString refusal = team_git::removeCheckedWorktree(repository, checkout);
        if (refusal.isEmpty())
            removedWorktrees.append(checkout.path);
        else
            toKeep.append(kept(checkout.path, refusal));
    }
    const QString warning =
        removedWorktrees.isEmpty() ? QString{} : team_git::pruneWorktrees(repository);
    return {{"ok", true},
            {"path", repository},
            {"removed_worktrees", removedWorktrees},
            {"keep_worktrees", toKeep},
            {"warning", warning}};
}

} // namespace ketplus::daemon
