#include "app/ConversationRepository.h"
#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"
#include "teams/TeamDirectory.h"

#include "machine/MachineComposition.h"
#include "machine/MachineWorkspaceView.h"

#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/RepositoryRouter.h"
#include "workspace/SidebarRepositoryNames.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QStatusBar>
#include <QTimer>
#include <QtConcurrentRun>

#include <algorithm>
#include <cstdio>

namespace faifocode {
namespace {
QString normalizedPath(const QString& path) {
    if (path.isEmpty()) {
        return {};
    }
    const QFileInfo file(path);
    const QString canonical = file.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? file.absoluteFilePath() : canonical);
}

} // namespace

QString MainWindow::activeSidebarRepository() const {
    if (machine_.isRemote()) {
        // ADR 0144: the machine's own worktree list, as in sidebarRepositoryForPath().
        const bool open = agentWorkspace_ != nullptr && !agentWorkspace_->activePath().isEmpty();
        const QString path =
            gitPathForWindow(open ? agentWorkspace_->executionPath() : workspaceRoot_);
        return machineRepositoryByWorktree_.value(path, path);
    }
    if (agentWorkspace_ != nullptr && !agentWorkspace_->activePath().isEmpty()) {
        const auto execution = agentWorkspace_->executionPath();
        // A conversation outlives its checkout. Keep its acknowledged repository
        // identity when the linked .git pointer disappears with that checkout.
        const auto remembered = sidebarRepositoryByPath_.value(normalizedPath(execution));
        if (!QFileInfo(execution).isDir() && !remembered.isEmpty())
            return remembered;
        return conversationRepositoryRoot(execution);
    }
    return conversationRepositoryRoot(repositoryDisplayRoot_.isEmpty() ? workspaceRoot_
                                                                       : repositoryDisplayRoot_);
}

void MainWindow::scheduleSidebarRefresh(const bool repositoriesChanged) {
    sidebarRepositoriesStale_ = sidebarRepositoriesStale_ || repositoriesChanged;
    if (sidebarRefreshPending_)
        return;
    sidebarRefreshPending_ = true;
    // Agent activity arrives in bursts; rebuild the sidebar once per event-loop turn.
    QTimer::singleShot(0, this, [this] {
        sidebarRefreshPending_ = false;
        refreshSidebarRepositories();
    });
}

QString MainWindow::sidebarRepositoryForPath(const QString& path) {
    if (machine_.isRemote()) {
        // ADR 0144: the machine's own worktree list; the path is never looked up on This Mac.
        const QString clean = path.isEmpty() ? QString{} : QDir::cleanPath(path);
        return machineRepositoryByWorktree_.value(clean, clean);
    }
    const QString normalized = normalizedPath(path);
    const auto cached = sidebarRepositoryByPath_.constFind(normalized);
    if (cached != sidebarRepositoryByPath_.cend())
        return *cached;
    if (!QFileInfo(normalized).isDir()) {
        // A deleted worktree keeps its conversations but no longer names its repository.
        // Attach it to the repository that contains it or that it was named after
        // ("<repo>/.claude/worktrees/x", "<repo>-feature"); otherwise leave it out.
        QString owner;
        const QString missing = followJunctions(normalized);
        for (const QString& root : std::as_const(sidebarRepositoryRoots_)) {
            const bool nested = missing.startsWith(root + QLatin1Char('/'));
            const bool sibling =
                QFileInfo(root).absolutePath() == QFileInfo(missing).absolutePath() &&
                QFileInfo(missing).fileName().startsWith(QFileInfo(root).fileName() +
                                                         QLatin1Char('-'));
            if ((nested || sibling) && root.size() > owner.size())
                owner = root;
        }
        return owner;
    }
    // Prefer the persisted metadata cache (no Git on the UI thread). The Git worktree list is
    // only a fallback: right after switching repositories it still describes the previous one.
    const QString root =
        conversationRepositoryRoot(RepositoryRouter::cachedRepositoryRoot(normalized));
    if (!root.isEmpty()) {
        sidebarRepositoryByPath_.insert(normalized, root);
        return root;
    }
    // Execution switches already validate an exact Git root. Resolve its .git pointer
    // synchronously (no process) so header/sidebar update in the same event-loop turn.
    if (QFileInfo(QDir(normalized).filePath(".git")).exists()) {
        const auto exactRoot = conversationRepositoryRoot(normalized);
        sidebarRepositoryByPath_.insert(normalized, exactRoot);
        return exactRoot;
    }
    for (const GitWorktree& worktree : std::as_const(worktrees_)) {
        if (normalizedPath(worktree.path) == normalized)
            return activeSidebarRepository();
    }
    // Unknown to both: resolve with Git off the UI thread, then regroup. Without this a
    // repository's conversation count depended on whether that repository was open.
    if (!sidebarRepositoryLookups_.contains(normalized)) {
        sidebarRepositoryLookups_.insert(normalized);
        auto* lookup = new QFutureWatcher<QString>(this);
        connect(lookup, &QFutureWatcher<QString>::finished, this, [this, lookup, normalized] {
            const QString resolved = conversationRepositoryRoot(lookup->result());
            if (!resolved.isEmpty()) {
                sidebarRepositoryByPath_.insert(normalized, resolved);
                scheduleSidebarRefresh();
            }
            lookup->deleteLater();
        });
        lookup->setFuture(QtConcurrent::run(&repositoryLookupPool_, [normalized] {
            return RepositoryRouter::repositoryRoot(normalized);
        }));
    }
    return {};
}

