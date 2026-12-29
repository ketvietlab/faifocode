// ADR 0114 §10: the team page's disk warning and the removal of a done task's worktree, in the
// session runtime. Measuring and git run off the event loop; the requests are served only to
// the desktop (handleCommand refuses team.* from any other client).
#include "runtime/ApprovalBroker.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"
#include "runtime/TeamGit.h"
#include "runtime/TeamWorktreeRemoval.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamRules.h"

#include "LinkedWorktreeRemoval.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QStorageInfo>
#include <QThreadPool>

namespace faifocode::daemon {
namespace {

QJsonObject refusedAnswer(const teams::TeamError& error) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), error.code},
            {QStringLiteral("error_message"), error.message}};
}

bool isWithin(const QString& path, const QString& folder) {
    if (path.isEmpty())
        return false;
    const QString canonical = QFileInfo(path).canonicalFilePath();
    const QString where = QDir::cleanPath(canonical.isEmpty() ? path : canonical);
    return where == folder || where.startsWith(folder + QLatin1Char('/'));
}

} // namespace

void SessionHost::askStorage(const QString& volumePath, const QStringList& worktrees,
                             teams::StorageDone done) {
    QThreadPool::globalInstance()->start([guard = QPointer<SessionHost>(this), volumePath,
                                          worktrees, done = std::move(done)]() mutable {
        teams::StorageFacts facts;
        QStorageInfo volume(volumePath);
        if (volume.isValid() && volume.isReady())
            facts.freeBytes = volume.bytesAvailable();
        for (const QString& worktree : worktrees)
            if (QFileInfo(worktree).isDir())
                facts.sizes.insert(worktree, team_git::sizeOnDisk(worktree));
        QMetaObject::invokeMethod(
            guard, [done = std::move(done), facts = std::move(facts)] { done(facts); },
            Qt::QueuedConnection);
    });
}

// T-23: on its own thread, in the order the removals were asked. A done task's worktree is read
// by no other team command, so it need not wait in the team's git queue, and a removal of
// several gigabytes holds nothing of any team behind it.
void SessionHost::askRemoveWorktree(const QString& repository, const QString& worktree,
                                    teams::RemovalDone done) {
    removeTeamWorktree(repository, worktree, {}, std::move(done));
}

QString SessionHost::cleanupWorktreeIdentity(const QString& path) const {
    return faifocode::git::linkedWorktreeIdentity(path);
}

// Neither behind the team's other questions to Git nor behind a removal: the leader waits.
void SessionHost::askCheckouts(const teams::Team& team, const QList<teams::Task>& tasks,
                               teams::CheckoutFactsDone done) {
    QThreadPool::globalInstance()->start(
        [guard = QPointer<SessionHost>(this), team, tasks, done = std::move(done)]() mutable {
            QHash<QString, teams::CheckoutFacts> facts;
            QHash<QString, QString> origins;
            for (const teams::Task& task : tasks) {
                const QString repository = teams::taskScope(team, task).repository;
                if (!origins.contains(repository))
                    origins.insert(repository,
                                   team_git::completionOrigin(repository).value_or(QString{}));
                facts.insert(task.id,
                             {.repositoryId = origins.value(repository),
                              .head = team_git::taskCommit(team, task),
                              .identity = faifocode::git::linkedWorktreeIdentity(task.worktree)});
            }
            if (!guard)
                return;
            QMetaObject::invokeMethod(
                guard, [done = std::move(done), facts = std::move(facts)] { done(facts); },
                Qt::QueuedConnection);
        });
}

void SessionHost::askRemoveVerifiedWorktree(const QString& repository, const QString& worktree,
                                            const QJsonObject& request, teams::RemovalDone done) {
    const QString identity = request.value("identity").toString();
    if (identity.isEmpty()) {
        done(QStringLiteral("The worktree registration was unavailable at merge verification."));
        return;
    }
    removeTeamWorktree(repository, worktree, request, std::move(done));
}

