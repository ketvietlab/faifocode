// T-1: when a turn the team starts gets a fresh native context, the team's context reset
// settings, and the briefing the fresh context begins with. ADR 0142: the context a member
// left for another task, resumed when it returns to that task. The coordinator cases use a fake
// runtime; the protocol cases the scripted fake providers. No real provider is started.
#include "teams/TeamContextReset.h"
#include "AgentTestFixture.h"
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/TeamRules.h"

#include <QDir>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTest>
#include <QTimeZone>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

std::optional<StoredSession> storedSession(const LocalJournal& journal, const QString& id) {
    for (const StoredSession& session : journal.sessions())
        if (session.id == id)
            return session;
    return std::nullopt;
}

QString queuedAssignment(const LocalJournal& journal, const QString& session, const QString& task) {
    for (const auto& team : journal.teamDocuments())
        for (const auto& value : team.value("outbox").toArray()) {
            const auto entry = value.toObject();
            if (entry.value("to") == session && entry.value("task_id") == task &&
                entry.value("kind") == "assignment")
                return entry.value("id").toString();
        }
    return {};
}

void git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git", arguments);
    QVERIFY(process.waitForFinished(15000));
    QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
}

QJsonObject plan() {
    return {{"leader", QJsonObject{{"provider", "claude"}}},
            {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
            {"reviewer", QJsonObject{{"provider", "claude"}}}};
}

} // namespace

class TeamContextResetTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};
    QString first_;
    QString second_;

    const Team& team() { return *teams_->team(team_); }
    QString reason(const QString& session, const QString& hint, const QString& thread,
                   const qint64 turn) {
        const auto planned = teams_->planContextReset(session, hint, thread, turn);
        return planned ? planned->reason : QString{};
    }
    // The thread's activity `idleMinutes` after its last turn ended, with `tokens` of context.
    static context_reset::ThreadActivity activity(const qint64 idleMinutes, const qint64 tokens) {
        const QDateTime now(QDate(2026, 1, 1), QTime(12, 0), QTimeZone::UTC);
        return {
            .lastTurnEnded = now.addSecs(-idleMinutes * 60), .contextTokens = tokens, .now = now};
    }
    QString coldReason(const QString& session, const QString& hint, const QString& thread,
                       const qint64 turn, const context_reset::ThreadActivity& when) {
        const auto planned = teams_->planContextReset(session, hint, thread, turn, when);
        return planned ? planned->reason : QString{};
    }
    void load() {
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->load();
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void planningReviewContextIsIsolatedEvenWithOrdinaryResetsDisabled() {
        Team snapshot = team();
        snapshot.contextReset = context_reset::never;
        auto round = planning::create(1, "integration");
        round.reviewer = "rev";
        round.pullRequest = "https://github.com/example/planning/pull/1";
        round.state = planning::State::waitingReview;
        snapshot.planningRounds.append(round);
        const auto* reviewer = snapshot.member("rev");
        QVERIFY(reviewer);
        const auto key = QStringLiteral("planning/") + round.id;
        QCOMPARE(context_reset::memberTask(snapshot, *reviewer, key), key);
        QVERIFY(!snapshot.task(key));
        std::optional<ContextMark> mark = ContextMark{.task = first_, .thread = "task-thread"};
        QCOMPARE(context_reset::decide(snapshot, *reviewer, mark, key, "task-thread", 3, {}),
                 context_reset::taskChanged);
        mark = ContextMark{.task = key, .thread = "plan-thread"};
        QVERIFY(
            context_reset::decide(snapshot, *reviewer, mark, key, "plan-thread", 4, {}).isEmpty());
        QCOMPARE(context_reset::decide(snapshot, *reviewer, mark, first_, "plan-thread", 5, {}),
                 context_reset::taskChanged);
        QVERIFY(context_reset::briefing(snapshot, *reviewer, key).contains(round.pullRequest));
        QHash<QString, ParkedContext> parked{{key, {.adapter = "claude", .thread = "plan-thread"}}};
        context_reset::keepParked(snapshot, *reviewer, parked);
        QVERIFY(parked.contains(key));
        snapshot.planningRounds.last().state = planning::State::merged;
        context_reset::keepParked(snapshot, *reviewer, parked);
        QVERIFY(!parked.contains(key));
    }

    void init() {
        teams_.reset();
        journal_.reset();
        QFile::remove(directory_.filePath("journal.sqlite3"));
        host_ = {};
        for (const QString& id : QStringList{"lead", "dev1", "dev2"})
            host_.add(id);
        host_.add("rev", "claude");
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        load();
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
        (void)teams_->createTask(team_,
                                 TaskDraft{.title = "First", .lane = "Web", .criteria = {"Works"}},
                                 "lead", &first_);
        (void)teams_->createTask(team_, {.title = "Second", .lane = "Web"}, "lead", &second_);
        QVERIFY(!first_.isEmpty() && !second_.isEmpty());
    }

    void defaultsAreTaskAndThresholdAtTwelveTurns() {
        QCOMPARE(team().contextReset, QStringLiteral("task_and_threshold"));
        QCOMPARE(team().contextResetTurns, 12);
        const QJsonObject json = teams_->teamJson(team());
        QCOMPARE(json.value("context_reset").toString(), QStringLiteral("task_and_threshold"));
        QCOMPARE(json.value("context_reset_turns").toInt(), 12);
        QCOMPARE(team().contextResetIdleMinutes, 60);
        QCOMPARE(json.value("context_reset_idle_minutes").toInt(), 60);
    }

    // A developer woken for another task starts fresh; the first sight of a context only
    // records it, and the fresh thread is adopted once the provider names it.
    void aDeveloperStartsFreshAtATaskBoundary() {
        QCOMPARE(reason("dev1", first_, "thread-a", 1), QString{});
        QCOMPARE(reason("dev1", first_, "thread-a", 3), QString{});
        const auto planned = teams_->planContextReset("dev1", second_, "thread-a", 4);
        QVERIFY(planned);
        QCOMPARE(planned->reason, QStringLiteral("task_changed"));
        QCOMPARE(planned->task, second_);
        QVERIFY(planned->briefing.contains(second_));
        // Not reset until the host says so: the same turn asks again and gets the same answer.
        QCOMPARE(reason("dev1", second_, "thread-a", 4), QStringLiteral("task_changed"));
        teams_->noteContextReset("dev1", *planned);
        QCOMPARE(reason("dev1", second_, "thread-b", 5), QString{});
        QCOMPARE(team().contexts.value("dev1").thread, QStringLiteral("thread-b"));
        QCOMPARE(team().contexts.value("dev1").task, second_);
        // The mark outlives the daemon.
        load();
        QCOMPARE(team().contexts.value("dev1").since, qint64{4});
    }

    void everyRoleStartsFreshPastTheThreshold() {
        QCOMPARE(reason("dev1", first_, "thread-a", 2), QString{});
        QCOMPARE(reason("dev1", first_, "thread-a", 13), QString{});
        QCOMPARE(reason("dev1", first_, "thread-a", 14), QStringLiteral("threshold"));
        // The leader is never reset (ADR 0114 §11 as amended), and keeps no mark.
        for (const qint64 turn : {1, 2, 13, 14, 500})
            QCOMPARE(reason("lead", turn % 2 ? first_ : second_, "lead-thread", turn), QString{});
        QVERIFY(!team().contexts.contains("lead"));
    }

    // The decision itself, for every policy and idle: no reason for the leader, and the same
    // rules as before for the developer and the reviewer.
    void theLeaderIsNeverResetUnderAnyPolicy() {
        const auto cold = activity(5000, 900000);
        for (const QString& policy : QStringList{"never", "threshold", "task_and_threshold"}) {
            QVERIFY(teams_->update(team_, {{"context_reset", policy}}, "user").ok());
            QVERIFY(teams_->update(team_, {{"context_reset_tokens", 100000}}, "user").ok());
            for (const qint64 turn : {1, 2, 40}) {
                const QString thread = QStringLiteral("t-%1").arg(policy);
                QVERIFY2(!teams_->planContextReset("lead", second_, thread, turn, cold),
                         qPrintable(policy));
            }
            QVERIFY(!team().contexts.contains("lead"));
        }
        // Directly, through decide: a mark the leader already holds is neither used nor changed.
        const Member& lead = *team().member("lead");
        std::optional<ContextMark> mark = ContextMark{.task = first_, .thread = "old", .since = 0};
        const auto stored = mark;
        QCOMPARE(context_reset::decide(team(), lead, mark, second_, "old", 900, cold), QString{});
        QCOMPARE(mark, stored);
        std::optional<ContextMark> none;
        QCOMPARE(context_reset::decide(team(), lead, none, second_, "new", 900, cold), QString{});
        QVERIFY(!none);
        // The developer is unchanged; the reviewer keeps its task's context (ADR 2026-12-09).
        QVERIFY(teams_->update(team_, {{"context_reset", "task_and_threshold"}}, "user").ok());
        QCOMPARE(coldReason("dev1", first_, "d", 1, cold), QString{});
        QVERIFY(!coldReason("dev1", first_, "d", 2, cold).isEmpty());
        QCOMPARE(coldReason("rev", first_, "r", 1, cold), QString{});
        QCOMPARE(coldReason("rev", first_, "r", 2, cold), QString{});
    }

    // A team document saved before the amendment holds a mark of the leader: it reads, and is
    // ignored.
    void aStoredLeaderMarkIsIgnored() {
        Team stored = team();
        stored.contexts.insert("lead", {.task = first_, .thread = "old", .since = 0});
        const Team read = teamFromJson(toJson(stored));
        QVERIFY(read.contexts.contains("lead"));
        QCOMPARE(reason("lead", second_, "old", 900), QString{});
    }

    void aReviewerStartsFreshForAnotherReview() {
        QCOMPARE(reason("rev", first_, "rev-thread", 1), QString{});
        QCOMPARE(reason("rev", second_, "rev-thread", 2), QStringLiteral("task_changed"));
    }

    // ADR 0142: a reviewer that reviews T-1, then T-2, then T-1's next round goes back to the
    // context it had for T-1, and keeps T-2's for its own return.
    void aReviewerResumesTheContextOfATaskItReturnsTo() {
        const auto warm = activity(5, 20000);
        QVERIFY(!teams_->planContextReset("rev", first_, "rev-1", 1, warm, "claude"));
        QVERIFY(!teams_->planContextReset("rev", first_, "rev-1", 3, warm, "claude"));
        const auto away = teams_->planContextReset("rev", second_, "rev-1", 4, warm, "claude");
        QVERIFY(away);
        QCOMPARE(away->reason, QStringLiteral("task_changed"));
        QVERIFY(!away->resume);
        QCOMPARE(away->next.task, second_);
        QCOMPARE(away->next.since, qint64{4});
        QCOMPARE(away->next.parked.value(first_),
                 (ParkedContext{.adapter = "claude",
                                .thread = "rev-1",
                                .turns = 3,
                                .lastTurnEnded = warm.lastTurnEnded,
                                .contextTokens = 20000}));
        teams_->noteContextReset("rev", *away);
        QVERIFY(!teams_->planContextReset("rev", second_, "rev-2", 5, warm, "claude"));
        QVERIFY(!teams_->planContextReset("rev", second_, "rev-2", 6, warm, "claude"));

        const auto back = teams_->planContextReset("rev", first_, "rev-2", 7, warm, "claude");
        QVERIFY(back);
        QCOMPARE(back->reason, QStringLiteral("task_returned"));
        QVERIFY(back->resume);
        QCOMPARE(back->resume->thread, QStringLiteral("rev-1"));
        QVERIFY(back->briefing.startsWith("[FaifoCode context resumed]"));
        QVERIFY(back->briefing.contains(first_));
        QCOMPARE(back->next.thread, QStringLiteral("rev-1"));
        // Its own three turns still count toward the threshold.
        QCOMPARE(back->next.since, qint64{4});
        QVERIFY(!back->next.parked.contains(first_));
        QCOMPARE(back->next.parked.value(second_).thread, QStringLiteral("rev-2"));
        QCOMPARE(back->next.parked.value(second_).turns, qint64{3});
        teams_->noteContextReset("rev", *back);
        QVERIFY(!teams_->planContextReset("rev", first_, "rev-1", 8, warm, "claude"));
        QCOMPARE(team().contexts.value("rev").thread, QStringLiteral("rev-1"));
        // T-2's context outlives the daemon.
        load();
        QCOMPARE(team().contexts.value("rev").parked.value(second_).thread,
                 QStringLiteral("rev-2"));
        QCOMPARE(team().contexts.value("rev").parked.value(second_).lastTurnEnded,
                 warm.lastTurnEnded);
        // ADR 2026-12-09: the reviewer's context of a task has no turn threshold.
        QCOMPARE(reason("rev", first_, "rev-1", 16), QString{});
        QCOMPARE(reason("rev", first_, "rev-1", 400), QString{});
    }

    // ADR 2026-12-09: one context per pull request. The reviewer keeps it through any number of
    // turns, any size and any rest, under every policy but "never", and returns to it from
    // another review whatever its age; only another provider or the task's end lets it go.
    void aReviewerKeepsOneContextPerPullRequest() {
        const auto cold = activity(5000, 900000);
        for (const QString& policy : QStringList{"task_and_threshold", "threshold"}) {
            QVERIFY(teams_->update(team_, {{"context_reset", policy}}, "user").ok());
            QVERIFY(teams_->update(team_, {{"context_reset_tokens", 100000}}, "user").ok());
            const QString thread = "pr-" + policy;
            for (const qint64 turn : {1, 2, 40, 900})
                QCOMPARE(coldReason("rev", first_, thread, turn, cold), QString{});
        }
        // Under "threshold" too, another task is another context.
        const auto away =
            teams_->planContextReset("rev", second_, "pr-threshold", 901, cold, "claude");
        QVERIFY(away);
        QCOMPARE(away->reason, QStringLiteral("task_changed"));
        QCOMPARE(away->next.parked.value(first_).thread, QStringLiteral("pr-threshold"));
        teams_->noteContextReset("rev", *away);
        QVERIFY(!teams_->planContextReset("rev", second_, "pr-2", 902, cold, "claude"));
        // Back days later with a huge context: resumed, not briefed afresh.
        const auto back = teams_->planContextReset("rev", first_, "pr-2", 903, cold, "claude");
        QVERIFY(back);
        QCOMPARE(back->reason, QStringLiteral("task_returned"));
        QCOMPARE(back->resume->thread, QStringLiteral("pr-threshold"));
        teams_->noteContextReset("rev", *back);
        // A context of another provider is not resumed: T-2's was Claude's.
        const auto codex =
            teams_->planContextReset("rev", second_, "pr-threshold", 904, cold, "codex");
        QVERIFY(codex);
        QCOMPARE(codex->reason, QStringLiteral("task_changed"));
        QVERIFY(!codex->resume);
        teams_->noteContextReset("rev", *codex);
        // "never" keeps one context for everything, as before.
        QVERIFY(teams_->update(team_, {{"context_reset", "never"}}, "user").ok());
        QCOMPARE(coldReason("rev", second_, "pr-y", 1, cold), QString{});
        QCOMPARE(coldReason("rev", first_, "pr-y", 2, cold), QString{});
    }

    // A context the reset rules would end is not resumed: the return starts fresh, and the
    // left context goes.
    void aContextPastTheRulesIsNotResumed() {
        QVERIFY(teams_->update(team_, {{"context_reset_tokens", 150000}}, "user").ok());
        const Member& developer = *team().member("dev1");
        const Member& reviewer = *team().member("rev");
        const ParkedContext parked{.adapter = "claude",
                                   .thread = "old",
                                   .turns = 2,
                                   .lastTurnEnded = activity(5, 0).lastTurnEnded,
                                   .contextTokens = 20000};
        const QDateTime now = activity(0, 0).now;
        QVERIFY(context_reset::resumable(team(), developer, parked, "claude", now));
        // Another provider's thread.
        QVERIFY(!context_reset::resumable(team(), developer, parked, "codex", now));
        QVERIFY(!context_reset::resumable(team(), developer, parked, {}, now));
        // Its own turns at the threshold.
        ParkedContext changed = parked;
        changed.turns = 12;
        QVERIFY(!context_reset::resumable(team(), developer, changed, "claude", now));
        // Its context at the size threshold.
        changed = parked;
        changed.contextTokens = team().contextResetTokens;
        QVERIFY(!context_reset::resumable(team(), developer, changed, "claude", now));
        // With Native a context of any size is resumed; its turns still end it.
        Team native = team();
        native.contextResetTokens = 0;
        changed.contextTokens = 900000;
        QVERIFY(context_reset::resumable(native, developer, changed, "claude", now));
        changed.turns = 12;
        QVERIFY(!context_reset::resumable(native, developer, changed, "claude", now));
        // A cold cache: 60 minutes of rest and 50,000 tokens.
        changed = parked;
        changed.contextTokens = 60000;
        changed.lastTurnEnded = activity(61, 0).lastTurnEnded;
        QVERIFY(!context_reset::resumable(team(), developer, changed, "claude", now));
        changed.contextTokens = 40000;
        QVERIFY(context_reset::resumable(team(), developer, changed, "claude", now));
        // A reviewer's context is resumed past every rule, only not for another provider.
        changed.turns = 900;
        changed.contextTokens = 900000;
        changed.lastTurnEnded = activity(5000, 0).lastTurnEnded;
        QVERIFY(context_reset::resumable(team(), reviewer, changed, "claude", now));
        QVERIFY(!context_reset::resumable(team(), reviewer, changed, "codex", now));

        // Through the coordinator: T-1's context, 90 minutes at rest with 70,000 tokens when
        // the developer left it, is parked; the return starts fresh.
        const auto early = activity(90, 70000);
        const auto warm = activity(1, 1000);
        QVERIFY(!teams_->planContextReset("dev1", first_, "dev-1", 1, early, "claude"));
        const auto away = teams_->planContextReset("dev1", second_, "dev-1", 2, early, "claude");
        QVERIFY(away);
        QCOMPARE(away->reason, QStringLiteral("task_changed"));
        teams_->noteContextReset("dev1", *away);
        QVERIFY(!teams_->planContextReset("dev1", second_, "dev-2", 3, warm, "claude"));
        const auto back = teams_->planContextReset("dev1", first_, "dev-2", 4, warm, "claude");
        QVERIFY(back);
        QCOMPARE(back->reason, QStringLiteral("task_changed"));
        QVERIFY(!back->resume);
        QVERIFY(!back->next.parked.contains(first_));
        QVERIFY(back->next.parked.contains(second_));
        QVERIFY(back->briefing.startsWith("[FaifoCode team briefing]"));
    }

    // Only open tasks are kept, at most four, the most recently left first.
    void parkedContextsAreBounded() {
        Team bounded = team();
        QStringList ids{first_, second_};
        for (int index = 0; index < 4; ++index) {
            QString id;
            (void)teams_->createTask(team_, {.title = QStringLiteral("More %1").arg(index)}, "lead",
                                     &id);
            ids << id;
        }
        bounded = team();
        QHash<QString, ParkedContext> parked;
        const QDateTime start = activity(0, 0).now;
        for (int index = 0; index < ids.size(); ++index)
            parked.insert(ids.at(index), {.adapter = "claude",
                                          .thread = QStringLiteral("t%1").arg(index),
                                          .turns = 1,
                                          .lastTurnEnded = start.addSecs(index * 60),
                                          .contextTokens = 1000});
        parked.insert("T-404", parked.value(first_));
        bounded.task(ids.last())->state = state::done;
        QHash<QString, ParkedContext> reviewed = parked;
        context_reset::keepParked(bounded, *bounded.member("dev1"), parked);
        QCOMPARE(parked.size(), 4);
        QVERIFY(!parked.contains("T-404"));
        QVERIFY(!parked.contains(ids.last()));
        // Of the five open ones, the one left longest ago goes.
        QVERIFY(!parked.contains(ids.first()));
        for (int index = 1; index < 5; ++index)
            QVERIFY(parked.contains(ids.at(index)));
        // A reviewer keeps the context of every open task (ADR 2026-12-09).
        context_reset::keepParked(bounded, *bounded.member("rev"), reviewed);
        QCOMPARE(reviewed.size(), 5);
        QVERIFY(!reviewed.contains("T-404"));
        QVERIFY(!reviewed.contains(ids.last()));
    }

    // A team document from before ADR 0142 has no parked contexts; the new one keeps them.
    void parkedContextsRoundTrip() {
        Team stored = team();
        stored.contexts.insert("rev", {.task = first_, .thread = "rev-1", .since = 3});
        QJsonObject json = toJson(stored);
        QVERIFY(!json.value("contexts").toObject().value("rev").toObject().contains("parked"));
        QCOMPARE(teamFromJson(json).contexts.value("rev"), stored.contexts.value("rev"));
        const ParkedContext parked{.adapter = "codex",
                                   .thread = "rev-2",
                                   .turns = 5,
                                   .lastTurnEnded = activity(3, 0).lastTurnEnded,
                                   .contextTokens = 42000};
        stored.contexts["rev"].parked.insert(second_, parked);
        json = toJson(stored);
        QCOMPARE(teamFromJson(json).contexts.value("rev"), stored.contexts.value("rev"));
        // An entry without its thread or provider is dropped as it is read.
        QJsonObject contexts = json.value("contexts").toObject();
        QJsonObject rev = contexts.value("rev").toObject();
        QJsonObject entries = rev.value("parked").toObject();
        entries.insert(first_, QJsonObject{{"adapter", "claude"}, {"turns", 1}});
        rev.insert("parked", entries);
        contexts.insert("rev", rev);
        json.insert("contexts", contexts);
        QCOMPARE(teamFromJson(json).contexts.value("rev").parked.size(), 1);
    }

    // ADR 0142: a fresh context of a reviewed task starts from its last review and the
    // changes since, not from the whole branch.
    void theBriefingStartsALaterRoundFromTheChanges() {
        Team reviewed = team();
        Task* task = reviewed.task(first_);
        const QString revision(40, QLatin1Char('a'));
        review_policy::Record record;
        record.revision = revision;
        record.reviewer = "rev";
        record.round = 1;
        for (int index = 1; index <= 8; ++index) {
            review_policy::Finding finding;
            finding.id = QStringLiteral("f%1").arg(index);
            finding.severity = "p1";
            finding.evidence = QStringLiteral("Evidence %1").arg(index);
            record.findings.append(finding);
        }
        task->reviewFindings = record;
        task->round = 2;
        const QString brief = context_reset::briefing(reviewed, *reviewed.member("rev"), first_);
        QVERIFY(brief.toUtf8().size() <= context_reset::maximumBriefingBytes);
        QVERIFY2(brief.contains("Last review: round 1 by "), qPrintable(brief));
        QVERIFY(brief.contains("- f1 p1, open: Evidence 1"));
        QVERIFY(brief.contains("- f6 p1, open: Evidence 6"));
        QVERIFY(!brief.contains("Evidence 7"));
        QVERIFY(brief.contains("2 more findings"));
        QVERIFY(brief.contains("git diff " + revision + "..HEAD"));
        const QString note = context_reset::resumeNote(reviewed, *reviewed.member("rev"), first_);
        QVERIFY(note.contains("git diff " + revision + "..HEAD"));
        QVERIFY(note.contains("round 2"));
        // Before its first review there is nothing to start from.
        task->reviewFindings.reset();
        QVERIFY(!context_reset::briefing(reviewed, *reviewed.member("rev"), first_)
                     .contains("git diff"));
    }

    // A thread the team has not seen (a provider handoff) is the start of a new context.
    // The context a provider handoff began is the member's for the task of the next turn. The
    // last reset's thread is still unnamed, so without the handoff's mark that turn would take
    // the new provider's thread for it and see the old task: a fresh context for nothing.
    void aHandoffContextTakesTheNextTurnsTask() {
        QVERIFY(!teams_->planContextReset("dev1", first_, "thread-a", 1));
        const auto size = teams_->planContextReset("dev1", second_, "thread-a", 2);
        QVERIFY(size);
        teams_->noteContextReset("dev1", *size);
        QCOMPARE(team().contexts.value("dev1").thread, QString{});
        // Without the mark, the review that comes back for the first task resets.
        {
            const ContextMark before = team().contexts.value("dev1");
            QCOMPARE(reason("dev1", first_, "cursor-1", 4), QStringLiteral("task_changed"));
            QVERIFY(team().contexts.value("dev1") == before);
        }
        teams_->noteHandoffContext("dev1", 3);
        QCOMPARE(team().contexts.value("dev1").task, QString{});
        QCOMPARE(team().contexts.value("dev1").since, qint64{3});
        QCOMPARE(reason("dev1", first_, "cursor-1", 4), QString{});
        QCOMPARE(team().contexts.value("dev1").thread, QStringLiteral("cursor-1"));
        QCOMPARE(team().contexts.value("dev1").task, first_);
        QCOMPARE(reason("dev1", first_, "cursor-1", 5), QString{});
        // The leader keeps no mark.
        teams_->noteHandoffContext("lead", 3);
        QVERIFY(!team().contexts.contains("lead"));
    }
    // A new thread adopted (a handoff the team did not see, a worktree move) keeps the contexts
    // parked for other tasks.
    void anAdoptedThreadKeepsWhatIsParked() {
        const auto warm = activity(5, 20000);
        QVERIFY(!teams_->planContextReset("dev1", first_, "dev-1", 1, warm, "codex"));
        const auto away = teams_->planContextReset("dev1", second_, "dev-1", 2, warm, "codex");
        QVERIFY(away);
        teams_->noteContextReset("dev1", *away);
        QVERIFY(!teams_->planContextReset("dev1", second_, "dev-2", 3, warm, "codex"));
        QVERIFY(!teams_->planContextReset("dev1", second_, "other", 4, warm, "codex"));
        QCOMPARE(team().contexts.value("dev1").thread, QStringLiteral("other"));
        QCOMPARE(team().contexts.value("dev1").parked.value(first_).thread,
                 QStringLiteral("dev-1"));
        const auto back = teams_->planContextReset("dev1", first_, "other", 5, warm, "codex");
        QVERIFY(back && back->resume);
        QCOMPARE(back->resume->thread, QStringLiteral("dev-1"));
    }
    void aNewThreadIsAdoptedNotReset() {
        QCOMPARE(reason("dev1", first_, "thread-a", 1), QString{});
        QCOMPARE(reason("dev1", second_, "handoff-thread", 40), QString{});
        QCOMPARE(team().contexts.value("dev1").since, qint64{40});
        QCOMPARE(reason("dev1", second_, "", 41), QString{});
    }

    void neverAndThresholdOnly() {
        QVERIFY(teams_->update(team_, {{"context_reset", "threshold"}}, "user").ok());
        QCOMPARE(reason("dev1", first_, "thread-a", 1), QString{});
        QCOMPARE(reason("dev1", second_, "thread-a", 2), QString{});
        QCOMPARE(reason("dev1", second_, "thread-a", 13), QStringLiteral("threshold"));
        QVERIFY(teams_->update(team_, {{"context_reset", "never"}}, "user").ok());
        QCOMPARE(reason("dev1", first_, "thread-a", 100), QString{});
        QCOMPARE(reason("lead", first_, "lead-thread", 1), QString{});
        QCOMPARE(reason("lead", first_, "lead-thread", 100), QString{});
        // A threshold of 0 keeps only the task boundary.
        QVERIFY(teams_
                    ->update(team_,
                             {{"context_reset", "task_and_threshold"}, {"context_reset_turns", 0}},
                             "user")
                    .ok());
        QCOMPARE(reason("dev2", first_, "dev2-thread", 1), QString{});
        QCOMPARE(reason("dev2", first_, "dev2-thread", 500), QString{});
        QCOMPARE(reason("dev2", second_, "dev2-thread", 501), QStringLiteral("task_changed"));
    }

    // T-17: the read model names the task whose context still holds a reviewer to its limit, for
    // the usage card. Under `never` that is a context tied before the change of rule, or one begun
    // when the reviewer moved from a plan to a task (ADR 0139).
    void theReadModelNamesAReviewersUnfinishedTask() {
        const auto named = [this](const QString& session) {
            QString task;
            for (const auto& value : teams_->directoryJson(team()).value("members").toArray())
                if (value.toObject().value("session_id") == session)
                    task = value.toObject().value("unfinished_review_task").toString();
            return task;
        };
        const auto finish = [this](const QString& id) {
            Team stored = team();
            for (Task& task : stored.tasks)
                if (task.id == id)
                    task.state = state::done;
            ++stored.revision;
            QVERIFY(journal_->saveTeam(team_, team().revision, toJson(stored),
                                       stored.memberSessions()));
            load();
        };
        host_.conversations["rev"].thread = "rev-1";
        host_.conversations["dev1"].thread = "dev-1";
        QCOMPARE(named("rev"), QString{});

        // Tied before the rule changed, and kept after it.
        QCOMPARE(reason("rev", first_, "rev-1", 1), QString{});
        QCOMPARE(reason("dev1", first_, "dev-1", 1), QString{});
        QCOMPARE(named("rev"), first_);
        QVERIFY(teams_->update(team_, {{"context_reset", "never"}}, "user").ok());
        QCOMPARE(named("rev"), first_);
        QCOMPARE(named("dev1"), QString{});
        QCOMPARE(named("lead"), QString{});
        // Another native thread is not the one that was tied.
        host_.conversations["rev"].thread = "rev-other";
        QCOMPARE(named("rev"), QString{});
        host_.conversations["rev"].thread = "rev-1";
        finish(first_);
        QCOMPARE(named("rev"), QString{});

        // A context begun under `never` is tied to no task, though its review is unfinished.
        teams_->noteHandoffContext("rev", 2);
        QCOMPARE(reason("rev", second_, "rev-1", 3), QString{});
        QCOMPARE(named("rev"), QString{});

        // From a plan to a task: the plan ties nothing, the task's fresh context does, before and
        // after the provider names its thread.
        teams_->noteContextReset("rev", {.next = {.task = "planning/p-1", .thread = "rev-1"}});
        QCOMPARE(named("rev"), QString{});
        const auto moved = teams_->planContextReset("rev", second_, "rev-1", 4);
        QVERIFY(moved);
        host_.conversations["rev"].thread.clear();
        QSignalSpy changed(teams_.get(), &TeamCoordinator::teamChanged);
        teams_->noteContextReset("rev", *moved);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(named("rev"), second_);
        host_.conversations["rev"].thread = "rev-2";
        QCOMPARE(named("rev"), second_);
        finish(second_);
        QCOMPARE(named("rev"), QString{});
    }

    void theAppliedContextLimitMatchesTheSharedCases() {
        QFile file(QStringLiteral(FAIFOCODE_TEST_FIXTURES "/team-context-limit-v1.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonArray cases =
            QJsonDocument::fromJson(file.readAll()).object().value("cases").toArray();
        QVERIFY(!cases.isEmpty());
        for (const auto& value : cases) {
            const QJsonObject row = value.toObject();
            const QString role = row.value("role").toString();
            const QString id = role == "leader"     ? QStringLiteral("lead")
                               : role == "reviewer" ? QStringLiteral("rev")
                                                    : QStringLiteral("dev1");
            Team stored = team();
            stored.contextReset = row.value("context_reset").toString();
            stored.planning = row.value("planning").toBool();
            stored.leaderCompactTokens = row.value("leader_compact_tokens").toInt();
            stored.contextResetTokens = row.value("context_reset_tokens").toInt();
            stored.reviewerCompactTokens = row.value("reviewer_compact_tokens").toInt();
            stored.contexts.clear();
            if (row.value("unfinished_review_task").toBool())
                stored.contexts.insert(id, {.task = first_, .thread = "thread"});
            QVERIFY2(context_reset::appliedContextLimit(stored, id,
                                                        row.value("provider").toString(),
                                                        "thread") == row.value("expected").toInt(),
                     qPrintable(row.value("name").toString()));
        }
    }

    // ADR 0116: a phone's `known_revision` must go stale whenever a member's limit changes.
    void aChangedContextLimitRaisesTheRevision() {
        const auto full = [this](const QString& session) {
            for (const auto& value : teams_->teamJson(team()).value("members").toArray())
                if (value.toObject().value("session_id") == session)
                    return value.toObject().value("context_limit_tokens").toInt(-1);
            return -1;
        };
        host_.conversations["rev"].thread = "rev-1";
        QCOMPARE(full("lead"), 150000);
        QCOMPARE(full("dev1"), 0);

        qint64 known = team().revision;
        QVERIFY(teams_->update(team_, {{"reviewer_compact_tokens", 200000}}, "user").ok());
        QVERIFY(team().revision > known);
        QCOMPARE(full("rev"), 200000);

        known = team().revision;
        const QString provider = host_.conversations["lead"].provider;
        host_.conversations["lead"].provider = "copilot";
        teams_->noteProviderChange("lead");
        QVERIFY(team().revision > known);
        QCOMPARE(full("lead"), 0);
        host_.conversations["lead"].provider = provider;

        // Under `never` the reviewer has a limit only while its context is a task's.
        known = team().revision;
        QCOMPARE(reason("rev", first_, "rev-1", 1), QString{});
        QVERIFY(team().revision > known);
        QVERIFY(teams_->update(team_, {{"context_reset", "never"}}, "user").ok());
        QCOMPARE(full("rev"), 200000);
        known = team().revision;
        QVERIFY(teams_->moveTask(team_, first_, "done", "user", "Retired", {}, true).ok());
        QVERIFY(team().revision > known);
        QCOMPARE(full("rev"), 0);

        // The leader is Native while the team plans; its saved limit stays and comes back.
        const int saved = team().leaderCompactTokens;
        for (const bool planning : {true, false}) {
            known = team().revision;
            const auto updated = teams_->update(team_, {{"planning", planning}}, "user");
            QVERIFY2(updated.ok(), qPrintable(updated.error ? updated.error->message : QString{}));
            QVERIFY(team().revision > known);
            QCOMPARE(full("lead"), planning ? 0 : saved);
            QCOMPARE(team().leaderCompactTokens, saved);
        }
    }

    void settingsAreValidatedAndKept() {
        for (const QJsonValue& bad : {QJsonValue(3), QJsonValue(101), QJsonValue(-1),
                                      QJsonValue(7.5), QJsonValue("12"), QJsonValue(true)}) {
            const auto refused = teams_->update(team_, {{"context_reset_turns", bad}}, "user");
            QVERIFY(!refused.ok());
            QCOMPARE(refused.error->code, QStringLiteral("invalid_payload"));
        }
        for (const QJsonValue& bad : {QJsonValue("sometimes"), QJsonValue(1), QJsonValue("")})
            QVERIFY(!teams_->update(team_, {{"context_reset", bad}}, "user").ok());
        // A refused change leaves the other one in the same command undone too.
        QVERIFY(
            !teams_->update(team_, {{"context_reset", "never"}, {"context_reset_turns", 2}}, "user")
                 .ok());
        QCOMPARE(team().contextReset, QStringLiteral("task_and_threshold"));
        QVERIFY(teams_
                    ->update(team_, {{"context_reset", "threshold"}, {"context_reset_turns", 4}},
                             "user")
                    .ok());
        QVERIFY(teams_->update(team_, {{"context_reset_turns", 100}}, "user").ok());
        load();
        QCOMPARE(team().contextReset, QStringLiteral("threshold"));
        QCOMPARE(team().contextResetTurns, 100);
        // A hand-edited document reads as the defaults.
        QJsonObject json = toJson(team());
        json.insert("context_reset", "sometimes");
        json.insert("context_reset_turns", 3);
        const Team read = teamFromJson(json);
        QCOMPARE(read.contextReset, QStringLiteral("task_and_threshold"));
        QCOMPARE(read.contextResetTurns, 12);
    }

    void sizeThresholdUsesTheLastReportedRequest() {
        QVERIFY(teams_->update(team_, {{"context_reset_tokens", 150000}}, "user").ok());
        QCOMPARE(coldReason("dev1", first_, "size-thread", 1, activity(0, 150000)), QString{});
        QCOMPARE(coldReason("dev1", first_, "size-thread", 2, activity(0, 149999)), QString{});
        QCOMPARE(coldReason("dev1", first_, "size-thread", 2, activity(0, 150000)),
                 QStringLiteral("context_size"));
        // Above the limit too, with a warm cache, the same task and few turns: only the size.
        for (const qint64 tokens : {150001, 900000})
            QCOMPARE(coldReason("dev1", first_, "size-thread", 2, activity(0, tokens)),
                     QStringLiteral("context_size"));
        QVERIFY(!teams_->update(team_, {{"context_reset_tokens", 5.5}}, "user").ok());
        QVERIFY(teams_->update(team_, {{"context_reset_tokens", 200000}}, "user").ok());
        QCOMPARE(coldReason("dev1", first_, "size-thread", 2, activity(0, 150000)), QString{});
        QCOMPARE(coldReason("dev1", first_, "size-thread", 2, activity(0, 200000)),
                 QStringLiteral("context_size"));
        load();
        QCOMPARE(team().contextResetTokens, 200000);
        QVERIFY(teams_->update(team_, {{"context_reset_tokens", 0}}, "user").ok());
        QCOMPARE(coldReason("dev1", first_, "size-thread", 2, activity(0, 200000)), QString{});
        // Native leaves the turns, the rest and the change of task.
        QCOMPARE(coldReason("dev1", first_, "size-thread", 2, activity(61, 200000)),
                 QStringLiteral("cache_cold"));
        QCOMPARE(coldReason("dev1", first_, "size-thread", 13, activity(0, 200000)),
                 QStringLiteral("threshold"));
        QCOMPARE(coldReason("dev1", second_, "size-thread", 2, activity(0, 200000)),
                 QStringLiteral("task_changed"));
    }

    // T-14: a new team holds its leader to 150,000 tokens and leaves the others on Native; a
    // restart keeps that.
    void aNewTeamLimitsOnlyItsLeader() {
        for (int pass = 0; pass < 2; ++pass) {
            QCOMPARE(team().leaderCompactTokens, 150000);
            QCOMPARE(team().contextResetTokens, 0);
            QCOMPARE(team().reviewerCompactTokens, 0);
            QCOMPARE(team().compactTokens("leader"), 150000);
            QCOMPARE(team().compactTokens("developer"), 0);
            const QJsonObject json = teams_->teamJson(team());
            QCOMPARE(json.value("leader_compact_tokens"), QJsonValue(150000));
            QCOMPARE(json.value("context_reset_tokens"), QJsonValue(0));
            QCOMPARE(json.value("reviewer_compact_tokens"), QJsonValue(0));
            load();
        }
    }

    // A team saved before the settings keeps the 150,000 every role had, and what it had chosen.
    void anOlderTeamKeepsItsLimits() {
        QJsonObject json = toJson(team());
        json.remove("leader_compact_tokens");
        json.remove("reviewer_compact_tokens");
        json.insert("context_reset_tokens", 150000);
        Team read = teamFromJson(json);
        QCOMPARE(read.leaderCompactTokens, 150000);
        QCOMPARE(read.contextResetTokens, 150000);
        QCOMPARE(read.reviewerCompactTokens, 150000);
        json.remove("context_reset_tokens");
        QCOMPARE(teamFromJson(json).contextResetTokens, 150000);
        // Saved while context_reset_tokens took any size, and Native.
        for (const int saved : {0, 1000, 5000000}) {
            json.insert("context_reset_tokens", saved);
            read = teamFromJson(json);
            QCOMPARE(read.contextResetTokens, saved);
            QCOMPARE(teamFromJson(toJson(read)).contextResetTokens, saved);
            QCOMPARE(teamFromJson(toJson(read)).leaderCompactTokens, 150000);
        }
        // A hand-edited document never reads as Native.
        for (const QJsonValue& bad :
             {QJsonValue(3), QJsonValue(-1), QJsonValue("0"), QJsonValue(150000.5), QJsonValue()}) {
            json.insert("leader_compact_tokens", bad);
            json.insert("reviewer_compact_tokens", bad);
            read = teamFromJson(json);
            QCOMPARE(read.leaderCompactTokens, 150000);
            QCOMPARE(read.reviewerCompactTokens, 150000);
        }
    }

    void theLimitsAreValidatedAndKept() {
        const QStringList keys{"leader_compact_tokens", "context_reset_tokens",
                               "reviewer_compact_tokens"};
        for (const QString& key : keys) {
            const Team before = team();
            for (const QJsonValue& bad :
                 {QJsonValue(1), QJsonValue(99999), QJsonValue(1000001), QJsonValue(-1),
                  QJsonValue(150000.5), QJsonValue("150000"), QJsonValue(true), QJsonValue()}) {
                // The refused value undoes the valid one beside it.
                const auto refused =
                    teams_->update(team_, {{"context_reset_turns", 20}, {key, bad}}, "user");
                QVERIFY2(!refused.ok(), qPrintable(key));
                QCOMPARE(refused.error->code, QStringLiteral("invalid_payload"));
                QCOMPARE(toJson(team()), toJson(before));
            }
            for (const int good : {100000, 1000000, 0, 175000}) {
                QVERIFY(teams_->update(team_, {{key, good}}, "user").ok());
                QCOMPARE(teams_->teamJson(team()).value(key), QJsonValue(good));
            }
        }
        load();
        for (const QString& key : keys)
            QCOMPARE(teams_->teamJson(team()).value(key), QJsonValue(175000));
    }

    // A size saved under the wider range stays until it is changed, and may be sent back.
    void aSavedSizeOutsideTheRangeMayStay() {
        QJsonObject json = toJson(team());
        json.insert("context_reset_tokens", 5000000);
        Team changed = teamFromJson(json);
        QVERIFY(!rules::readContextLimits(
            {{"context_reset_tokens", 5000000}, {"leader_compact_tokens", 0}}, changed));
        QCOMPARE(changed.contextResetTokens, 5000000);
        QCOMPARE(changed.leaderCompactTokens, 0);
        QVERIFY(rules::readContextLimits({{"context_reset_tokens", 4000000}}, changed));
        QCOMPARE(changed.contextResetTokens, 5000000);
    }

    // One update for one command, with the old and the new value of what changed, and none
    // when nothing did. The change moves the settings' revision, so a stale app is refused.
    void aChangeSaysTheOldAndTheNewValue() {
        const auto changes = [&] {
            QList<TeamUpdateRecord> found;
            for (const auto& update : journal_->teamUpdates(team_, false, 100))
                if (update.kind == "context_reset")
                    found.append(update);
            return found;
        };
        QVERIFY(teams_->update(team_, {{"leader_compact_tokens", 150000}}, "user").ok());
        QCOMPARE(changes().size(), 0);
        const qint64 revision = team().settingsRevision;
        QVERIFY(teams_
                    ->update(team_,
                             {{"leader_compact_tokens", 0},
                              {"context_reset_tokens", 200000},
                              {"context_reset_turns", 0}},
                             "user")
                    .ok());
        QVERIFY(team().settingsRevision > revision);
        QCOMPARE(changes().size(), 1);
        const TeamUpdateRecord update = changes().first();
        QCOMPARE(update.actor, QStringLiteral("user"));
        QCOMPARE(update.text,
                 QStringLiteral("Context limits: leader 150,000 tokens → Native; developers "
                                "Native → 200,000 tokens; developers' turns 12 turns → off."));
        QCOMPARE(update.data.value("leader_tokens_from").toInt(), 150000);
        QCOMPARE(update.data.value("leader_tokens_to").toInt(-1), 0);
        QCOMPARE(update.data.value("tokens_from").toInt(-1), 0);
        QCOMPARE(update.data.value("tokens_to").toInt(), 200000);
        QCOMPARE(update.data.value("reviewer_tokens_to").toInt(-1), 0);
    }

    // Through the protocol: an older app sends none of the settings, a newer one all five, and a
    // wrong one starts neither the team nor a conversation.
    void theProtocolCreatesATeamWithItsLimits() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto create = [&](const QJsonObject& settings) {
            QJsonObject payload{{"repository", fixture.directory.path()},
                                {"name", "Limits"},
                                {"goal", "Ship it"},
                                {"integration_branch", "integration"},
                                {"plan", plan()}};
            for (auto it = settings.begin(); it != settings.end(); ++it)
                payload.insert(it.key(), it.value());
            return fixture.host->handleCommand(agent_test::request("team.create", payload),
                                               "desktop-test");
        };
        const auto sessions = fixture.journal->sessions().size();
        for (const QString& key :
             {"leader_compact_tokens", "context_reset_tokens", "reviewer_compact_tokens",
              "context_reset_turns", "context_reset_idle_minutes"})
            for (const QJsonValue& bad : {QJsonValue(1), QJsonValue(1000001), QJsonValue("150000"),
                                          QJsonValue(150000.5), QJsonValue(true)}) {
                const QJsonObject refused = create({{key, bad}});
                QCOMPARE(refused.value("error_code").toString(), QStringLiteral("invalid_payload"));
            }
        QVERIFY(fixture.journal->teamDocuments().isEmpty());
        QCOMPARE(fixture.journal->sessions().size(), sessions);

        const QJsonObject older = create({});
        QVERIFY2(older.value("ok").toBool(), qPrintable(agent_test::text(older)));
        QJsonObject made = older.value("team").toObject();
        QCOMPARE(made.value("leader_compact_tokens"), QJsonValue(150000));
        QCOMPARE(made.value("context_reset_tokens"), QJsonValue(0));
        QCOMPARE(made.value("reviewer_compact_tokens"), QJsonValue(0));
        QCOMPARE(made.value("context_reset_turns"), QJsonValue(12));
        QCOMPARE(made.value("context_reset_idle_minutes"), QJsonValue(60));

        const QJsonObject settings{{"leader_compact_tokens", 0},
                                   {"context_reset_tokens", 300000},
                                   {"reviewer_compact_tokens", 250000},
                                   {"context_reset_turns", 0},
                                   {"context_reset_idle_minutes", 120}};
        const QJsonObject newer = create(settings);
        QVERIFY2(newer.value("ok").toBool(), qPrintable(agent_test::text(newer)));
        made = newer.value("team").toObject();
        const QJsonObject read = fixture.host->handleCommand(
            agent_test::request("team.get", {{"team_id", made.value("id")}}), "desktop-test");
        for (auto it = settings.begin(); it != settings.end(); ++it) {
            QCOMPARE(made.value(it.key()), it.value());
            QCOMPARE(read.value("team").toObject().value(it.key()), it.value());
        }
    }

    // T-10: a member woken after its thread rested an hour, with a large context, starts fresh
    // for any role. The first sight of a thread only records it.
    void aColdCacheStartsEveryRoleFresh() {
        const auto cold = activity(61, 60000);
        // The reviewer keeps its task's context (ADR 2026-12-09).
        QCOMPARE(coldReason("rev", first_, "rev-thread", 1, cold), QString{});
        QCOMPARE(coldReason("rev", first_, "rev-thread", 2, cold), QString{});
        for (const QString& session : QStringList{"dev1"}) {
            const QString thread = session + "-thread";
            QCOMPARE(coldReason(session, first_, thread, 1, cold), QString{});
            const auto planned = teams_->planContextReset(session, first_, thread, 2, cold);
            QVERIFY2(planned, qPrintable(session));
            QCOMPARE(planned->reason, QStringLiteral("cache_cold"));
            QVERIFY(!planned->briefing.isEmpty());
        }
    }

    // Both must hold: an idle at least the team's setting, and a known context of 50,000
    // tokens or more.
    void aColdCacheNeedsTheIdleAndTheSize() {
        QCOMPARE(coldReason("dev1", first_, "t", 1, activity(90, 90000)), QString{});
        const auto reasonFor = [&](const qint64 minutes, const qint64 tokens) {
            return coldReason("dev1", first_, "t", 2, activity(minutes, tokens));
        };
        QCOMPARE(reasonFor(60, 50000), QStringLiteral("cache_cold"));
        QCOMPARE(reasonFor(59, 90000), QString{});
        QCOMPARE(reasonFor(90, 49999), QString{});
        QCOMPARE(reasonFor(90, 0), QString{});
        // A size the provider never reported (or none yet on this thread).
        QCOMPARE(reasonFor(90, -1), QString{});
        auto unknownEnd = activity(90, 90000);
        unknownEnd.lastTurnEnded = {};
        QCOMPARE(coldReason("dev1", first_, "t", 2, unknownEnd), QString{});
        QCOMPARE(coldReason("dev1", first_, "t", 2, {}), QString{});
        // The team's own setting is the idle.
        QVERIFY(teams_->update(team_, {{"context_reset_idle_minutes", 5}}, "user").ok());
        QCOMPARE(reasonFor(5, 60000), QStringLiteral("cache_cold"));
        QCOMPARE(reasonFor(4, 60000), QString{});
        QVERIFY(teams_->update(team_, {{"context_reset_idle_minutes", 1440}}, "user").ok());
        QCOMPARE(reasonFor(1439, 60000), QString{});
        QCOMPARE(reasonFor(1440, 60000), QStringLiteral("cache_cold"));
    }

    // Off with a zero idle and with "never"; it also works under "threshold".
    void aColdCacheIsOffForNeverAndAZeroIdle() {
        const auto cold = activity(300, 90000);
        QCOMPARE(coldReason("dev1", first_, "t", 1, cold), QString{});
        QCOMPARE(coldReason("dev1", first_, "t", 2, cold), QStringLiteral("cache_cold"));
        QVERIFY(teams_->update(team_, {{"context_reset_idle_minutes", 0}}, "user").ok());
        QCOMPARE(coldReason("dev1", first_, "t", 2, cold), QString{});
        QVERIFY(teams_->update(team_, {{"context_reset_idle_minutes", 60}}, "user").ok());
        QVERIFY(teams_->update(team_, {{"context_reset", "never"}}, "user").ok());
        QCOMPARE(coldReason("dev1", first_, "t", 2, cold), QString{});
        QCOMPARE(coldReason("dev1", first_, "t2", 1, cold), QString{});
        QCOMPARE(coldReason("dev1", first_, "t2", 2, cold), QString{});
        QVERIFY(teams_->update(team_, {{"context_reset", "threshold"}}, "user").ok());
        QCOMPARE(coldReason("dev1", first_, "t", 2, cold), QStringLiteral("cache_cold"));
    }

    // The older reasons keep their order, and their behaviour without activity is unchanged.
    void aColdCacheYieldsToTheOlderReasons() {
        const auto cold = activity(300, 90000);
        QCOMPARE(coldReason("dev1", first_, "t", 1, cold), QString{});
        QCOMPARE(coldReason("dev1", second_, "t", 2, cold), QStringLiteral("task_changed"));
        QCOMPARE(coldReason("dev1", first_, "t", 13, cold), QStringLiteral("threshold"));
        QCOMPARE(coldReason("dev1", first_, "t", 13, {}), QStringLiteral("threshold"));
    }

    void theIdleSettingIsValidatedAndKept() {
        for (const QJsonValue& bad : {QJsonValue(4), QJsonValue(1441), QJsonValue(-1),
                                      QJsonValue(7.5), QJsonValue("60"), QJsonValue(true)}) {
            const auto refused =
                teams_->update(team_, {{"context_reset_idle_minutes", bad}}, "user");
            QVERIFY(!refused.ok());
            QCOMPARE(refused.error->code, QStringLiteral("invalid_payload"));
        }
        QCOMPARE(team().contextResetIdleMinutes, 60);
        for (const int good : {5, 1440, 0, 90}) {
            QVERIFY(teams_->update(team_, {{"context_reset_idle_minutes", good}}, "user").ok());
            QCOMPARE(team().contextResetIdleMinutes, good);
        }
        // One refused value undoes the others in the same command.
        QVERIFY(!teams_
                     ->update(team_,
                              {{"context_reset_turns", 5}, {"context_reset_idle_minutes", 2}},
                              "user")
                     .ok());
        QCOMPARE(team().contextResetTurns, 12);
        load();
        QCOMPARE(team().contextResetIdleMinutes, 90);
        QCOMPARE(teams_->teamJson(team()).value("context_reset_idle_minutes").toInt(), 90);
        // A document from before the setting, and a hand-edited one, read as the default.
        QJsonObject json = toJson(team());
        json.remove("context_reset_idle_minutes");
        QCOMPARE(teamFromJson(json).contextResetIdleMinutes, 60);
        json.insert("context_reset_idle_minutes", 3);
        QCOMPARE(teamFromJson(json).contextResetIdleMinutes, 60);
        json.insert("context_reset_idle_minutes", 0);
        QCOMPARE(teamFromJson(json).contextResetIdleMinutes, 0);
    }

    void theBriefingStaysWithinFourKilobytes() {
        Team big = team();
        big.goal = QString(5000, QLatin1Char('g'));
        Task* task = big.task(first_);
        task->owner = "dev1";
        task->state = state::inProgress;
        task->criteria.clear();
        for (int index = 0; index < maximumCriteria; ++index)
            task->criteria.append(
                {QStringLiteral("Criterion %1 ").arg(index) + QString(450, QChar(0x1EC7)),
                 index % 2 == 0});
        for (int index = 0; index < 30; ++index)
            task->history.append(
                {.at = nowIso(),
                 .actor = "dev1",
                 .kind = "note",
                 .text = QStringLiteral("entry-%1 ").arg(index) + QString(1500, QChar(0x1EC7))});
        const QString text = context_reset::briefing(big, *big.member("dev1"), first_);
        QVERIFY(text.toUtf8().size() <= context_reset::maximumBriefingBytes);
        QVERIFY(text.contains(first_));
        QVERIFY(text.contains("team_get"));
        QVERIFY(text.contains("briefing shortened"));
        QVERIFY(text.endsWith(QStringLiteral("\n\n")));
        QCOMPARE(QString::fromUtf8(text.toUtf8()), text);
        // Small enough to be whole: the last five entries, and none before them.
        task->criteria = {{"Works", true}};
        for (HistoryEntry& entry : task->history)
            entry.text = entry.text.left(9);
        const QString whole = context_reset::briefing(big, *big.member("dev1"), first_);
        QVERIFY(whole.toUtf8().size() <= context_reset::maximumBriefingBytes);
        QVERIFY(whole.contains("- [x] Works"));
        QVERIFY(whole.contains("entry-25") && whole.contains("entry-29"));
        QVERIFY(!whole.contains("entry-24"));
        QVERIFY(whole.contains("lane \"Web\""));
    }

    void theBriefingListsTaskFilesAndSummarizesCriteria() {
        Team project = team();
        Task* task = project.task(first_);
        task->description = QStringLiteral("Read `docs/design.md` and `src/main.cpp`. "
                                           "Skip `/tmp/secret.txt`, `../other.md`, `0.1.53`, "
                                           "`team.name`, and `node.js`.");
        task->criteria = {{QStringLiteral("Verify `src/main.cpp` with `tests/reset.cpp`."), true},
                          {QStringLiteral("Document the limit. ") + QString(600, 'a'), false}};
        const QString brief = context_reset::briefing(project, *project.member("dev1"), first_);
        QVERIFY(brief.contains("Files to read in the task worktree:\n- AGENTS.md\n"
                               "- docs/design.md\n- src/main.cpp\n- tests/reset.cpp\n"));
        QVERIFY(!brief.contains("\n- /tmp/secret.txt"));
        QVERIFY(!brief.contains("\n- ../other.md"));
        QVERIFY(!brief.contains("\n- 0.1.53"));
        QVERIFY(!brief.contains("\n- team.name"));
        QVERIFY(!brief.contains("\n- node.js"));
        QVERIFY(brief.contains("Acceptance criteria (summary):"));
        QVERIFY(brief.contains("- [x] Verify"));
        QVERIFY(brief.contains("- [ ] Document the limit."));
        QVERIFY(brief.contains("more characters)"));
    }

    // Through the daemon: the leader's team turns never start fresh, however many.
    void theLeaderKeepsItsThreadPastTheThreshold() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QJsonObject created =
            command("team.create", {{"repository", fixture.directory.path()},
                                    {"name", "Reset"},
                                    {"goal", "Ship the reset"},
                                    {"integration_branch", "integration"},
                                    {"plan", plan()}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonValue teamId = created.value("team").toObject().value("id");
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        const QString leader = members.at(0).toObject().value("session_id").toString();
        const QString developer = members.at(1).toObject().value("session_id").toString();
        const QJsonObject changed =
            command("team.update", {{"team_id", teamId}, {"context_reset_turns", 4}});
        QVERIFY2(changed.value("ok").toBool(), qPrintable(agent_test::text(changed)));
        const QJsonObject read = fixture.agents(developer, "agents.team_get");
        QCOMPARE(read.value("team").toObject().value("context_reset_turns").toInt(), 4);
        QVERIFY(!read.value("team").toObject().contains("contexts"));

        const auto prompts = [&] {
            QList<QByteArray> turns;
            for (const auto& line : agent_test::logText(fixture.claudeLog).split('\n'))
                if (line.startsWith(("turn:" + leader).toUtf8()))
                    turns.append(line);
            return turns;
        };
        const auto ready = [&] {
            const auto session = storedSession(*fixture.journal, leader);
            return session && session->state == QStringLiteral("ready");
        };
        const auto wake = [&](const int index) {
            const int turns = fixture.count(leader, "turn.completed");
            const QJsonObject sent = fixture.agents(
                developer, "agents.send",
                {{"to", "leader"}, {"text", QStringLiteral("Update %1").arg(index)}});
            QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
            QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") > turns, 5000);
            QTRY_VERIFY_WITH_TIMEOUT(ready(), 5000);
        };
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(), 5000);
        const QString firstThread = storedSession(*fixture.journal, leader)->threadId;
        QVERIFY(!firstThread.isEmpty());
        // Far past the threshold of four turns, the leader keeps its thread: no reset, no
        // transcript note, no briefing.
        for (int index = 0; index < 8; ++index)
            wake(index);
        QCOMPARE(fixture.count(leader, "session.context_reset"), 0);
        QCOMPARE(storedSession(*fixture.journal, leader)->threadId, firstThread);
        QVERIFY(!QFileInfo::exists(
            QDir(fixture.directory.filePath("handoff/" + leader)).filePath("transcript.md")));
        for (const QByteArray& prompt : prompts())
            QVERIFY(!prompt.contains("[FaifoCode context reset]") &&
                    !prompt.contains("[FaifoCode team briefing]"));
        // The user's turns continue the same thread too.
        QVERIFY(!fixture.start("claude", "hello", leader).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(ready(), 5000);
        wake(100);
        QCOMPARE(fixture.count(leader, "session.context_reset"), 0);
        QCOMPARE(storedSession(*fixture.journal, leader)->threadId, firstThread);
    }

    // T-10, through the daemon: a leader woken after an hour of rest, with the 85,000 tokens
    // the fake provider reports, keeps its thread (ADR 0114 §11 as amended), whatever the
    // idle setting; the rest is still timed from the end of the last turn.
    void aColdCacheNeverResetsAWokenLeader() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QDateTime base(QDate(2026, 1, 1), QTime(9, 0), QTimeZone::UTC);
        qint64 offsetMinutes = 0;
        fixture.host->setClockForTest([&] { return base.addSecs(offsetMinutes * 60); });
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QJsonObject created =
            command("team.create", {{"repository", fixture.directory.path()},
                                    {"name", "Cold"},
                                    {"goal", "Ship it"},
                                    {"integration_branch", "integration"},
                                    {"plan", plan()}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonValue teamId = created.value("team").toObject().value("id");
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        const QString leader = members.at(0).toObject().value("session_id").toString();
        const QString developer = members.at(1).toObject().value("session_id").toString();
        const auto ready = [&] {
            const auto session = storedSession(*fixture.journal, leader);
            return session && session->state == QStringLiteral("ready");
        };
        // The minutes the leader's next turn adds to the clock before it ends (a long turn).
        qint64 turnMinutes = 0;
        QObject::connect(
            fixture.host.get(), &SessionHost::eventReady, [&](const QJsonObject& event) {
                if (event.value("event_type").toString() == QStringLiteral("usage.context") &&
                    event.value("session_id").toString() == leader)
                    offsetMinutes += std::exchange(turnMinutes, 0);
            });
        const auto wake = [&](const QString& text) {
            const int turns = fixture.count(leader, "turn.completed");
            const QJsonObject sent =
                fixture.agents(developer, "agents.send", {{"to", "leader"}, {"text", text}});
            QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
            QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") > turns, 5000);
            QTRY_VERIFY_WITH_TIMEOUT(ready(), 5000);
        };
        const auto resets = [&] { return fixture.count(leader, "session.context_reset"); };
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(), 5000);
        const QString firstThread = storedSession(*fixture.journal, leader)->threadId;
        QVERIFY(!firstThread.isEmpty());

        // Rested 59 minutes: the cache is warm.
        offsetMinutes = 59;
        wake("Early");
        QCOMPARE(resets(), 0);
        // The user's turn after three hours is never reset.
        offsetMinutes += 180;
        QVERIFY(!fixture.start("claude", "hello", leader).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 3, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(), 5000);
        QCOMPARE(resets(), 0);
        // A long turn: it takes two hours, and ends five minutes before the next wake. The
        // rest is five minutes, not the two hours since the message.
        turnMinutes = 120;
        wake("Long");
        offsetMinutes += 5;
        wake("Soon after");
        QCOMPARE(resets(), 0);

        // A zero idle and "never" keep the thread however long it rested.
        QVERIFY(command("team.update", {{"team_id", teamId}, {"context_reset_idle_minutes", 0}})
                    .value("ok")
                    .toBool());
        offsetMinutes += 600;
        wake("Zero");
        QCOMPARE(resets(), 0);
        QVERIFY(command("team.update", {{"team_id", teamId},
                                        {"context_reset_idle_minutes", 60},
                                        {"context_reset", "never"}})
                    .value("ok")
                    .toBool());
        offsetMinutes += 600;
        wake("Never");
        QCOMPARE(resets(), 0);

        // Back on: an hour of rest and a large context still leave the leader's thread alone.
        QVERIFY(
            command("team.update", {{"team_id", teamId}, {"context_reset", "task_and_threshold"}})
                .value("ok")
                .toBool());
        offsetMinutes += 61;
        wake("Late");
        QCOMPARE(resets(), 0);
        QCOMPARE(storedSession(*fixture.journal, leader)->threadId, firstThread);
        QVERIFY(!agent_test::logText(fixture.claudeLog).contains("[FaifoCode team briefing]"));
    }

    // A daemon restart forgets what it saw of every thread. The journal still says when the
    // developer's last turn ended and how large its context was, so a wake long after the
    // restart starts a fresh context instead of rewriting a large cold one, and the fresh
    // thread is not judged by the old thread's numbers after a second restart.
    void aRestartKeepsWhatTheJournalKnowsOfTheThread() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QJsonObject created = command(
            "team.create",
            {{"repository", fixture.directory.path()},
             {"name", "Restart"},
             {"goal", "Ship it"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "claude"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        const QString leader = members.at(0).toObject().value("session_id").toString();
        const QString developer = members.at(1).toObject().value("session_id").toString();
        const auto ready = [&](const QString& id) {
            const auto session = storedSession(*fixture.journal, id);
            return session && session->state == QStringLiteral("ready");
        };
        const auto wake = [&](const QString& text) {
            const int turns = fixture.count(developer, "turn.completed");
            const QJsonObject sent = fixture.agents(
                leader, "agents.send", {{"to", fixture.number(developer)}, {"text", text}});
            QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
            QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "turn.completed") > turns, 8000);
            QTRY_VERIFY_WITH_TIMEOUT(ready(leader) && ready(developer), 8000);
        };
        const auto resets = [&] { return fixture.count(developer, "session.context_reset"); };
        // The journal stamps events with the real time, so the fake clock runs ahead of it.
        const auto restartAfter = [&](const qint64 minutes) {
            fixture.restart();
            fixture.host->setClockForTest(
                [minutes] { return QDateTime::currentDateTimeUtc().addSecs(minutes * 60); });
        };
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(leader) && ready(developer), 8000);
        wake("First");
        QCOMPARE(resets(), 0);
        const QString firstThread = storedSession(*fixture.journal, developer)->threadId;
        QVERIFY(!firstThread.isEmpty());

        // Restarted a moment later: the cache is as warm as the journal says.
        restartAfter(0);
        wake("Soon after the restart");
        QCOMPARE(resets(), 0);
        QCOMPARE(storedSession(*fixture.journal, developer)->threadId, firstThread);

        // Restarted and woken two hours later: 85,000 tokens of cold context start fresh.
        restartAfter(120);
        wake("Long after the restart");
        QCOMPARE(resets(), 1);
        for (const QJsonValue& value : fixture.events(developer)) {
            const QJsonObject event = value.toObject();
            if (event.value("event_type").toString() == QStringLiteral("session.context_reset"))
                QCOMPARE(event.value("payload").toObject().value("reason").toString(),
                         QStringLiteral("cache_cold"));
        }
        const QString secondThread = storedSession(*fixture.journal, developer)->threadId;
        QVERIFY(secondThread != firstThread);

        // The new thread ended its turn a moment ago: nothing before the reset counts.
        restartAfter(0);
        wake("After the reset");
        QCOMPARE(resets(), 1);
        QCOMPARE(storedSession(*fixture.journal, developer)->threadId, secondThread);
    }

    // A transcript that cannot be written keeps the thread: the turn runs on it.
    void aTranscriptFailureKeepsTheThread() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QJsonObject created =
            command("team.create", {{"repository", fixture.directory.path()},
                                    {"name", "Reset"},
                                    {"goal", "Ship the reset"},
                                    {"integration_branch", "integration"},
                                    {"plan", plan()}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonValue teamId = created.value("team").toObject().value("id");
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        const QString leader = members.at(0).toObject().value("session_id").toString();
        const QString developer = members.at(1).toObject().value("session_id").toString();
        QVERIFY(command("team.update", {{"team_id", teamId}, {"context_reset_turns", 4}})
                    .value("ok")
                    .toBool());
        // A file where the transcript's directory would be.
        QVERIFY(QDir().mkpath(fixture.directory.filePath("handoff")));
        QFile blocker(fixture.directory.filePath("handoff/" + leader));
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();
        const auto ready = [&] {
            const auto session = storedSession(*fixture.journal, leader);
            return session && session->state == QStringLiteral("ready");
        };
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(), 5000);
        const QString thread = storedSession(*fixture.journal, leader)->threadId;
        QVERIFY(!thread.isEmpty());
        for (int index = 0; index < 7; ++index) {
            const int turns = fixture.count(leader, "turn.completed");
            QVERIFY(
                fixture
                    .agents(developer, "agents.send",
                            {{"to", "leader"}, {"text", QStringLiteral("Update %1").arg(index)}})
                    .value("ok")
                    .toBool());
            QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") > turns, 5000);
            QTRY_VERIFY_WITH_TIMEOUT(ready(), 5000);
        }
        QCOMPARE(fixture.count(leader, "session.context_reset"), 0);
        QCOMPARE(storedSession(*fixture.journal, leader)->threadId, thread);
    }

    // T-1 review f1: the task a team message names belongs to that message, and the turn that
    // delivers it takes it, even one that does not reset. Here T-2's provider switch delivers
    // T-2's assignment in a handoff, while the developer still works on T-1. Its task, left
    // over, would mark the new thread with T-2, and the next wake about no task would start
    // the developer fresh for a task boundary that never was.
    void aMessageDeliveredInAHandoffLeavesNoTaskForTheNextWake() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QString repository = fixture.directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-q", "-b", "integration"});
        git(repository, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                         "--allow-empty", "-m", "start"});
        const QJsonObject created = command("team.create", {{"repository", repository},
                                                            {"name", "Reset"},
                                                            {"goal", "Ship the reset"},
                                                            {"integration_branch", "integration"},
                                                            {"plan", plan()}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonValue teamId = created.value("team").toObject().value("id");
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        const QString leader = members.at(0).toObject().value("session_id").toString();
        const QString developer = members.at(1).toObject().value("session_id").toString();
        const auto ready = [&](const QString& id) {
            const auto session = storedSession(*fixture.journal, id);
            return session && session->state == QStringLiteral("ready");
        };
        const auto settle = [&] {
            QTRY_VERIFY_WITH_TIMEOUT(ready(leader) && ready(developer), 8000);
        };
        const auto finished = [&](const int before) {
            QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "turn.completed") > before, 8000);
        };
        const auto assign = [&](const QString& title) {
            const QJsonObject task =
                fixture.agents(leader, "agents.team_task_create",
                               {{"title", title}, {"criteria", QJsonArray{"Works"}}});
            QVERIFY2(task.value("ok").toBool(), qPrintable(agent_test::text(task)));
            const QString id = task.value("task").toObject().value("id").toString();
            const QJsonObject assigned =
                fixture.agents(leader, "agents.team_task_assign",
                               {{"task_id", id}, {"owner", "#" + fixture.number(developer)}});
            QVERIFY2(assigned.value("ok").toBool(), qPrintable(agent_test::text(assigned)));
        };
        const auto wake = [&](const QString& text) {
            const int turns = fixture.count(developer, "turn.completed");
            const QJsonObject sent = fixture.agents(
                leader, "agents.send", {{"to", fixture.number(developer)}, {"text", text}});
            QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
            finished(turns);
            settle();
        };
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 8000);
        settle();

        // T-1 is the developer's task: the approved plan sends its assignment, and it starts.
        int turns = fixture.count(developer, "turn.completed");
        assign("First");
        QString decision;
        for (const QJsonValue& value : command("team.get", {{"team_id", teamId}})
                                           .value("team")
                                           .toObject()
                                           .value("decisions")
                                           .toArray())
            if (value.toObject().value("kind").toString() == QStringLiteral("first_plan"))
                decision = value.toObject().value("id").toString();
        QVERIFY(command("team.decision.answer",
                        {{"team_id", teamId}, {"decision_id", decision}, {"choice", "Start"}})
                    .value("ok")
                    .toBool());
        finished(turns);
        settle();
        const QJsonObject started = fixture.agents(developer, "agents.team_task_update",
                                                   {{"task_id", "T-1"}, {"state", "in_progress"}});
        QVERIFY2(started.value("ok").toBool(), qPrintable(agent_test::text(started)));
        settle();
        wake("Keep going");
        QCOMPARE(fixture.count(developer, "session.context_reset"), 0);

        // A second assignment waits while T-1 owns the lane and its checkout.
        const QString firstWorktree = storedSession(*fixture.journal, developer)->worktreePath;
        QVERIFY(firstWorktree != repository);
        assign("Second");
        const QString assignment = queuedAssignment(*fixture.journal, developer, "T-2");
        QVERIFY(!assignment.isEmpty());
        wake("Continue the first task");
        QCOMPARE(queuedAssignment(*fixture.journal, developer, "T-2"), assignment);
        QVERIFY(!fixture.journal->agentMessage(assignment));
        QCOMPARE(storedSession(*fixture.journal, developer)->worktreePath, firstWorktree);

        // Once T-1 is blocked, T-2's assignment is the turn that takes the developer to Claude.
        const QJsonObject switched = command(
            "team.provider.set",
            {{"team_id", teamId}, {"provider", "claude"}, {"members", QJsonArray{developer}}});
        QVERIFY2(switched.value("ok").toBool(), qPrintable(agent_test::text(switched)));
        turns = fixture.count(developer, "turn.completed");
        const auto blocked = fixture.agents(developer, "agents.team_task_update",
                                            {{"task_id", "T-1"},
                                             {"state", "blocked"},
                                             {"question", "Waiting for the first task's input."}});
        QVERIFY2(blocked.value("ok").toBool(), qPrintable(agent_test::text(blocked)));
        finished(turns);
        settle();
        QCOMPARE(fixture.count(developer, "turn.completed"), turns + 1);
        const auto delivered = fixture.journal->agentMessage(assignment);
        QVERIFY(delivered && delivered->state == "delivered");
        QCOMPARE(storedSession(*fixture.journal, developer)->adapter, QStringLiteral("claude"));

        // The wakes after it are about no task: the developer keeps its new context.
        wake("Status?");
        const auto teams = fixture.journal->teamDocuments();
        QCOMPARE(teams.size(), 1);
        const auto context = teamFromJson(teams.front()).contexts.value(developer);
        QVERIFY(!context.thread.isEmpty());
        QCOMPARE(context.thread, storedSession(*fixture.journal, developer)->threadId);
        QCOMPARE(context.task, QString{});
        wake("Status again?");
        QCOMPARE(fixture.count(developer, "session.context_reset"), 0);
    }

    // ADR 0142, through the daemon: a developer that leaves T-1 for T-2 and is then woken for
    // T-1 again resumes T-1's thread, with a session.context_resumed event and the note.
    // Cursor, which takes its working directory only when a thread begins, parks and resumes
    // its threads the same way: each task's thread stays in that task's worktree.
    void aDeveloperResumesItsThreadOnReturn_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<bool>("deliverFacts");
        QTest::addColumn<bool>("changeParkedSource");
        QTest::addColumn<QString>("retainPolicy");
        QTest::newRow("codex") << "codex" << false << false << QString{};
