#pragma once

#include "TeamLanguage.h"
#include "teams/TeamPlanReview.h"
#include "teams/TeamPlanning.h"
#include "teams/TeamReviewPolicy.h"
#include "teams/TeamRiskPolicy.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <limits>

#include <algorithm>
#include <functional>
#include <optional>

namespace faifocode::daemon::teams {

// Fixed English system text. The language argument remains for source compatibility.
[[nodiscard]] inline QString say(const QString& language, const char* source) {
    return ::faifocode::remote::team_language::text(language, "Team", source);
}

// ADR 0114. Role, state and policy names are the protocol's strings.
namespace role {
inline const QString leader = QStringLiteral("leader");
inline const QString developer = QStringLiteral("developer");
inline const QString reviewer = QStringLiteral("reviewer");
} // namespace role

namespace state {
inline const QString todo = QStringLiteral("todo");
inline const QString inProgress = QStringLiteral("in_progress");
inline const QString inReview = QStringLiteral("in_review");
inline const QString ready = QStringLiteral("ready");
inline const QString blocked = QStringLiteral("blocked");
inline const QString done = QStringLiteral("done");
} // namespace state

// The choice of a "Merge T-n?" decision that lets the leader merge that task (ADR 0114 §5).
// T-56: the daemon's fixed choices are shown in the team's language (say()); an answer is
// matched by its place among the decision's choices, so the answer must match the stored choice at
// that position, even after a language change.
inline constexpr const char* leaderMergesSource =
    QT_TRANSLATE_NOOP("Team", "Let the leader merge this one");
inline const QString leaderMergesChoice = QString::fromLatin1(leaderMergesSource);

namespace decision_kind {
// A counted review pass beyond the team's Max review passes: the first choice allows it.
inline const QString reviewPass = QStringLiteral("review_pass");
// A task's pull request is merged but its completion could not be verified: the first
// choice closes the task as the user's completion override.
inline const QString mergedUnverified = QStringLiteral("merged_unverified");
} // namespace decision_kind

// The choices of the "stalled" decision the watchdog raises (ADR 0114 §8).
inline constexpr const char* wakeLeaderSource = QT_TRANSLATE_NOOP("Team", "Wake the leader again");
inline constexpr const char* pauseTeamSource = QT_TRANSLATE_NOOP("Team", "Pause the team");
inline const QString wakeLeaderChoice = QString::fromLatin1(wakeLeaderSource);
inline const QString pauseTeamChoice = QString::fromLatin1(pauseTeamSource);

// Fixed English status text. auto keeps the same canonical words as legacy English.
[[nodiscard]] inline QString stateName(const QString& language, const QString& value) {
    if (::faifocode::remote::team_language::orEnglish(language) !=
        ::faifocode::remote::team_language::vietnamese)
        return value;
    if (value == state::todo)
        return say(language, QT_TRANSLATE_NOOP("Team", "todo"));
    if (value == state::inProgress)
        return say(language, QT_TRANSLATE_NOOP("Team", "in progress"));
    if (value == state::inReview)
        return say(language, QT_TRANSLATE_NOOP("Team", "in review"));
    if (value == state::ready)
        return say(language, QT_TRANSLATE_NOOP("Team", "ready"));
    if (value == state::blocked)
        return say(language, QT_TRANSLATE_NOOP("Team", "blocked"));
    if (value == state::done)
        return say(language, QT_TRANSLATE_NOOP("Team", "done"));
    return value;
}

[[nodiscard]] inline QString roleName(const QString& language, const QString& value) {
    if (value == role::leader)
        return say(language, QT_TRANSLATE_NOOP("Team", "leader"));
    if (value == role::developer)
        return say(language, QT_TRANSLATE_NOOP("Team", "developer"));
    if (value == role::reviewer)
        return say(language, QT_TRANSLATE_NOOP("Team", "reviewer"));
    return value;
}

// T-40: where a team's reviews happen: on the board (the reviewer's reply is the record) or
// on the task's pull request (the findings become a comment there, and the board keeps the
// verdict and the comment's link).
namespace place {
inline const QString board = QStringLiteral("board");
inline const QString pullRequest = QStringLiteral("pull_request");
} // namespace place

inline constexpr int maximumDevelopers = 10;
// T-23: a team has up to three reviewers; with none, the leader reviews.
inline constexpr int maximumReviewers = 3;
inline constexpr int maximumCriteria = 20;
// T-40, T-53: the review passes a team gives a task before the leader decides, one to five
// (Max review passes per PR). The default stays at the user's rule of two.
inline constexpr int defaultReviewRounds = 2;
inline constexpr int maximumReviewRounds = 5;
// Team.maxRounds of a team that reviews until no finding blocks. The automatic turn budget
// still stops it.
inline constexpr int unlimitedReviewRounds = 0;
// Task.roundLimit and Task.passLimit keep 0 for "not recorded", so a pass that started under
// Unlimited records this instead.
inline constexpr int unlimitedTaskRounds = -1;
// The cap of an unlimited pass: no round ever reaches it.
inline constexpr int noReviewCap = std::numeric_limits<int>::max();
// A max_rounds setting as the number of passes to compare a round against.
[[nodiscard]] constexpr int reviewCap(const int maxRounds) {
    return maxRounds == unlimitedReviewRounds ? noReviewCap : maxRounds;
}
// The same for what a task recorded; a task that recorded nothing follows the team's setting.
[[nodiscard]] constexpr int recordedCap(const int recorded, const int maxRounds) {
    if (recorded == unlimitedTaskRounds)
        return noReviewCap;
    return recorded > 0 ? recorded : reviewCap(maxRounds);
}
[[nodiscard]] constexpr int recordedRounds(const int cap) {
    return cap == noReviewCap ? unlimitedTaskRounds : cap;
}
// Automatic turns a team may start since the user last acted on it (ADR 0114, open point 2):
// the daemon's global value until the user changes it (Settings → Teams), and the range a
// team's own value and the global one keep.
inline constexpr int defaultTurnBudget = 40;
inline constexpr int minimumTurnBudget = 5;
inline constexpr int maximumTurnBudget = 200;
// The budget of a team that never pauses for its turns; they are still counted.
inline constexpr int unlimitedTurnBudget = 0;

// How long updates that can wait are held for the leader (teams/LeaderUpdates.h), in seconds;
// 0 for not at all.
struct LeaderHolds final {
    static constexpr int maximumSeconds = 15 * 60;
    // Idle developers, tasks ready to merge, messages that need no reply.
    int routineSeconds{120};
    // Answers to what the leader asked.
    int replySeconds{30};
    // What only informs the leader goes with its next update.
    bool infoRides{true};
    bool operator==(const LeaderHolds&) const = default;
};

// What is held for a leader now, and how long until it starts the leader's turn.
struct LeaderWaiting final {
    qsizetype count{0};
    qint64 leftMs{0};
};

// T-1: when a turn the team starts gets a fresh native context, so a member's context does
// not grow with every wake. "task_and_threshold": a developer or reviewer woken for another
// task than its context's, and every member past the turn threshold; "threshold": only the
// threshold; "never". A threshold of 0 turns the threshold off. Either policy also starts
// fresh when the provider's cache has gone cold (context_reset_idle_minutes); 0 turns that off.
namespace context_reset {
inline const QString taskAndThreshold = QStringLiteral("task_and_threshold");
inline const QString threshold = QStringLiteral("threshold");
inline const QString never = QStringLiteral("never");
// How much context each role carries on with: the leader and a reviewer compact after a turn
// that ends above it (ADR 0139), a developer starts fresh at it. 0 is Native: the team sets no
// limit, and only the conversation's own auto-compaction bounds the context.
inline constexpr int defaultLeaderTokens = 150000;
inline constexpr int defaultDeveloperTokens = 0;
inline constexpr int defaultReviewerTokens = 0;
// What a document without the value had: every role was held to it before it was a setting.
inline constexpr int storedContextTokens = 150000;
inline constexpr int minimumContextTokens = 100000;
inline constexpr int maximumContextTokens = 1000000;
// ADR 2026-12-29: the range of the leader's handover limit (leader_handover_tokens), 0 off.
inline constexpr int minimumHandoverTokens = 50000;
inline constexpr int maximumHandoverTokens = 1000000;
// context_reset_tokens took any number up to this one; a value saved then still counts.
inline constexpr int maximumStoredTokens = 10000000;
inline constexpr int defaultTurns = 12;
inline constexpr int minimumTurns = 4;
inline constexpr int maximumTurns = 100;
// A member woken after its thread rested this many minutes (0: never) may start fresh when the
// provider's cache has gone cold; see context_reset::decide.
inline constexpr int defaultIdleMinutes = 60;
inline constexpr int minimumIdleMinutes = 5;
inline constexpr int maximumIdleMinutes = 1440;

// What the daemon knows of a member's native thread when a turn the team starts is about to
// begin: when its last turn ended and how large its context was then (-1: not known), and
// the time now. Without the first two (a daemon that has not seen the thread work, a provider
// that reports no usage) the cache is never judged cold.
struct ThreadActivity final {
    QDateTime lastTurnEnded;
    qint64 contextTokens{-1};
    QDateTime now;
};
} // namespace context_reset

// ADR 0142: the native context a member left for another task, kept so the team's next turn
// for that task resumes it: the provider and thread, how many turns it had run, when its
// last turn ended and how large its context was then (the reset rules judge it on return).
struct ParkedContext final {
    QString adapter;
    QString thread;
    qint64 turns{0};
    QDateTime lastTurnEnded;
    qint64 contextTokens{-1};
    bool operator==(const ParkedContext&) const = default;
};

// T-1: what a member's current native context began with: the task it was for (empty: none
// yet), the native thread it is (empty until the provider names the fresh one), and the
// conversation's turn count before its first turn. `parked` holds, by task, the contexts it
// left for another task that may still be resumed (ADR 0142).
struct ContextMark final {
    QString task;
    QString thread;
    qint64 since{0};
    QHash<QString, ParkedContext> parked;
    bool operator==(const ContextMark&) const = default;
};

// T-2 (team.provider.set): the agent a member moves to when its next turn starts. A turn that
// runs, or waits for an approval, is never interrupted for it. An empty model or effort is the
// new provider's default: a model of one provider means nothing to another.
struct ProviderSwitch final {
    QString provider;
    QString model;
    QString effort;
    QString requestedAt;
    bool operator==(const ProviderSwitch&) const = default;
};

struct Member final {
    QString sessionId;
    QString role;
    QString name;
    // Developers only: the lane's name. T-10: a lane is only a name; it holds no paths.
    QString lane;
    QString joinedAt;
    std::optional<ProviderSwitch> pendingSwitch;
    // T-3: the execution policy the member's conversation takes when its next turn starts,
    // after team.provider.set gave the team Full access. Empty when none waits.
    QString pendingPolicy;
};

struct Criterion final {
    QString text;
    bool met{false};
    // The index of the task's step the criterion belongs to; -1 for a task without steps.
    // The criteria of a step are contiguous and in the order of the steps.
    int step{-1};
};

namespace step_kind {
inline const QString plain;
inline const QString followUp = QStringLiteral("follow_up");
inline const QString verify = QStringLiteral("verify");
} // namespace step_kind

// One ordered part of a task (ADR 2026-12-09). Its state is derived from its criteria.
struct Step final {
    QString title;
    // step_kind: empty, follow_up or verify.
    QString kind;
    // The task folded into this step, if any.
    QString origin;
};

inline constexpr int maximumSteps = 12;

// One append-only entry of a task's history.
struct HistoryEntry final {
    QString at;
    // A session id, "user" or "daemon".
    QString actor;
    QString kind;
    QString text;
    QJsonObject data;
    // T-36: the text before the cut, when `text` was cut. Never in the document: commit()
    // saves it to the journal, where team_tasks reads it by entry, and clears it.
    QString wholeText;
};

// A team's whole document goes to clients in one daemon frame (1 MiB), so what a task keeps
// grows with its work, never with the size of a diff. A list longer than the bound keeps its
// first entries and records the full count next to it as "<key>_total".
inline constexpr qsizetype maximumHistoryText = 2000;
inline constexpr qsizetype maximumHistoryListItems = 50;
// T-36: the most of one entry's text the journal keeps whole beside the document.
inline constexpr qsizetype maximumWholeHistoryText = 65536;

// The entry within the bounds above. Entries read from older documents are bounded too, and
// so are the team's Updates (their text and data), when written and when read.
[[nodiscard]] HistoryEntry bounded(HistoryEntry entry);
[[nodiscard]] QString boundedText(QString text);
// `text` within `bound` characters; a cut one ends "… (N more characters; <hint>)", or
// without the hint when it is empty.
[[nodiscard]] QString cutText(QString text, qsizetype bound, const QString& hint = {});
[[nodiscard]] QJsonObject boundedData(QJsonObject data);

// Written only by the daemon after validated review/policy acceptance. This is
// durable provenance, not a caller-supplied receipt or a claim that a merge ran.
// Version 1 is what earlier daemons wrote; it is judged once, when a team is loaded
// (completion::upgrade), and is never a valid acceptance afterwards.
struct TaskAcceptance final {
    QString head;
    QString context;
    QString source;
    QString actor;
    QString at;
    QString repositoryId;
    int version{2};
};

struct Task final {
    QString id;
    QString title;
    QString description;
    QString lane;
    QStringList dependsOn;
    QList<Criterion> criteria;
    // Empty: a task without steps, as every task before ADR 2026-12-09.
    QList<Step> steps;
    QString owner;
    QString state{state::todo};
    bool beganWork{false};
    QString planningRound;
    qint64 planningRevision{0};
    QString planningRelease;
    QJsonObject sddFollowUp;
    QJsonArray foldedSddFollowUps;
    [[nodiscard]] bool hasStarted() const {
        return beganWork || state == state::inProgress || state == state::inReview ||
               state == state::ready ||
               (state == state::blocked && resumeState == state::inProgress);
    }
    // The state a blocked task returns to when its question is answered.
    QString resumeState;
    QString externalWaitQuestion;
    QString question;
    // Protocol reason, never inferred from the localized question.
    QString reviewBlock;
    QString branch;
    QString worktree;
    QString baseCommit;
    QString headCommit;
    QString pullRequest;
    std::optional<risk::Decision> routingDecision;
    std::optional<TaskAcceptance> acceptance;
    // ADR 0140: the worktree of verified merged work, from its merge until it is removed
    // (TeamCoordinatorMergedCleanup.cpp).
    QJsonObject mergedWorktreeCleanup;
    // ADR 0140: where its members worked (TeamWorkplaces.h), who said that is all of it and
    // when, and the last number given to a place.
    QJsonArray workplaces;
    QJsonObject workplacesConfirmed;
    int workplacesNumbered{0};
    // By the id of a place on this computer: how the daemon recognizes it (TeamTaskPlaces.h) and
    // the name it gets while it is deleted. `error` says why the task has no folder of its own.
    QJsonObject workplaceRecords;
    // Structured findings of the last completed review; never a permission token.
    std::optional<review_policy::Record> reviewFindings;
    // T-90 (ADR 0123): the repository and integration branch the task works in when they are
    // not the team's: named when the task was created, or kept from before the team's
    // repository changed. Empty: the team's. Read them through taskScope().
    QString repository;
    QString integrationBranch;
    // T-93 (ADR 0123 §9): the branch the task's worktree gets, `<type>/<slug>-t<n>`, named or
    // derived when it was created. Empty slug: a task from before, `team/<id>/t-<n>`.
    QString branchType;
    QString branchSlug;
    int round{0};
    // T-23: the reviewer of its last round, which reviews its next round while it is on the
    // team.
    QString reviewer;
    // T-19: replies in a row without a verdict line for the round in review.
    int missingVerdicts{0};
    // T-40: the team's rounds and review place when the task last entered review, so a
    // change of the team's settings applies to tasks that enter review afterwards. The place
    // is the board for a task without a pull request. Zero and empty: never reviewed.
    // unlimitedTaskRounds: the pass started under Unlimited.
    int roundLimit{0};
    // The team's Max review passes when this pass started: the reviewer was told it, so the
    // verdict of the pass is read against it whatever the setting is by then. Zero: never
    // reviewed, or reviewed by an earlier build.
    int passLimit{0};
    // One explicit leader arbitration may authorize one further content round at this head.
    int arbitratedRound{0};
    QString arbitrationHead;
    QString reviewPlace;
    // The link of the comment its last review on the pull request left there.
    QString reviewComment;
    // ADR 0114, open point 5: an assignment made before the first plan is approved.
    bool assignmentHeld{false};
    // The user allowed the leader to merge this task under mergePolicy "user".
    bool leaderMayMerge{false};
    // ADR 0114 §5: the task was offered for merging (ready, its dependencies done), once.
    bool mergeOffered{false};
    QList<HistoryEntry> history;
    // ADR 0116 §4: the team revision at which this task last changed, the fence of a change
    // a paired phone asks for.
    qint64 changedRevision{0};
};

// Whether the task's newest entry already says this: a retried step that fails the same way
// records it once, so a retry loop does not grow the team with every attempt.
[[nodiscard]] bool repeatsLastHistory(const Task& task, const QString& actor, const QString& kind,
                                      const QString& text, const QJsonObject& data = {});
// Drops the daemon's consecutive repeats of one "worktree" entry, keeping the first. Earlier
// versions recorded every retried move. Only entries after the last index that has a whole
// text in the journal (`wholeTextEntries`, asked only when there is a repeat) are dropped:
// that text is stored by index. Returns the number of entries dropped.
qsizetype collapseRepeatedWorktreeHistory(Task& task,
                                          const std::function<QSet<qsizetype>()>& wholeTextEntries);

struct Decision final {
    QString id;
    // "question" (the leader), "first_plan", "budget", "merge", "empty_role", "stalled",
    // "review_pass" (a review pass beyond the team's limit).
    QString kind{QStringLiteral("question")};
    QString question;
    QString context;
    QStringList choices;
    QString recommended;
    // The choice that lets the task's owner close it without a merge; empty when none does.
    QString closeChoice;
    QString taskId;
    QString raisedBy;
    QString raisedAt;
    // "open", "answered" or "withdrawn".
    QString state{QStringLiteral("open")};
    QString answer;
    QString answeredAt;
    QString reason;
    // ADR 0116 §4: the team revision at which this decision last changed.
    qint64 changedRevision{0};
};

// A member that must leave a worktree that was handed to someone else. It is stored with
// the handover and kept until the conversation has left: a conversation cannot always move
// while its turn runs (ADR 0114, point 1).
struct Relocation final {
    QString session;
    QString from;
    bool operator==(const Relocation&) const = default;
};

// A verdict that was given and is not on the task yet (ADR 0132): its reviewer is asked once
// for the severities the daemon could not read, or its comment is being posted on the pull
// request. The task stays In review, in the same round, meanwhile. `text` may be cut, so what
// decides whether the verdict blocks was read from the whole reply and is kept beside it.
struct KeptVerdict final {
    QString text;
    // The findings of the whole reply; none for a clean verdict without a block.
    std::optional<review_policy::Record> record;
    // How many p0, p1 or unknown findings, and mandatory rules, the whole reply names.
    int serious{0};
    int mandatory{0};
    bool noFindings{false};
    // The commit it was given for.
    QString head;
    // The comment it left on the pull request, when it was reviewed there.
    bool posted{false};
    QString commentUrl;
    QString commentError;
};

// T-23: one reviewer's share of the reviews (ADR 0114 §2): the task it reviews, the request
// that review is bound to, and the tasks waiting for it, first in first out. A team keeps
// one per reviewer, in the order the reviewers joined.
struct ReviewSlot final {
    QString reviewer;
    QString reviewing;
    // The id of the message that asks for that review, chosen when the review starts and
    // stored with it, before the message is sent. Empty with a review in flight only in a
    // journal written before reviews were bound to their request.
    QString message;
    QStringList queue;
    // Set while `message` asks for the severities of this verdict, not for a review.
    std::optional<KeptVerdict> ungraded;
    // Set while the answer to `message` is posted on the pull request.
    std::optional<KeptVerdict> posting;
};

inline constexpr qsizetype maximumSharedRulesBytes = 2048;

struct Team final {
    qint64 id{0};
    QString repository;
    // Sidebar placement is immutable; repository remains the mutable execution scope.
    // Absent on legacy teams, empty for a team created without a repository.
    std::optional<QString> sidebarRepository;
    QString name;
    QString goal;
    QString sharedRules;
    qint64 sharedRulesRevision{0};
    QString integrationBranch;
    QString mergePolicy{role::leader};
    // What the leader and the developers may do without asking: a conversation's execution
    // policy ("read-only", "ask" or "full"), given to every such member the team starts.
    // The reviewer is not in it: a review turn is always read-only (ADR 0067).
    QString executionPolicy{QStringLiteral("ask")};
    // T-2: the agent ("codex", "claude", ...) a member added later starts with when its request
    // names none; empty when the team has no single provider (a legacy or mixed team).
    QString provider;
    // Content preference only: auto follows the prompt; legacy en/vi are fallback hints.
    QString language{QStringLiteral("auto")};
    bool leaderWritesRequirements{true};
    // The user plans the work with the leader first: until the user ends planning, the
    // leader discusses and creates no task.
    bool planning{false};
    // Current teams use one shared Markdown document. Explicit legacy clients can still
    // use the old wire contract while they upgrade.
    bool planningDocument{false};
    bool draftPlanAtStart{false};
    qint64 planRevision{0};
    QString planMarkdown;
    // Preserve a managed journal entry even if a newer or damaged record cannot be decoded.
    // It must never fall through to the legacy "end planning" path.
    QList<planning::Round> planningRounds;
    QJsonValue unreadablePlanningRounds{QJsonValue::Undefined};
    // Planning by pull request: while `planning` is set, the owner works with the leader
    // alone, the leader commits the plan (documents, ADRs, mocks) on `planBranch()` and opens
    // a pull request into the integration branch, and its merge ends planning. Each planning
    // gets the next number and its own branch.
    bool planningByPullRequest{false};
    QString planningWorkflowPreference;
    QJsonObject planSdd;
    QJsonArray planSddHistory;
    // Standard PR Planning rounds recorded from Planning view v1 onward.
    QJsonArray standardPlanHistory;
    bool tracksStandardPlan{false};
    QStringList standardPlanTasks;
    qint64 planNumber{0};
    QString planPullRequest;
    QString planHead;
    QString planMergeCommit;
    // A prepared replacement and the old checkout the leader can leave without cleaning it.
    QString planSwitchWorktree;
    QString planSwitchSource;
    [[nodiscard]] bool planningPullRequestOpen() const {
        return planningByPullRequest && planning && planNumber > 0;
    }
    [[nodiscard]] QString planBranch() const {
        return planNumber > 0 ? QStringLiteral("team/%1/plan-%2").arg(id).arg(planNumber)
                              : QString{};
    }
    [[nodiscard]] bool hasManagedPlanning() const {
        return !planningDocument &&
               (!planningRounds.isEmpty() || !unreadablePlanningRounds.isUndefined());
    }
    [[nodiscard]] const planning::Round* activePlanningRound() const {
        if (planningDocument || planningRounds.isEmpty() ||
            planningRounds.last().state == planning::State::merged)
            return nullptr;
        return &planningRounds.last();
    }
    [[nodiscard]] const planning::Round* lastMergedPlan() const {
        for (auto it = planningRounds.crbegin(); it != planningRounds.crend(); ++it)
            if (it->state == planning::State::merged)
                return &*it;
        return nullptr;
    }
    [[nodiscard]] const planning::Round* planningRoundById(const QString& id) const {
        for (const auto& round : planningRounds)
            if (round.id == id)
                return &round;
        return nullptr;
    }
    [[nodiscard]] bool canDecideMergedImpact(const Task& task, const planning::Round& round) const {
        return !planning && task.hasStarted() && task.state != state::done &&
               task.planningRound != round.id && round.continuingTasks.contains(task.id) &&
               !round.impacts.contains(task.id);
    }
    [[nodiscard]] bool planningHolds(const Task& task) const {
        if (const auto* round = activePlanningRound())
            return !round->continuingTasks.contains(task.id);
        // Work already under way finishes; work not yet started waits for the plan.
        if (planningPullRequestOpen())
            return !task.hasStarted();
        return hasManagedPlanning() && planning;
    }
    [[nodiscard]] bool planningRequiresRelease(const Task& task) const {
        const auto* merged = lastMergedPlan();
        return !planningDocument && merged && !task.hasStarted() &&
               task.planningRelease != merged->id;
    }
    // Hydrated by the coordinator from immutable Done tasks in the round journal.
    QSet<QString> archivedDoneDependencies;
    [[nodiscard]] bool dependenciesDone(const Task& task) const {
        for (const QString& id : task.dependsOn)
            if (const Task* dependency = this->task(id);
                dependency && dependency->state != state::done)
                return false;
        return true;
    }
    [[nodiscard]] bool assignableTodo(const Task& task) const {
        return task.state == state::todo && task.owner.isEmpty() && !task.assignmentHeld &&
               !planningHolds(task) && !planningRequiresRelease(task) && dependenciesDone(task);
    }
    [[nodiscard]] bool developerHasWork(const QString& session) const {
        return std::any_of(tasks.cbegin(), tasks.cend(), [&](const Task& task) {
            return task.owner == session &&
                   (task.state == state::todo || task.state == state::inProgress ||
                    task.state == state::blocked);
        });
    }
    bool paused{false};
    QString pausedReason;
    QString quiescedReason;
    int maxRounds{defaultReviewRounds};
    QString reviewPlace{place::board};
    // A developer whose task came back with only p2/nit findings fixes them on a new commit,
    // checks again and hands back, and the task is ready without another review pass. On
    // unless the owner turns it off; an older team document without it is on.
    bool developerFixesMinor{true};
    int turnBudget{defaultTurnBudget};
    int automaticTurns{0};
    // The team's own holds; without them those of Settings → Teams apply.
    std::optional<LeaderHolds> leaderHolds;
    // The leader's handover to a new context the user asked for (LeaderHandover.h). Empty when
    // none was asked for.
    QJsonObject leaderHandover;
    // The leader's latest compaction not yet acted on: "session_id", "thread" and, once
    // measured above the handover limit, "tokens". Bookkeeping, never sent to clients.
    QJsonObject leaderCompaction;
    // Whether the next automatic turn has to wait for the user.
    [[nodiscard]] bool turnBudgetUsed() const {
        return turnBudget != unlimitedTurnBudget && automaticTurns >= turnBudget;
    }
    QString contextReset{context_reset::taskAndThreshold};
    int contextResetTurns{context_reset::defaultTurns};
    int contextResetTokens{context_reset::defaultDeveloperTokens};
    int contextResetIdleMinutes{context_reset::defaultIdleMinutes};
    int leaderCompactTokens{context_reset::defaultLeaderTokens};
    int reviewerCompactTokens{context_reset::defaultReviewerTokens};
    // The leader hands over when a compaction leaves more than this; 0 for never.
    int leaderHandoverTokens{0};
    // The size above which the role compacts after its turn (ADR 0139); 0 for never. While any
    // kind of planning is open the leader is Native, so the discussion stays in its context;
    // the saved limit applies again from the first turn that ends after planning.
    [[nodiscard]] int compactTokens(const QString& role) const {
        return role == role::leader     ? (planning ? 0 : leaderCompactTokens)
               : role == role::reviewer ? reviewerCompactTokens
                                        : 0;
    }
    // T-1: each member's current context, by session id. Bookkeeping, not a setting.
    QHash<QString, ContextMark> contexts;
    bool planApproved{false};
    // The leader has had its first turn with the goal.
    bool leaderStarted{false};
    // The leader has not been started, and must not be started by an ordinary update.
    // Set for a start_at and left set when that start is cancelled.
    bool startWaiting{false};
    // Local civil time and IANA zone, while a team_start schedule is waiting.
    QString startAt;
    QString startTimeZone;
    QString startScheduleId;
    QList<Member> members;
    QList<Task> tasks;
    QList<Decision> decisions;
    // Newest last (TeamPlanReview.h).
    QList<PlanReview> planReviews;
    // Automatic turns held while the team is paused, oldest first (ADR 0114, open point 2):
    // {to, from, kind, task_id, body, expect_reply}.
    QJsonArray held;
    // T-28: messages the team decided to send, in the same form, sent after the command that
    // decided them is answered. Stored, so a restart sends what is left, once.
    QJsonArray outbox;
    // ADR 0114 §2, T-23: each reviewer's reviews, and the tasks in review that wait while the
    // team has no reviewer, first in first out.
    QList<ReviewSlot> reviews;
    QStringList reviewQueue;
    QList<Relocation> relocations;
    int nextTask{1};
    int nextDecision{1};
    std::optional<risk::Decision> lastRoutingDecision;
    qint64 revision{0};
    // ADR 0116 §4: the team revisions at which its settings (name, goal, branch, merge
    // setting, paused and its reason) and its member list last changed.
    qint64 settingsRevision{0};
    qint64 membersRevision{0};
    QString createdAt;
    QString changedAt;