void SessionHost::removeTeamWorktree(const QString& repository, const QString& worktree,
                                     const QJsonObject& verified, teams::RemovalDone done) {
    const QString canonical = QFileInfo(worktree).canonicalFilePath();
    const QString key = QDir::cleanPath(canonical.isEmpty() ? worktree : canonical);
    // A setup that only waits for the user's answer keeps the conversation from being idle.
    if (managedTasks_)
        managedTasks_->dropSetupQuestion(key);
    if (workspaceWorktreeRemovalPending(worktree)) {
        done(QStringLiteral("The worktree is being removed already."));
        return;
    }
    const auto within = [key](const QString& folder) { return isWithin(folder, key); };
    QString busy = conversationRunningIn(worktree);
    if (!busy.isEmpty())
        busy += QStringLiteral(" in this worktree. Remove it once the conversation is idle.");
    else if (managedTasks_)
        busy = managedTasks_->jobRunningIn(within);
    if (!busy.isEmpty()) {
        done(busy);
        return;
    }
    workspaceWorktreesBeingRemoved_.insert(key);
    faifocode::git::VerifiedMergedHead merged{verified.value("accepted_branch").toString(),
                                              verified.value("accepted_head").toString()};
    if (!verified.isEmpty()) {
        const auto origin = verified.value("repository_id").toString();
        merged.matchesOrigin = [origin](const QString& url) {
            return !origin.isEmpty() && teams::completion::repositoryId(url) == origin;
        };
    }
    const auto finish = [this, key, done = std::move(done)](const QString& error) {
        workspaceWorktreesBeingRemoved_.remove(key);
        done(error);
    };
    // Reserved above, so no turn, job or setup starts there now. A setup that runs ends first,
    // then the idle provider processes, whose helpers stand in the folder.
    auto close = [this, key, repository, worktree, merged, finish,
                  identity = verified.value("identity").toString(),
                  reconcileOnly = verified.value("reconcile_only").toBool(),
                  mark = verified.value("mark").toString()] {
        closeIdleTransportsIn(key, [=, this](const QString& kept) {
            if (!kept.isEmpty()) {
                finish(kept);
                return;
            }
            // T-69: ticked in the delete dialog, as it was then.
            if (!mark.isEmpty())
                team_git::removeMarkedInBackground(teamWorktreeRemovals_, this, repository,
                                                   worktree, mark, finish);
            else
                team_git::removeInBackground(teamWorktreeRemovals_, this, repository, worktree,
                                             finish, identity, merged, reconcileOnly);
        });
    };
    if (managedTasks_)
        managedTasks_->endSetup(key, std::move(close));
    else
        close();
}

void SessionHost::closeIdleTransportsIn(const QString& folder,
                                        std::function<void(const QString&)> done) {
    struct Closing final {
        int waiting{0};
        QStringList kept;
    };
    const auto within = [folder](const QString& where) { return isWithin(where, folder); };
    const auto nameOf = [this](const QString& id) {
        const auto session = sessions_.constFind(id);
        return session == sessions_.cend() || session->stored.title.isEmpty()
                   ? id
                   : session->stored.title;
    };
    QList<QPair<ProviderAdapter*, QString>> idle;
    for (auto* adapter : providers_)
        for (const QString& id : adapter->sessionsStandingIn(within)) {
            const auto session = sessions_.constFind(id);
            const QString busy = session == sessions_.cend() ? QString{} : busyWith(*session);
            if (!busy.isEmpty()) {
                done(QStringLiteral("“%1” %2 and still has a process in this worktree. Remove it "
                                    "once the conversation is idle.")
                         .arg(nameOf(id), busy));
                return;
            }
            idle.append({adapter, id});
        }
    if (idle.isEmpty()) {
        done({});
        return;
    }
    auto closing = std::make_shared<Closing>();
    closing->waiting = static_cast<int>(idle.size());
    for (const auto& [adapter, id] : std::as_const(idle))
        adapter->closeIdleTransport(id, [this, folder, closing, done,
                                         name = nameOf(id)](const QString& kept) {
            if (!kept.isEmpty())
                closing->kept.append(QStringLiteral("“%1” %2").arg(name, kept));
            if (--closing->waiting > 0)
                return;
            if (closing->kept.isEmpty()) {
                done({});
                return;
            }
            const QString text = closing->kept.join(QStringLiteral("; "));
            // Codex may not say which process a background command is, so name what stands there.
            teamWorktreeRemovals_.start([guard = QPointer<SessionHost>(this), folder, text, done] {
                const QString there = faifocode::git::linkedWorktreeProcesses(folder);
                if (!guard)
                    return;
                QMetaObject::invokeMethod(
                    guard,
                    [done,
                     text = there.isEmpty()
                                ? text + QLatin1Char('.')
                                : QStringLiteral("%1. In the worktree: %2.").arg(text, there)] {
                        done(text);
                    },
                    Qt::QueuedConnection);
            });
        });
}

// What keeps a conversation from being idle, or nothing.
QString SessionHost::busyWith(const Session& session) const {
    const QString where = QDir::cleanPath(session.stored.worktreePath);
    // The question of a setup that waits is dropped with the worktree: it holds nothing up.
    const qsizetype setupQuestions =
        managedTasks_ && managedTasks_->setupAsks(session.stored.id, where) ? 1 : 0;
    const bool approvals = approvals_->pendingPage(session.stored.id, session.stored.generation)
                               .value(QStringLiteral("pending_approvals"))
                               .toArray()
                               .size() > setupQuestions;
    return teams::storage::busy(session.stored.state,
                                agentConversationOf(session).idle && !session.startingTurn,
                                approvals);
}

