#pragma once

// A fake runtime for the team coordinator: conversations, worktrees and the messages a team
// sends, all in memory (ADR 0114).
#include "TestPaths.h"
#include "teams/TeamCoordinator.h"

#include <QCryptographicHash>
#include <QDir>
#include <QHash>
#include <QSet>

#include <functional>
#include <utility>

namespace team_test {

using namespace faifocode::daemon::teams;

class FakeHost : public TeamHostPort {
    TeamCoordinator* coordinator_{nullptr};

  public:
    std::function<void()> onSchedulesChanged;
    std::function<void(qint64)> onScheduledTeamMayStart;
    void schedulesChanged() override {
        if (onSchedulesChanged)
            onSchedulesChanged();
    }
    void scheduledTeamMayStart(const qint64 teamId) override {
        if (onScheduledTeamMayStart)
            onScheduledTeamMayStart(teamId);
    }
    // Keeps an assignment waiting until its `done` is called; without it, nothing is prepared.
    std::function<void(const TeamMessage&, std::function<void(const QString&)>)> onPrepare;
    void prepareAssignment(const TeamMessage& message,
                           std::function<void(const QString&)> done) override {
        if (onPrepare)
            onPrepare(message, std::move(done));
        else
            done({});
    }
    bool countPostedTurns{true};
    std::optional<TeamConversation> teamConversation(const QString& sessionId) const override {
        const auto it = conversations.constFind(sessionId);
        return it == conversations.cend() ? std::nullopt : std::optional(it.value());
    }
    std::optional<TeamConversation> conversationByNumber(const QString& number) const override {
        for (const TeamConversation& conversation : conversations)
            if (conversation.number == number)
                return conversation;
        return std::nullopt;
    }
    QString conversationRepository(const QString& sessionId) const override {
        return conversations.contains(sessionId) ? repository : QString{};
    }
    std::optional<QString> sidebarRepositoryAtCreation(const QString& path) const override {
        return sidebarPlacements.contains(path) ? sidebarPlacements.value(path)
                                                : std::optional<QString>{path};
    }
    std::optional<TaskWorktree> createTaskWorktree(const Team& team, const Task& task,
                                                   QString* error) override {
        ++made;
        if (!worktreeError.isEmpty()) {
            *error = worktreeError;
            return std::nullopt;
        }
        // T-90: made in the repository the task works in, as team_git::createWorktree does.
        const Team scope = taskScope(team, task);
        madeIn.append(scope.repository);
        return TaskWorktree{.branch = QStringLiteral("team/%1/%2").arg(team.id).arg(task.id),
                            .worktree = worktreeRoot + task.id,
                            .baseCommit = QStringLiteral("base"),
                            .repository = scope.repository,
                            .integrationBranch = scope.integrationBranch};
    }
    RepositoryCheck checkRepository(const QString& path,
                                    const QString& integrationBranch) const override {
        repositoryChecks.append({path, integrationBranch});
        if (const QString error = repositoryErrors.value(path); !error.isEmpty())
            return {.repository = {}, .error = error};
        return {.repository = QDir::cleanPath(path), .error = {}};
    }
    // T-93: the branches git already has, by repository and name.
    std::optional<bool> branchTaken(const QString& repository,
                                    const QString& branch) const override {
        if (unlistedRepositories.contains(repository))
            return std::nullopt;
        return takenBranches.contains(repository + QLatin1Char('|') + branch);
    }
    QString pointConversationAt(const QString& sessionId, const QString& worktree) override {
        if (const QString error = pointErrors.value(sessionId); !error.isEmpty())
            return error;
        pointed.insert(sessionId, worktree);
        if (conversations.contains(sessionId))
            conversations[sessionId].worktree = worktree;
        return {};
    }
    std::optional<bool> hasUncommittedWork(const QString& worktree) const override {
        ++statusReads;
        if (unansweredStatus || goneWorktrees.contains(worktree))
            return std::nullopt;
        return dirty.contains(worktree);
    }
    std::optional<risk::VerifiedEvidence> routingEvidence(const Team&, const Task&,
                                                          const QString& id) const override {
        const auto it = routingReceipts.constFind(id);
        return it == routingReceipts.cend() ? std::nullopt : std::optional(*it);
    }
    QHash<QString, risk::VerifiedEvidence> routingReceipts;
    // Git does not answer, as when it times out or the disk is away.
    bool unansweredStatus{false};
    bool unansweredHead{false};
    bool unansweredOrigin{false};
    // Git answers, and these are not there any more.
    QSet<QString> goneWorktrees;
    QSet<QString> goneBranches;
    bool worktreeExists(const QString& worktree) const override {
        return !goneWorktrees.contains(worktree);
    }
    // Git reads that keep the event loop waiting.
    mutable int gitReads{0};
    QString taskCommit(const Team&, const Task& task) const override {
        ++gitReads;
        if (unansweredHead || goneBranches.contains(task.branch))
            return {};
        return heads.value(
            task.branch,
            QString::fromLatin1(
                QCryptographicHash::hash(task.branch.toUtf8(), QCryptographicHash::Sha1).toHex()));
    }
    bool completionOriginKnown{true};
    QString movedOrigin;
    // The checkout the plan's answer was read for, when the team left it meanwhile.
    QString checkoutOfBefore;
    std::optional<QString> completionRepository(const Team& team, const Task& task) const override {
        ++gitReads;
        if (unansweredOrigin)
            return std::nullopt;
        if (!completionOriginKnown)
            return QString{};
        if (!movedOrigin.isEmpty())
            return movedOrigin;
        return QString::fromLatin1(
            QCryptographicHash::hash(taskScope(team, task).repository.toUtf8(),
                                     QCryptographicHash::Sha256)
                .toHex());
    }
    std::optional<bool> branchExists(const Team&, const Task& task) const override {
        if (unansweredHead)
            return std::nullopt;
        return !goneBranches.contains(task.branch);
    }
    std::optional<QString> ownHead(const Team& team, const Task& task) const override {
        if (unreadableHeads.contains(task.branch))
            return std::nullopt;
        if (goneBranches.contains(task.branch))
            return QString{};
        return TeamHostPort::ownHead(team, task);
    }
    // Given instead of a task's own diff when a test sets it.
    std::optional<TaskDiff> fixedDiff;