void MainWindow::refreshSidebarRepositories() {
    // FAIFOCODE_SIDEBAR_TRACE=1: one stderr line per refresh, for the large-workspace benchmark.
    static const bool trace = qEnvironmentVariableIsSet("FAIFOCODE_SIDEBAR_TRACE");
    QElapsedTimer timer;
    if (trace)
        timer.start();
    if (machine_.isRemote()) {
        // While the Relay stands in, the section lists what it says.
        if (!sidebarInWindow_ || !sectionViaRelay(machine_.id))
            refreshMachineSidebar();
        return;
    }
    // ADR 0119: the selected machine's lists, never This Mac's. This Mac's are still read, for
    // Attention.
    const bool showsThisMac = selectedMachineId_ == QStringLiteral("local");
    const QVector<SidebarRepository> picked = !showsThisMac && machines_ != nullptr
                                                  ? machines_->sidebarRepositories()
                                                  : QVector<SidebarRepository>{};
    // A machine with a section of its own never takes this computer's place.
    const bool inSection = !showsThisMac && sidebarInWindow_ && sectionViaRelay(selectedMachineId_);
    if (!showsThisMac && !inSection)
        host_->setRepositories(this, picked);
    publishPickedMachine(picked);
    emit relayViewChanged();
    const QString activeRepository = activeSidebarRepository();
    if (sidebarRepositoriesStale_) {
        // Keep path-to-repository mappings: a worktree never changes repository.
        sidebarRepositoriesStale_ = false;
        sidebarRepositoryRoots_.clear();
        for (const QString& root : RepositoryRouter::cachedRecentRepositories()) {
            const QString normalized = conversationRepositoryRoot(root);
            if (!normalized.isEmpty() && isSidebarRepository(normalized) &&
                !sidebarRepositoryRoots_.contains(normalized))
                sidebarRepositoryRoots_.append(normalized);
        }
    }
    // SidebarRepositoryList keeps pin/name order across conversation and team updates.
    QStringList roots;
    for (const QString& root : std::as_const(sidebarRepositoryRoots_)) {
        if (!roots.contains(root))
            roots.append(root);
    }
    // Conversations are stored per worktree. Group them under their repository so the
    // sidebar reads repository > conversation, with the worktree carried by each row.
    QHash<QString, QVariantList> conversationsByRepository;
    QHash<QString, QString> navigationRoots;
    const auto navigationRoot = [&navigationRoots](const QString& path) {
        auto it = navigationRoots.constFind(path);
        return it == navigationRoots.cend()
                   ? *navigationRoots.insert(path, sidebarRepositoryKey(path))
                   : *it;
    };
    // T-92: the open conversation's group is the highlighted one, also after it switched to a
    // worktree of another repository.
    QString selectedRepository;
    bool selectedGroupFound = false;
    // Whether the open transcript's conversation has a row. Its group is where it was created,
    // so the repository of the worktree it runs in adds no group of its own.
    bool openConversationListed = false;
    if (agentManager_ != nullptr) {
        // The transcript may show a worktree other than the open folder (a deleted worktree
        // opened as history). Selection follows the transcript in every mode, so opening
        // Files or Source Control never highlights another conversation.
        const QString transcriptPath =
            agentWorkspace_ != nullptr ? agentWorkspace_->activePath() : QString{};
        const QString currentWorktree =
            gitPathForWindow(transcriptPath.isEmpty() ? workspaceRoot_ : transcriptPath);
        const QString shownWorktree = gitPathForWindow(shownConversationWorktree());
        QStringList paths = agentManager_->conversationPaths().values();
        // A stable order: moving the open worktree first would reshuffle rows on every click.
        std::sort(paths.begin(), paths.end());
        for (const QString& path : std::as_const(paths)) {
            // T-92: grouped by where it was created (`path`, the daemon's conversation_path,
            // written once), not the worktree it runs in now: switching worktree or repository
            // changes Source Control, Files and the composer's label, never the row's group.
            // Resolved once per worktree: it touches the file system.
            for (const QVariant& value : agentManager_->conversations(path)) {
                QVariantMap conversation = value.toMap();
                if (sidebarRemovals_.conversations.contains(
                        conversation.value(QStringLiteral("id")).toString()))
                    continue;
                // The daemon keeps the path a repository had when the conversation began. A
                // repository that moved and left a link there resolves to the group it has now.
                const auto fallback =
                    conversation.value(QStringLiteral("sidebarRepositoryFallback")).toString();
                const QString repository =
                    conversation.value(QStringLiteral("sidebarRepositoryKnown")).toBool()
                        ? navigationRoot(conversation.value(QStringLiteral("sidebarRepositoryPath"))
                                             .toString())
                    : fallback.isEmpty() ? sidebarRepositoryForPath(path)
                                         : navigationRoot(fallback);
                const bool selected = path == currentWorktree &&
                                      conversation.value(QStringLiteral("active")).toBool();
                // Activating a worktree creates an untitled placeholder. Keep those hidden so
                // review and detached worktrees do not add a row. A conversation the user
                // created, including one that owns a linked worktree, stays listed before the
                // first turn.
                if (!conversation.value(QStringLiteral("started")).toBool() &&
                    !conversation.value(QStringLiteral("running")).toBool() &&
                    conversation.value(QStringLiteral("title")).toString() ==
                        QStringLiteral("New conversation") &&
                    !conversation.value(QStringLiteral("ownsWorktree")).toBool() &&
                    !conversation.value(QStringLiteral("listed")).toBool())
                    continue;
                if (path == currentWorktree)
                    openConversationListed = true;
                conversation.insert(QStringLiteral("path"), path);
                conversation.insert(QStringLiteral("selected"), selected);
                conversation.insert(QStringLiteral("viewed"),
                                    path == shownWorktree &&
                                        conversation.value(QStringLiteral("active")).toBool());
                if (selected) {
                    selectedRepository = repository;
                    selectedGroupFound = true;
                }
                conversationsByRepository[repository].append(conversation);
                if (!roots.contains(repository))
                    roots.append(repository);
            }
        }
    }

    // An open folder with no listed conversation still shows its repository. A listed
    // conversation running in another repository's worktree, such as a team member's task
    // checkout, did not: that repository's empty group came and went with each selection.
    if (!openConversationListed && !activeRepository.isEmpty() &&
        isSidebarRepository(activeRepository) && !roots.contains(activeRepository))
        roots.append(activeRepository);

    // Placement is independent of a team's mutable execution repository (ADR 0123).
    const QHash<QString, QList<QJsonObject>> sidebarTeams =
        teams_ != nullptr && teams_->hasTeams() ? teams_->sidebarTeamsByRepository()
                                                : QHash<QString, QList<QJsonObject>>{};
    for (auto it = sidebarTeams.cbegin(); it != sidebarTeams.cend(); ++it)
        if (!roots.contains(it.key()))
            roots.append(it.key());
    // Members stay under their team, whichever execution worktree a task gives them.
    QHash<QString, QVector<SidebarTeam>> teamsByRepository;
    for (const QString& root : std::as_const(roots)) {
        auto folders = takeSidebarTeams(root, sidebarTeams, conversationsByRepository);
        folders.removeIf(
            [this](const SidebarTeam& team) { return sidebarRemovals_.teams.contains(team.id); });
        for (const auto& team : folders)
            for (const auto& member : team.members)
                if (member.toMap().value(QStringLiteral("selected")).toBool()) {
                    selectedRepository = root;
                    selectedGroupFound = true;
                }
        teamsByRepository.insert(root, folders);
    }
    QVector<SidebarRepository> repositories;
    repositories.reserve(roots.size());
    for (const QString& root : std::as_const(roots)) {
        if (removedSidebarRepositories_.contains(root) ||
            sidebarRemovals_.repositories.contains(root))
            continue;
        // A folder that is gone and holds no row of its own: its members are listed under their
        // team, in the repository the team works in.
        if (!root.isEmpty() && conversationsByRepository.value(root).isEmpty() &&
            teamsByRepository.value(root).isEmpty() && !QFileInfo::exists(root))
            continue;
        repositories.append(
            {.path = root,
             .name = root.isEmpty() ? tr("Other conversations") : QFileInfo(root).fileName(),
             .active = root == (selectedGroupFound ? selectedRepository : activeRepository),
             .conversations = conversationsByRepository.value(root),
             .teams = teamsByRepository.value(root),
             .pinnable = !root.isEmpty()});
    }
    distinguishSidebarRepositoryNames(repositories);
    markMissingSidebarRepositories(repositories);
    if (inSection) {
        // What is open is the other machine's: no row of this computer is selected.
        for (SidebarRepository& repository : repositories) {
            repository.active = false;
            for (QVariant& value : repository.conversations) {
                QVariantMap conversation = value.toMap();
                conversation.insert(QStringLiteral("selected"), false);
                value = conversation;
            }
        }
    }
    if (showsThisMac || inSection) {
        // A team hidden while its deletion is asked is not gone: it keeps its folds.
        sidebarList()->setTeamsListed(teams_ != nullptr && teams_->isListed() &&
                                      sidebarRemovals_.teams.isEmpty());
        host_->setRepositories(this, repositories);
        updateTeamRoles();
    }
    publishAttention(repositories);
    presentAttention();
    if (trace) {
        qsizetype conversations = 0;
        for (const SidebarRepository& repository : std::as_const(repositories))
            conversations += repository.conversations.size();
        std::fprintf(
            stderr, "FAIFOCODE_SIDEBAR_REFRESH ms=%.2f repositories=%lld conversations=%lld\n",
            double(timer.nsecsElapsed()) / 1e6, static_cast<long long>(repositories.size()),
            static_cast<long long>(conversations));
    }
}

