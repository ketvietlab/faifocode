// ADR 0114 §6: the task side of teams in the session runtime — the task's worktree, the
// owner's conversation, team messages, and the teams.tasks/1 requests.
#include "runtime/SessionHost.h"
#include "teams/TeamPlanningView.h"

#include "runtime/TeamSddSnapshot.h"
#include "runtime/WorkspacePullRequests.h"

#include "protocol/DaemonProtocol.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/TeamGit.h"
#include "runtime/TeamPullRequestStreams.h"
#include "runtime/TeamPullRequests.h"
#include "runtime/TeamRepositoryOrigins.h"
#include "teams/TeamBranchNames.h"
#include "teams/TeamCompletionPolicy.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QUuid>

#include <algorithm>

namespace faifocode::daemon {
namespace {

QJsonObject refused(const QString& code, const QString& message) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), code},
            {QStringLiteral("error_message"), message}};
}

QStringList strings(const QJsonValue& value) {
    QStringList result;
    for (const auto& item : value.toArray())
        result.append(item.toString());
    return result;
}

} // namespace

std::optional<teams::TaskWorktree>
SessionHost::createTaskWorktree(const teams::Team& team, const teams::Task& task, QString* error) {
    teams::WorktreeAnswer answer = team_git::createWorktree(team, task);
    *error = answer.error;
    return answer.worktree;
}

// T-90: a short local git check (no fetch), on the caller's thread like conversationRepository.
teams::RepositoryCheck SessionHost::checkRepository(const QString& path,
                                                    const QString& integrationBranch) const {
    return team_git::checkRepository(path, integrationBranch);
}

// T-93: answered from the last listing of the repository's branches, never by git on the
// event loop (a slow git would hold every reply). The listing is asked again on its own thread
// when it is missing or old, and an old one still answers meanwhile. Teams' repositories are
// listed when the teams load; until a repository's first listing arrives the answer is unknown,
// the task's history says so, and the worktree's creation, which runs git off this thread
// anyway, checks the name for good. An empty `branch` only asks for the listing.
std::optional<bool> SessionHost::branchTaken(const QString& repository,
                                             const QString& branch) const {
    if (repository.isEmpty())
        return std::nullopt;
    BranchNames& known = branchNames_[repository];
    const QDateTime now = QDateTime::currentDateTimeUtc();
    if (!known.reading && (!known.read.isValid() || known.read.msecsTo(now) > branchNamesAgeMs)) {
        known.reading = true;
        auto* self = const_cast<SessionHost*>(this);
        self->teamBranchNames_.start([guard = QPointer<SessionHost>(self), repository]() {
            const auto names = team_git::branchNames(repository);
            QMetaObject::invokeMethod(
                guard,
                [guard, repository, names] {
                    if (!guard)
                        return;
                    BranchNames& entry = guard->branchNames_[repository];
                    entry.reading = false;
                    if (!names)
                        return;
                    entry.names = *names;
                    entry.read = QDateTime::currentDateTimeUtc();
                },
                Qt::QueuedConnection);
        });
    }
    if (!known.read.isValid() || branch.isEmpty())
        return std::nullopt;
    return teams::branch_names::clashesWithAny(branch, known.names);
}

// A prepared command's git runs on the thread of the team's other questions, in their order.
void SessionHost::askWorktree(const teams::Team& team, const teams::Task& task,
                              teams::WorktreeDone done) {
    teamGit_.start([guard = QPointer<SessionHost>(this), team, task, busy = checkoutUse(),
                    done = std::move(done)]() mutable {
        teams::WorktreeAnswer answer;
        // Only a failed fetch holds the assignment: a task starts from origin's integration
        // branch, whatever the user's own checkout of the local branch holds.
        const teams::Team scope = teams::taskScope(team, task);
        if (team_git::fetchIntegration(scope) == team_git::IntegrationFetch::failed)
            answer.error =
                QStringLiteral("Could not fetch origin/%1. Check the remote and try again.")
                    .arg(scope.integrationBranch);
        else
            (void)team_git::syncLocalIntegration(scope, *busy);
        if (answer.error.isEmpty() && task.branch.isEmpty())
            answer = team_git::createWorktree(team, task);
        QMetaObject::invokeMethod(
            guard,
            [guard, done = std::move(done), answer] {
                // A failed fetch refuses the assignment, which says so to whoever asked. It says
                // nothing about the leader's own checkout.
                if (guard)
                    done(answer);
            },
            Qt::QueuedConnection);
        if (!answer.worktree)
            return;
        // Read after the answer, which it must not hold up, and before the git that moves the
        // owner's conversation there: the assignment is sent after that and says what runs.
        auto plan = std::make_shared<setup::SetupPlan>(setup::buildPlan(
            {.worktree = answer.worktree->worktree, .baseCommit = answer.worktree->baseCommit}));
        QMetaObject::invokeMethod(
            guard,
            [guard, plan = std::move(plan)] {
                if (guard && guard->managedTasks_)
                    guard->managedTasks_->keepTeamSetup(plan);
            },
            Qt::QueuedConnection);
    });
}

