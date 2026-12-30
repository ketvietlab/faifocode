#pragma once

#include "teams/LeaderHandover.h"

#include "agents/ReviewIntegrity.h"
#include "storage/ScheduleRecord.h"
#include "teams/Team.h"
#include "teams/TeamRules.h"
#include "teams/TeamSteps.h"
#include "teams/TeamStorage.h"
#include "teams/TeamTaskPlaces.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>

class QTimer;

#include <functional>
#include <memory>
#include <optional>

namespace faifocode::daemon {
class WorktreeRemovalHostTest;

class LocalJournal;
struct AgentMessageRecord;
struct TeamUpdateRecord;

namespace teams {

// What the coordinator reads about a conversation (ADR 0114).
struct TeamConversation final {
    QString sessionId;
    qint64 generation{0};
    QString number;
    QString title;
    QString provider;
    QString model;
    QString effort;
    QString worktree;
    QString executionPolicy;
    bool idle{false};
    // It owns a managed background job that has not ended (ADR 0127): the job's completion or
    // notice starts its next turn, so it is at work while it waits.
    bool backgroundJobs{false};
    QString runState;
    QString lastTurnStartedAt;
    // The native thread its provider resumes; empty before it names one.
    QString thread;
};

// A task's own branch and worktree, cut from the integration branch (ADR 0114, point 1).
struct TaskWorktree final {
    QString branch;
    QString worktree;
    QString baseCommit;
    // T-90: the repository and integration branch it was made in; empty when not known.
    QString repository;
    QString integrationBranch;
};

// The task takes the worktree git made for it. T-90: one made in another repository than the
// team's (the task's own, or the team's before it changed meanwhile) is kept with the task.
void takeWorktree(const Team& team, Task& task, const TaskWorktree& made);

// T-90 (ADR 0123): a repository checked for a team or a task. `repository` is the canonical
// path of its main checkout; `error`, when set, says in words a person can act on why it was
// refused.
struct RepositoryCheck final {
    QString repository;
    QString error;
};

struct PlanningRepositoryCheckout final {
    QString repository;
    QString integrationBranch;
    QString worktree;
    QString source;
};

// A message the team sends into a member's conversation through the broker (ADR 0027).
struct TeamMessage final {
    qint64 teamId{0};
    QString teamName;
    QString toSession;
    // The member it comes from, or empty for the team itself (a digest, a decision).
    QString fromSession;
    // "assignment", "digest", "review", "decision", "nudge", "stall", "wait",
    // "message_failed" or "team".
    QString kind;
    QString taskId;
    QString body;
    bool expectReply{false};
    // The id the queued message gets, when the team must know it before it is sent (a
    // review); empty lets the broker choose one.
    QString id;
    // An assignment: the worktree its receiver is pointed at before the message is sent.
    QString pointAt;
    bool planningAssignment{false};
    // Stored by the commit that changed the state it tells of (queueWithState): nothing
    // else would send it again.
    bool withState{false};
    qint64 digestFirst{0};
    qint64 digestThrough{0};
};

// The session runtime as the coordinator sees it. SessionHost implements it; tests fake it.
// The changes of a task's branch against the integration branch it was cut from.
struct TaskDiff final {
    QString diff;
    QStringList files;
    // T-38: the branch has no commit of its own; the work is where the hand to review said.
    bool outsideBranch{false};
};

// What git knows about one task, for a check the daemon makes by itself.
struct TaskFacts final {
    // Merge: the commit the task's branch points at, and whether the integration branch
    // contains the branch. Nothing where git could not tell.
    QString head;
    std::optional<bool> merged;
};
enum class TaskQuestion { Merge };
// ADR 0140: what says whether a task's checkout still is the one its merge was verified for: the
// repository's origin and the branch's commit as Git has them now, and the checkout's identity.
struct CheckoutFacts final {
    QString repositoryId;
    QString head;
    QString identity;
};
using CheckoutFactsDone = std::function<void(const QHash<QString, CheckoutFacts>&)>;
using TaskFactsDone = std::function<void(const QHash<QString, TaskFacts>&)>;
// What git answered when a task's worktree was asked for: the worktree, or why there is none.
struct WorktreeAnswer final {
    std::optional<TaskWorktree> worktree;
    QString error;
};
// What a hand to review reads from git, and the worktree and branch it was read for: whether
// work is uncommitted (nothing when git failed) and the commit the branch points at.
struct HandoffFacts final {
    QString worktree;
    QString branch;
    std::optional<bool> dirty;
    QString head;
    // T-38: false when git could not tell which commit is the task's own; then `head` says
    // nothing and the hand to review is refused with git_unavailable.
    bool headRead{true};
};
using WorktreeDone = std::function<void(const WorktreeAnswer&)>;
using HandoffDone = std::function<void(const HandoffFacts&)>;
using TaskDiffDone = std::function<void(const std::optional<TaskDiff>&)>;
// ADR 0118: what the remote says about one pull request. `state` is "open", "merged" or
// "closed"; empty with `error` set when the remote could not tell.
struct PullRequestFact final {
    QString state;
    QString title;
    bool draft{false};
    QString mergeCommit;
    QString error;
    QString headCommit;
    QString headBranch;
    QString baseBranch;
    QString url;
    QString repositoryId;
    // Whether its branch is in another repository than its base; nothing when not read.
    std::optional<bool> fromFork;
    QJsonObject checkRollup;
    QJsonArray workflowRuns;
    // What a batched read saw of the head's workflow runs, without their attempts: it tells
    // whether runs read before still hold. Nothing when not read whole.
    std::optional<QJsonArray> runStates;
    // The reads ended before its checks or workflow runs were asked for: what is here holds, and
    // the next check starts with it as with one that was not asked.
    bool cutShort{false};
    // Attention: "approved" or "changes_requested"; empty when nobody decided or not read.
    QString review;
    // Whether it conflicts with its base; nothing while GitHub is still working it out.
    std::optional<bool> conflict;
    // When people other than the signed-in account commented, oldest first; nothing when not read.
    std::optional<QStringList> commentTimes;
    // The plan's pull request only: the checkout it was asked for and the identity of that
    // checkout's origin, read by the worker. Nothing when git did not tell; empty without one.
    QString originRepository;
    std::optional<QString> originId;
    qint64 sddRound{0};
    qint64 sddRevision{-1};
    QJsonObject sddMerge;
    QString sddError;
    QJsonObject archiveEvidence;
};
using PullRequestsDone = std::function<void(const QHash<QString, PullRequestFact>&)>;
// T-3: what the remote has open for a task's branch: the one pull request that is the task's, or
// why none of those there can be linked. `branch` and `integration` are what was asked about.
struct PullRequestLink final {
    // What was asked about: the checkout, its origin's identity and the two branches.
    QString repository;
    QString repositoryId;
    QString branch;
    QString integration;
    QString url;
    QString problem;
    // The remote did not answer; it is asked again at the next check.
    bool unanswered{false};
    // The problem is how the repository is set up on purpose: it is noted and wakes nobody.
    bool quiet{false};
};
// By task id: a task that is left out has none.
using PullRequestLinksDone = std::function<void(const QHash<QString, PullRequestLink>&)>;
// T-40: the comment a review on the pull request left there: its link, or the error in
// words when it could not be posted.
struct ReviewComment final {
    QString url;
    QString error;
};
using ReviewCommentDone = std::function<void(const ReviewComment&)>;
// The error of pointing a conversation at a worktree; empty when it worked.
using PointDone = std::function<void(const QString&)>;

class TeamCoordinator;

class TeamHostPort : public places::Host {
  public:
    // ADR 2026-12-28: whether a merge of the team's plan runs now.
    [[nodiscard]] virtual bool planMergeRunning(qint64) const { return false; }
    // A persisted merge state does not imply the current host has a live worker.
    [[nodiscard]] virtual bool canResumePlanningMerge(qint64) const { return false; }
    // ADR 0129: trusted, immutable receipts; command payloads cannot supply these facts.
    // The default adapter disables fast-pass until a verified receipt producer is wired.
    [[nodiscard]] virtual std::optional<risk::VerifiedEvidence>
    routingEvidence(const Team&, const Task&, const QString&) const {
        return std::nullopt;
    }

