// T-69 (ADR 0114 §10): the worktrees a team leaves behind, as the delete dialog lists them:
// those of its tasks in any state, archived ones too, and the ones its members work in. Never a
// repository's main checkout.
#include "runtime/SessionHost.h"
#include "runtime/TeamWorktreeRemoval.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QPointer>
#include <QThreadPool>

#include <algorithm>

namespace faifocode::daemon {
namespace {

QString canonicalFolder(const QString& path) {
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? path : canonical);
}

bool standsIn(const QString& where, const QString& folder) {
    if (where.isEmpty())
        return false;
    const QString canonical = canonicalFolder(where);
    return canonical == folder || canonical.startsWith(folder + QLatin1Char('/'));
}

// A linked checkout has a .git file; a main checkout has a folder, a subfolder has neither.
bool isLinkedCheckout(const QString& path) {
    return QFileInfo(QDir(path).filePath(QStringLiteral(".git"))).isFile();
}

} // namespace

QList<SessionHost::LeftWorktree> SessionHost::leftWorktrees(const qint64 teamId) const {
    QList<LeftWorktree> found;
    const teams::Team* team = teams_ ? teams_->team(teamId) : nullptr;
    if (!team)
        return found;
    QHash<QString, qsizetype> byPath;
    const auto add = [&](const QString& folder, const QString& repository) -> LeftWorktree* {
        if (folder.isEmpty() || !QFileInfo(folder).isDir())
            return nullptr;
        const QString path = canonicalFolder(folder);
        if (path == canonicalFolder(repository) || !isLinkedCheckout(path))
            return nullptr;
        const auto known = byPath.constFind(path);
        if (known != byPath.cend())
            return &found[*known];
        byPath.insert(path, found.size());
        found.append({.path = path, .repository = canonicalFolder(repository)});
        return &found.last();
    };
    // A team's tasks, those its earlier rounds archived too.
    const auto everyTask = [this](const teams::Team& of) {
        QList<teams::Task> all = of.tasks;
        for (const TeamRoundItem& item :
             journal_->teamRoundItemsOfKind(of.id, QStringLiteral("task")))
            if (!of.task(item.itemId))
                all.append(teams::archivedTaskFromJson(item.document));
        return all;
    };
    const QList<teams::Task> tasks = everyTask(*team);
    for (const teams::Task& task : tasks)
        if (LeftWorktree* entry = add(task.worktree, teams::taskScope(*team, task).repository)) {
            // The last task to work in a folder names it.
            entry->taskId = task.id;
            entry->taskState = task.state;
            entry->title = task.title;
            entry->branch = task.branch;
            entry->workers << task.owner << task.reviewer;
        }
    const QStringList members = team->memberSessions();
    for (const QString& sessionId : members) {
        const auto it = sessions_.constFind(sessionId);
        if (it == sessions_.cend())
            continue;
        if (LeftWorktree* entry = add(it->stored.worktreePath, team->repository);
            entry && entry->taskId.isEmpty() && entry->title.isEmpty())
            entry->title = it->stored.title;
    }
    // The folders other teams' tasks work in, by the task that names them.
    QHash<QString, QString> elsewhere;
    for (const teams::Team* other : teams_->teams())
        if (other->id != teamId)
            for (const teams::Task& task : everyTask(*other))
                if (!task.worktree.isEmpty())
                    elsewhere.insert(canonicalFolder(task.worktree), task.id);
    for (LeftWorktree& entry : found) {
        for (auto it = sessions_.cbegin(); it != sessions_.cend(); ++it) {
            if (!standsIn(it->stored.worktreePath, entry.path))
                continue;
            if (members.contains(it.key()))
                entry.sessions.append(it.key());
            else
                entry.blocked = QStringLiteral("“%1”, outside this team, works in it.")
                                    .arg(it->stored.title.isEmpty() ? it.key() : it->stored.title);
        }
        if (const auto task = elsewhere.constFind(entry.path); task != elsewhere.cend())
            entry.blocked = QStringLiteral("%1 of another team works in it too.").arg(*task);
        if (entry.blocked.isEmpty() && workspaceWorktreeRemovalPending(entry.path))
            entry.blocked = QStringLiteral("The worktree is being removed already.");
    }
    return found;
}