#if defined(Q_OS_UNIX)
        QTest::newRow("codex-approved-facts") << "codex" << true << false << QString{};
        QTest::newRow("codex-changed-parked-source") << "codex" << true << true << QString{};
        QTest::newRow("codex-never-retains-history")
            << "codex" << true << false << QString("never");
        QTest::newRow("codex-threshold-retains-history")
            << "codex" << true << false << QString("threshold");
#endif
        QTest::newRow("cursor") << "cursor" << false << false << QString{};
    }
    void aDeveloperResumesItsThreadOnReturn() {
        QFETCH(QString, provider);
        QFETCH(bool, deliverFacts);
        QFETCH(bool, changeParkedSource);
        QFETCH(QString, retainPolicy);
        // The fake Codex logs each prompt it is given.
        const QByteArray inputLog = qgetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
        qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
        const auto restore = qScopeGuard([inputLog] {
            if (inputLog.isNull())
                qunsetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
            else
                qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", inputLog);
        });
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QString repository = fixture.directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-q", "-b", "integration"});
        if (deliverFacts) {
            QFile facts(repository + "/facts.json");
            QVERIFY(facts.open(QIODevice::WriteOnly));
            QVERIFY(facts.write(R"({"target":"approved_fixture_target"})") > 0);
            facts.close();
            git(repository, {"add", "facts.json"});
        }
        git(repository, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                         "--allow-empty", "-m", "start"});
        QJsonObject teamPlan = plan();
        teamPlan.insert("developers", QJsonObject{{"count", 1}, {"provider", provider}});
        const QJsonObject created = command("team.create", {{"repository", repository},
                                                            {"name", "Resume"},
                                                            {"goal", "Ship the resume"},
                                                            {"integration_branch", "integration"},
                                                            {"plan", teamPlan}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonValue teamId = created.value("team").toObject().value("id");
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        const QString leader = members.at(0).toObject().value("session_id").toString();
        const QString developer = members.at(1).toObject().value("session_id").toString();
        const auto ready = [&](const QString& id) {
            const auto session = storedSession(*fixture.journal, id);
            return session && session->state == QStringLiteral("ready");
        };
        const auto settle = [&] {
            QTRY_VERIFY_WITH_TIMEOUT(ready(leader) && ready(developer), 8000);
        };
        const auto finished = [&](const int before) {
            QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "turn.completed") > before, 8000);
        };
        const auto assign = [&](const QString& title) {
            const QJsonObject task =
                fixture.agents(leader, "agents.team_task_create",
                               {{"title", title}, {"criteria", QJsonArray{"Works"}}});
            QVERIFY2(task.value("ok").toBool(), qPrintable(agent_test::text(task)));
            const QString id = task.value("task").toObject().value("id").toString();
            const QJsonObject assigned =
                fixture.agents(leader, "agents.team_task_assign",
                               {{"task_id", id}, {"owner", "#" + fixture.number(developer)}});
            QVERIFY2(assigned.value("ok").toBool(), qPrintable(agent_test::text(assigned)));
        };
        const auto wake = [&](const QString& text) {
            const int turns = fixture.count(developer, "turn.completed");
            const QJsonObject sent = fixture.agents(
                leader, "agents.send", {{"to", fixture.number(developer)}, {"text", text}});
            QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
            finished(turns);
            settle();
        };
        const auto thread = [&] { return storedSession(*fixture.journal, developer)->threadId; };
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 8000);
        settle();

        // T-1 starts on the developer's first thread.
        int turns = fixture.count(developer, "turn.completed");
        assign("First");
        QString decision;
        for (const QJsonValue& value : command("team.get", {{"team_id", teamId}})
                                           .value("team")
                                           .toObject()
                                           .value("decisions")
                                           .toArray())
            if (value.toObject().value("kind").toString() == QStringLiteral("first_plan"))
                decision = value.toObject().value("id").toString();
        QVERIFY(command("team.decision.answer",
                        {{"team_id", teamId}, {"decision_id", decision}, {"choice", "Start"}})
                    .value("ok")
                    .toBool());
        finished(turns);
        settle();
        const QJsonObject started = fixture.agents(developer, "agents.team_task_update",
                                                   {{"task_id", "T-1"}, {"state", "in_progress"}});
        QVERIFY2(started.value("ok").toBool(), qPrintable(agent_test::text(started)));
        settle();
        wake("Keep going");
        const QString first = thread();
        QVERIFY(!first.isEmpty());

        // T-2's assignment starts a fresh thread and leaves T-1's.
        QVERIFY(command("team.rules.update",
                        {{"team_id", teamId},
                         {"expected_rules_revision", 0},
                         {"shared_rules", "Use the local fixture for all checks."}})
                    .value("ok")
                    .toBool());
        const QString firstWorktree = storedSession(*fixture.journal, developer)->worktreePath;
        QVERIFY(firstWorktree != repository);
        if (deliverFacts) {
            using namespace repository_facts;
            using namespace prefix_memory;
            const LocalOwner owner{"fixture-owner", "fixture-machine", [] { return true; }};
            const auto enrollment =
                fixture.host->localRepositoryScope().enroll(owner, firstWorktree);
            QVERIFY(enrollment);
            const QJsonObject grant{{"account", "local-fixture"},
                                    {"client", "desktop"},
                                    {"endpoint", "fixture-endpoint"},
                                    {"model", "fixture-model"},
                                    {"provider", "codex"},
                                    {"role", "developer"}};
            auto& approvals = fixture.host->repositoryFactApprovals();
            const auto draft = approvals.control(
                owner, *enrollment, "preview",
                {{"selection", QJsonArray{QJsonObject{{"path", "facts.json"},
                                                      {"section", "facts"},
                                                      {"fields", QJsonArray{"target"}}}}},
                 {"destinations", QJsonArray{grant}}});
            QVERIFY2(draft.value("ok").toBool(), qPrintable(agent_test::text(draft)));
            const auto approved = approvals.control(
                owner, *enrollment, "approve",
                {{"preview", draft.value("preview")}, {"generation", draft.value("generation")}});
            QVERIFY(approved.value("ok").toBool());
            const auto enabled = approvals.control(
                owner, *enrollment, "enable",
                {{"generation", approved.value("generation")}, {"roles", QJsonArray{"developer"}}});
            QVERIFY(enabled.value("ok").toBool());
            fixture.host->repositoryPrefixEvidenceSource_ =
                [owner, enrollment, grant, first, developer,
                 firstWorktree](const RepositoryPrefixTarget& target,
                                const QJsonObject&) -> std::optional<RepositoryPrefixEvidence> {
                if (target.conversation != developer || target.thread != first ||
                    target.checkout != firstWorktree)
                    return {};
                const Window window{owner.principal,
                                    owner.machine,
                                    enrollment->repository,
                                    "local-fixture",
                                    "codex",
                                    "fixture-model",
                                    first,
                                    "a"};
                const BudgetReading budget{
                    {Occupancy{window, 32000, 1000}, {}, 0, {}, {0, 0, 0, 300, 0, 0, 0, 50, 50}},
                    {},
                    1,
                    target.turn};
                return RepositoryPrefixEvidence{owner,
                                                window,
                                                grant,
                                                budget,
                                                [](const QByteArray& item) -> Bound { return item.size(); },
                                                true};
            };
        }
        assign("Second");
        const QString assignment = queuedAssignment(*fixture.journal, developer, "T-2");
        QVERIFY(!assignment.isEmpty());
        wake("Continue the first task");
        QCOMPARE(queuedAssignment(*fixture.journal, developer, "T-2"), assignment);
        QVERIFY(!fixture.journal->agentMessage(assignment));
        QCOMPARE(storedSession(*fixture.journal, developer)->worktreePath, firstWorktree);
        QCOMPARE(thread(), first);

        const auto providerLog =
            provider == QStringLiteral("codex") ? fixture.codexLog : fixture.cursorLog;
        const auto logBeforeReset = agent_test::logText(providerLog).size();
        if (!retainPolicy.isEmpty()) {
            const auto updated =
                command("team.update", {{"team_id", teamId}, {"context_reset", retainPolicy}});
            QVERIFY2(updated.value("ok").toBool(), qPrintable(agent_test::text(updated)));
        }
        const int errors = fixture.count(developer, "runtime.error");
        turns = fixture.count(developer, "turn.completed");
        const auto blocked = fixture.agents(developer, "agents.team_task_update",
                                            {{"task_id", "T-1"},
                                             {"state", "blocked"},
                                             {"question", "Waiting for the first task's input."}});
        QVERIFY2(blocked.value("ok").toBool(), qPrintable(agent_test::text(blocked)));
        if (!retainPolicy.isEmpty()) {
            QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "runtime.error") > errors, 8000);
            QCOMPARE(fixture.count(developer, "turn.completed"), turns);
            QCOMPARE(thread(), first);
            QCOMPARE(fixture.count(developer, "session.context_reset"), 0);
            QVERIFY(!agent_test::logText(providerLog).mid(logBeforeReset).contains("input:"));
            QCOMPARE(agent_test::logText(providerLog).count("approved_fixture_target"), 1);
            return;
        }
        finished(turns);
        settle();
        QCOMPARE(fixture.count(developer, "turn.completed"), turns + 1);
        const auto delivered = fixture.journal->agentMessage(assignment);
        QVERIFY(delivered && delivered->state == "delivered");
        QCOMPARE(fixture.count(developer, "session.context_reset"), 1);
        const QString second = thread();
        QVERIFY(!second.isEmpty() && second != first);
        const auto resetTurnLog = agent_test::logText(providerLog).mid(logBeforeReset);
        QVERIFY(resetTurnLog.contains("Use the local fixture for all checks."));

        if (deliverFacts) {
            QVERIFY(!resetTurnLog.contains("approved_fixture_target"));
            QVERIFY(!resetTurnLog.contains("transcript"));
        }

        const auto writeFirstSource = [&](const QByteArray& contents) {
            QFile source(firstWorktree + "/facts.json");
            return source.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                   source.write(contents) == contents.size();
        };
        if (changeParkedSource) {
            QVERIFY(writeFirstSource(R"({"target":"new_uncommitted_target"})"));
            wake("Continue the second task with A parked");
            QCOMPARE(thread(), second);
        }

        // Once its blocker clears, a wake for T-1 resumes the thread it parked.
        const auto resumed = fixture.agents(developer, "agents.team_task_update",
                                            {{"task_id", "T-1"}, {"state", "in_progress"}});
        QVERIFY2(resumed.value("ok").toBool(), qPrintable(agent_test::text(resumed)));
        if (deliverFacts &&
            storedSession(*fixture.journal, developer)->worktreePath != firstWorktree) {
            // A plain agent wake will not select the checkout. The old native thread must
            // stay parked until its execution directory actually points back at A.
            auto current = fixture.host->sessions_.find(developer);
            QVERIFY(current != fixture.host->sessions_.end());
            QVERIFY(!fixture.host->resetTeamContext(*current, "T-1").isEmpty());
            QCOMPARE(thread(), second);
            const auto moved =
                fixture.host->handleCommand(agent_test::request("session.worktree.switch",
                                                                {{"worktree_path", firstWorktree},
                                                                 {"expected_context_revision",
                                                                  current->stored.contextRevision}},
                                                                developer, 1),
                                            "desktop-test");
            QVERIFY2(moved.value("ok").toBool(), qPrintable(agent_test::text(moved)));
        }
        if (changeParkedSource) {
            auto current = fixture.host->sessions_.find(developer);
            QVERIFY(current != fixture.host->sessions_.end());
            QCOMPARE(current->stored.worktreePath, firstWorktree);
            const auto before = agent_test::logText(providerLog);
            QVERIFY(!fixture.host->resetTeamContext(*current, "T-1").isEmpty());
            QCOMPARE(thread(), second);
            QCOMPARE(agent_test::logText(providerLog), before);
            QVERIFY(writeFirstSource(R"({"target":"approved_fixture_target"})"));
        }
        if (changeParkedSource) {
            const auto sql = [&](const QString& statement) {
                const QString connection = QStringLiteral("restricted-resume-fixture");
                bool ok = false;
                {
                    auto database = QSqlDatabase::addDatabase("QSQLITE", connection);
                    database.setDatabaseName(fixture.journal->databasePath());
                    if (database.open()) {
                        QSqlQuery query(database);
                        ok = query.exec(statement);
                    }
                }
                QSqlDatabase::removeDatabase(connection);
                return ok;
            };
            QVERIFY(sql("CREATE TRIGGER deny_context_resume BEFORE INSERT ON events "
                        "WHEN NEW.event_type='session.context_resumed' "
                        "BEGIN SELECT RAISE(ABORT, 'fixture journal failure'); END"));
            auto current = fixture.host->sessions_.find(developer);
            QVERIFY(current != fixture.host->sessions_.end());
            QVERIFY(!fixture.host->resetTeamContext(*current, "T-1").isEmpty());
            QCOMPARE(current->stored.threadId, second);
            QCOMPARE(thread(), second);
            QCOMPARE(fixture.count(developer, "session.context_resumed"), 0);
            QVERIFY(sql("DROP TRIGGER deny_context_resume"));
        }
        wake("Back to the first one");
        QCOMPARE(fixture.count(developer, "session.context_resumed"), 1);
        QCOMPARE(fixture.count(developer, "session.context_reset"), 1);
        QCOMPARE(thread(), first);
        for (const QJsonValue& value : fixture.events(developer)) {
            const QJsonObject event = value.toObject();
            if (event.value("event_type").toString() == QStringLiteral("session.context_resumed")) {
                const QJsonObject payload = event.value("payload").toObject();
                QCOMPARE(payload.value("reason").toString(), QStringLiteral("task_returned"));
                QCOMPARE(payload.value("task_id").toString(), QStringLiteral("T-1"));
            }
        }
        // The resumed turn's prompt begins with the note.
        if (provider == QStringLiteral("codex"))
            QVERIFY(agent_test::logText(fixture.codexLog).contains("[FaifoCode context resumed]"));
        else {
            // The thread came back by name, never as a fresh one in another worktree.
            const QString log = QString::fromUtf8(agent_test::logText(fixture.cursorLog));
            QVERIFY2(log.contains("session/load:" + first), qPrintable(log));
            QCOMPARE(fixture.count(developer, "session.context_reset"), 1);
        }
        // It stays there for the next wake.
        wake("And again");
        QCOMPARE(fixture.count(developer, "session.context_resumed"), 1);
        QCOMPARE(thread(), first);
        if (deliverFacts) {
            const auto log = agent_test::logText(fixture.codexLog);
            QCOMPARE(log.count("approved_fixture_target"), 1);
            QVERIFY(log.contains("[FaifoCode context resumed]"));
        }
    }
};

QTEST_GUILESS_MAIN(TeamContextResetTest)
#include "TeamContextResetTest.moc"