    // Asks git about the tasks for one check and answers `done` on the caller's thread, by task
    // id. Here it answers before it returns. The session runtime asks git off its event loop
    // and answers later, so the caller applies the answer to the team as it then is.
    virtual void askTasks(const Team& team, const QList<Task>& tasks, TaskQuestion question,
                          TaskFactsDone done) {
        QHash<QString, TaskFacts> facts;
        for (const Task& task : tasks)
            facts.insert(task.id,
                         TaskFacts{.head = taskCommit(team, task), .merged = isMerged(team, task)});
        done(facts);
    }
    // Reads the task's diff for its review and answers `done` on the caller's thread: before
    // it returns here, later where the session runtime reads it off its event loop.
    virtual void askDiff(const Team& team, const Task& task, TaskDiffDone done) {
        done(taskDiff(team, task));
    }
    // Creates the task's branch and worktree, and reads what a hand to review needs, for a
    // command that was prepared (TeamCoordinator::prepare). Both answer `done` on the caller's
    // thread: before they return here, later where the session runtime asks git off its
    // event loop.
    virtual void askWorktree(const Team& team, const Task& task, WorktreeDone done) {
        WorktreeAnswer answer;
        if (task.branch.isEmpty())
            answer.worktree = createTaskWorktree(team, task, &answer.error);
        done(answer);
    }
    virtual void askHandoff(const Team& team, const Task& task, HandoffDone done) {
        const auto head = ownHead(team, task);
        done({.worktree = task.worktree,
              .branch = task.branch,
              .dirty = hasUncommittedWork(task.worktree),
              .head = head.value_or(QString{}),
              .headRead = head.has_value()});
    }
    // ADR 0118: asks the remote about the pull requests, by URL, and answers `done` on the
    // caller's thread. Without a way to ask, every one is unknown and the leader closes the
    // task by hand.
    virtual void watchPullRequests(const Team&) {}
    virtual void askPullRequests(const Team& team, const QStringList& urls, PullRequestsDone done) {
        (void)team;
        QHash<QString, PullRequestFact> facts;
        for (const QString& url : urls)
            facts.insert(url, {.state = {},
                               .mergeCommit = {},
                               .error = QStringLiteral("Pull requests cannot be checked here.")});
        done(facts);
    }
    // T-3: looks for the pull request opened from each task's branch (by a workflow or by hand)
    // and answers `done` on the caller's thread by task id. Without a way to ask, no task has
    // one.
    virtual void askPullRequestLinks(const Team& team, const QList<Task>& tasks,
                                     PullRequestLinksDone done) {
        (void)team;
        (void)tasks;
        done({});
    }
    // T-40: posts `body` as a comment on the task's pull request and answers its link on the
    // caller's thread. The reviewer stays read-only (ADR 0067): the daemon posts its words.
    virtual void askPostReviewComment(const Team& team, const Task& task, const QString& body,
                                      ReviewCommentDone done) {
        (void)team;
        (void)task;
        (void)body;
        done({.url = {}, .error = QStringLiteral("Comments cannot be posted here.")});
    }
    [[nodiscard]] virtual std::optional<TeamConversation>
    teamConversation(const QString& sessionId) const = 0;
    // The numbered conversation on this computer (`@agent/<number>`), for the goal's mentions.
    [[nodiscard]] virtual std::optional<TeamConversation>
    conversationByNumber(const QString& number) const {
        (void)number;
        return std::nullopt;
    }
    // The repository's main worktree the conversation works in: the key a team belongs to.
    // Asked only for a conversation that is to join a team, because the session runtime may
    // have to ask git for it.
    [[nodiscard]] virtual QString conversationRepository(const QString& sessionId) const = 0;
    // Display placement at creation, independently of execution scope. Empty means known
    // no-repository; nullopt means the host could not establish an identity.
    [[nodiscard]] virtual std::optional<QString>
    sidebarRepositoryAtCreation(const QString& path) const {
        (void)path;
        return std::nullopt;
    }
    // The integration checkout lock is decided by the daemon that owns the repository.
    [[nodiscard]] virtual QString leaderIntegrationBranch(const Team& team) const {
        (void)team;
        return {};
    }
    // T-90 (ADR 0123): whether a team or task may work in `path`: the main checkout of a Git
    // repository whose origin has `integrationBranch` (any repository when it is empty).
    [[nodiscard]] virtual RepositoryCheck checkRepository(const QString& path,
                                                          const QString& integrationBranch) const {
        (void)path;
        (void)integrationBranch;
        return {.repository = {}, .error = QStringLiteral("Repositories cannot be checked here.")};
    }
    // T-93 (ADR 0123 §9): whether `branch` is already a local branch of `repository` or a
    // branch of its origin (as last fetched). Nothing when git could not answer.
    [[nodiscard]] virtual std::optional<bool> branchTaken(const QString& repository,
                                                          const QString& branch) const {
        (void)repository;
        (void)branch;
        return false;
    }
    // Creates the task's branch and worktree. Nothing, with `error` set, when git failed.
    virtual std::optional<TaskWorktree> createTaskWorktree(const Team& team, const Task& task,
                                                           QString* error) {
        (void)team;
        (void)task;
        *error = QStringLiteral("Worktrees are not available.");
        return std::nullopt;
    }
    // Points the conversation at a worktree before its next turn. Returns an error.
    virtual QString pointConversationAt(const QString& sessionId, const QString& worktree) {
        (void)sessionId;
        (void)worktree;
        return {};
    }
    // The same, with git off the caller's thread: `done` runs on it once the switch is
    // stored, so a slow git holds up no command and no conversation's events (T-28).
    // A caller may fence the switch on state that can change while Git is running.
    virtual void askPointConversationAt(const QString& sessionId, const QString& worktree,
                                        PointDone done, std::function<bool()> canSwitch = {}) {
        if (canSwitch && !canSwitch()) {
            done(QStringLiteral("The team assignment can no longer move its checkout."));
            return;
        }
        done(pointConversationAt(sessionId, worktree));
    }
    // Whether a worktree a conversation is to stand in is still a folder. Asked after a move
    // failed, to tell a checkout that is gone from one that cannot be entered yet.
    [[nodiscard]] virtual bool worktreeExists(const QString& worktree) const {
        (void)worktree;
        return true;
    }
    // Whether the worktree has changes that are not committed; nothing when git failed.
    [[nodiscard]] virtual std::optional<bool> hasUncommittedWork(const QString& worktree) const {
        (void)worktree;
        return false;
    }
    // The commit the task's branch points at in the team's repository: what is reviewed
    // and merged, whatever a worktree has checked out. Empty when git could not tell.
    [[nodiscard]] virtual QString taskCommit(const Team& team, const Task& task) const {
        (void)team;
        (void)task;
        return {};
    }
    // Opaque canonical origin, read from the execution repository by the host. Empty when git
    // answered and the repository has no usable origin; nothing when git did not answer.
    [[nodiscard]] virtual std::optional<QString> completionRepository(const Team&,
                                                                      const Task&) const {
        return QString{};
    }
    // Whether the task's branch is there, whatever it holds; nothing when git could not tell.
    [[nodiscard]] virtual std::optional<bool> branchExists(const Team& team,
                                                           const Task& task) const {
        return taskCommit(team, task).isEmpty() ? std::nullopt : std::optional<bool>(true);
    }
    // T-38: the commit of the task's branch when it is the task's own (team_git::ownHead);
    // empty when it is not, nothing when git could not tell.
    [[nodiscard]] virtual std::optional<QString> ownHead(const Team& team, const Task& task) const {
        const QString tip = taskCommit(team, task);
        if (tip.isEmpty())
            return std::nullopt;
        return tip == task.baseCommit ? QString{} : tip;
    }
    // Queues the message; it starts a turn when the receiver is idle. Returns an error.
    // The task's branch against its base on the integration branch; nothing when git failed.
    [[nodiscard]] virtual std::optional<TaskDiff> taskDiff(const Team& team,
                                                           const Task& task) const {
        (void)team;
        (void)task;
        return std::nullopt;
    }
    // Whether the integration branch contains the task's branch (ADR 0114, open point 3);
    // nothing when git failed.
    [[nodiscard]] virtual std::optional<bool> isMerged(const Team& team, const Task& task) const {
        (void)team;
        (void)task;
        return std::nullopt;
    }
    // Starts what belongs to an assignment before it is sent, such as the setup of the task's
    // worktree, and answers what the assignment says of it. It may answer later: only messages
    // to the same member wait for it.
    virtual void prepareAssignment(const TeamMessage& message,
                                   std::function<void(const QString&)> done) {
        (void)message;
        done({});
    }
    virtual QString postTeamMessage(const TeamMessage& message) {
        (void)message;
        return {};
    }
    // Whether a message with this id was queued already: the outbox sends each entry once,
    // also when the daemon stopped between sending it and forgetting it (T-28).
    [[nodiscard]] virtual bool deliversDigestThroughBroker() const { return false; }
    [[nodiscard]] virtual bool teamMessagePosted(const QString& id) const {
        (void)id;
        return false;
    }
    // A Planning assignment owns the recipient's checkout until the broker claims or
    // discards it. Hosts without a broker acknowledge posting synchronously.
    [[nodiscard]] virtual bool teamMessagePending(const QString&) const { return false; }
    virtual void retryPendingTeamDelivery(const QString&) {}
    // The coordinator that reads this host, once it exists. A host that runs no broker of its
    // own may count the turns its posted messages start (takeMemberTurn).
    virtual void coordinatorCreated(TeamCoordinator* coordinator) { (void)coordinator; }
    // Holds (or releases) the delivery of posted messages to a member, so that a burst the
    // coordinator posts in one go starts a single turn.
    virtual void holdTeamDelivery(const QString& sessionId, bool hold) {
        (void)sessionId;
        (void)hold;
    }
    // How long a team's leader waits for messages changed (teams/LeaderUpdates.h): what is
    // queued for it is looked at again.
    virtual void leaderHoldsChanged(const QString& leaderSession) { (void)leaderSession; }
    // The messages queued for a leader while all of them may still wait; nothing otherwise.
    [[nodiscard]] virtual std::optional<LeaderWaiting>
    messagesWaitingForLeader(const QString& leaderSession) const {
        (void)leaderSession;
        return std::nullopt;
    }
    // ADR 0114 §2: the team continued; the messages its members' agents sent each other and
    // that waited for it are delivered.
    virtual void releaseTeamHeldMessages(const QStringList& sessionIds) { (void)sessionIds; }
    // A team_start schedule was stored, replaced or removed. The schedule runner re-arms.
    virtual void schedulesChanged() {}
    // Whether the conversation holds a native context a handover could leave.
    [[nodiscard]] virtual bool holdsContext(const QString&) const { return true; }
    // A paused team that is still waiting for its start was resumed. `teamId` is decimal.
    virtual void scheduledTeamMayStart(qint64 teamId) { (void)teamId; }
    // Shows a line in the conversation without starting a turn.
    virtual void noteInConversation(const QString& sessionId, const QJsonObject& note) {
        (void)sessionId;
        (void)note;
    }
    // ADR 0114 §10: the free space of the volume that holds `volumePath` and the size on disk
    // of each worktree, answered on the caller's thread. Without a way to measure, nothing is
    // known.
    virtual void askStorage(const QString& volumePath, const QStringList& worktrees,
                            StorageDone done) {
        (void)volumePath;
        (void)worktrees;
        done({});
    }
    // Removes the worktree the way `git worktree remove` without force and then `git worktree
    // prune` do, from the main checkout `repository`, after refusing a worktree with
    // uncommitted or untracked changes, with commits on no remote branch, or that is the main
    // checkout. Answers the error in words, empty when it was removed.
    virtual void askRemoveWorktree(const QString& repository, const QString& worktree,
                                   RemovalDone done) {
        (void)repository;
        (void)worktree;
        done(QStringLiteral("Worktrees cannot be removed here."));
    }
    [[nodiscard]] virtual QString cleanupWorktreeIdentity(const QString& path) const {
        return path;
    }
    // Reads them for each task, by its id, and answers on the caller's thread: before it returns
    // here, later where the session runtime asks Git off its event loop.
    virtual void askCheckouts(const Team& team, const QList<Task>& tasks, CheckoutFactsDone done) {
        QHash<QString, CheckoutFacts> facts;
        for (const Task& task : tasks)
            facts.insert(task.id,
                         {.repositoryId = completionRepository(team, task).value_or(QString{}),
                          .head = taskCommit(team, task),
                          .identity = cleanupWorktreeIdentity(task.worktree)});
        done(facts);
    }
    virtual void askRemoveVerifiedWorktree(const QString& repository, const QString& worktree,
                                           const QJsonObject& request, RemovalDone done) {
        const QString identity = request.value("identity").toString();
        if (identity.isEmpty() || cleanupWorktreeIdentity(worktree) != identity) {
            done(QStringLiteral("The worktree registration changed after merge verification."));
            return;
        }
        askRemoveWorktree(repository, worktree, std::move(done));
    }
    // A conversation in `path` or a folder under it that is not idle, as "“title” is running a
    // turn" (storage::busy); empty when there is none.
    [[nodiscard]] virtual QString conversationRunningIn(const QString& path) const {
        (void)path;
        return {};
    }
    // The conversations whose folder is `path` or a folder under it, idle or not.
    [[nodiscard]] virtual QList<FolderConversation> conversationsIn(const QString& path) const {
        (void)path;
        return {};
    }
    // team and team_start schedules removed with the team, so the desktop can drop them.
    virtual void schedulesDeleted(const QList<ScheduleRecord>& schedules) { (void)schedules; }
};

// A new task as the leader or the user writes it.
namespace sdd {
struct Validation;
}

struct TaskDraft final {
    QString title;
    QString description;
    QString lane;
    QStringList dependsOn;
    // Either the criteria of a task without steps, or its steps, each with its criteria.
    QStringList criteria;
    QList<steps::Draft> steps;
    // T-90 (ADR 0123): another repository than the team's for this task, and its integration
    // branch (the team's when empty). Empty: the team's repository.
    QString repository;
    QString integrationBranch;
    // T-93 (ADR 0123 §9): the type (feat, fix, chore, docs, refactor, test) and slug of the
    // task's branch `<type>/<slug>-t<n>`; derived from the title when empty.
    QString branchType;
    QString branchSlug;
    QJsonValue sddFollowUp{QJsonValue::Undefined};
};

struct TeamResult final {
    std::optional<TeamError> error;
    qint64 teamId{0};

    [[nodiscard]] bool ok() const { return !error.has_value(); }
};

// Owns every team of the daemon: the rules, the journal and the change events. Every change
// goes through commit(), which raises the revision, stores the document and the updates and
// emits teamChanged.
class TeamCoordinator : public QObject {
    Q_OBJECT
    friend class faifocode::daemon::WorktreeRemovalHostTest;

  public:
    TeamCoordinator(LocalJournal* journal, TeamHostPort* host, QObject* parent = nullptr);
    ~TeamCoordinator() override;

    // Reads the stored teams, at start and again when that failed. A journal that cannot
    // be read keeps the teams in memory as they were.
    void load();
    [[nodiscard]] bool isLoaded() const noexcept { return loaded_; }
    // T-28: what a command sets off, pointing members at worktrees and sending their messages,
    // is stored in the team's outbox with the change and sent after the command is answered,
    // one entry per event-loop pass. Off, it is sent at once, as the tests of the rules expect.
    void setDeferSending(bool defer) noexcept { deferSending_ = defer; }