void SessionHost::teamWorktreesCommand(const qint64 teamId, const bool forRefresh,
                                       CommandCallback done) {
    if (!teams_ || !teams_->team(teamId))
        return done(
            {{QStringLiteral("ok"), false},
             {QStringLiteral("error_code"), QStringLiteral("team_not_found")},
             {QStringLiteral("error_message"), QStringLiteral("The team no longer exists.")}});
    QList<LeftWorktree> entries = forRefresh ? refreshWorktrees(teamId) : leftWorktrees(teamId);
    // Counted here, where the board is: the workers below know only the disk.
    QList<QStringList> freed;
    for (const LeftWorktree& entry : std::as_const(entries))
        freed.append(forRefresh ? teams_->tasksFreedByRemoving(teamId, entry.path) : QStringList{});
    const QStringList members = teams_->team(teamId)->memberSessions();
    // The idle provider processes of the team's own conversations end before a removal.
    QStringList ownProcesses;
    for (const LeftWorktree& entry : std::as_const(entries)) {
        const auto within = [&entry](const QString& where) { return standsIn(where, entry.path); };
        for (auto* adapter : providers_)
            for (const QString& id : adapter->sessionsStandingIn(within))
                if (members.contains(id))
                    ownProcesses.append(entry.path);
    }
    QThreadPool::globalInstance()->start([guard = QPointer<SessionHost>(this), entries,
                                          ownProcesses, freed, forRefresh,
                                          done = std::move(done)]() mutable {
        const auto processes = faifocode::git::processFolders();
        QList<team_git::WorktreeFacts> facts(entries.size());
        // Each one waits on git and walks its folder: a few at once.
        QThreadPool reads;
        reads.setMaxThreadCount(4);
        for (qsizetype i = 0; i < entries.size(); ++i)
            reads.start([&, i] {
                const LeftWorktree& entry = entries.at(i);
                facts[i] = team_git::readWorktree(entry.repository, entry.path,
                                                  ownProcesses.contains(entry.path) ? nullptr
                                                                                    : &processes);
            });
        reads.waitForDone();
        QJsonArray worktrees;
        for (qsizetype i = 0; i < entries.size(); ++i) {
            const LeftWorktree& entry = entries.at(i);
            const team_git::WorktreeFacts& read = facts.at(i);
            QJsonObject row{
                {QStringLiteral("path"), entry.path},
                {QStringLiteral("branch"), read.branch.isEmpty() ? entry.branch : read.branch},
                {QStringLiteral("task_id"), entry.taskId},
                {QStringLiteral("task_state"), entry.taskState},
                {QStringLiteral("title"), entry.title},
                {QStringLiteral("session_ids"), QJsonArray::fromStringList(entry.sessions)},
                {QStringLiteral("size_bytes"), read.sizeBytes},
                {QStringLiteral("uncommitted"), read.uncommitted},
                {QStringLiteral("unpushed"), read.unpushed},
                {QStringLiteral("blocked"), entry.blocked.isEmpty() ? read.blocked : entry.blocked},
                {QStringLiteral("mark"), read.mark}};
            if (forRefresh)
                row.insert(QStringLiteral("frees_task_ids"),
                           QJsonArray::fromStringList(freed.at(i)));
            worktrees.append(row);
        }
        QMetaObject::invokeMethod(
            guard,
            [done = std::move(done), worktrees] {
                done({{QStringLiteral("ok"), true}, {QStringLiteral("worktrees"), worktrees}});
            },
            Qt::QueuedConnection);
    });
}

} // namespace faifocode::daemon