    std::optional<TaskDiff> taskDiff(const Team& team, const Task& task) const override {
        (void)team;
        if (unreadable.contains(task.id))
            return std::nullopt;
        if (fixedDiff)
            return fixedDiff;
        return TaskDiff{.diff = QStringLiteral("+++ b/web/%1.txt\n+change of %1").arg(task.id),
                        .files = {QStringLiteral("web/%1.txt").arg(task.id)}};
    }
    std::optional<bool> isMerged(const Team& team, const Task& task) const override {
        (void)team;
        return merged.contains(task.id);
    }
    void coordinatorCreated(TeamCoordinator* coordinator) override { coordinator_ = coordinator; }
    // Without a broker, each posted message starts one turn, which the budget counts when it
    // starts (ADR 0114 §2).
    QString postTeamMessage(const TeamMessage& message) override {
        if (!postError.isEmpty() && (postErrorKind.isEmpty() || message.kind == postErrorKind))
            return postError;
        messages.append(message);
        if (coordinator_ && countPostedTurns)
            (void)coordinator_->takeMemberTurn(message.toSession);
        return {};
    }
    // Set: no message is stored, as when the journal refuses the write.
    QString postError;
    // Set: only messages of this kind are refused.
    QString postErrorKind;
    void noteInConversation(const QString& sessionId, const QJsonObject& note) override {
        notes.append({sessionId, note});
    }
    void holdTeamDelivery(const QString& sessionId, const bool hold) override {
        holds.append({sessionId, hold});
    }
    QList<std::pair<QString, bool>> holds;
    void releaseTeamHeldMessages(const QStringList& sessionIds) override {
        released.append(sessionIds);
    }
    // With `holdAnswers`, git is read when it is asked and the answer waits for answer(), as
    // the session runtime answers a check after the caller's turn.
    void askTasks(const Team& team, const QList<Task>& tasks, const TaskQuestion question,
                  TaskFactsDone done) override {
        ++asked;
        if (!holdAnswers) {
            TeamHostPort::askTasks(team, tasks, question, std::move(done));
            return;
        }
        TeamHostPort::askTasks(team, tasks, question,
                               [this, done](const QHash<QString, TaskFacts>& facts) {
                                   held.append([done, facts] { done(facts); });
                               });
    }
    void askDiff(const Team& team, const Task& task, TaskDiffDone done) override {
        ++asked;
        if (!holdAnswers) {
            done(taskDiff(team, task));
            return;
        }
        held.append([done, diff = taskDiff(team, task)] { done(diff); });
    }
    // A prepared command's git: done when it is asked, as git works while the caller waits.
    void askWorktree(const Team& team, const Task& task, WorktreeDone done) override {
        ++asked;
        TeamHostPort::askWorktree(team, task, [this, done](const WorktreeAnswer& answer) {
            if (holdAnswers)
                held.append([done, answer] { done(answer); });
            else
                done(answer);
        });
    }
    void askHandoff(const Team& team, const Task& task, HandoffDone done) override {
        ++asked;
        TeamHostPort::askHandoff(team, task, [this, done](const HandoffFacts& facts) {
            if (holdAnswers)
                held.append([done, facts] { done(facts); });
            else
                done(facts);
        });
    }
    // The answer for a pull request that is open with the work of `task` in it.
    PullRequestFact openPullRequest(const Team& team, const Task& task) const {
        return {.state = QStringLiteral("open"),
                .headCommit = task.headCommit.isEmpty() ? taskCommit(team, task) : task.headCommit,
                .headBranch = task.branch,
                .baseBranch = taskScope(team, task).integrationBranch,
                .url = task.pullRequest.trimmed(),
                .repositoryId = completionRepository(team, task).value_or(QString{}),
                .fromFork = false};
    }
    // ADR 0118: the remote's pull requests. One not in `pullRequests` is open with the work of
    // its task; held like git with `holdAnswers`. Counted apart from git, so a test of git's
    // checks is unchanged.
    void askPullRequests(const Team& team, const QStringList& urls,
                         PullRequestsDone done) override {
        pullRequestAsks.append(urls);
        QHash<QString, PullRequestFact> facts;
        bool stopped = false;
        for (const QString& url : urls) {
            // As the probe does: one that does not answer is an error and ends the batch. What a
            // batched request said of the ones after it is told, without their workflow runs.
            if (hangingPullRequests.contains(url)) {
                if (stopped)
                    continue;
                facts.insert(url, {.state = {}, .mergeCommit = {}, .error = "timed out"});
                if (!batchedPullRequests)
                    break;
                stopped = true;
                continue;
            }
            PullRequestFact fact{.state = QStringLiteral("open")};
            for (const Task& task : team.tasks)
                if (task.pullRequest.trimmed() == url)
                    fact = openPullRequest(team, task);
            fact = pullRequests.value(url, fact);
            fact.cutShort = stopped;
            facts.insert(url, fact);
        }
        // As the worker does for the plan's answer; not a read on the event loop.
        if (const auto plan = facts.find(team.planPullRequest);
            plan != facts.end() && team.planningPullRequestOpen()) {
            const Task task{.id = QStringLiteral("plan"), .branch = team.planBranch()};
            const int reads = gitReads;
            plan->originRepository =
                checkoutOfBefore.isEmpty() ? taskScope(team, task).repository : checkoutOfBefore;
            plan->originId = completionRepository(team, task);
            gitReads = reads;
        }
        if (holdAnswers)
            held.append([done, facts] { done(facts); });
        else
            done(facts);
    }
    // T-3: the pull request each branch has on the remote, by branch; none when absent. Or why
    // it has none that can be linked; "unanswered" stands for a remote that did not answer, and
    // a problem that starts with "quiet" for a repository that is meant to have none.
    QHash<QString, QString> linkProblems;
    void askPullRequestLinks(const Team& team, const QList<Task>& tasks,
                             PullRequestLinksDone done) override {
        QHash<QString, PullRequestLink> links;
        for (const Task& task : tasks) {
            linkAsks.append(task.id);
            const QString problem = linkProblems.value(task.branch);
            const bool unanswered = problem == QStringLiteral("unanswered");
            if (branchPullRequests.contains(task.branch) || !problem.isEmpty())
                links.insert(task.id,
                             {.repository = taskScope(team, task).repository,
                              .repositoryId = completionRepository(team, task).value_or(QString{}),
                              .branch = task.branch,
                              .integration = taskScope(team, task).integrationBranch,
                              .url = branchPullRequests.value(task.branch),
                              .problem = unanswered ? QString{} : problem,
                              .unanswered = unanswered,
                              .quiet = problem.startsWith(QStringLiteral("quiet"))});
        }
        if (holdLinks)
            held.append([done, links] { done(links); });
        else
            done(links);
    }
    // T-40: a review on the pull request posts its findings there; the comment gets a link
    // unless `commentError` is set. Held like git with `holdAnswers`.
    void askPostReviewComment(const Team& team, const Task& task, const QString& body,
                              ReviewCommentDone done) override {
        (void)team;
        comments.append({task.pullRequest, body});
        const ReviewComment answer = commentError.isEmpty()
                                         ? ReviewComment{.url = QStringLiteral("%1#issuecomment-%2")
                                                                    .arg(task.pullRequest)
                                                                    .arg(comments.size()),
                                                         .error = {}}
                                         : ReviewComment{.url = {}, .error = commentError};
        if (holdAnswers)
            held.append([done, answer] { done(answer); });
        else
            done(answer);
    }
    // ADR 0114 §10: the disk under the team and a done task's worktree removal. The removal
    // deletes the folder unless `removalError` says why it failed.
    void askStorage(const QString& volumePath, const QStringList& worktrees,
                    StorageDone done) override {
        storageAsks.append({volumePath, worktrees});
        done(storageFacts);
    }
    QHash<QString, QString> cleanupIdentities;
    QString cleanupWorktreeIdentity(const QString& path) const override {
        return cleanupIdentities.value(path, path);
    }
    // Read by a worker thread in the real host.
    QList<QStringList> checkoutAsks;
    void askCheckouts(const Team& team, const QList<Task>& tasks, CheckoutFactsDone done) override {
        QStringList ids;
        for (const Task& task : tasks)
            ids.append(task.id);
        checkoutAsks.append(ids);
        const int before = gitReads;
        TeamHostPort::askCheckouts(team, tasks,
                                   [this, done](const QHash<QString, CheckoutFacts>& facts) {
                                       if (holdAnswers)
                                           held.append([done, facts] { done(facts); });
                                       else
                                           done(facts);
                                   });
        if (holdAnswers)
            gitReads = before;
    }
    void askRemoveWorktree(const QString& repository, const QString& worktree,
                           RemovalDone done) override {
        removals.append({repository, worktree});
        const auto finish = [done, worktree, error = removalError] {
            if (error.isEmpty())
                QDir(worktree).removeRecursively();
            done(error);
        };
        if (holdAnswers)
            held.append(finish);
        else
            finish();
    }
    QString conversationRunningIn(const QString& path) const override {
        return runningIn.value(path);
    }
    QList<FolderConversation> conversationsIn(const QString& path) const override {
        QList<FolderConversation> found;
        for (const QString& id : inFolder.value(path))
            found.append({.sessionId = id, .title = conversations.value(id).title});
        return found;
    }
    void answer() {
        const QList<std::function<void()>> waiting = std::exchange(held, {});
        for (const auto& one : waiting)
            one();
    }