    [[nodiscard]] QList<const Team*> teams(const QString& repository = {}) const;
    [[nodiscard]] const Team* team(qint64 teamId) const;
    [[nodiscard]] const Team* teamOf(const QString& sessionId) const;
    [[nodiscard]] bool isMember(const QString& sessionId) const { return teamOf(sessionId); }
    // ADR 0114 §2: one automatic turn of a member that a teammate's message starts, counted
    // against the team's budget like a turn the team starts. Empty when it may start;
    // "team_paused" or "team_budget" (the budget is used up: the team pauses and asks) when
    // the message waits for the team to continue.
    QString takeMemberTurn(const QString& sessionId);
    // A leader's turn is about to start for another reason (a teammate's message, a wait, an
    // answered decision): the digest that is due is posted now and read in the same turn, so
    // the turn's end has nothing left to start a second turn for. The posted message's id;
    // empty when no digest is due or the conversation is not a leader's.
    QString postDigestForTurn(const QString& sessionId);
    // TeamCoordinatorHandover.cpp: the leader's handover to a new context, asked for by
    // `source` (handover::fromUser and the like). The leader writes a note on its old context,
    // leaves that thread when the turn ends, and the note opens the first turn of the new one. Each
    // step is stored with the team, so a restart continues where it was.
    [[nodiscard]] TeamResult requestLeaderHandover(qint64 teamId, const QString& source);
    // Marks `team` to hand over, unless one is already under way; true when it did.
    bool stageLeaderHandover(Team& team, const QString& source) const;
    // handover::requested and the like of the team's leader, empty for anyone else.
    [[nodiscard]] QString handoverState(const QString& sessionId) const;
    // The turn that writes, or wrote, the note.
    [[nodiscard]] qint64 handoverTurn(const QString& sessionId) const;
    bool handoverStarting(const QString& sessionId, qint64 turnSequence);
    // The handover turn was refused for now: asked again later.
    void handoverDeferred(const QString& sessionId);
    // A step whose turn is over could not be stored. Nothing else brings it back, so the host
    // stores it again; false while it still cannot be.
    [[nodiscard]] bool handoverUnstored(const QString& sessionId) const;
    bool storePendingHandover(const QString& sessionId);
    [[nodiscard]] TeamResult writeHandoverNote(const QString& sessionId, const QString& note);
    void handoverTurnEnded(const QString& sessionId, bool succeeded, const QString& failure,
                           const QString& code = {});
    // Keeps the old context and says why. `code` is kept for a draft only.
    void handoverFailed(const QString& sessionId, const QString& failure, const QString& code = {});
    // The leader left its thread: `writes` stores that in the same transaction.
    bool completeHandover(const QString& sessionId, const std::function<bool(QString*)>& writes);
    // What opens the new context's first turn; empty when nothing waits to be told.
    [[nodiscard]] QString handoverOpening(const QString& sessionId) const;
    void handoverDelivered(const QString& sessionId);
    // After a restart: a turn that ran while the daemon stopped is over.
    void recoverHandovers();

    // TeamCoordinatorHandoverDraft.cpp: the note a user reads before a refresh.
    struct DraftResult final {
        TeamResult result;
        QJsonArray blockers;
        // The leader's turn that was writing when the draft was discarded.
        QString stopped;
    };
    DraftResult prepareDraft(qint64 teamId, qint64 expectedRevision);
    // The answer of team.refresh_handover.get; nothing without a draft.
    [[nodiscard]] std::optional<QJsonObject> draftJson(qint64 teamId) const;
    DraftResult saveDraft(qint64 teamId, const QString& draftId, qint64 revision,
                          const QString& note);
    DraftResult discardDraft(qint64 teamId, const QString& draftId);
    // Whether the conversation's team takes no work because a draft is open.
    [[nodiscard]] bool heldForDraft(const QString& sessionId) const;
    // While a refresh removes worktrees the team takes no new work either.
    void holdForRefresh(qint64 teamId, bool held) {
        if (held)
            refreshing_.insert(teamId);
        else
            refreshing_.remove(teamId);
    }
    // A refresh removed the folder: the conversations in it move to the main checkout and the
    // done tasks that worked there forget it.
    [[nodiscard]] QStringList tasksWorkingIn(qint64 teamId, const QString& path) const;
    void forgetRemovedWorktree(qint64 teamId, QStringList taskIds, const QString& path,
                               std::function<void()> done);
    // How many more done tasks a refresh archives once this folder is gone.
    [[nodiscard]] QStringList tasksFreedByRemoving(qint64 teamId, const QString& path) const;
    // Whether the user saw the team as it is, apart from changes of its draft.
    [[nodiscard]] static bool sawTeam(const Team& team, qint64 expectedRevision);
    // TeamCoordinatorHandoverLimit.cpp: a handover asked for by the team's handover limit. It is
    // looked at only after a compaction of the leader's native thread `thread`: the first size
    // the provider reports after it, when above the limit, waits until the leader is free.
    void leaderCompacted(const QString& sessionId, const QString& thread);
    // True when a handover now waits for the leader to be free.
    bool leaderContextMeasured(const QString& sessionId, const QString& thread, qint64 tokens);
    [[nodiscard]] bool handoverAfterCompactionDue(const QString& sessionId) const;
    // Asks for the handover that is due, unless its reason has gone. False when the team or the
    // store cannot take it yet.
    bool requestHandoverAfterCompaction(const QString& sessionId, const QString& thread);

    // T-1 (TeamCoordinatorContextReset.cpp): a turn the team starts for `sessionId` on native
    // thread `thread` (empty: none yet), after `turnSequence` turns of the conversation, and
    // the task its message named, if any. A plan says the turn starts a fresh context, why,
    // and the briefing it begins with; nothing when it continues the current one. The member's
    // context mark is stored either way, but a reset only by noteContextReset.
    // ADR 0142: with `resume`, the turn instead resumes the context the member left for that
    // task, `reason` is context_reset::taskReturned and `briefing` the note it begins with.
    // `next` is the member's context once the plan is carried out, with what it parks.
    struct ContextResetPlan final {
        QString reason;
        QString task;
        QString briefing;
        std::optional<ParkedContext> resume;
        ContextMark next;
    };
    // `activity` is what the daemon knows of the thread: when its last turn ended, how large
    // its context was, and now (the cache_cold reason; see context_reset::ThreadActivity).
    // `adapter` is the provider the thread belongs to; without one nothing is parked or resumed.
    std::optional<ContextResetPlan>
    planContextReset(const QString& sessionId, const QString& taskHint, const QString& thread,
                     qint64 turnSequence, const context_reset::ThreadActivity& activity = {},
                     const QString& adapter = {});
    // The plan was carried out: the fresh or resumed context is the member's from now on.
    void noteContextReset(const QString& sessionId, const ContextResetPlan& plan);
    // A provider handoff began a fresh context outside the team's rules: it is the member's from
    // now on, and its task is the one of the next turn the team starts. Without this, that
    // turn would take the new provider's thread for the unnamed thread of the last reset and
    // compare its task against the one that reset was for.
    void noteHandoffContext(const QString& sessionId, qint64 turnSequence);
    // A member's conversation now runs another provider. That changes what a client reads about
    // the member (its agent and its context limit) without changing the team, so this raises the
    // team's revision: a phone that sends `known_revision` reads it again.
    void noteProviderChange(const QString& sessionId);
    // Whether the team's context rules (T-1, ADR 0142) govern this conversation's context: a
    // developer or reviewer of a team. The leader is never reset.
    [[nodiscard]] bool managesContext(const QString& sessionId) const;
    // The repository of a worktree the team made for one of its tasks; nothing for another
    // path. Such a worktree belongs to its team's repository, so git is not asked (T-32).
    [[nodiscard]] QString taskWorktreeRepository(const QString& worktree) const;
    // The team as clients receive it: the document plus each member's number, title and agent.
    [[nodiscard]] QJsonObject teamJson(const Team& team) const;
    [[nodiscard]] QJsonObject agentStatus(const Team& team, qint64 offset, int limit) const;
    // The leader's way back to what a digest summed up or left out: the updates before `before`
    // (0: the newest), newest first, whole, at most `limit` and 16 KiB a page.
    [[nodiscard]] QJsonObject agentUpdates(const Team& team, qint64 before, int limit) const;
    // ADR 0115: the team for team.list and team.changed: teamJson without its tasks and
    // decisions, marked "directory". Its size follows the members, so the sidebar always
    // receives every team; a page reads the rest with team.get.
    [[nodiscard]] QJsonObject directoryJson(const Team& team) const;
    [[nodiscard]] QJsonArray updatesJson(qint64 teamId, int limit = defaultPage,
                                         qint64 beforeId = 0,
                                         const QString& planningRound = {}) const;
    // T-36: the whole text of a task's history entry whose text in the document was cut;
    // nothing when it was not cut or the journal has no copy.
    [[nodiscard]] std::optional<QString> wholeHistoryText(qint64 teamId, const QString& taskId,
                                                          qsizetype entry) const;
    // The entries of the task that have a whole text in the journal.
    [[nodiscard]] QSet<qsizetype> wholeHistoryEntries(qint64 teamId, const QString& taskId) const;