QString SessionHost::conversationRunningIn(const QString& path) const {
    const QString folder = QDir::cleanPath(path);
    for (const Session& session : sessions_) {
        const QString where = QDir::cleanPath(session.stored.worktreePath);
        if (where != folder && !where.startsWith(folder + QLatin1Char('/')))
            continue;
        const QString busy = busyWith(session);
        if (!busy.isEmpty())
            return QStringLiteral("“%1” %2").arg(
                session.stored.title.isEmpty() ? session.stored.id : session.stored.title, busy);
    }
    return {};
}

QList<teams::FolderConversation> SessionHost::conversationsIn(const QString& path) const {
    const QString folder = QDir::cleanPath(path);
    QList<teams::FolderConversation> found;
    for (const Session& session : sessions_) {
        const QString where = QDir::cleanPath(session.stored.worktreePath);
        if (where == folder || where.startsWith(folder + QLatin1Char('/')))
            found.append({.sessionId = session.stored.id, .title = session.stored.title});
    }
    return found;
}

void SessionHost::teamStorageCommand(const QJsonObject& request, CommandCallback done) {
    const QString type = request.value(QStringLiteral("message_type")).toString();
    const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    if (!teams_ || !teams_->isLoaded()) {
        done(refusedAnswer({QStringLiteral("teams_unavailable"),
                            QStringLiteral("The teams could not be read. Try again.")}));
        return;
    }
    // Everything else here deletes folders, which an update must not cut into.
    if (updateHeld_ && type != QStringLiteral("team.storage.get") &&
        type != QStringLiteral("team.worktrees.list")) {
        done(heldForUpdateError());
        return;
    }
    if (type == QStringLiteral("team.storage.get")) {
        teams_->storage(teamId,
                        [done = std::move(done)](const std::optional<teams::TeamError>& error,
                                                 const QJsonObject& storage) {
                            done(error ? refusedAnswer(*error)
                                       : QJsonObject{{QStringLiteral("ok"), true},
                                                     {QStringLiteral("storage"), storage}});
                        });
        return;
    }
    if (type == QStringLiteral("team.worktrees.list")) {
        teamWorktreesCommand(teamId,
                             payload.value(QStringLiteral("purpose")) == QStringLiteral("refresh"),
                             std::move(done));
        return;
    }
    if (type == QStringLiteral("team.delete")) {
        // T-10: as team.delete in teamCommand, fenced the same way, after the done tasks'
        // worktrees were removed or kept.
        if (const teams::Team* fenced = teams_->team(teamId)) {
            if (const auto stale = teams::rules::fence(*fenced, type, payload)) {
                QJsonObject refusal = refusedAnswer(*stale);
                refusal.insert(QStringLiteral("team"), teams_->teamJson(*fenced));
                done(refusal);
                return;
            }
        }
        if (payload.value(QStringLiteral("delete_conversations")).toBool() ||
            payload.contains(QStringLiteral("worktrees"))) {
            deleteTeamWithConversations(request, std::move(done));
            return;
        }
        teams_->removeWithWorktrees(
            teamId, [teamId, done = std::move(done)](const std::optional<teams::TeamError>& error,
                                                     const QJsonObject& worktrees) {
                QJsonObject answer =
                    error ? refusedAnswer(*error)
                          : QJsonObject{{QStringLiteral("ok"), true},
                                        {QStringLiteral("team_id"), QString::number(teamId)}};
                answer.insert(QStringLiteral("worktrees"), worktrees);
                done(answer);
            });
        return;
    }
    if (type == QStringLiteral("team.worktree.cleanup")) {
        // T-23: answers at once with the cleanup's state; the removals run in the background.
        QStringList taskIds;
        for (const QJsonValue& value : payload.value(QStringLiteral("task_ids")).toArray())
            taskIds.append(value.toString());
        teams_->cleanupWorktrees(
            teamId, taskIds, QStringLiteral("user"),
            [done = std::move(done)](const std::optional<teams::TeamError>& error,
                                     const QJsonObject& cleanup) {
                done(error ? refusedAnswer(*error)
                           : QJsonObject{{QStringLiteral("ok"), true},
                                         {QStringLiteral("cleanup"), cleanup}});
            });
        return;
    }
    teams_->removeWorktree(
        teamId, payload.value(QStringLiteral("task_id")).toString(), QStringLiteral("user"),
        [guard = QPointer<SessionHost>(this),
         done = std::move(done)](const teams::TeamResult& result, const QString& note) {
            if (!result.ok()) {
                done(refusedAnswer(*result.error));
                return;
            }
            const teams::Team* team = guard ? guard->teams_->team(result.teamId) : nullptr;
            // `note` names a conversation that could not be moved out of the removed folder.
            done({{QStringLiteral("ok"), true},
                  {QStringLiteral("team"), team ? guard->teams_->teamJson(*team) : QJsonObject{}},
                  {QStringLiteral("note"), note}});
        });
}

} // namespace faifocode::daemon