    void add(const QString& id, const QString& provider = QStringLiteral("codex")) {
        conversations.insert(id, {.sessionId = id,
                                  .generation = 1,
                                  .number = id,
                                  .title = id,
                                  .provider = provider,
                                  .idle = true});
    }
    void setIdle(const QString& id, const bool idle) { conversations[id].idle = idle; }
    [[nodiscard]] QList<TeamMessage> of(const QString& kind) const {
        QList<TeamMessage> result;
        for (const TeamMessage& message : messages)
            if (message.kind == kind)
                result.append(message);
        return result;
    }

    QHash<QString, TeamConversation> conversations;
    QHash<QString, QString> pointed;
    QHash<QString, QString> heads;
    // T-38: branches git cannot read.
    QSet<QString> unreadableHeads;
    QHash<QString, PullRequestFact> pullRequests;
    QList<QStringList> pullRequestAsks;
    QHash<QString, QString> branchPullRequests;
    bool holdLinks{false};
    QStringList linkAsks;
    QSet<QString> dirty;
    QSet<QString> unreadable;
    // Whether the pull requests after a hanging one still have what a batched request said.
    bool batchedPullRequests{false};
    QSet<QString> hangingPullRequests;
    // T-40: the comments posted, as {pull request, body}.
    QList<std::pair<QString, QString>> comments;
    QString commentError;
    QSet<QString> merged;
    bool holdAnswers = false;
    int asked = 0;
    // Worktrees made and worktrees read, however they were asked for.
    int made = 0;
    mutable int statusReads = 0;
    QString worktreeError;
    // Where the worktrees it makes are; a test that needs them on disk points it at a folder.
    QString worktreeRoot = QStringLiteral("/wt/");
    // The repository its conversations are in.
    QString repository = absoluteTestPath(QStringLiteral("repo"));
    QHash<QString, std::optional<QString>> sidebarPlacements;
    // T-90: the repository each worktree was made in, the repositories checked, and the
    // ones refused with the reason.
    QStringList madeIn;
    mutable QList<std::pair<QString, QString>> repositoryChecks;
    QHash<QString, QString> repositoryErrors;
    // T-93: "<repository>|<branch>" of branches git has.
    QSet<QString> takenBranches;
    // T-93 review L1: repositories whose branches were not listed yet.
    QSet<QString> unlistedRepositories;
    StorageFacts storageFacts;
    QList<std::pair<QString, QStringList>> storageAsks;
    QList<std::pair<QString, QString>> removals;
    QString removalError;
    QHash<QString, QString> runningIn;
    QHash<QString, QStringList> inFolder;
    // A conversation that refuses to be pointed elsewhere, with the reason.
    QHash<QString, QString> pointErrors;
    QList<std::function<void()>> held;
    QList<TeamMessage> messages;
    QList<std::pair<QString, QJsonObject>> notes;
    QStringList released;
};

// The first reviewer's share of the reviews (T-23), empty when the team has no reviewer.
inline ReviewSlot firstReviews(const Team& team) {
    return team.reviews.isEmpty() ? ReviewSlot{} : team.reviews.first();
}

// `verdict` with the severity block a reviewer is asked for: one finding of the task. For
// tests that count review messages or read the verdict's line, and are not about severities.
inline QString graded(const QString& verdict, const QString& severity = QStringLiteral("p1")) {
    return QStringLiteral("```faifocode-findings-v1\n"
                          "{\"version\":1,\"findings\":[{\"id\":\"f1\",\"severity\":\"%1\","
                          "\"impact\":\"behavior\",\"scope\":\"task\","
                          "\"close_when\":\"regression_passes\",\"mandatory_rule\":false}]}\n"
                          "```\n%2")
        .arg(severity, verdict);
}

// The reviewer `session` answers the request its review in flight is bound to.
// Findings without a readable severity block make the team ask the reviewer once more; unless a
// test is about that question, it stays without an answer.
inline void finishReview(TeamCoordinator& teams, const QString& session, const QString& text,
                         const bool noFindings, const QString& failure = {}) {
    const Team* team = teams.teamOf(session);
    const ReviewSlot* slot = team ? team->reviewSlot(session) : nullptr;
    teams.reviewFinished(session, slot ? slot->message : QString{}, text, noFindings, failure);
    team = teams.teamOf(session);
    slot = team ? team->reviewSlot(session) : nullptr;
    if (slot && slot->ungraded)
        teams.reviewFinished(session, QString(slot->message), {}, false,
                             QStringLiteral("no_reply"));
}

inline Team standardTeam() {
    Team team;
    team.repository = absoluteTestPath(QStringLiteral("repo"));
    team.name = QStringLiteral("Checkout");
    team.integrationBranch = QStringLiteral("integration");
    // The first plan is approved unless a test is about it (ADR 0114, open point 5).
    team.planApproved = true;
    team.members = {{.sessionId = "lead", .role = role::leader, .name = "Lead"},
                    {.sessionId = "dev1", .role = role::developer, .name = "Dev 1", .lane = "Web"},
                    {.sessionId = "dev2", .role = role::developer, .name = "Dev 2", .lane = "Api"},
                    {.sessionId = "rev", .role = role::reviewer, .name = "Reviewer"}};
    return team;
}

} // namespace team_test