    // `draft` carries the settings and the members with their session ids. Nothing is stored
    // when a rule refuses it.
    // `startAt` empty starts the leader now. Otherwise it is {at, timezone}: the team is
    // stored and the leader waits for that team_start schedule. `now` empty is the clock.
    TeamResult create(Team draft, const QString& actor, const QJsonObject& startAt = {},
                      const QDateTime& now = {});
    // Starts a waiting team now and drops its team_start schedule.
    TeamResult startNow(qint64 teamId, const QString& actor);
    TeamResult updateStartAt(qint64 teamId, const QJsonObject& startAt, const QString& actor,
                             const QDateTime& now = {});
    // Drops the schedule. The team stays waiting until startNow.
    TeamResult cancelStartAt(qint64 teamId, const QString& actor);
    // The team_start runner's delivery. False when no turn was sent: already started,
    // no goal, no leader, or the journal refused the change.
    bool startLeader(qint64 teamId);
    // name, goal, integration_branch, merge_policy, leader_writes_requirements, planning, paused,
    // max_rounds (1 to 5, or 0 for Unlimited), review_place ("board" or "pull_request"),
    // developer_fixes_minor, turn_budget, the context settings (changeContextReset), and repository
    // with an optional reason (T-90); other keys are ignored.
    TeamResult update(qint64 teamId, const QJsonObject& changes, const QString& actor,
                      const PlanningRepositoryCheckout* prepared = nullptr);
    TeamResult updateSharedRules(qint64 teamId, const QJsonObject& changes, const QString& actor);
    [[nodiscard]] QString refreshDigest(const QString& sessionId, qint64 first, qint64 through,
                                        QStringList* reminders) const;
    void noteDigestReminders(const QString& sessionId, const QStringList& reminders);
    TeamResult recordSddCheck(const Team& snapshot, const QString& actor, const QString& change,
                              const QString& repositoryId, const QString& head, bool checked,
                              bool valid, const QJsonObject& validation = {},
                              const QJsonObject& artifacts = {}, const QJsonObject& baselines = {},
                              const QJsonObject& amendment = {});
    [[nodiscard]] static bool validSddAmendmentBindings(const Team& team,
                                                        const QJsonObject& amendment);
    [[nodiscard]] static QJsonObject sddApprovedRound(const Team& team, qint64 number,
                                                      qint64 revision);
    TeamResult startPlanning(qint64 teamId, const QJsonObject& input, const QString& actor);
    // What the leader is told while planning by pull request is open.
    [[nodiscard]] static QString planningInstructions(const Team& team);
    // Whether planning by pull request is open, for each of the leader's turns; what that means
    // is in its host instructions and in the message that opened planning.
    [[nodiscard]] static QString planningTurnNote(const Team& team);
    std::optional<TeamError> recordPlanningCheckout(qint64 teamId, const QString& roundId,
                                                    const QString& worktree, const QString& base,
                                                    const QString& repositoryId);
    std::optional<TeamError> recordPlanningWrite(qint64 teamId, const QString& actor,
                                                 const QString& roundId, qint64 revision,
                                                 const QString& commit, QJsonObject receipt);
    TeamResult planningAction(qint64 teamId, const QString& action, const QJsonObject& payload,
                              const QString& actor);
    TeamResult planningMergeResult(qint64 teamId, const QString& roundId, qint64 revision,
                                   const planning::PullRequest& fact, bool authorized = true);
    std::optional<TeamError> beginPlanningMergeSubmission(qint64 teamId, const QString& roundId,
                                                          qint64 revision,
                                                          const planning::PullRequest& fact);
    void endPlanningMergeSubmission(qint64 teamId);
    [[nodiscard]] QString planningAssignmentTask(const QString& sessionId,
                                                 const QString& messageId) const;
    [[nodiscard]] bool assignmentWaitsForLaneTask(const QString& sessionId,
                                                  const QString& messageId) const;
    TeamResult releasePlanningTask(qint64 teamId, const QJsonObject& payload, const QString& actor);
    TeamResult savePlanDocument(qint64 teamId, qint64 expectedRevision, const QString& markdown,
                                const QString& actor);
    std::optional<TeamError> remove(qint64 teamId,
                                    const QList<QPair<QString, qint64>>& conversations = {});
    // T-69 (TeamCoordinatorDelete.cpp): the team while its members are stopped before it is
    // deleted with their conversations. It starts no turn, sends no digest, asks the user
    // nothing and records no decision; what it would send is held, and sent if it stays.
    [[nodiscard]] std::optional<TeamError> deletionRefusal(qint64 teamId) const;
    void beginDeletion(qint64 teamId);
    void endDeletion(qint64 teamId);
    [[nodiscard]] bool isDeleting(qint64 teamId) const { return deleting_.contains(teamId); }
    // ADR 0114, open point 2 (TeamCoordinatorSettings.cpp): the settings of all teams, kept in
    // the journal. `turn_budget` is what a new team starts from; changing it changes no team.
    // `leader_updates` (ADR 2026-12-30) is that of every team without its own, from then on.
    [[nodiscard]] QJsonObject teamSettings() const;
    [[nodiscard]] int turnBudgetSetting() const;
    [[nodiscard]] LeaderHolds leaderHoldsSetting() const;
    // How much longer a message a member sent its leader waits for the leader's other updates
    // (TeamCoordinatorDigest.cpp); 0 when it starts the leader's turn now.
    [[nodiscard]] qint64 leaderHoldMs(const AgentMessageRecord& message) const;
    // What waits for the team's leader may have changed, or its turn started or ended: once the
    // current step is over, the team's `leader_waiting` says how it stands.
    void noteLeaderWaiting(qint64 teamId);
    std::optional<TeamError> updateTeamSettings(const QJsonObject& changes);
    TeamResult addMember(qint64 teamId, Member member, const QString& actor);
    // T-4: several members in one change, one revision and one update each; all or none.
    TeamResult addMembers(qint64 teamId, QList<Member> members, const QString& actor);
    // T-10: renames a developer's lane; a lane holds no paths.
    TeamResult updateMember(qint64 teamId, const QString& sessionId, const QString& lane,
                            const QString& actor, const QString& reason = {});
    // T-11 (TeamCoordinatorInterrupt.cpp, ADR 0114 §11): the leader interrupts a member. Checks
    // the member, the pause and the hourly limit, then records `leader interrupted <member>:
    // <reason>` in the history of the member's open tasks and in Updates. Errors: not_member,
    // not_allowed, team_paused, invalid_payload, interrupt_limit.
    TeamResult noteLeaderInterrupt(qint64 teamId, const QString& sessionId, const QString& reason,
                                   const QString& actor);
    static constexpr int maximumInterruptsPerHour = 3;
    TeamResult removeMember(qint64 teamId, const QString& sessionId, const QString& actor);
    // T-2 (TeamCoordinatorProviders.cpp): team.provider.set. The members of `chosen` forget an
    // earlier pending switch; those of `switching` move to `target` when their next turn starts.
    // `skipped` lists the members that cannot, each {session_id, name, error_code, reason}, for
    // the team's Updates. With `teamDefault` the provider is also the team's own, the one a
    // member added later starts with. T-3: with `fullAccess` the team's execution policy
    // becomes Full access in the same change, the user having acknowledged the risk; every
    // member but a reviewer takes it when its next turn starts (a reviewer takes it with Codex).
    TeamResult setProvider(qint64 teamId, const ProviderSwitch& target, const QStringList& chosen,
                           const QStringList& switching, const QJsonArray& skipped,
                           bool teamDefault, const QString& actor, bool fullAccess = false);
    // The member's pending switch, if it has one.
    [[nodiscard]] std::optional<ProviderSwitch> pendingSwitch(const QString& sessionId) const;
    // The member's conversation took its pending policy; it is cleared without an Update, the
    // turn's own "Permissions changed" saying so.
    void finishPolicy(const QString& sessionId);
    // The member's pending switch took effect (`reason` empty) or was dropped because of
    // `reason`; either way it is cleared, with an Update.
    void finishProviderSwitch(const QString& sessionId, const QString& reason);
    // T-59: the user chose something else in the member's conversation since the switch.
    void withdrawProviderSwitch(const QString& sessionId);

    // Tasks (ADR 0114 §6), in TeamCoordinatorTasks.cpp. `actor` is "user", "daemon" or the
    // session id of the member that acts; the daemon refuses what its role may not do.
    TeamResult createTask(qint64 teamId, const TaskDraft& draft, const QString& actor,
                          QString* taskId = nullptr);
    TeamResult handoffSdd(const Team& snapshot, const QString& actor,
                          const sdd::Validation& validation, const QString& verifiedBase = {});
    [[nodiscard]] static std::optional<Team> sddRecoveryRound(const Team& team, qint64 number);
    [[nodiscard]] static std::optional<Team> sddHandoffRound(const Team& team, qint64 number);
    [[nodiscard]] static QJsonObject sddRecoveryLinks(const Team& team, const Team& scope,
                                                      const sdd::Validation& validation,
                                                      const QJsonObject& choices, bool confirming);
    TeamResult recoverSddApproval(const Team& snapshot, qint64 number, const PullRequestFact& fact,
                                  const QJsonObject& links, const QJsonObject& confirmation);
    void noteSddHandoffDrift(const Team& snapshot, const QString& reason);
    [[nodiscard]] static QJsonObject approvedSddHandoffRequest(const Team& team);
    [[nodiscard]] static QJsonArray sddDispatchQueue(const Team& team);
    void recordApprovedSddHandoffResult(qint64 teamId, const QJsonObject& request,
                                        const QJsonObject& result);
    TeamResult createSddArchiveTask(qint64 teamId, qint64 number, qint64 revision,
                                    const QString& approvedMerge, const QString& actor,
                                    QString* taskId);
    [[nodiscard]] static QString sddTaskCheckoutBase(const Team& team, const Task& task);
    [[nodiscard]] static QString sddTaskRevision(const Team& team, const Task& task);
    [[nodiscard]] static QJsonObject sddArchiveRound(const Team& team, const QString& taskId);
    [[nodiscard]] static QSet<QString> sddArchiveItems(const Team& team, const QJsonObject& round);
    [[nodiscard]] static QStringList sddArchiveDeliveryMerges(const Team& team,
                                                              const QJsonObject& round);
    TeamResult prepareSddArchive(qint64 teamId, const QString& taskId, const QString& actor,
                                 const QJsonObject& round, const QString& base);
    [[nodiscard]] static QString sddTaskContext(const Team& team, const Task& task,
                                                QString* excerpts = nullptr);
    [[nodiscard]] static bool sddAssignmentMatches(const Team& team, const Task& task);
    // A queued assignment waits for the spec only while its task is unfinished and still its
    // receiver's; otherwise it is dropped like any other that no longer applies.
    [[nodiscard]] static bool assignmentWaitsForSpec(const Team& team, const TeamMessage& message);
    // title, description, lane, depends_on (leader, user); pull_request and note (owner,
    // leader, user); met: [{index, met}] (owner, user).
    // Records a route only: no completion, reviewer verdict, merge or permission approval.
    // Empty taskId permits non-mutating leader advice without allocating a task/worktree.
    TeamResult decideRoute(qint64 teamId, const QString& taskId, const QJsonObject& request,
                           const QString& actor);
    TeamResult updateTask(qint64 teamId, const QString& taskId, const QJsonObject& changes,
                          const QString& actor);
    TeamResult assignTask(qint64 teamId, const QString& taskId, const QString& owner,
                          const QString& actor);
    TeamResult handoverTask(qint64 teamId, const QString& taskId, const QString& owner,
                            const QString& reason, const QString& actor);
    // `note` is the question of a blocked task. `reportedHead` is the commit a hand to review
    // names for work done outside the task's branch (T-38, TeamCoordinatorAttribution.cpp).
    TeamResult moveTask(qint64 teamId, const QString& taskId, const QString& to,
                        const QString& actor, const QString& note = {},
                        const QString& reportedHead = {}, bool userOverride = false);
    TeamResult setCriteria(qint64 teamId, const QString& taskId, const QStringList& texts,
                           const QString& actor);
    // ADR 2026-12-09, TeamCoordinatorSteps.cpp: append a step to a task not done (leader,
    // user), remove one with its criteria from a task not done that keeps another step, and
    // fold a To do task that never started into another open task as its last step, removing
    // it from the board. `step` is the index in the task's steps, from 0.
    TeamResult addStep(qint64 teamId, const QString& taskId, const steps::Draft& step,
                       const QString& actor);
    TeamResult removeStep(qint64 teamId, const QString& taskId, int step, const QString& actor);
    TeamResult foldTask(qint64 teamId, const QString& taskId, const QString& intoId,
                        const QString& actor);
    // TeamCoordinatorGit.cpp. An assignment and a handover make the task's worktree, and a
    // hand to review reads the worktree, through the host on the caller's thread. prepare()
    // asks the host first, where it may answer later, and then calls `then`: the command is
    // run there as always and finds the answer instead of asking. `then` is called at once
    // for a command that would be refused or asks git nothing. One worktree is asked for a
    // task however many commands wait for it.
    struct TaskRequest final {
        enum class Kind { Assign, Handover, Move };
        Kind kind{Kind::Assign};
        qint64 teamId{0};
        QString taskId;
        QString actor;
        QString owner;
        QString reason;
        QString to;
    };
    void prepare(const TaskRequest& request, std::function<void()> then);
    // "user", "daemon", the member's role, or empty for a stranger.
    [[nodiscard]] QString actorRole(const Team& team, const QString& actor) const;
    [[nodiscard]] QString actorName(const Team& team, const QString& actor) const;

    void userMessageReceived(const QString& sessionId);

    // A member's turn ended (ADR 0114 §7): after the leader's turn the waiting digest is sent,
    // and the team is watched for a stall (§8). `stoppedByUser` is the user's Stop; nothing
    // keeps what the member's last turn said (its worker exited, no turn ended).
    void memberTurnEnded(const QString& sessionId, std::optional<bool> stoppedByUser = false);
    // ADR 0114 §8 (TeamCoordinatorStall.cpp). A team with work left and nobody working is
    // moved on: a developer that left its task in progress is nudged once, then the leader
    // is woken, then the user is asked.
    static constexpr int defaultStallPeriodMs = 3 * 60 * 1000;
    static constexpr int maxStallWakes = 2;
    void setStallPeriod(int milliseconds) { stallPeriod_ = milliseconds; }
    void checkStall(qint64 teamId);
    // ADR 0114 §8 (TeamCoordinatorWaits.cpp). A leader or developer can ask to check again after
    // `minutes`. A developer waiting on the leader can also notify them immediately. Until then the
    // watchdog leaves it, and the team it keeps waiting, alone. Kept in memory: after a
    // restart the watchdog takes over.
    static constexpr int maxWaitMinutes = 60;
    TeamResult wait(qint64 teamId, const QString& sessionId, int minutes, const QString& reason,
                    const QString& taskId = {},
                    const QString& waitingOn = QStringLiteral("external"));
    [[nodiscard]] bool isWaiting(const QString& sessionId) const {
        return waits_.value(sessionId).timer != nullptr;
    }
    void setWaitMinuteForTesting(int milliseconds) { waitMinuteMs_ = milliseconds; }
    // A message the member sent to `peer`, a conversation outside its team, failed or was
    // never answered (`reason`, the broker's): the member is woken to decide what to do.
    void outsideMessageFailed(const QString& sessionId, const QString& peer, const QString& reason);
    // ADR 0114 §3 (TeamCoordinatorDecisions.cpp). Only the leader raises a decision; only the
    // user answers one, with one of its choices or free text.
    TeamResult raiseQuestion(qint64 teamId, const QJsonObject& draft, const QString& actor,
                             QString* decisionId = nullptr);
    TeamResult answerDecision(qint64 teamId, const QString& decisionId, const QString& answer,
                              const QString& actor);
    TeamResult answerDecisions(qint64 teamId, const QJsonArray& answers, const QString& actor,
                               QJsonArray* rejected, QJsonArray* accepted, bool batch = true);
    TeamResult withdrawDecision(qint64 teamId, const QString& decisionId, const QString& reason,
                                const QString& actor);