void SessionHost::askHandoff(const teams::Team& team, const teams::Task& task,
                             teams::HandoffDone done) {
    teamGit_.start(
        [guard = QPointer<SessionHost>(this), team, task, done = std::move(done)]() mutable {
            teams::HandoffFacts facts = team_git::handoff(team, task);
            QMetaObject::invokeMethod(
                guard, [done = std::move(done), facts = std::move(facts)] { done(facts); },
                Qt::QueuedConnection);
        });
}

QJsonObject SessionHost::pointRequest(const QString& sessionId, const QString& worktree) const {
    const auto it = sessions_.constFind(sessionId);
    return QJsonObject{
        {QStringLiteral("protocol_version"), protocol::currentVersion},
        {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {QStringLiteral("message_type"), QStringLiteral("session.worktree.switch")},
        {QStringLiteral("sent_at"), protocol::timestamp()},
        {QStringLiteral("session_id"), sessionId},
        {QStringLiteral("session_generation"), it->stored.generation},
        {QStringLiteral("payload"),
         QJsonObject{{QStringLiteral("worktree_path"), worktree},
                     {QStringLiteral("expected_context_revision"), it->stored.contextRevision}}}};
}

namespace {

QString pointError(const QJsonObject& result) {
    return result.value(QStringLiteral("ok")).toBool()
               ? QString{}
               : result.value(QStringLiteral("error_message")).toString();
}

} // namespace

QString SessionHost::pointConversationAt(const QString& sessionId, const QString& worktree) {
    const auto it = sessions_.constFind(sessionId);
    if (it == sessions_.cend())
        return QStringLiteral("The conversation no longer exists.");
    if (QDir::cleanPath(it->stored.worktreePath) == QDir::cleanPath(worktree))
        return {};
    return pointError(switchWorktree(pointRequest(sessionId, worktree)));
}

// T-28: the checks that need no git run here, git runs on the team's git thread, and the
// switch is checked again and stored here once git answers: the session may have changed.
void SessionHost::askPointConversationAt(const QString& sessionId, const QString& worktree,
                                         teams::PointDone done, std::function<bool()> canSwitch) {
    const auto it = sessions_.constFind(sessionId);
    if (it == sessions_.cend()) {
        done(QStringLiteral("The conversation no longer exists."));
        return;
    }
    if (QDir::cleanPath(it->stored.worktreePath) == QDir::cleanPath(worktree)) {
        done({});
        return;
    }
    Session* session = nullptr;
    QString target;
    if (const QJsonObject refused =
            switchRefusal(pointRequest(sessionId, worktree), &session, &target);
        !refused.isEmpty()) {
        done(pointError(refused));
        return;
    }
    teamGit_.start([guard = QPointer<SessionHost>(this), sessionId, worktree, target,
                    done = std::move(done), canSwitch = std::move(canSwitch)]() mutable {
        WorktreeFacts facts = worktreeFacts(target);
        QMetaObject::invokeMethod(
            guard,
            [guard, sessionId, worktree, target, facts = std::move(facts), done = std::move(done),
             canSwitch = std::move(canSwitch)] {
                if (canSwitch && !canSwitch()) {
                    done(QStringLiteral("The team assignment can no longer move its checkout."));
                    return;
                }
                if (!guard->sessions_.contains(sessionId)) {
                    done(QStringLiteral("The conversation no longer exists."));
                    return;
                }
                const QJsonObject request = guard->pointRequest(sessionId, worktree);
                Session* current = nullptr;
                QString again;
                if (const QJsonObject refused = guard->switchRefusal(request, &current, &again);
                    !refused.isEmpty()) {
                    done(pointError(refused));
                    return;
                }
                if (again != target) {
                    done(QStringLiteral("The worktree changed while git was asked."));
                    return;
                }
                done(pointError(
                    guard->finishSwitch(*current, target, facts,
                                        request.value(QStringLiteral("message_id")).toString())));
            },
            Qt::QueuedConnection);
    });
}

bool SessionHost::worktreeExists(const QString& worktree) const {
    return QFileInfo(worktree).isDir();
}

std::optional<bool> SessionHost::hasUncommittedWork(const QString& worktree) const {
    return team_git::hasUncommittedWork(worktree);
}

std::optional<teams::TaskDiff> SessionHost::taskDiff(const teams::Team& team,
                                                     const teams::Task& task) const {
    return team_git::taskDiff(team, task);
}

// A review's diff is read on the thread of the team's other questions to git.
void SessionHost::askDiff(const teams::Team& team, const teams::Task& task,
                          teams::TaskDiffDone done) {
    teamGit_.start(
        [guard = QPointer<SessionHost>(this), team, task, done = std::move(done)]() mutable {
            (void)team_git::fetchIntegration(teams::taskScope(team, task));
            std::optional<teams::TaskDiff> diff = team_git::taskDiff(team, task);
            QMetaObject::invokeMethod(
                guard, [done = std::move(done), diff = std::move(diff)] { done(diff); },
                Qt::QueuedConnection);
        });
}

QString SessionHost::taskCommit(const teams::Team& team, const teams::Task& task) const {
    return team_git::taskCommit(team, task);
}

std::optional<bool> SessionHost::branchExists(const teams::Team& team,
                                              const teams::Task& task) const {
    return team_git::branchExists(team, task);
}

std::optional<QString> SessionHost::ownHead(const teams::Team& team,
                                            const teams::Task& task) const {
    return team_git::ownHead(team, task);
}

std::optional<bool> SessionHost::isMerged(const teams::Team& team, const teams::Task& task) const {
    return team_git::isMerged(team, task);
}

// The daemon's own checks ask git on another thread: a slow repository holds no client and no
// other conversation. The team and the tasks are copies; the answer comes back queued.
void SessionHost::askTasks(const teams::Team& team, const QList<teams::Task>& tasks,
                           const teams::TaskQuestion question, teams::TaskFactsDone done) {
    teamGit_.start([guard = QPointer<SessionHost>(this), team, tasks, question,
                    done = std::move(done)]() mutable {
        QHash<QString, teams::TaskFacts> facts = team_git::facts(team, tasks, question);
        QMetaObject::invokeMethod(
            guard, [done = std::move(done), facts = std::move(facts)] { done(facts); },
            Qt::QueuedConnection);
    });
}

namespace {
// `origin` gives a repository's origin and is asked once for each repository.
team_pull_requests::MonitoredBranches
monitoredBranches(const teams::Team& team, const std::function<QString(const QString&)>& origin,
                  const QStringList& urls = {}) {
    team_pull_requests::MonitoredBranches branches;
    QHash<QString, QString> origins;
    for (const auto& task : team.tasks) {
        if (task.state == teams::state::done || task.branch.isEmpty() ||
            (!urls.isEmpty() && !urls.contains(task.pullRequest.trimmed())))
            continue;
        const QString route = TeamPullRequestStreams::route(task.pullRequest.trimmed());
        if (route.isEmpty())
            continue;
        const auto scope = teams::taskScope(team, task);
        if (!origins.contains(scope.repository))
            origins.insert(scope.repository, origin(scope.repository));
        if (origins.value(scope.repository) == teams::completion::repositoryId(route))
            branches.insert(route, {.branch = task.branch, .integration = scope.integrationBranch});
    }
    return branches;
}

// The repositories whose origin monitoredBranches() needs.
QStringList monitoredRepositories(const teams::Team& team) {
    QStringList repositories;
    (void)monitoredBranches(team, [&repositories](const QString& repository) {
        repositories.append(repository);
        return QString{};
    });
    return repositories;
}
} // namespace

// Runs whenever a team changes, so the event loop never waits for git here: a worker reads the
// origins, and the answer is applied to the team as it is by then.
void SessionHost::watchPullRequests(const teams::Team& team) {
    const QStringList repositories = monitoredRepositories(team);
    if (repositories.isEmpty()) {
        if (pullRequestStreams_)
            pullRequestStreams_->watch(team.id, {});
        return;
    }
    if (pullRequestOriginReads_.contains(team.id))
        return;
    pullRequestOriginReads_.insert(team.id);
    teamGit_.start([guard = QPointer<SessionHost>(this), id = team.id, repositories,
                    reader = pullRequestOrigins_, stopping = teamRemoteStopping_] {
        QHash<QString, QString> origins;
        for (const QString& repository : repositories) {
            if (stopping->load())
                return;
            origins.insert(repository, reader->origin(repository));
        }
        QMetaObject::invokeMethod(
            guard, [guard, id, origins] { guard->pullRequestOriginsRead(id, origins); },
            Qt::QueuedConnection);
    });
}

void SessionHost::pullRequestOriginsRead(const qint64 teamId,
                                         const QHash<QString, QString>& origins) {
    pullRequestOriginReads_.remove(teamId);
    const teams::Team* team = teams_ ? teams_->team(teamId) : nullptr;
    if (!team)
        return;
    // A task that joined during the read may be in a repository it did not cover.
    const QStringList repositories = monitoredRepositories(*team);
    if (std::any_of(repositories.cbegin(), repositories.cend(),
                    [&origins](const QString& path) { return !origins.contains(path); })) {
        watchPullRequests(*team);
        return;
    }
    const auto branches =
        monitoredBranches(*team, [&origins](const QString& path) { return origins.value(path); });
    const QSet<QString> routes(branches.keyBegin(), branches.keyEnd());
    if (pullRequestStreams_ || !routes.isEmpty())
        githubStreams()->watch(teamId, routes);
}

TeamPullRequestStreams* SessionHost::githubStreams() {
    if (!pullRequestStreams_) {
        pullRequestStreams_ = new TeamPullRequestStreams(
            [this](qint64 teamId, const QString& route) {
                if (teams_)
                    teams_->wakePullRequest(teamId, route);
            },
            this);
    }
    return pullRequestStreams_;
}

// ADR 0118: the remote is asked on its own worker, bounded per request and per batch, so a
// slow network holds no question to git and no client. The repositories' origins are read there
// too.
void SessionHost::askPullRequests(const teams::Team& team, const QStringList& urls,
                                  teams::PullRequestsDone done) {
    QList<workspace_pull_requests::Link> links;
    if (workspacePullRequests_.contains(QStringLiteral("team:") + QString::number(team.id))) {
        links = workspace_pull_requests::teamLinks(team);
        links.removeIf([&urls](const auto& link) { return !urls.contains(link.url); });
    }
    teamRemote_.start([guard = QPointer<SessionHost>(this), team, urls, links = std::move(links),
                       origins = pullRequestOrigins_, runs = workflowRuns_,
                       stopping = teamRemoteStopping_, done = std::move(done)]() mutable {
        const auto branches = monitoredBranches(
            team,
            [&origins, &stopping](const QString& path) {
                return stopping->load() ? QString{} : origins->origin(path);
            },
            urls);
        const auto pinned = workspace_pull_requests::pinLinks(links);
        const auto readAt = QDateTime::currentDateTimeUtc();
        QHash<QString, teams::PullRequestFact> facts = team_pull_requests::ask(
            team.repository, urls, {}, {}, stopping.get(), branches, runs.get());
        // The plan's answer is compared with the origin, which is read here too.
        if (const auto plan = facts.find(team.planPullRequest);
            plan != facts.end() && team.planningPullRequestOpen() && !stopping->load()) {
            const teams::Task task{.id = QStringLiteral("plan"), .branch = team.planBranch()};
            plan->originRepository = teams::taskScope(team, task).repository;
            plan->originId = origins->read(plan->originRepository);
            if (!team.planSdd.isEmpty())
                team_git::attachSddMerge(team, *plan);
        }
        for (const auto& task : team.tasks) {
            if (task.state != teams::state::ready || stopping->load())
                continue;
            const auto fact = facts.find(task.pullRequest.trimmed());
            if (fact != facts.end())
                team_git::attachSddArchive(team, task, *fact);
        }
        const auto rows = workspace_pull_requests::project(pinned, facts, readAt);
        QMetaObject::invokeMethod(
            guard,
            [guard, team, urls, rows, done = std::move(done), facts = std::move(facts)] {
                guard->updateWorkspaceTeamPullRequests(team, urls, rows);
                done(facts);
            },
            Qt::QueuedConnection);
    });
}

// T-3: the pull request opened from each task's branch, on the same worker and bounds.
void SessionHost::askPullRequestLinks(const teams::Team& team, const QList<teams::Task>& tasks,
                                      teams::PullRequestLinksDone done) {
    QList<team_pull_requests::Lookup> lookups;
    for (const teams::Task& task : tasks) {
        const auto scope = teams::taskScope(team, task);
        lookups.append({.taskId = task.id,
                        .directory = scope.repository,
                        .branch = task.branch,
                        .integration = scope.integrationBranch});
    }
    teamRemote_.start([guard = QPointer<SessionHost>(this), lookups = std::move(lookups),
                       stopping = teamRemoteStopping_, done = std::move(done)]() mutable {
        QHash<QString, teams::PullRequestLink> links =
            team_pull_requests::findLinks(lookups, {}, {}, stopping.get());
        QMetaObject::invokeMethod(
            guard, [done = std::move(done), links = std::move(links)] { done(links); },
            Qt::QueuedConnection);
    });
}

// T-40: on the same worker as the pull request probe, bounded, so a slow network holds no
// question to git and no client.
void SessionHost::askPostReviewComment(const teams::Team& team, const teams::Task& task,
                                       const QString& body, teams::ReviewCommentDone done) {
    teamRemote_.start([guard = QPointer<SessionHost>(this),
                       directory = teams::taskScope(team, task).repository, url = task.pullRequest,
                       body, stopping = teamRemoteStopping_, done = std::move(done)]() mutable {
        teams::ReviewComment posted =
            team_pull_requests::comment(directory, url, body, {}, 30000, stopping.get());
        QMetaObject::invokeMethod(
            guard, [done = std::move(done), posted = std::move(posted)] { done(posted); },
            Qt::QueuedConnection);
    });
}

void SessionHost::teamRequestFinished(const QString& sessionId, const AgentMessageRecord& request,
                                      const QString& text, const QString& failure) {
    if (teams_ && request.kind == QStringLiteral("review"))
        teams_->reviewFinished(sessionId, request.id, text, AgentBroker::verdictHasNoFindings(text),
                               failure);
}

std::optional<review_integrity::Scope>
SessionHost::teamReviewScope(const QString& reviewerSession, const QString& requestId) const {
    if (!teams_)
        return std::nullopt;
    return teams_->reviewScope(reviewerSession, requestId);
}

void SessionHost::teamReviewTampered(const QString& reviewerSession,
                                     const AgentMessageRecord& request, const QJsonArray& changes) {
    if (teams_)
        teams_->reviewTampered(reviewerSession, request.id, changes);
}

// ADR 0114 §8: a member that asked a conversation outside its team would wait for an answer
// that never comes. Messages inside the team are the team's own and are handled there.
void SessionHost::agentMessageFailed(const AgentMessageRecord& message, const QString& reason) {
    if (message.fromSession.isEmpty()) {
        if (teams_)
            teams_->severitiesRequestFailed(message.toSession, message.id, reason);
        return;
    }
    const teams::Team* team = teams_ ? teams_->teamOf(message.fromSession) : nullptr;
    if (!team || team->member(message.toSession))
        return;
    teams_->outsideMessageFailed(message.fromSession, QLatin1Char('#') + message.toNumber, reason);
}

// The setup of a task's worktree starts with its assignment, however it was held before.
void SessionHost::prepareAssignment(const teams::TeamMessage& message,
                                    std::function<void(const QString&)> done) {
    const auto* team = teams_ ? teams_->team(message.teamId) : nullptr;
    const auto* task = team ? team->task(message.taskId) : nullptr;
    if (!managedTasks_ || !task || task->owner != message.toSession || task->worktree.isEmpty()) {
        done({});
        return;
    }
    managedTasks_->startTeamSetup(message.toSession, task->worktree, task->baseCommit,
                                  std::move(done));
}

QString SessionHost::postTeamMessage(const teams::TeamMessage& message) {
    QString id;
    const QString error = agents_->postTeamMessage(
        message.fromSession, QStringLiteral("Team %1").arg(message.teamName), message.toSession,
        message.planningAssignment ? QStringLiteral("planning_assignment") : message.kind,
        message.body, message.expectReply, &id, message.id, false, message.digestFirst,
        message.digestThrough);
    // T-1: the turn that delivers the message reads which task it is about. Delivery waits
    // for the broker's timer, so the hint is kept before any turn can take the message.
    if (error.isEmpty() && !message.taskId.isEmpty() && message.kind != "dependency_resume")
        teamWakeTasks_.insert(id, {.sessionId = message.toSession, .taskId = message.taskId});
    return error;
}

bool SessionHost::teamLimitsMessage(const AgentMessageRecord& message) const {
    const teams::Team* team = teams_ ? teams_->teamOf(message.toSession) : nullptr;
    // An empty sender is the team itself; a conversation always sends with its session id.
    return team && (message.fromSession.isEmpty() || team->member(message.fromSession));
}

bool SessionHost::teamDeliveryAllowed(const AgentMessageRecord& message) const {
    const auto* team = teams_ ? teams_->teamOf(message.toSession) : nullptr;
    if (message.kind == "planning_review" ||
        (team && team->planningDocument && message.kind == "team" &&
         team->planningRoundById(message.id)))
        return false; // A legacy Planning review or merge handoff may already be in the broker.
    return !managedPlanningAssignment(message) ||
           (planningDeliveryTask(message) && !teamAssignmentWaitsForCheckout(message));
}

bool SessionHost::refreshTeamDigest(AgentMessageRecord& message) const {
    if (message.kind != "digest" || message.digestFirst <= 0)
        return true;
    if (!teams_)
        return false;
    message.body = teams_->refreshDigest(message.toSession, message.digestFirst,
                                         message.digestThrough, &message.digestReminders);
    return !message.body.isEmpty();
}

void SessionHost::teamDigestDelivered(const AgentMessageRecord& message) {
    if (teams_)
        teams_->noteDigestReminders(message.toSession, message.digestReminders);
}

bool SessionHost::managedPlanningAssignment(const AgentMessageRecord& message) const {
    const auto* team = teams_ ? teams_->teamOf(message.toSession) : nullptr;
    return message.kind == "planning_assignment" ||
           (message.kind == "assignment" && team && team->hasManagedPlanning());
}

const teams::Task* SessionHost::planningDeliveryTask(const AgentMessageRecord& message) const {
    const auto* team = teams_ ? teams_->teamOf(message.toSession) : nullptr;
    if (!team)
        return nullptr;
    auto id = teams_->planningAssignmentTask(message.toSession, message.id);
    const auto hint = teamWakeTasks_.constFind(message.id);
    if (id.isEmpty() && hint != teamWakeTasks_.cend() && hint->sessionId == message.toSession)
        id = hint->taskId;
    const auto* task = team->task(id);
    if (!task || task->owner != message.toSession || team->planningHolds(*task) ||
        team->planningRequiresRelease(*task) ||
        !teams::TeamCoordinator::sddAssignmentMatches(*team, *task))
        return nullptr;
    return task;
}

bool SessionHost::teamAssignmentWaitsForCheckout(const AgentMessageRecord& message) const {
    if (!managedPlanningAssignment(message))
        return false;
    if (teamAssignmentWaitsForLane(message))
        return true;
    const auto* task = planningDeliveryTask(message);
    const auto session = sessions_.constFind(message.toSession);
    return task && session != sessions_.cend() && !task->worktree.isEmpty() &&
           QDir::cleanPath(task->worktree) != QDir::cleanPath(session->stored.worktreePath);
}

bool SessionHost::teamAssignmentWaitsForLane(const AgentMessageRecord& message) const {
    return managedPlanningAssignment(message) && teams_ &&
           teams_->assignmentWaitsForLaneTask(message.toSession, message.id);
}

void SessionHost::checkTeamAssignmentBranch(const AgentMessageRecord& message,
                                            std::function<void(bool)> done) {
    const auto* task = planningDeliveryTask(message);
    const auto session = sessions_.constFind(message.toSession);
    if (!task || session == sessions_.cend() ||
        session->stored.generation != message.toGeneration || task->worktree.isEmpty() ||
        task->branch.isEmpty() || teamAssignmentWaitsForCheckout(message)) {
        done(false);
        return;
    }
    teamGit_.start([guard = QPointer<SessionHost>(this), message, id = task->id,
                    path = task->worktree, branch = task->branch,
                    generation = session->stored.generation,
                    revision = session->stored.contextRevision, done = std::move(done)] {
        const auto facts = worktreeFacts(path);
        const bool matches = facts.registered && facts.branch == branch;
        QMetaObject::invokeMethod(
            guard,
            [guard, message, id, path, branch, generation, revision, matches, done] {
                if (!guard)
                    return;
                const auto* current = guard->planningDeliveryTask(message);
                const auto session = guard->sessions_.constFind(message.toSession);
                // A receipt is for this delivery attempt only, never a cached branch answer.
                done(matches && current && current->id == id && current->worktree == path &&
                     current->branch == branch && session != guard->sessions_.cend() &&
                     session->stored.generation == generation &&
                     session->stored.contextRevision == revision &&
                     !guard->teamAssignmentWaitsForCheckout(message));
            },
            Qt::QueuedConnection);
    });
}

QString SessionHost::takeTeamTurn(const QString& sessionId) {
    return teams_ ? teams_->takeMemberTurn(sessionId) : QString{};
}

QStringList SessionHost::teamMessagesForTurn(const QString& sessionId) {
    const QString digest = teams_ ? teams_->postDigestForTurn(sessionId) : QString{};
    return digest.isEmpty() ? QStringList{} : QStringList{digest};
}

void SessionHost::releaseTeamHeldMessages(const QStringList& sessionIds) {
    agents_->releaseTeamHeldMessages(sessionIds);
}

void SessionHost::holdTeamDelivery(const QString& sessionId, const bool hold) {
    agents_->holdDelivery(sessionId, hold);
}

void SessionHost::leaderHoldsChanged(const QString& leaderSession) {
    agents_->leaderHoldsChanged(leaderSession);
}

qint64 SessionHost::leaderHoldMs(const AgentMessageRecord& message) const {
    return teams_ ? teams_->leaderHoldMs(message) : 0;
}

void SessionHost::leaderMessagesHeld(const QString& sessionId) {
    if (const teams::Team* team = teams_ ? teams_->teamOf(sessionId) : nullptr)
        teams_->noteLeaderWaiting(team->id);
}

std::optional<teams::LeaderWaiting>
SessionHost::messagesWaitingForLeader(const QString& leaderSession) const {
    const auto conversation = agentConversation(leaderSession);
    if (!conversation)
        return std::nullopt;
    std::optional<teams::LeaderWaiting> waiting;
    for (const AgentMessageRecord& message : journal_->agentMessagesTo(
             leaderSession, conversation->generation, {QStringLiteral("queued")})) {
        const qint64 left = leaderHoldMs(message);
        // One that may not wait starts the turn now, with the others.
        if (left <= 0)
            return std::nullopt;
        waiting = teams::LeaderWaiting{.count = waiting ? waiting->count + 1 : 1,
                                       .leftMs = waiting ? std::min(waiting->leftMs, left) : left};
    }
    return waiting;
}

bool SessionHost::teamMessagePosted(const QString& id) const {
    return !id.isEmpty() && journal_->agentMessage(id).has_value();
}

bool SessionHost::teamMessagePending(const QString& id) const {
    const auto message = journal_->agentMessage(id);
    return message && (message->state == "queued" || message->state == "held" ||
                       message->state == "releasing");
}

void SessionHost::retryPendingTeamDelivery(const QString& sessionId) {
    agents_->checkoutReady(sessionId);
}

void SessionHost::noteInConversation(const QString& sessionId, const QJsonObject& note) {
    const auto it = sessions_.constFind(sessionId);
    if (it != sessions_.cend())
        appendAgentNotice(sessionId, it->stored.generation, note);
}

// The user's task commands that reach git: assign, hand over, and move, which reads the
// worktree when the task goes to review. handleCommand refuses what it always refused.
void SessionHost::prepareTeamTask(const QJsonObject& request, std::function<void()> then) {
    using Kind = teams::TeamCoordinator::TaskRequest::Kind;
    const QString type = request.value(QStringLiteral("message_type")).toString();
    std::optional<Kind> kind;
    if (type == QStringLiteral("team.task.assign"))
        kind = Kind::Assign;
    else if (type == QStringLiteral("team.task.handover"))
        kind = Kind::Handover;
    else if (type == QStringLiteral("team.task.move"))
        kind = Kind::Move;
    if (!kind || !teams_ || !teams_->isLoaded()) {
        then();
        return;
    }
    const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
    teams_->prepare({.kind = *kind,
                     .teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong(),
                     .taskId = payload.value(QStringLiteral("task_id")).toString(),
                     .actor = QStringLiteral("user"),
                     .owner = payload.value(QStringLiteral("owner")).toString(),
                     .reason = payload.value(QStringLiteral("reason")).toString(),
                     .to = payload.value(QStringLiteral("state")).toString()},
                    std::move(then));
}

// teams.tasks/1, for trusted local clients: the user acts on the team's tasks.
QJsonObject SessionHost::teamTaskCommand(const QString& type, const QJsonObject& request) {
    const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    const QString taskId = payload.value(QStringLiteral("task_id")).toString();
    const auto answer = [&](const teams::TeamResult& result, const QString& id) {
        if (!result.ok())
            return refused(result.error->code, result.error->message);
        const teams::Team* team = teams_->team(result.teamId);
        const teams::Task* task = team ? team->task(id) : nullptr;
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("team"), team ? teams_->teamJson(*team) : QJsonObject{}},
            {QStringLiteral("task"), task ? teams::taskPageJson(*task) : QJsonObject{}}};
    };
    const teams::Team* team = teams_->team(teamId);
    if (!team)
        return refused(QStringLiteral("team_not_found"),
                       QStringLiteral("The team no longer exists."));
    const QString user = QStringLiteral("user");
    if (type == QStringLiteral("team.task.list")) {
        QJsonArray tasks;
        const QString wanted = payload.value(QStringLiteral("state")).toString();
        for (const teams::Task& task : team->tasks)
            if (wanted.isEmpty() || task.state == wanted)
                tasks.append(teams::toJson(task, false));
        return {{QStringLiteral("ok"), true}, {QStringLiteral("tasks"), tasks}};
    }
    if (type == QStringLiteral("team.task.get")) {
        const teams::Task* task = team->task(taskId);
        // ADR 2026-12-28: an archived task reads as it was, with the round that closed it.
        const auto archived = task ? std::nullopt : teams_->archivedTask(teamId, taskId);
        if (archived)
            task = &archived->first;
        if (const QJsonValue round = payload.value(QStringLiteral("round"));
            !round.isUndefined() && (!archived || round.toInteger(-1) != archived->second))
            return refused(QStringLiteral("task_not_found"),
                           QStringLiteral("That round has no task %1.").arg(taskId));
        if (!task)
            return refused(QStringLiteral("task_not_found"),
                           QStringLiteral("There is no task %1.").arg(taskId));
        // ADR 0115: one page of history, newest last; history_before reads the page before.
        const QJsonValue before = payload.value(QStringLiteral("history_before"));
        auto detail = teams::taskPageJson(
            *task, payload.value(QStringLiteral("history_limit")).toInt(teams::defaultPage),
            before.isDouble() ? before.toInteger() : -1);
        const auto round = teams::planning_view::taskRound(*team, task->id);
        if (round > 0)
            detail.insert("planning_round", round);
        if (archived)
            detail.insert("archived_round", archived->second);
        return {{"ok", true}, {"task", detail}};
    }
    if (type == QStringLiteral("team.task.create")) {
        QString created;
        const auto result = teams_->createTask(
            teamId,
            {.title = payload.value(QStringLiteral("title")).toString(),
             .description = payload.value(QStringLiteral("description")).toString(),
             .lane = payload.value(QStringLiteral("lane")).toString(),
             .dependsOn = strings(payload.value(QStringLiteral("depends_on"))),
             .criteria = strings(payload.value(QStringLiteral("criteria"))),
             .steps = teams::steps::draftsFromJson(payload.value(QStringLiteral("steps"))),
             .repository = payload.value(QStringLiteral("repository")).toString(),
             .integrationBranch = payload.value(QStringLiteral("integration_branch")).toString(),
             // T-93: optional, as on the leader's team_task_create.
             .branchType = payload.value(QStringLiteral("branch_type")).toString(),
             .branchSlug = payload.value(QStringLiteral("branch_slug")).toString(),
             .sddFollowUp = payload.value("sdd_follow_up")},
            user, &created);
        return answer(result, created);
    }
    if (type == QStringLiteral("team.task.update"))
        return answer(teams_->updateTask(teamId, taskId, payload, user), taskId);
    if (type == QStringLiteral("team.task.assign"))
        return answer(teams_->assignTask(teamId, taskId,
                                         payload.value(QStringLiteral("owner")).toString(), user),
                      taskId);
    if (type == QStringLiteral("team.task.handover"))
        return answer(
            teams_->handoverTask(teamId, taskId, payload.value(QStringLiteral("owner")).toString(),
                                 payload.value(QStringLiteral("reason")).toString(), user),
            taskId);
    if (type == QStringLiteral("team.task.move"))
        return answer(teams_->moveTask(teamId, taskId,
                                       payload.value(QStringLiteral("state")).toString(), user,
                                       payload.value(QStringLiteral("note")).toString(), {},
                                       payload.value(QStringLiteral("user_override")).isBool() &&
                                           payload.value(QStringLiteral("user_override")).toBool()),
                      taskId);
    if (type == QStringLiteral("team.task.close")) {
        const QString note = payload.value(QStringLiteral("note")).toString();
        if (note.trimmed().isEmpty())
            return refused(QStringLiteral("invalid_payload"),
                           QStringLiteral("Say in a note why the task is closed."));
        return answer(teams_->moveTask(teamId, taskId, teams::state::done, user, note, {}, true),
                      taskId);
    }
    if (type == QStringLiteral("team.task.criteria.set"))
        return answer(teams_->setCriteria(teamId, taskId,
                                          strings(payload.value(QStringLiteral("criteria"))), user),
                      taskId);
    if (type == QStringLiteral("team.task.step.add"))
        return answer(teams_->addStep(teamId, taskId,
                                      teams::steps::draftFromJson(
                                          payload.value(QStringLiteral("step")).toObject()),
                                      user),
                      taskId);
    if (type == QStringLiteral("team.task.step.remove")) {
        const QJsonValue step = payload.value(QStringLiteral("step"));
        return answer(teams_->removeStep(teamId, taskId, step.isDouble() ? step.toInt() : -1, user),
                      taskId);
    }
    if (type == QStringLiteral("team.task.findings.close") ||
        type == QStringLiteral("team.review.decide")) {
        if (type == QStringLiteral("team.review.decide")) {
            const QString action = payload.value(QStringLiteral("action")).toString();
            if (!action.isEmpty() && action != QStringLiteral("accept_findings"))
                return refused(
                    action == QStringLiteral("resolve_findings")
                        ? QStringLiteral("role_forbidden")
                        : QStringLiteral("invalid_payload"),
                    action == QStringLiteral("resolve_findings")
                        ? QStringLiteral("Only the team's leader arbitrates with host receipts.")
                        : QStringLiteral(
                              "Choose accept_findings to decide open findings as owner."));
        }
        const QJsonArray items = payload.contains(QStringLiteral("findings"))
                                     ? payload.value(QStringLiteral("findings")).toArray()
                                     : payload.value(QStringLiteral("resolutions")).toArray();
        QList<teams::TeamCoordinator::FindingClosure> closures;
        closures.reserve(items.size());
        for (const QJsonValue& value : items) {
            const QJsonObject row = value.toObject();
            closures.append({.id = row.value(QStringLiteral("id")).toString(),
                             .status = row.value(QStringLiteral("status")).toString(),
                             .task = row.value(QStringLiteral("task")).toString(),
                             .criterion = row.value(QStringLiteral("criterion")).toString()});
        }
        const QString note = payload.contains(QStringLiteral("note"))
                                 ? payload.value(QStringLiteral("note")).toString()
                                 : payload.value(QStringLiteral("reason")).toString();
        return answer(teams_->closeFindings(teamId, taskId, closures, note, user), taskId);
    }
    // ADR 0114 §3: decisions, answered only by the user through a client.
    const QString decisionId = payload.value(QStringLiteral("decision_id")).toString();
    if (type == QStringLiteral("team.decision.list")) {
        // ADR 0115: newest first, one page; before_id reads older ones.
        const QString wanted = payload.value(QStringLiteral("state")).toString();
        const QString before = payload.value(QStringLiteral("before_id")).toString();
        const int limit =
            std::clamp(payload.value(QStringLiteral("limit")).toInt(teams::defaultPage), 1,
                       teams::maximumPage);
        QJsonArray decisions;
        bool reached = before.isEmpty();
        bool more = false;
        for (auto it = team->decisions.crbegin(); it != team->decisions.crend(); ++it) {
            if (!reached) {
                reached = it->id == before;
                continue;
            }
            if (!wanted.isEmpty() && it->state != wanted)
                continue;
            if (!decisionId.isEmpty() && it->id != decisionId)
                continue;
            if (decisions.size() == limit) {
                more = true;
                break;
            }
            decisions.append(teams::toJson(*it));
        }
        return {{QStringLiteral("ok"), true},
                {QStringLiteral("decisions"), decisions},
                {QStringLiteral("has_more"), more}};
    }
    if (type == QStringLiteral("team.decisions.answer_batch")) {
        const auto answers = payload.value("answers").toArray();
        if (answers.isEmpty())
            return refused("invalid_payload", "Submit at least one decision answer.");
        QJsonArray rejected;
        QJsonArray accepted;
        const auto result = teams_->answerDecisions(teamId, answers, user, &rejected, &accepted);
        if (!result.ok())
            return refused(result.error->code, result.error->message);
        const auto* current = teams_->team(teamId);
        return {{"ok", true},
                {"team", current ? teams_->teamJson(*current) : QJsonObject{}},
                {"accepted", accepted},
                {"rejected", rejected}};
    }
    if (type == QStringLiteral("team.decision.answer")) {
        const QString choice = payload.value(QStringLiteral("choice")).toString();
        const auto result = teams_->answerDecision(
            teamId, decisionId,
            choice.isEmpty() ? payload.value(QStringLiteral("text")).toString() : choice, user);
        if (!result.ok())
            return refused(result.error->code, result.error->message);
        const teams::Team* current = teams_->team(teamId);
        return {{QStringLiteral("ok"), true},
                {QStringLiteral("team"), current ? teams_->teamJson(*current) : QJsonObject{}}};
    }
    return refused(QStringLiteral("unknown_operation"),
                   QStringLiteral("Unknown team request %1.").arg(type));
}

} // namespace faifocode::daemon