    [[nodiscard]] const Member* member(const QString& sessionId) const;
    [[nodiscard]] Member* member(const QString& sessionId);
    [[nodiscard]] const Member* memberWithRole(const QString& role) const;
    [[nodiscard]] int count(const QString& role) const;
    [[nodiscard]] const Task* task(const QString& id) const;
    [[nodiscard]] Task* task(const QString& id);
    [[nodiscard]] Decision* decision(const QString& id);
    [[nodiscard]] const Decision* decision(const QString& id) const;
    [[nodiscard]] int openDecisions() const;
    [[nodiscard]] QStringList memberSessions() const;
    [[nodiscard]] ReviewSlot* reviewSlot(const QString& reviewer);
    [[nodiscard]] const ReviewSlot* reviewSlot(const QString& reviewer) const;
    // The slot that reviews the task now or has it queued, else nullptr.
    [[nodiscard]] const ReviewSlot* reviewSlotOf(const QString& taskId) const;
    // A reviewer reviews the task now.
    [[nodiscard]] bool reviewInFlight(const QString& taskId) const;
    // The task is reviewed now, queued for a reviewer, or waits for one.
    [[nodiscard]] bool reviewPending(const QString& taskId) const;
    // A reviewer reviews something now, or has something queued.
    [[nodiscard]] bool reviewsWaiting() const;
    // The record of this planning round and head, or the one a request is bound to.
    // The plan's pull request that a decision offers to review; empty for any other decision.
    [[nodiscard]] QString pullRequestOfDecision(const QString& decisionId) const;
    [[nodiscard]] PlanReview* planReview(qint64 number, const QString& head);
    [[nodiscard]] const PlanReview* planReviewOf(const QString& message) const;
    [[nodiscard]] bool reviewingPlan(const QString& reviewer) const;
};

// The document stored in the journal and sent to clients (without the client-only fields
// a SessionHost adds, such as numbers and titles).
[[nodiscard]] QJsonObject toJson(const Team& team);
[[nodiscard]] Team teamFromJson(const QJsonObject& json);
// One task as its JSON has it, such as an archived one (ADR 2026-12-28).
[[nodiscard]] Task archivedTaskFromJson(const QJsonObject& json);
[[nodiscard]] QJsonObject toJson(const Task& task, bool withHistory = true);

// T-90 (ADR 0123): the team as the task sees it: its repository and integration branch are
// the task's own when it has them. Git about a task (its worktree, branch, merge, diff and
// cleanup) reads them from here, never from the team directly.
[[nodiscard]] Team taskScope(const Team& team, const Task& task);

// ADR 0115: what clients read is bounded by the size of the team, never by how long it ran.
// The summary lists the newest answered decisions; the rest comes from team.task.get,
// team.updates and team.decision.list, page by page.
inline constexpr qsizetype summaryAnsweredDecisions = 20;
inline constexpr int defaultPage = 50;
inline constexpr int maximumPage = 200;

// The task without history in a summary.
[[nodiscard]] QJsonObject summaryJson(const Task& task);
// The task with one page of its history: the newest `limit` entries before index `before`
// (the end when negative), oldest first, with "history_total" and "history_start".
[[nodiscard]] QJsonObject taskPageJson(const Task& task, int limit = defaultPage,
                                       qsizetype before = -1);
[[nodiscard]] QJsonObject toJson(const HistoryEntry& entry);
[[nodiscard]] QJsonObject toJson(const Decision& decision);
[[nodiscard]] QJsonObject toJson(const Member& member);

[[nodiscard]] QString nowIso();

} // namespace faifocode::daemon::teams