    // ADR 0114 §5 (TeamCoordinatorMerges.cpp): marks every Ready task the integration branch
    // contains as done. Run when a member's turn ends and when a client reads the team. Git
    // is asked through the host, which may answer later; one question is open for a team at a
    // time, and a check asked for meanwhile runs when it is answered.
    void checkMerged(qint64 teamId);
    // ADR 0118 (TeamCoordinatorDone.cpp): every task that records a pull request and is not
    // done is done once the remote says it is merged. Asked when a team is checked for merges,
    // at load and on a timer, at most once per `minimumGap` for a team and for at most
    // maxPullRequestsPerCheck pull requests; an error never moves a task.
    static constexpr int defaultPullRequestPeriodMs = 2 * 60 * 1000;
    static constexpr int defaultPullRequestGapMs = 60 * 1000;
    static constexpr int maxPullRequestsPerCheck = 20;
    void checkPullRequests(qint64 teamId);
    void wakePullRequest(qint64 teamId, const QString& route);
    // Whether the task records a pull request URL: then only the pull request says it is done.
    [[nodiscard]] static bool recordsPullRequest(const Task& task);
    // T-38 (TeamCoordinatorAttribution.cpp): whether `branchHead`, the commit the task's branch
    // points at, is work of the task's own, and whether the task was handed to review with a
    // commit of its own branch. Only then does git's rule make it done.
    [[nodiscard]] static bool branchHasOwnCommits(const Task& task, const QString& branchHead);
    [[nodiscard]] static bool reviewedOwnCommit(const Task& task);
    // The head a hand to review records: the branch's own commit read from git, or, for work
    // done in another worktree or repository, the pull request with the commit it names.
    // Refused when there is neither.
    [[nodiscard]] static std::optional<TeamError> attributeHead(const Team& team, Task& task,
                                                                const QString& readHead,
                                                                const QString& reportedHead);
    void setPullRequestPeriod(int periodMs, int minimumGapMs);
    // The leader closes a task by hand: `evidence` is a pull request URL or a commit. With a
    // decision id as the evidence, closeByDecision.
    TeamResult closeTask(qint64 teamId, const QString& taskId, const QString& evidence,
                         const QString& note, const QString& actor);
    // The task's owner (or the leader) closes it without a merge, because the user chose the
    // decision's choice that says so.
    // TeamCoordinatorPlanReview.cpp. The leader invites the owner to have the plan's pull
    // request reviewed at `head`: GitHub is read first, then one "plan_review" decision is
    // raised for the round and head, and `done` gets its id.
    using PlanReviewOffered =
        std::function<void(const std::optional<TeamError>&, const QString& decisionId)>;
    void offerPlanReview(const QString& leaderSession, qint64 number, const QString& head,
                         PlanReviewOffered done);
    TeamResult closeByDecision(qint64 teamId, const QString& taskId, const QString& decisionId,
                               const QString& note, const QString& actor);
    // Whether a merge check, a review's diff or a prepared command is still with git.
    [[nodiscard]] bool checksOpen() const {
        return !mergeChecks_.isEmpty() || !pullRequestChecks_.isEmpty() ||
               !pullRequestLinks_.isEmpty() || !reviewDiffs_.isEmpty() ||
               !reviewComments_.isEmpty() || !worktreeWaits_.isEmpty() || handoffsAsked_ > 0;
    }
    // A worktree or a task's folder is being deleted, or waits its turn in a cleanup.
    [[nodiscard]] bool removalsOpen() const;

    // ADR 0114 §2: the team's reviewer answered the review it was sent, or its turn failed
    // (`failure` set). `noFindings` is the verdict line of ADR 0067; a reply without that
    // line has no verdict and is not counted (T-19).
    // `messageId` is the review request that ended. A review is bound to its request from
    // the moment it starts, sent or still held, so a request with another id is ignored.
    // T-23: the reviewer a member's "reviewer" names: the only one, else the one that reviews
    // or last reviewed its tasks; empty when that is not one reviewer.
    [[nodiscard]] static QString reviewerFor(const Team& team, const QString& sessionId);
    // With no reviewer the leader reviews, if its agent can: it holds the team's one review
    // slot. A reviewer that joins takes that slot's reviews over, the one in flight first.
    // Called after every change of the team's members.
    void syncLeaderReview(Team& team);
    [[nodiscard]] bool leaderReviews(const Team& team) const;
    void reviewFinished(const QString& reviewerSession, const QString& messageId,
                        const QString& text, bool noFindings, const QString& failure = {});
    // The request for a kept verdict's severities (TeamCoordinatorSeverities.cpp) will not be
    // answered: it was refused, expired or never sent. The verdict is recorded without them.
    // Any other message is ignored.
    void severitiesRequestFailed(const QString& reviewerSession, const QString& messageId,
                                 const QString& reason);
    // faifocode#295 (TeamCoordinatorTamper.cpp): what the review bound to `messageId` reviews;
    // nothing when that review is not in flight.
    [[nodiscard]] std::optional<review_integrity::Scope>
    reviewScope(const QString& reviewerSession, const QString& messageId) const;
    // The reviewer changed the branch during that review: its verdict does not count.
    void reviewTampered(const QString& reviewerSession, const QString& messageId,
                        const QJsonArray& changes);
    // T-19 (TeamCoordinatorReviewTools.cpp), the leader's: void the last recorded verdict of
    // a task, which goes back to In review with its round counted once less; or accept a
    // review made outside the board, which makes a task in review, or blocked by its review,
    // Ready.
    TeamResult voidReview(qint64 teamId, const QString& taskId, const QString& reason,
                          const QString& actor);
    TeamResult acceptReview(qint64 teamId, const QString& taskId, const QString& evidence,
                            const QString& reason, const QString& actor);
    // The user's, from the desktop (TeamCoordinatorFindingResolutions.cpp): close the task's open
    // findings of any severity, each `accepted` or `handed_over` to another task with a
    // criterion, with a note for the history. The task becomes Ready on the current clean head.
    struct FindingClosure final {
        QString id;
        QString status;
        QString task;
        QString criterion;
    };
    TeamResult closeFindings(qint64 teamId, const QString& taskId,
                             const QList<FindingClosure>& closures, const QString& note,
                             const QString& actor);
    // How many times a reply without a verdict is answered by asking the reviewer again.
    static constexpr int verdictRetries = 1;

    // The quiet period after which an idle member receives a burst of messages. Zero since
    // ADR 2026-12-09. The leader's digest waits for as long as its updates may be held (ADR
    // 2026-12-30); a quiet period tests set replaces every one of those holds.
    static constexpr int defaultQuietPeriodMs = 0;
    void setQuietPeriod(int milliseconds) { quietPeriod_ = milliseconds; }

    // ADR 0114 §10 (TeamCoordinatorStorage.cpp), the user's only, from the desktop: the disk
    // under the team's worktrees with the done tasks whose worktree is still on it, and the
    // removal of one of those worktrees. Both answer `done` once the host measured or removed;
    // a refusal answers at once and changes nothing.
    using StorageAnswer = std::function<void(const std::optional<TeamError>&, const QJsonObject&)>;
    // With the removal, `note` names in words each conversation that could not be moved out
    // of the folder; empty when there was none.
    using RemovalAnswer = std::function<void(const TeamResult&, const QString& note)>;
    void storage(qint64 teamId, StorageAnswer done);
    void removeWorktree(qint64 teamId, const QString& taskId, const QString& actor,
                        RemovalAnswer done);
    // T-23 (TeamCoordinatorCleanup.cpp): a background cleanup of done worktrees. It answers at
    // once with the team's cleanup state (cleanupJson) and removes them one after another, each
    // through removeWorktree and its checks, while the host works off its event loop. A
    // worktree a check refuses is kept with its reason, and the others are still removed; asked
    // again while a cleanup runs, the worktrees join its queue.
    using CleanupAnswer =
        std::function<void(const std::optional<TeamError>&, const QJsonObject& cleanup)>;
    void cleanupWorktrees(qint64 teamId, const QStringList& taskIds, const QString& actor,
                          CleanupAnswer done);
    // ADR 0140 (TeamCoordinatorMergedCleanup.cpp): the leader removes the worktrees of merged
    // tasks, those named or every one left, and then the places reported on this computer
    // (TeamCoordinatorPlaces.cpp). Answers {removed, kept: [{task_id, reason, next, places}],
    // refused, pending, space} once each has its outcome or the wait is over; what is pending
    // goes on.
    void cleanupMerged(qint64 teamId, const QStringList& taskIds, bool allMerged,
                       const QString& actor, CleanupAnswer done);
    // Under the 30 seconds an agent's tool call may take.
    static constexpr int defaultMergedCleanupWaitMs = 20'000;
    void setMergedCleanupWait(int milliseconds) { mergedCleanupWait_ = milliseconds; }
    // ADR 0140 (TeamWorkplaces.cpp): where the task's owner, its reviewer and the leader worked.
    // `changes` has places, withdraw, confirm and the leader's cleaned; all of it or nothing.
    TeamResult reportPlaces(qint64 teamId, const QString& taskId, const QJsonObject& changes,
                            const QString& actor);
    // The folders a turn of this conversation in `directory` may write to besides it: those of
    // the open task it works on or reviews there, and no other task's.
    [[nodiscard]] QStringList writablePlaces(const QString& session,
                                             const QString& directory) const;
    // The done tasks whose merged work still has its worktree.
    [[nodiscard]] static QStringList mergedWorktreesLeft(const Team& team);
    // {run, active: [{task_id, state: queued|removing}], last: {run, removed, kept, notes,
    // freed_bytes, freed_exact, finished_at} or null}. Kept in memory only, so a restarted
    // daemon has no cleanup that "runs".
    [[nodiscard]] QJsonObject cleanupJson(qint64 teamId) const;
    // The done tasks whose worktree is a folder on disk other than the main checkout.
    [[nodiscard]] static QList<const Task*> doneWorktrees(const Team& team);
    // ADR 2026-12-28 (TeamCoordinatorRefresh.cpp). The blockers that refuse a refresh now.
    [[nodiscard]] QJsonArray refreshBlockers(qint64 teamId) const;
    // The `refresh` block of team.get.
    [[nodiscard]] QJsonObject refreshState(qint64 teamId) const;
    struct Refreshed final {
        TeamResult result;
        QJsonArray blockers;
        qint64 round{0};
        int tasks{0};
        // The developers and reviewers whose next turn starts a new context.
        QStringList members;
    };
    // The runtime's part of the refresh, inside the same journal transaction.
    using RefreshWrites = std::function<bool(const Team& next, qint64 round, int tasks,
                                             const QStringList& members, QString* error)>;
    // What refresh would refuse with, asked without changing anything.
    [[nodiscard]] Refreshed refreshRefusal(qint64 teamId, qint64 expectedRevision,
                                           const QJsonObject& chosen) const;
    Refreshed refresh(qint64 teamId, qint64 expectedRevision, const QString& actor,
                      bool deleteHistory, const RefreshWrites& writes,
                      const QJsonObject& chosen = {});
    [[nodiscard]] QJsonObject roundsJson(qint64 teamId, qint64 before, int limit) const;
    // Nothing when the team has no such round.
    [[nodiscard]] std::optional<QJsonObject>
    roundJson(qint64 teamId, qint64 round, const QString& section, qint64 before, int limit) const;
    // An archived task and its round.
    [[nodiscard]] std::optional<std::pair<Task, qint64>> archivedTask(qint64 teamId,
                                                                      const QString& taskId) const;
    void loadArchivedDependencies(Team& team, const QSet<QString>& archiving = {}) const;
    [[nodiscard]] QString archivedTaskState(qint64 teamId, const QString& taskId) const;
    // task_archived when one of the ids is off the board because a refresh moved it.
    [[nodiscard]] std::optional<TeamError> archivedRefusal(qint64 teamId,
                                                           const QStringList& taskIds) const;
    // T-10 (TeamCoordinatorDelete.cpp): team.delete with its done tasks' worktrees, the user's
    // only, from the desktop. Each worktree goes through removeWorktree and its checks, one after
    // another, while the team still says whose it is; then the team is deleted as remove() does.
    // `worktrees` is {removed: [path], kept: [{path, reason}], notes: [text]}, also with an
    // error: a worktree with changes, with commits on no remote branch, or that an open task
    // also uses is kept.
    using DeleteAnswer =
        std::function<void(const std::optional<TeamError>&, const QJsonObject& worktrees)>;
    // A member whose work did not stop: the worktree it is in, and those of the tasks it owns
    // or reviews, are kept.
    struct Unstopped {
        QString session;
        QString title;
        QString worktree;
    };
    void removeWithWorktrees(qint64 teamId, DeleteAnswer done,
                             const QList<QPair<QString, qint64>>& conversations = {},
                             const QList<Unstopped>& unstopped = {});