void MainWindow::openSidebarConversation(const QString& worktreePath,
                                         const QString& conversationId) {
    if (selectedMachineId_ != QStringLiteral("local")) {
        // A remote row names a host path or a Relay id; it is never resolved on This Mac.
        setMachineWorkspaceVisible(true);
        if (machines_->shown() && !conversationId.isEmpty())
            machines_->existingView()->openConversation(conversationId);
        return;
    }
    if (machine_.isRemote()) {
        // ADR 0144: a path on the machine. The daemon says whether its worktree still exists.
        const QString path = QDir::cleanPath(worktreePath);
        if (worktreePath.isEmpty() || conversationId.isEmpty())
            return;
        setAgentWorkspaceVisible(true);
        navigatingConversationId_ = conversationId;
        if (path != QDir::cleanPath(workspaceRoot_))
            openWorkspaceFolder(path, false);
        navigatingConversationId_.clear();
        if (agentWorkspace_ != nullptr)
            agentWorkspace_->setActivePath(path);
        if (agentManager_ != nullptr) {
            agentManager_->activate(path, true, conversationId);
            agentManager_->selectConversation(path, conversationId);
        }
        scheduleSidebarRefresh();
        return;
    }
    const QString path = normalizedPath(worktreePath);
    if (path.isEmpty() || conversationId.isEmpty())
        return;
    // The sidebar spans repositories, so navigation stays in this window.
    setAgentWorkspaceVisible(true);
    if (!QFileInfo(path).isDir()) {
        // A deleted worktree keeps its history: open it read-only instead of as a folder. Its
        // repository still opens, so Files, Source Control and Atlas show the repository the
        // sidebar selected rather than whichever was open before.
        const QString repository = sidebarRepositoryForPath(path);
        if (!repository.isEmpty() && repository != activeSidebarRepository()) {
            const bool suppressRestore = suppressWorkspaceRestore_;
            suppressWorkspaceRestore_ = true;
            openFolder(repository);
            suppressWorkspaceRestore_ = suppressRestore;
            setAgentWorkspaceVisible(true);
        }
        if (agentWorkspace_ != nullptr)
            agentWorkspace_->setActivePath(path);
        if (agentManager_ != nullptr) {
            agentManager_->activate(path, true, conversationId);
            agentManager_->selectConversation(path, conversationId);
        }
        statusBar()->showMessage(QStringLiteral("Worktree missing. The agent continues from the "
                                                "repository's main worktree."),
                                 7000);
        scheduleSidebarRefresh();
        return;
    }
    if (path != normalizedPath(workspaceRoot_)) {
        // Opening another repository restores its saved workspace state, which can switch to
        // Explorer or Source Control, or to a different worktree and conversation. The sidebar
        // asked for this conversation, so skip that restore.
        const bool suppressRestore = suppressWorkspaceRestore_;
        suppressWorkspaceRestore_ = true;
        // Activating the worktree opens this conversation, not the one it had open.
        navigatingConversationId_ = conversationId;
        if (sidebarRepositoryForPath(path) == activeSidebarRepository())
            switchToWorktree(path);
        else
            openFolder(path);
        navigatingConversationId_.clear();
        suppressWorkspaceRestore_ = suppressRestore;
        // Whatever navigation showed, a conversation opens in the Agent Workspace.
        setAgentWorkspaceVisible(true);
    }
    if (agentManager_ != nullptr)
        agentManager_->selectConversation(path, conversationId);
}

} // namespace faifocode