    // A deleted conversation leaves its team (ADR 0114, open point 4).
    void conversationDeleted(const QString& sessionId);
    // Archiving a member is refused; a reason, or nothing when it may be archived.
    [[nodiscard]] std::optional<TeamError> archiveRefusal(const QString& sessionId) const;

  signals:
    void teamChanged(const QJsonObject& team);
    void leaderIntegrationChanged(const QString& sessionId);
    void approvedSddHandoffReady(qint64 teamId);
    // T-23: the team's cleanup of worktrees moved on; storage is read again.
    void storageChanged(qint64 teamId);
    void teamRemoved(const QString& teamId, const QString& repository);

  protected:
    // The record once its note stands.
    [[nodiscard]] static QJsonObject finishedNote(QJsonObject record);
    // Remembers since which revision only the draft changed.
    static void stampDraft(Team& team, const Team& before);
    [[nodiscard]] QJsonObject boardPreview(const Team& team) const;
    [[nodiscard]] QJsonObject roundHandover(const Team& team, const QString& note,
                                            const QString& writtenBy, bool edited) const;

    [[nodiscard]] static QString questionKey(const QString& question);
    [[nodiscard]] static QString quiescenceReason(const Team& team);

    void unquiesce(qint64 teamId);

    // One Updates entry to store with the next commit.
    struct Update final {
        QString kind;
        QString text;
        QString taskId;
        bool actionable{false};
        QJsonObject data;
        // Who the update comes from. Empty is whoever's command is committed; an update the
        // daemon works out from a command (a task freed, a goal reached, a merge to offer) names
        // the daemon, so the digest does not take it for the caller's own action (T-9).
        QString actor;
    };

    // The team's Updates from the journal, within the bounds of Team.h.
    [[nodiscard]] QList<TeamUpdateRecord> updateRecords(qint64 teamId, bool undigestedOnly,
                                                        int limit, qint64 beforeId = 0,
                                                        qint64 fromId = 0) const;
    [[nodiscard]] Team* mutableTeam(qint64 teamId);
    [[nodiscard]] Team* mutableTeamOf(const QString& sessionId);
    // Stores `team` with revision + 1 and the updates, then emits teamChanged. On a journal
    // failure the in-memory team is restored from `before`.
    std::optional<TeamError> commit(Team& team, const Team& before, const QString& actor,
                                    const QList<Update>& updates, bool atomicUpdates = false,
                                    const std::function<bool(QString*)>& within = {},
                                    const QList<Task>& newlyArchived = {});
    // A team's own holds for its leader's updates, or null for those of the settings.
    std::optional<TeamError> changeLeaderUpdates(Team& team, const QJsonValue& value,
                                                 QList<Update>& updates);
    // A team's own budget, from team.update; a team paused by its budget runs again when the
    // new one leaves turns. The turns used stay counted.
    std::optional<TeamError> changeTurnBudget(Team& team, const QJsonValue& value,
                                              QList<Update>& updates);
    // TeamCoordinatorPlanning.cpp: only the user starts or ends planning.
    std::optional<TeamError> changePlanning(Team& team, const QJsonObject& changes,
                                            const QString& actor, QList<Update>& updates) const;
    void planningEnded(qint64 teamId);
    // TeamCoordinatorPlanReview.cpp.
    [[nodiscard]] std::optional<TeamError>
    planReviewRefusal(const QString& leaderSession, qint64 number, const QString& head) const;
    void raisePlanReview(const QString& leaderSession, qint64 number, const QString& head,
                         const PullRequestFact& fact, const PlanReviewOffered& done);
    void planReviewAnswered(Team& team, const QString& decisionId, bool requested);
    // Cancels what the planning no longer backs, before a change of the team is stored.
    static void reconcilePlanReviews(Team& team, QList<Update>& updates);
    // The pull request moved on: what was offered or asked for another head is cancelled.
    [[nodiscard]] bool isOpenPlanPullRequest(const Team& team, const PullRequestFact& fact) const;
    // TeamCoordinatorFlow.cpp: a message stored with the state change that asks for it.
    void queueWithState(Team& team, TeamMessage message, QList<Update>& updates);
    static void dropQueuedMessage(Team& team, const QString& id);
    static void planHeadMoved(Team& team, const QString& head, QList<Update>& updates);
    static void cancelPlanReview(Team& team, PlanReview& review, const QString& reason,
                                 QList<Update>& updates);
    void startPlanReview(qint64 teamId);
    [[nodiscard]] bool planReviewFinished(const QString& reviewerSession, const QString& messageId,
                                          const QString& text, bool noFindings,
                                          const QString& failure);
    void requeueInterruptedPlanReviews(qint64 teamId);
    [[nodiscard]] static review_integrity::Scope planReviewScope(const Team& team,
                                                                 const PlanReview& review);
    [[nodiscard]] static QString planReviewText(const Team& team, const PlanReview& review);
    // TeamCoordinatorPlanningPullRequest.cpp: planning by pull request.
    std::optional<TeamError> changePullRequestPlanning(Team& team, bool planning, bool cancelled,
                                                       QList<Update>& updates) const;
    void planningOpened(qint64 teamId);
    // A plan pull request found for the plan branch, or the facts read for it. Returns true
    // when the merge ended planning.
    void linkPlanPullRequest(Team& team, const PullRequestLink& link, QList<Update>& updates);
    // Tells the leader once why the plan's pull request is not linked, until the reason changes.
    void notePlanProblem(const Team& team, const QString& problem, bool actionable,
                         QList<Update>& updates);
    [[nodiscard]] bool sddChangeInUse(const Team& team, const QString& change,
                                      const QString& repositoryId) const;
    bool applySddPlanFact(Team& team, const PullRequestFact& fact, QList<Update>& updates);
    bool applyPlanFact(Team& team, const PullRequestFact& fact, QList<Update>& updates);
    void planMerged(qint64 teamId);
    void enqueuePlanningWake(Team& team, const TeamMessage& message);
    void restoreDocumentPlanning(qint64 teamId);
    bool enqueueDependencyResumes(Team& team, const Team& before, QList<Update>& updates);
    void enqueuePlanningAssignment(Team& team, const Task& task, const QString& actor,
                                   bool handover = false, const QString& reason = {});
    std::optional<TeamError> planningScopeEdit(const Team& team, const Task& task,
                                               const QString& requestedPlan = {}) const;
    // Applies context_reset and the settings of rules::readContextLimits from team.update when
    // present, with one update that names each old and new value. A turn already running is
    // left alone: the limits are read when a turn ends or a member is woken.
    std::optional<TeamError> changeContextReset(Team& team, const QJsonObject& changes,
                                                QList<Update>& updates);
    // T-90 (ADR 0123), in TeamCoordinatorRepository.cpp: moves the team to another
    // repository (and integration branch). Tasks that already have a branch keep the
    // repository they were started in; nothing on disk moves.
    std::optional<TeamError> changeRepository(Team& team, const QJsonObject& changes,
                                              const QString& actor, QList<Update>& updates,
                                              const PlanningRepositoryCheckout* prepared);
    // The repository a new task names, checked; empty values for the team's own.
    [[nodiscard]] bool completedSddHandoff(const Team& team, const QJsonObject& record) const;
    TeamResult createTaskWithSddLink(qint64 teamId, const TaskDraft& draft, const QString& actor,
                                     QString* taskId, const QString& deliverable, QJsonObject link,
                                     std::optional<qsizetype> archiveRound = std::nullopt,
                                     qsizetype handoffHistoryIndex = -1);
    [[nodiscard]] static qsizetype sddHistoricalIndex(const Team& team, qint64 number);
    [[nodiscard]] static QJsonObject sddArchiveEvidence(const Team& team, const QJsonObject& round);
    static void setSddArchive(Team& team, const QString& taskId, const QJsonObject& archive,
                              bool archived = false);
    [[nodiscard]] static bool sddArchiveFactMatches(const Team& team, const Task& task,
                                                    const PullRequestFact& fact);
    std::optional<TeamError> taskRepository(const Team& team, const TaskDraft& draft,
                                            Task& task) const;
    std::optional<TeamError> setSddFollowUp(const Team& team, const QJsonValue& source,
                                            Task& task) const;
    // T-93 (ADR 0123 §9), in TeamCoordinatorBranchNames.cpp: names the branch of a task not
    // started yet, `type`/`slug` or the title's when empty, refused when another branch or a
    // task of a team in the same repository has that name or clashes with it as a folder.
    // `unchecked` is set when the repository's own branches were not known yet.
    std::optional<TeamError> nameTaskBranch(const Team& team, Task& task, const QString& type,
                                            const QString& slug, bool* unchecked = nullptr) const;
    // Leaves the developer's open tasks unassigned, with an entry in their history.
    void unassignTasksOf(Team& team, const QString& sessionId, const QString& actor,
                         const QString& reason, QList<Update>& updates);
    // A counted review pass beyond the team's Max review passes is the user's to allow: raises
    // one "review_pass" decision on the task (or names the open one) and refuses the leader's
    // request with `user_decision_required`. The task stays blocked until the answer.
    TeamResult askUserForReviewPass(Team& team, const QString& taskId, const QString& head,
                                    const QString& reason, const QString& actor);
    // accept_findings: the leader closes the task's open p2/nit findings, handing each over to
    // another task (which gets a criterion for it) or accepting it, and the task becomes Ready.
    // With actor `user` (closeFindings), any severity, at any pass; the reason is the note.
    TeamResult acceptFindings(Team& team, const QString& taskId,
                              const review_policy::Request& request, const QString& reason,
                              const QString& actor);
    // The user's answer: the first choice sends the task to review for one pass; any other
    // leaves it blocked for the leader to close or hand over.
    void reviewPassAnswered(Team& team, Task& task, const QString& decisionId, bool allowed,
                            QList<Update>& updates);
    Decision& raiseDecision(Team& team, const QString& kind, const QString& question,
                            const QString& context, const QStringList& choices,
                            const QString& recommended, const QString& taskId,
                            const QString& raisedBy);
    static void addHistory(Task& task, const QString& actor, const QString& kind,
                           const QString& text, const QJsonObject& data = {});
    // T-36: saves the whole texts of the entries cut since the last save, after the document.
    void saveWholeHistoryTexts(Team& team);
    [[nodiscard]] std::optional<Candidate> candidate(const QString& sessionId) const;
    // Moves a task and records it; no permission check. Adds the actionable updates.
    void applyMove(Team& team, Task& task, const QString& to, const QString& actor,
                   const QString& reason, QList<Update>& updates);
    // T-53: blocks a task that already had the passes a lowered limit allows; true if it did.
    bool blockAtLoweredLimit(Team& team, Task& task, QList<Update>& updates);
    // Starts a turn of `toSession` after the commit that caused it, counted against the
    // budget; held while the team is paused (TeamCoordinatorFlow.cpp).
    virtual void wake(const Team& team, const TeamMessage& message);
    // Pauses a running team whose budget is used up and asks whether to continue.
    void pauseIfBudgetUsed(Team& team, QList<Update>& updates);
    // Sends the messages held while paused, in order, once the team runs again.
    void releaseHeld(qint64 teamId);
    // T-28 (TeamCoordinatorOutbox.cpp): the send step of wake(): settles the receiver's moves,
    // points it at its worktree and queues the message.
    void send(qint64 teamId, const TeamMessage& message);
    void scheduleOutbox();
    [[nodiscard]] bool assignmentWakeWaits(const Team& team, const TeamMessage& message) const;
    void sendFromOutbox();
    // The rest of one outbox entry once its conversation stands where it should: posts it
    // when `deliver`, then forgets it.
    void finishOutboxEntry(qint64 teamId, const QJsonObject& entry, bool deliver);
    void retryOutboxEntry(const QString& id);
    // ADR 0114 §2: holds the entry of an idle member that has more waiting for one quiet period.
    [[nodiscard]] bool holdForQuiet(const Team& team, const QJsonObject& entry);
    [[nodiscard]] bool waitsInQuietBurst(const Team& team, const QJsonValue& value,
                                         const QString& session) const;
    [[nodiscard]] bool waitsForPreparation(const Team& team, const QJsonObject& entry);
    [[nodiscard]] bool messageAwaitsDelivery(const QString& id, bool planningAssignment) const;
    // Whether an outbox entry is still for a member that has not received it.
    [[nodiscard]] bool stillDelivers(qint64 teamId, const TeamMessage& message) const;
    void forgetRelocations(qint64 teamId, const QString& sessionId);
    void notePointError(qint64 teamId, const TeamMessage& message, const QString& error);
    // Ends a Planning outbox entry whose worktree is gone: noted on the task, the leader told.
    void withdrawForMissingWorktree(qint64 teamId, const QJsonObject& entry,
                                    const TeamMessage& message);
    void applyMergeFacts(qint64 teamId, const QList<Task>& asked,
                         const QHash<QString, TaskFacts>& facts);
    void applyPullRequestFacts(qint64 teamId, const QHash<QString, PullRequestFact>& facts);
    // T-3: records the pull request found for a task's branch on the task, once, or tells the
    // leader why it cannot (TeamCoordinatorPullRequestMatch.cpp).
    void applyPullRequestLinks(qint64 teamId, const QHash<QString, PullRequestLink>& links);
    // Whether the answer is about the task as it is now: its repository, origin and branches.
    [[nodiscard]] bool linkIsFor(const Team& team, const Task& task,
                                 const PullRequestLink& link) const;
    // Moves a task that is not done to done (ADR 0118): withdraws its merge decisions and its
    // place with the reviewer, and records `kind` with `data` in its history.
    // What git says now about the work a ready task was accepted for (ADR 0134). A git that
    // does not answer is not a git that answers something else: `unread` finishes nothing and
    // is asked again, and only `changed` or another `head` withdraws the acceptance.
    struct AcceptedWork {
        QString head;        // Empty when git did not say.
        bool changed{false}; // Another origin, changes that are not committed, or it is gone.
        bool unread{false};
        [[nodiscard]] bool movedFrom(const QString& accepted) const {
            return !head.isEmpty() && head != accepted;
        }
    };
    [[nodiscard]] AcceptedWork readAcceptedWork(const Team& team, const Task& task,
                                                bool withCheckout) const;
    void invalidateAcceptance(Team& team, Task& task, const QString& reason,
                              QList<Update>& updates);
    void refreshAcceptances(Team& team, QList<Update>& updates);
    // A merged pull request the daemon cannot take as the task's completion: the user is asked
    // once whether to close the task, so the team does not wait for a close no one can make.
    void askToCloseMerged(Team& team, const Task& task, const PullRequestFact& fact,
                          QList<Update>& updates);
    void finishTask(Team& team, Task& task, const QString& actor, const QString& reason,
                    const QString& kind, const QJsonObject& data, QList<Update>& updates);
    // The goal_reached update, when every task is done.
    static void noteGoalReached(const Team& team, QList<Update>& updates);
    // Offers each Ready task whose dependencies are done for merging, once: an actionable
    // update for the leader, and under mergePolicy "user" a "Merge T-n?" decision. A task that
    // records a pull request is offered only from an answer about it: `fresh` is the one just
    // read. Without it, or with `askMissing` for one that is not in it, the remote is asked and
    // its answer offers the task.
    using PullRequestFacts = QHash<QString, PullRequestFact>;
    void offerMerges(Team& team, QList<Update>& updates, const PullRequestFacts* fresh = nullptr,
                     bool askMissing = false);
    // Whether the task's pull request is open at the accepted commit; notes once why not.
    bool pullRequestCarriesWork(Team& team, Task& task, const PullRequestFacts* fresh,
                                bool askMissing, QList<Update>& updates);
    // Takes back the offers of tasks whose pull request was closed or left the accepted work.
    void withdrawMovedOffers(Team& team, const PullRequestFacts& facts, QList<Update>& updates);
    // Whether the user let the leader merge the task and its pull request is still to be read
    // before the leader may.
    [[nodiscard]] static bool permissionWaits(const Team& team, const Task& task);
    // The task records another pull request than `before`: an offer made without it is made again
    // from an answer about the new one.
    void pullRequestChanged(Team& team, Task& task, const QString& before, QList<Update>& updates);
    // Asks about this pull request at once, whatever the time of the last check.
    void askBeforeMerge(qint64 teamId, const QString& url);
    // The command that merges the accepted commit and nothing pushed after it.
    [[nodiscard]] static QString pinnedMerge(const Task& task);
    // The last thing the board said about the task's pull request, so the same is said once.
    [[nodiscard]] static QString lastPullRequestNote(const Task& task);
    // Takes back every merge offer, permission and open merge decision of the tasks that are not
    // done; their acceptances stay. True when there was an offer or a permission.
    static bool withdrawMergeOffers(Team& team, const QString& reason);
    // The same for one task, whose acceptance ends.
    static void withdrawMergeOffer(Team& team, Task& task, const QString& reason);
    // Sends the next queued task to an idle reviewer (TeamCoordinatorReviews.cpp). The diff is
    // read through the host first, which may answer later; nothing of the team changes until
    // then, so a restart meanwhile leaves the task queued.
    void pumpReviews(qint64 teamId);
    [[nodiscard]] bool reviewDiffPending(qint64 teamId, const QString& reviewer) const;
    // Starts the review the diff was read for, if that task is still the next one of that
    // reviewer as it was.
    void startReview(qint64 teamId, const QString& reviewerSession, const Task& asked,
                     const QString& repository, const QString& integration,
                     const std::optional<TaskDiff>& diff);
    // T-23 (TeamCoordinatorReviewers.cpp): a task entering In review goes to one reviewer's
    // queue, or waits while the team has none; it leaves every queue and review in flight; a
    // reviewer that joins takes what waited; one that leaves hands its reviews over, the one
    // in flight first and not counted.
    static void queueReview(Team& team, const Task& task);
    // developer_fixes_minor: the task's developer hands it back after a review that found only
    // p2/nit findings, on a new commit. The findings become fixed_by_developer and the task
    // Ready, without another pass. False, with nothing changed, otherwise.
    bool closeMinorFixes(Team& team, Task& task, const QString& actor, QList<Update>& updates);
    // Whether the task's developer may close its last review's findings that way.
    [[nodiscard]] static bool developerCloses(const Team& team, const Task& task);
    // Whether that developer recorded, since the verdict, what it checked on the commit it hands
    // back: a note on the task that names it.
    [[nodiscard]] bool fixVerified(const Team& team, const Task& task) const;
    static void dropReview(Team& team, const QString& taskId);
    static void reviewerJoined(Team& team, const QString& sessionId);
    static void reviewerLeft(Team& team, const QString& sessionId);
    static bool rebalanceReviewQueues(Team& team);
    // Moves one queued review the source slot has not started to the idle slot.
    static bool moveQueuedReview(Team& team, qsizetype sourceIndex, qsizetype idleIndex);
    // The questions of a task the review blocked.
    [[nodiscard]] static QString noVerdictQuestion(const QString& language, int round, int replies);
    [[nodiscard]] static QString roundLimitQuestion(const QString& language, int round,
                                                    int maxRounds);
    [[nodiscard]] static bool blockedByReview(const Task& task);
    [[nodiscard]] static QString reviewText(const Team& team, const Task& task,
                                            const std::optional<TaskDiff>& diff);
    // TeamCoordinatorSeverities.cpp. What a reviewer is told about the block its findings need.
    [[nodiscard]] static QString severityBlockGuide();
    // The one request for the severities of a verdict that came without a readable block.
    [[nodiscard]] static QString severitiesText(const Team& team, const Task& task,
                                                const KeptVerdict& verdict);
    // The severities the reviewer's answer gives a kept verdict; nothing when the answer has
    // no valid block, is about another commit, or is milder than the verdict was.
    [[nodiscard]] static std::optional<review_policy::Record>
    severitiesOf(const KeptVerdict& verdict, const QString& answer, const Task& task,
                 const QString& reviewer);
    // After a restart: whether the request bound to the slot can still reach its reviewer.
    [[nodiscard]] static bool severitiesStillComing(const Team& team, const ReviewSlot& slot,
                                                    const QString& requestState);
    // T-40: records the answer of the review bound to `messageId`, with the comment its
    // findings left on the pull request when it was reviewed there. A verdict without readable
    // severities is kept and its reviewer asked for them once; that answer records it.
    void recordReview(const QString& reviewerSession, const QString& messageId,
                      const QString& reply, bool replyNoFindings, const QString& replyFailure,
                      const std::optional<ReviewComment>& replyComment);
    // The rounds a task in review has: those of the team when it entered review.
    [[nodiscard]] static int roundLimit(const Team& team, const Task& task);
    // Sends the team's digest when the first of its updates has been held for long enough.
    void scheduleDigest(qint64 teamId);
    // The updates that need the leader and how long until then; nothing when none does.
    [[nodiscard]] std::optional<LeaderWaiting> digestWaiting(qint64 teamId);
    void refreshLeaderWaiting(qint64 teamId);
    [[nodiscard]] LeaderHolds leaderHolds(const Team& team) const;
    // The holds that apply to the team changed: what waits is timed again.
    void leaderHoldsChanged(qint64 teamId);
    // One digest of every update since the last one, when one of them is actionable and is not
    // held any more.
    void sendDigest(qint64 teamId);
    // The digest the leader is due and the last update it covers, reading nothing; nothing
    // when no update since the last digest needs the leader, or the team is paused or at rest.
    std::optional<TeamMessage> dueDigest(qint64 teamId, bool render = false);
    bool postQueuedDigest(qint64 teamId, TeamMessage message);
    // The digest up to `lastUpdate` reached its leader: its updates are read, its timer stops.
    void digestRead(qint64 teamId, qint64 lastUpdate);
    // ADR 0114, open point 5: holds an assignment the leader makes before the first plan is
    // approved, behind one "Start these N tasks?" decision. True when it was held.
    bool holdForFirstPlan(qint64 teamId, const QString& taskId, const QString& actor);
    void askFirstPlan(Team& team);
    void askFirstPlanAgain(qint64 teamId);
    // Points the owner at the task's worktree and sends the assignment.
    // ADR 0114 §7 (TeamCoordinatorRelocations.cpp): moves a member out of the worktrees it was
    // handed out of and forgets each move that is settled: done, or no longer needed. Git runs
    // off this thread; `done`, if given, gets why one is still waiting, or nothing.
    void settleRelocations(qint64 teamId, const QString& sessionId, PointDone done);
    void settleStep(qint64 teamId, const QString& sessionId, PointDone done);
    // Where a conversation handed out of `move.from` goes; nothing when it needs no switch.
    [[nodiscard]] std::optional<QString> relocationHome(const Team& team,
                                                        const Relocation& move) const;
    // Moves stored before a restart are settled when the teams are loaded.
    void settleStoredRelocations();
    // One worktree switch of a conversation at a time: `job` runs now, or after the jobs
    // before it, and ends with conversationFree().
    void whenConversationFree(const QString& sessionId, std::function<void()> job);
    void conversationFree(const QString& sessionId);
    void deliverAssignment(const Team& team, const Task& task, const QString& from, bool handover,
                           const QString& reason = {});
    [[nodiscard]] static QString assignmentText(const Team& team, const Task& task,
                                                const QString& fromName, bool handover,
                                                const QString& reason);
    // Why the command is refused before git is asked for anything; nothing when it may go on.
    [[nodiscard]] std::optional<TeamError> assignRefusal(const Team& team, const Task& task,
                                                         const QString& owner,
                                                         const QString& actor) const;
    [[nodiscard]] std::optional<TeamError> handoverRefusal(const Team& team, const Task& task,
                                                           const QString& owner,
                                                           const QString& reason,
                                                           const QString& actor) const;
    // The task's worktree and what its hand to review reads: the answer prepare() got, or the
    // host's on this thread.
    [[nodiscard]] WorktreeAnswer worktreeFor(const Team& team, const Task& task);
    [[nodiscard]] HandoffFacts handoffFor(const Team& team, const Task& task) const;
    void worktreeAnswered(qint64 teamId, const QString& taskId, const WorktreeAnswer& answer);

    LocalJournal* journal_{nullptr};
    TeamHostPort* host_{nullptr};
    QHash<qint64, Team> teams_;
    QSet<qint64> deleting_; // T-69
    // Checks whose question to git is open, and those asked for again meanwhile: a team id
    // for the merge check, "<team>/<developer>" for the lane check.
    // Reviewers whose next review waits for git to read its diff, as "<team>/<session>".
    QSet<QString> reviewDiffs_;
    // T-40: reviews whose comment is being posted on the pull request, by request id.
    QSet<QString> reviewComments_;
    QSet<qint64> mergeChecks_;
    QSet<qint64> mergeChecksAgain_;
    QSet<qint64> pullRequestChecks_;
    QHash<qint64, QStringList> pullRequestWakes_;
    QSet<qint64> pullRequestWakeTimers_;
    struct PullRequestCi final {
        QString url;
        QString head;
        QString oldestUpdate;
        QJsonObject checks;
        QHash<QString, QJsonObject> runs;
    };
    QHash<qint64, QHash<QString, PullRequestCi>> pullRequestCi_;
    void schedulePullRequestWake(qint64 teamId);
    void observePullRequestCi(const Team& team, const Task& task, const PullRequestFact& fact,
                              QHash<QString, PullRequestCi>& observations, QList<Update>& updates);
    QSet<qint64> pullRequestLinks_;
    // What was last said about a plan without a linked pull request, by team.
    QHash<qint64, QString> planNotes_;
    QHash<qint64, qint64> pullRequestCheckedAt_;
    // Per team, the pull request the next check starts at: the one after the last asked, so
    // one that never answers cannot keep the others from being asked.
    QHash<qint64, QString> pullRequestCursor_;
    QTimer* pullRequestTimer_{nullptr};
    int pullRequestPeriod_{defaultPullRequestPeriodMs};
    int pullRequestGap_{defaultPullRequestGapMs};
    // Prepared commands, by "<team>/<task>": those waiting for the task's worktree, and the
    // answers that are there while the commands they were asked for run.
    QHash<QString, QList<std::function<void()>>> worktreeWaits_;
    // ADR 0114 §10: the worktrees the host is removing now, so one is removed once.
    QSet<QString> worktreeRemovals_;
    [[nodiscard]] std::optional<TeamError> removalRefusal(qint64 teamId, const QString& taskId,
                                                          const QString& actor) const;
    // T-23: a team's cleanup run. `last` is the finished run's summary, until the next starts.
    struct CleanupItem final {
        QString taskId;
        QString text; // a kept worktree's reason, or the note of a removed one
        qint64 bytes{-1};
    };
    struct Cleanup final {
        qint64 run{0};
        QStringList waiting;
        QString removing;
        QList<CleanupItem> removed;
        QList<CleanupItem> kept;
        QJsonObject last;
        // ADR 0140: the waiting tasks the leader asked for, with who that was.
        QHash<QString, QString> leaders;
    };
    QHash<qint64, Cleanup> cleanups_;
    qint64 cleanupRuns_{0};
    void pumpCleanup(qint64 teamId);
    void finishCleanup(qint64 teamId);
    void queueCleanup(qint64 teamId, const QStringList& taskIds, const QString& actor);
    // ADR 0140: the leader's calls that wait for an outcome, and the outcomes no call read yet.
    struct MergedCleanupCall;
    QList<std::shared_ptr<MergedCleanupCall>> mergedCleanupCalls_;
    QHash<QString, QJsonObject> unreadCleanups_;
    int mergedCleanupWait_{defaultMergedCleanupWaitMs};
    [[nodiscard]] static bool isLeader(const Team& team, const QString& actor);
    [[nodiscard]] static QJsonObject mergedWorktreeRecord(const Team& team, const Task& task,
                                                          const QJsonObject& evidence,
                                                          const QString& identity);
    [[nodiscard]] static QJsonObject mergeEvidence(const Team& team, const Task& task);
    [[nodiscard]] static QJsonObject recordFromHistory(const Team& team, const Task& task,
                                                       const CheckoutFacts& facts);
    QHash<QString, QString> recordMerges(qint64 teamId, const QStringList& ids,
                                         const QHash<QString, CheckoutFacts>& facts);
    bool updateMergedWorktree(qint64 teamId, const QString& taskId, const QJsonObject& previous,
                              const QJsonObject& next);
    void keepMergedWorktree(qint64 teamId, const QString& taskId, const QString& actor,
                            const QString& reason);
    void answerMergedCleanup(const std::shared_ptr<MergedCleanupCall>& call);
    void noteCleanupOutcome(qint64 teamId, const QString& taskId, bool byLeader,
                            const QJsonObject& outcome);
    void mergedRemovalEnded(qint64 teamId, const QString& taskId, const QString& actor,
                            const TeamResult& result, const QString& note);
    void settleMovesOut(qint64 teamId, const QString& path, PointDone done);
    void startMergedCleanup(qint64 teamId, const QStringList& ids, const QString& actor,
                            const std::shared_ptr<MergedCleanupCall>& call,
                            const QHash<QString, CheckoutFacts>& facts);
    // `otherwise` answers for a task no verified merge closed; 0 means now.
    [[nodiscard]] static qint64 mergedAtMs(const Task& task, qint64 otherwise = 0);
    // Folder cleanup reaches a task in a closed round too (ADR 2026-12-28).
    [[nodiscard]] qint64 logsSinceMs(qint64 teamId, const Task& task, qint64 round) const;
    [[nodiscard]] QStringList archivedExpiredLogs(qint64 teamId) const;
    [[nodiscard]] bool saveArchivedTask(qint64 teamId, const Task& task);
    // The task's own folders, and the cleanup of its places, one task after another. `outcome`
    // is the worktree's; its places are added to it.
    struct PlaceCleanup final {
        qint64 teamId{0};
        QString taskId;
        QString actor;
        QJsonObject outcome;
    };
    QList<PlaceCleanup> placeCleanups_;
    void ensurePlaces(const Team& team, Task& task);
    [[nodiscard]] static QStringList placeLines(const Task& task);
    [[nodiscard]] static bool placesLeft(const Task& task);
    [[nodiscard]] bool cleansPlaces(qint64 teamId, const QString& taskId) const;
    void cleanPlaces(const PlaceCleanup& cleanup);
    void pumpPlaces();
    void protectPlaces(qint64 teamId, const QString& taskId, places::Request& request) const;
    QString usedElsewhere(qint64 teamId, const QString& taskId, const QJsonObject& place) const;
    void placesCleaned(const QJsonArray& told, const QList<places::Outcome>& outcomes);
    QStringList addWorktreeReminder(TeamMessage& digest) const;
    struct DeleteRun;
    void continueDelete(qint64 teamId, const std::shared_ptr<DeleteRun>& run);
    QSet<qint64> refreshing_;
    void worktreeRemoved(qint64 teamId, const QString& taskId, const QString& path,
                         const QString& actor, RemovalAnswer done);
    void recordWorktreeRemoval(qint64 teamId, const QString& taskId, const QString& path,
                               const QString& actor, const QJsonObject& dispatch,
                               const QStringList& moved, const QStringList& stayed,
                               RemovalAnswer done);
    // ADR 0114 §10: the size of each done worktree, measured once when it is first listed, so
    // reading the free space again walks no folder.
    QHash<QString, qint64> worktreeSizes_;
    QHash<QString, WorktreeAnswer> worktrees_;
    QHash<QString, HandoffFacts> handoffs_;
    int handoffsAsked_{0};
    QHash<QString, qint64> teamBySession_;
    bool loaded_{false};
    bool deferSending_{false};
    bool outboxScheduled_{false};
    QSet<QString> outboxBackoff_;
    // What each assignment in the outbox is to add, by entry; nothing until the host answered.
    QHash<QString, std::optional<QString>> outboxPrepared_;
    QSet<qint64> planningMergeSubmissions_;
    // An outbox entry waits for git: the next one waits for it, so the order is kept.
    bool outboxSending_{false};
    // Conversations with a worktree switch running, and the switches waiting behind it.
    QHash<QString, QList<std::function<void()>>> conversationJobs_;
    QHash<qint64, QTimer*> digestTimers_;
    // When each waiting "has no task left" update first needed the leader, by team and update: a
    // developer may be idle long before there is a task to give it. Not stored.
    QHash<qint64, QHash<qint64, qint64>> idleSince_;
    // `leader_waiting` in the team's JSON: what an idle leader's turn waits with, and the time
    // the turn starts (ms since the epoch). Not stored.
    struct ShownWaiting final {
        qsizetype count{0};
        qint64 dueAt{0};
    };
    QHash<qint64, ShownWaiting> leaderWaiting_;
    QSet<qint64> leaderWaitingNotes_;
    int quietPeriod_{defaultQuietPeriodMs};
    // Members whose burst of messages waits in the outbox until the time: session → release.
    QHash<QString, QDateTime> outboxQuiet_;
    // The times of the leader's interrupts of each member in the last hour. Not stored.
    QHash<QString, QList<QDateTime>> interrupts_;

    // What the watchdog did since the team's work last changed. Not stored: a restart
    // starts the count again, which only costs one more wake.
    struct Stall final {
        QString signature;
        int wakes{0};
        QSet<QString> nudged;
        // Members whose last turn the user stopped; they are not woken on their own.
        QSet<QString> stopped;
    };
    void watchForStall(qint64 teamId);
    QHash<qint64, QTimer*> stallTimers_;
    QHash<qint64, Stall> stalls_;
    bool storeHandover(Team& team, const QJsonObject& next);
    QHash<qint64, QJsonObject> unstoredHandovers_;
    int stallPeriod_{defaultStallPeriodMs};

    struct Wait final {
        QTimer* timer{nullptr};
        QString reason;
        QString taskId;
        QString notifiedLeader;
        // The task's state when the leader was notified: a task that moved on is a new wait.
        QString taskState;
        // T-12: a leader's wait is dropped when another wake reached the leader after it was
        // set, and postponed once when the team did not change since.
        quint64 leaderWakes{0};
        qint64 revision{0};
        bool postponed{false};
        int minutes{0};
    };
    // Turns started for each team's leader other than its own waits (T-12).
    QHash<qint64, quint64> leaderWakes_;
    void noteDelivered(qint64 teamId, const TeamMessage& message);
    void cancelWait(const QString& sessionId);
    void forgetEndedWait(const QString& sessionId);
    void waitEnded(const QString& sessionId);
    // By member session.
    QHash<QString, Wait> waits_;
    int waitMinuteMs_{60 * 1000};
};

} // namespace teams
} // namespace faifocode::daemon
