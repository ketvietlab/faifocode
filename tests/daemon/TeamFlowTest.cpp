// ADR 0114 §7 and open point 2: what starts a turn, the leader's digest, pause and the budget
// of automatic turns. The coordinator runs on a real journal with a fake runtime and a short
// quiet period. No provider is started.
#include "AgentTestFixture.h"
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/TeamRemoteView.h"
#include "teams/TeamVerdictLine.h"

#include <QDir>
#include <QElapsedTimer>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace faifocode::daemon;
using namespace faifocode::daemon::teams;
using namespace team_test;

class TeamFlowTest final : public QObject {
    Q_OBJECT

  private:
    static constexpr int quiet = 60;
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};

    void reopen() {
        teams_.reset();
        journal_.reset();
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(quiet);
        teams_->load();
    }

    void start(const int budget = defaultTurnBudget) {
        Team draft = standardTeam();
        draft.turnBudget = budget;
        team_ = teams_->create(draft, "user").teamId;
        QVERIFY(team_ > 0);
    }

    QString task(const QString& title) {
        QString id;
        (void)teams_->createTask(team_, {.title = title, .lane = "Web", .criteria = {"Works"}},
                                 "lead", &id);
        return id;
    }

    const Team& team() { return *teams_->team(team_); }

    // Waits longer than the quiet period, letting its timer fire.
    static void settle() { QTest::qWait(quiet * 4); }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        // Windows cannot delete a database that is still open.
        teams_.reset();
        journal_.reset();
        QFile::remove(directory_.filePath("journal.sqlite3"));
        host_ = {};
        for (const QString& id : {"lead", "dev1", "dev2"})
            host_.add(id);
        host_.add("rev", "claude");
        reopen();
    }

    void anAssignmentWakesOnlyItsNewOwner() {
        start();
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QCOMPARE(host_.messages.size(), 1);
        QCOMPARE(host_.messages.first().kind, QStringLiteral("assignment"));
        QCOMPARE(host_.messages.first().toSession, QStringLiteral("dev1"));
        QVERIFY(teams_->handoverTask(team_, id, "dev2", "Api knows the cart", "lead").ok());
        QCOMPARE(host_.messages.size(), 2);
        QCOMPARE(host_.messages.last().toSession, QStringLiteral("dev2"));
        QCOMPARE(team().automaticTurns, 2);
    }

    void dependentAssignmentLeavesItsLanesWorktreeAloneUntilReady() {
        teams_->setDeferSending(true);
        start();
        const auto first = task("Prerequisite");
        QString followUp;
        QVERIFY(teams_
                    ->createTask(team_,
                                 {.title = "Follow-up",
                                  .lane = "Web",
                                  .dependsOn = {first},
                                  .criteria = {"Works"}},
                                 "lead", &followUp)
                    .ok());
        const auto other = task("Independent work");
        const auto deliveries = [&](const QString& taskId) {
            int count = 0;
            for (const auto& message : host_.of("assignment"))
                count += message.taskId == taskId;
            return count;
        };
        QVERIFY(teams_->assignTask(team_, followUp, "dev1", "lead").ok());
        settle();
        QVERIFY(!host_.pointed.contains("dev1"));
        QCOMPARE(deliveries(followUp), 0);
        QVERIFY(teams_->assignTask(team_, first, "dev1", "lead").ok());
        QVERIFY(teams_->assignTask(team_, other, "dev2", "lead").ok());
        QTRY_COMPARE(deliveries(first), 1);
        QTRY_COMPARE(deliveries(other), 1);
        QVERIFY(teams_->moveTask(team_, first, state::inProgress, "dev1").ok());
        settle();
        QCOMPARE(host_.pointed.value("dev1"), team().task(first)->worktree);
        QCOMPARE(deliveries(followUp), 0);
        QVERIFY(teams_->moveTask(team_, first, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
        settle();
        host_.setIdle("dev1", false);
        host_.merged.insert(first);
        teams_->checkMerged(team_);
        QCOMPARE(team().task(first)->state, state::done);
        reopen();
        teams_->setDeferSending(true);
        settle();
        QVERIFY(host_.pointed.value("dev1") != team().task(followUp)->worktree);
        QCOMPARE(deliveries(followUp), 0);
        host_.setIdle("dev1", true);
        teams_->memberTurnEnded("dev1");
        QTRY_COMPARE(deliveries(followUp), 1);
        QCOMPARE(host_.pointed.value("dev1"), team().task(followUp)->worktree);
        reopen();
        settle();
        QCOMPARE(deliveries(followUp), 1);
    }

    // What starts with an assignment may take a while to answer. The assignment and what comes
    // after it for the same member wait; another member's messages go on.
    void anAssignmentWaitsForWhatStartsWithIt() {
        teams_->setDeferSending(true);
        start();
        QHash<QString, std::function<void(const QString&)>> asked;
        host_.onPrepare = [&](const TeamMessage& message, auto done) {
            QVERIFY(!asked.contains(message.taskId)); // once for each assignment
            asked.insert(message.taskId, done);
        };
        const QString cart = task("Cart");
        const QString tax = task("Tax");
        const QString pay = task("Pay");
        QVERIFY(teams_->assignTask(team_, cart, "dev1", "lead").ok());
        QTRY_VERIFY_WITH_TIMEOUT(asked.contains(cart), 2000);
        QVERIFY(teams_->assignTask(team_, tax, "dev1", "lead").ok());
        QVERIFY(teams_->assignTask(team_, pay, "dev2", "lead").ok());
        QTRY_VERIFY_WITH_TIMEOUT(asked.contains(pay), 2000);
        asked.value(pay)(" It is ready.");
        const auto to = [&](const QString& session) {
            QStringList found;
            for (const auto& message : host_.messages)
                if (message.toSession == session)
                    found.append(message.kind + ':' + message.body.right(13));
            return found;
        };
        QTRY_COMPARE_WITH_TIMEOUT(to("dev2"), QStringList{"assignment: It is ready."}, 5000);
        settle();
        QVERIFY(to("dev1").isEmpty() && !asked.contains(tax));
        QCOMPARE(team().outbox.size(), 2);
        asked.value(cart)({});
        QTRY_VERIFY_WITH_TIMEOUT(asked.contains(tax), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(to("dev1").size(), 1, 5000);
        asked.value(tax)(" It is ready.");
        QTRY_COMPARE_WITH_TIMEOUT(to("dev1").size(), 2, 5000);
        QCOMPARE(to("dev1").last(), QStringLiteral("assignment: It is ready."));
        QTRY_VERIFY_WITH_TIMEOUT(team().outbox.isEmpty(), 5000);
        host_.onPrepare = {};
    }

    // A member that left while its assignment waited is sent nothing.
    void anAssignmentTakenBackWhileItWaitsIsNotSent() {
        teams_->setDeferSending(true);
        start();
        std::function<void(const QString&)> done;
        host_.onPrepare = [&](const TeamMessage& message, auto answer) {
            if (message.toSession == "dev1")
                done = answer;
            else
                answer({});
        };
        const QString cart = task("Cart");
        QVERIFY(teams_->assignTask(team_, cart, "dev1", "lead").ok());
        QTRY_VERIFY_WITH_TIMEOUT(!!done, 2000);
        QVERIFY(teams_->removeMember(team_, "dev1", "user").ok());
        done("Late.");
        QTRY_VERIFY_WITH_TIMEOUT(team().outbox.isEmpty(), 5000);
        for (const auto& message : host_.messages)
            QVERIFY(message.toSession != "dev1");
        host_.onPrepare = {};
    }

    void routingDigestNamesTheLeaderAuditWithoutInventingAVerdict() {
        start();
        const QString id = task("A real task remains todo");
        const QString question = task("An unrelated developer question");
        QVERIFY(teams_->assignTask(team_, question, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, question, state::inProgress, "dev1").ok());
        host_.messages.clear();
        QVERIFY(teams_
                    ->decideRoute(team_, {},
                                  {{"expected_team_revision", team().revision},
                                   {"kind", "synthesis"},
                                   {"reason", "summarize_options"}},
                                  "lead")
                    .ok());
        settle();
        // An informational route must not manufacture an actionable digest.
        QVERIFY(host_.of("digest").isEmpty());
        QVERIFY(teams_->moveTask(team_, question, state::blocked, "dev1", "Need a decision?").ok());
        QTRY_VERIFY_WITH_TIMEOUT(!host_.of("digest").isEmpty(), 2000);
        const auto digest = host_.of("digest").last().body;
        QVERIFY(digest.contains("Leader route leader_direct"));
        QVERIFY(digest.contains("actor lead"));
        QVERIFY(digest.contains("evidence none"));
        QVERIFY(digest.contains("historical audit, not reviewer verdict/approval"));
        QVERIFY(!digest.contains("Verdict: no findings"));
        QCOMPARE(team().task(id)->state, state::todo);
        QCOMPARE(team().task(id)->round, 0);
    }

    void aNoteOrAMetMarkAloneStartsNoTurn() {
        start();
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        host_.messages.clear();
        QVERIFY(teams_->updateTask(team_, id, {{"note", "Halfway"}}, "dev1").ok());
        QVERIFY(teams_
                    ->updateTask(team_, id,
                                 {{"met", QJsonArray{QJsonObject{{"index", 0}, {"met", true}}}}},
                                 "dev1")
                    .ok());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        settle();
        teams_->memberTurnEnded("lead");
        teams_->memberTurnEnded("dev1");
        QVERIFY(host_.messages.isEmpty());
    }

    void tenUpdatesDuringALeaderTurnBecomeOneDigestAfterIt() {
        start();
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        host_.messages.clear();
        host_.setIdle("lead", false);
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        for (int index = 0; index < 5; ++index) {
            QVERIFY(teams_
                        ->moveTask(team_, id, state::blocked, "dev1",
                                   QStringLiteral("Question %1?").arg(index))
                        .ok());
            QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        }
        QVERIFY(teams_->updateTask(team_, id, {{"note", "A note rides along"}}, "dev1").ok());
        settle();
        QVERIFY2(host_.messages.isEmpty(), "No turn starts while the leader's turn runs.");
        host_.setIdle("lead", true);
        teams_->memberTurnEnded("lead");
        QCOMPARE(host_.messages.size(), 1);
        const TeamMessage digest = host_.messages.first();
        QCOMPARE(digest.kind, QStringLiteral("digest"));
        QCOMPARE(digest.toSession, QStringLiteral("lead"));
        QVERIFY(digest.fromSession.isEmpty());
        QVERIFY(digest.body.contains("T-1 \"Cart\""));
        QCOMPARE(digest.body.count("[needs you]"), 5 + 1); // five questions, plus the footer
        QVERIFY(digest.body.contains("A note rides along"));
        // Nothing waits any more: neither the next turn end nor the timer sends another.
        teams_->memberTurnEnded("lead");
        settle();
        QCOMPARE(host_.messages.size(), 1);
    }

    // A leader's turn that starts for another reason takes the digest that is due with it:
    // posted at once, not after the quiet period, and not again when that turn ends.
    // A digest that could not be stored reads nothing: the question is still due afterwards.
    void aDigestThatCouldNotBeStoredIsStillDue() {
        start();
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        settle();
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "EUR or USD?").ok());
        host_.messages.clear();
        host_.postError = QStringLiteral("The journal is read-only.");
        QVERIFY(teams_->postDigestForTurn("lead").isEmpty());
        QVERIFY(host_.messages.isEmpty());
        host_.postError.clear();
        const QString posted = teams_->postDigestForTurn("lead");
        QVERIFY(!posted.isEmpty());
        QCOMPARE(host_.messages.size(), 1);
        QVERIFY(host_.messages.first().body.contains("EUR or USD?"));
        QVERIFY(teams_->postDigestForTurn("lead").isEmpty());
    }

    void aLeaderTurnAboutToStartTakesTheDueDigest() {
        start();
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        settle();
        host_.messages.clear();
        // Nothing needs the leader yet, and only a leader's turn takes a digest.
        QVERIFY(teams_->postDigestForTurn("lead").isEmpty());
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "EUR or USD?").ok());
        QVERIFY(teams_->postDigestForTurn("dev1").isEmpty());
        QVERIFY(host_.messages.isEmpty());
        const QString posted = teams_->postDigestForTurn("lead");
        QVERIFY(!posted.isEmpty());
        QCOMPARE(host_.messages.size(), 1);
        QCOMPARE(host_.messages.first().kind, QStringLiteral("digest"));
        QCOMPARE(host_.messages.first().id, posted);
        QCOMPARE(host_.messages.first().toSession, QStringLiteral("lead"));
        QVERIFY(host_.messages.first().body.contains("EUR or USD?"));
        // The updates are read: neither the timer, the turn's end nor another turn repeats them.
        QVERIFY(teams_->postDigestForTurn("lead").isEmpty());
        teams_->memberTurnEnded("lead");
        settle();
        QCOMPARE(host_.messages.size(), 1);
        // A paused team adds nothing to a turn.
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Still EUR?").ok());
        QVERIFY(teams_->update(team_, {{"paused", true}}, "user").ok());
        QVERIFY(teams_->postDigestForTurn("lead").isEmpty());
    }

    // T-75: a task of dev1 with a pull request, in review, and the leader's inbox empty.
    QString reviewed(const QString& title) {
        const QString id = task(title);
        if (!teams_->assignTask(team_, id, "dev1", "lead").ok() ||
            !teams_
                 ->updateTask(team_, id, {{"pull_request", "https://example.test/pull/12"}}, "lead")
                 .ok() ||
            !teams_->moveTask(team_, id, state::inProgress, "dev1").ok() ||
            !teams_->moveTask(team_, id, state::inReview, "dev1").ok())
            return {};
        settle();
        host_.messages.clear();
        return id;
    }
    QString verdictUpdate(const QString& id, const bool actionable = true) {
        for (const auto& update : journal_->teamUpdates(team_, false, 100))
            if ((update.kind == "verdict" || update.kind == "round_limit") && update.taskId == id)
                return update.actionable == actionable ? update.text
                                                       : QStringLiteral("other actionability");
        return {};
    }

    // T-75: a findings verdict below the limit sends the task back to its developer, who
    // starts a turn for it. The leader's line, with the round, the reviewer and the findings
    // by severity, starts no turn: it rides along with the next digest that has a reason.
    void aFindingsVerdictBelowTheLimitWaitsForTheNextDigest() {
        start();
        const QString id = reviewed("Cart");
        QVERIFY(!id.isEmpty());
        QVERIFY(host_.of("digest").isEmpty());
        QVERIFY(teams_->update(team_, {{"developer_fixes_minor", false}}, "user").ok());
        finishReview(*teams_, "rev",
                     graded("## Findings\n- **L1 — Low — `web/cart.ts:4`:** no total.\n"
                            "- **L2 — Low — `web/cart.ts:9`:** rounding.\n"
                            "- **N1 — Nit — `web/cart.ts:2`:** a name.\nL1 again: see above.\n"
                            "Verdict: findings",
                            "p2"),
                     false);
        QCOMPARE(team().task(id)->state, state::inProgress);
        const QString line = verdictUpdate(id, false);
        QCOMPARE(line,
                 QStringLiteral("Verdict on %1 (PR https://example.test/pull/12), round 1 of 2 by "
                                "Reviewer: findings (0 High, 0 Medium, 2 Low, 1 Nit). Back to its "
                                "developer; decide on any finding outside the task's scope.")
                     .arg(id));
        // The developer gets the findings; nothing goes from member to member besides.
        QCOMPARE(host_.of("review").size(), 1);
        QCOMPARE(host_.of("review").first().toSession, QStringLiteral("dev1"));
        settle();
        teams_->memberTurnEnded("lead");
        QVERIFY2(host_.of("digest").isEmpty(), "Findings the developer is fixing start no turn.");
        // The developer's question is a reason: the verdict is listed with it, unmarked.
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Which currency?").ok());
        QTRY_COMPARE_WITH_TIMEOUT(host_.of("digest").size(), 1, 2000);
        const TeamMessage digest = host_.of("digest").first();
        QCOMPARE(digest.toSession, QStringLiteral("lead"));
        QVERIFY2(digest.body.contains(line), qPrintable(digest.body));
        QVERIFY(!digest.body.contains(QStringLiteral("[needs you] ") + line));
        QVERIFY(digest.body.contains("Which currency?"));
    }

    void aPassVerdictMakesTheLeadersDigestDue() {
        start();
        const QString id = reviewed("Cart");
        finishReview(*teams_, "rev", "Nothing to fix.\nVerdict: no findings", true);
        QCOMPARE(team().task(id)->state, state::ready);
        const QString line = verdictUpdate(id);
        QCOMPARE(line, QStringLiteral("Verdict on %1 (PR https://example.test/pull/12), round 1 "
                                      "of 2 by Reviewer: no findings. Ready to merge.")
                           .arg(id));
        QTRY_COMPARE_WITH_TIMEOUT(host_.of("digest").size(), 1, 2000);
        QVERIFY(host_.of("digest").first().body.contains(line));
    }

    void aBlockFlushesTheLeadersPendingBackgroundDigest() {
        start();
        const QString review = reviewed("Cart");
        const QString question = task("Delivery");
        QVERIFY(teams_->assignTask(team_, question, "dev2", "lead").ok());
        QVERIFY(teams_->moveTask(team_, question, state::inProgress, "dev2").ok());
        teams_->setQuietPeriod(TeamCoordinator::defaultQuietPeriodMs);
        host_.messages.clear();

        finishReview(*teams_, "rev", "Nothing to fix.\nVerdict: no findings", true);
        QTest::qWait(100);
        QVERIFY(host_.of("digest").isEmpty());
        QVERIFY(teams_->moveTask(team_, question, state::blocked, "dev2", "Choose a carrier").ok());
        QTRY_COMPARE_WITH_TIMEOUT(host_.of("digest").size(), 1, 1200);
        const QString digest = host_.of("digest").first().body;
        QVERIFY(digest.contains("Choose a carrier"));
        QVERIFY(digest.contains(verdictUpdate(review)));
    }

    void aRoundLimitVerdictMakesTheLeadersDigestDue() {
        start();
        QVERIFY(teams_->update(team_, {{"max_rounds", 1}}, "user").ok());
        const QString id = reviewed("Cart");
        host_.messages.clear();
        finishReview(*teams_, "rev", graded("web/cart.ts:4 high: no total.\nVerdict: findings"),
                     false);
        QCOMPARE(team().task(id)->state, state::blocked);
        const QString line = verdictUpdate(id);
        QVERIFY2(line.endsWith("round 1 of 1 by Reviewer: findings (1 High, 0 Medium, 0 Low, "
                               "0 Nit). The round limit is reached: you decide."),
                 qPrintable(line));
        QTRY_COMPARE_WITH_TIMEOUT(host_.of("digest").size(), 1, 2000);
        QVERIFY(host_.of("digest").first().body.contains(line));
        QVERIFY(host_.of("review").isEmpty());
        // One line says the limit is reached: the verdict is the round_limit warning.
        int limits = 0;
        for (const auto& update : journal_->teamUpdates(team_, false, 100))
            limits += update.kind == "round_limit" || update.kind == "verdict" ? 1 : 0;
        QCOMPARE(limits, 1);
    }

    // The team page's Updates and the phone's team payload carry the same verdict line.
    void theVerdictLineIsInTheTeamPageAndThePhonePayload() {
        start();
        const QString id = reviewed("Cart");
        finishReview(*teams_, "rev", "- **L1, Low.** `web/cart.ts:4`: no total.\nVerdict: findings",
                     false);
        const QString line = verdictUpdate(id, false);
        QVERIFY(line.contains("(0 High, 0 Medium, 1 Low, 0 Nit)"));
        const QJsonArray page = teams_->updatesJson(team_);
        const auto has = [&line](const QJsonArray& updates, bool* warning = nullptr) {
            for (const QJsonValue& value : updates) {
                const QJsonObject update = value.toObject();
                if (update.value("text").toString() != line)
                    continue;
                if (warning)
                    *warning = update.value("warning").toBool();
                // Below the limit the line is listed, not marked for the leader.
                return !update.value("actionable").toBool();
            }
            return false;
        };
        QVERIFY(has(page));
        bool warning = true;
        QVERIFY(has(remote::updates(page, teams_->teamJson(team())), &warning));
        QVERIFY(!warning);
    }

    // A busy leader reads the verdict when its turn ends, not before.
    void aBusyLeaderReadsTheVerdictWhenItsTurnEnds() {
        start();
        const QString id = reviewed("Cart");
        host_.setIdle("lead", false);
        finishReview(*teams_, "rev", "Nothing to fix.\nVerdict: no findings", true);
        settle();
        QVERIFY(host_.of("digest").isEmpty());
        host_.setIdle("lead", true);
        teams_->memberTurnEnded("lead");
        QTRY_COMPARE_WITH_TIMEOUT(host_.of("digest").size(), 1, 2000);
        QVERIFY(host_.of("digest").first().body.contains(QStringLiteral("Verdict on %1").arg(id)));
        QVERIFY(host_.of("digest").first().body.contains("Ready to merge"));
    }

    void severitiesAreCountedOncePerFinding() {
        using verdict_line::count;
        using verdict_line::counts;
        QCOMPARE(counts(count("**M1 — Medium — a.cpp:1:** x\n**M1** again\n- L3 - low: y\n"
                              "F2: Critical z\nVerdict: findings")),
                 QStringLiteral("1 High, 1 Medium, 1 Low, 0 Nit"));
        QCOMPARE(counts(count("a.cpp:4 medium: x\nb.cpp:2 nit: y\nVerdict: findings")),
                 QStringLiteral("0 High, 1 Medium, 0 Low, 1 Nit"));
        QCOMPARE(counts(count("Some issues.\nVerdict: findings")),
                 QStringLiteral("severity not stated"));
    }

    // The formats the team's reviewers write, as they reached the board.
    void severitiesAreCountedInTheReviewersFormats() {
        using verdict_line::count;
        using verdict_line::counts;
        // "- **H1, High.** …", with the ids mentioned again in the prose and a summary.
        QCOMPARE(counts(count("**Findings**\n- **H1, High.** `a.cpp:33`: both patterns miss.\n"
                              "  - Counts — High: 0, Medium: 1, Low: 2 reads as one High.\n"
                              "- **M1, Medium.** `a.cpp:38`: fixed findings count.\n"
                              "- **L1, Low.** `b.cpp:134`: no test.\n"
                              "- **N1, Nit.** `c.cpp:440`: three lines.\n"
                              "- **N2, Nit.** `sources.cmake:135`: order.\n"
                              "- **N3, Nit.** `a.h:22`: not the format. Fix with H1.\n"
                              "In short: 1 High, 1 Medium, 1 Low and 3 Nit.\nVerdict: findings")),
                 QStringLiteral("1 High, 1 Medium, 1 Low, 3 Nit"));
        // "- **L1 (Low), file:**".
        QCOMPARE(counts(count("- **L1 (Low), `a.cpp:12`:** stale summary.\n"
                              "- **N1 (Nit), `b.qml:3`:** spacing.\nVerdict: findings")),
                 QStringLiteral("0 High, 0 Medium, 1 Low, 1 Nit"));
        // "- **Low**, `file`:", without ids.
        QCOMPARE(counts(count("- **Low**, `a.cpp:4`: no total.\n- **Medium**, `b.cpp:9`: race.\n"
                              "- Low-level calls are fine.\nVerdict: findings")),
                 QStringLiteral("0 High, 1 Medium, 1 Low, 0 Nit"));
    }

    // Round 2 lists round 1's findings again with what became of them; only open ones count.
    void settledFindingsAreNotCounted() {
        using verdict_line::count;
        using verdict_line::counts;
        QCOMPARE(counts(count("- L1 — Low — fixed in abc123.\n- **N1 (Nit)** ✅ fixed\n"
                              "✅ **N2, Nit.** sorted.\n- N3 — Nit — still open: the doc.\n"
                              "Verdict: findings")),
                 QStringLiteral("0 High, 0 Medium, 0 Low, 1 Nit"));
        QCOMPARE(counts(count("- **L1, Low.** đã sửa.\nVerdict: findings")),
                 QStringLiteral("0 High, 0 Medium, 0 Low, 0 Nit"));
        QCOMPARE(counts(count("Counts — High: 0, Medium: 1, Low: 2\nVerdict: findings")),
                 QStringLiteral("severity not stated"));
        // T-62 r2 as it reached the board: the mark comes after the finding's text.
        const QString settledLine =
            "- **L1 (Low), xoá sạch thì trang mất tóm tắt:** ✅ **đã sửa.**\n";
        QCOMPARE(counts(count(settledLine + settledLine + settledLine + "Verdict: findings")),
                 QStringLiteral("0 High, 0 Medium, 0 Low, 0 Nit"));
        QCOMPARE(counts(count("- **L1 (Low), xoá sạch thì trang mất tóm tắt:** ✅ **đã sửa.**\n"
                              "- **L2 (Low), danh sách vẫn giữ dòng cũ:** ❌ chưa sửa.\n"
                              "Verdict: findings")),
                 QStringLiteral("0 High, 0 Medium, 1 Low, 0 Nit"));
        // "fixed" in a finding's own words is not its mark.
        QCOMPARE(counts(count("- **N1 (Nit), the docs say fixed-width:** still open.\n"
                              "- **N2 (Nit), a.cpp:3:** fixed values are hard-coded.\n"
                              "Verdict: findings")),
                 QStringLiteral("0 High, 0 Medium, 0 Low, 2 Nit"));
    }

    // A summary of counts, or a severity with nothing under it, is no finding.
    void summariesAndEmptySeveritiesAreNoFindings() {
        using verdict_line::count;
        for (const char* reply : {"High: 0, Medium: 1, Low: 2\nVerdict: findings",
                                  "- High: 0\n- Medium: 1\n- Low: 2\nVerdict: findings",
                                  "- **High**: không có.\n- **Medium**: none\nVerdict: findings"})
            QVERIFY2(!count(QString::fromUtf8(reply)).any(), reply);
        // Words after the severity are a finding, in either language.
        QVERIFY(count("- **Low**: không có test cho trang.\nVerdict: findings").low == 1);
    }

    void anIdleLeaderReadsABurstAsOneDigestAfterTheQuietPeriod() {
        start();
        const QString first = task("Cart");
        const QString second = task("Api");
        QVERIFY(teams_->assignTask(team_, first, "dev1", "lead").ok());
        QVERIFY(teams_->assignTask(team_, second, "dev2", "lead").ok());
        host_.messages.clear();
        QVERIFY(teams_->moveTask(team_, first, state::blocked, "dev1", "Which currency?").ok());
        QVERIFY(teams_->moveTask(team_, second, state::blocked, "dev2", "Which route?").ok());
        QVERIFY(host_.messages.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(host_.of("digest").size(), 1, 2000);
        const QString body = host_.of("digest").first().body;
        QVERIFY(body.indexOf("T-1") < body.indexOf("T-2"));
        QVERIFY(body.contains("Which currency?") && body.contains("Which route?"));
        settle();
        QCOMPARE(host_.of("digest").size(), 1);
    }

    void pauseHoldsEveryTurnAndResumeReleasesThemInOrder() {
        start();
        const QString first = task("Cart");
        const QString second = task("Api");
        QVERIFY(teams_->update(team_, {{"paused", true}}, "user").ok());
        QVERIFY(teams_->assignTask(team_, first, "dev1", "lead").ok());
        QVERIFY(teams_->assignTask(team_, second, "dev2", "lead").ok());
        QVERIFY(teams_->moveTask(team_, first, state::blocked, "dev1", "Which currency?").ok());
        settle();
        QVERIFY(host_.messages.isEmpty());
        QCOMPARE(team().held.size(), 2);
        // Held messages survive a restart.
        reopen();
        QCOMPARE(team().held.size(), 2);
        QVERIFY(teams_->update(team_, {{"paused", false}}, "user").ok());
        QCOMPARE(host_.messages.size(), 2);
        QCOMPARE(host_.messages.at(0).toSession, QStringLiteral("dev1"));
        QCOMPARE(host_.messages.at(1).toSession, QStringLiteral("dev2"));
        QVERIFY(team().held.isEmpty());
        // The question asked while paused reaches the leader after the quiet period.
        QTRY_COMPARE_WITH_TIMEOUT(host_.of("digest").size(), 1, 2000);
    }

    void aHeldMessageToAMemberThatLeftIsDropped() {
        start();
        Member third{.sessionId = "dev3", .role = role::developer, .name = "Dev 3", .lane = "Ui"};
        host_.add("dev3");
        QVERIFY(teams_->addMember(team_, third, "user").ok());
        const QString id = task("Cart");
        QVERIFY(teams_->update(team_, {{"paused", true}}, "user").ok());
        QVERIFY(teams_->assignTask(team_, id, "dev3", "lead").ok());
        QVERIFY(teams_->removeMember(team_, "dev3", "user").ok());
        QVERIFY(teams_->update(team_, {{"paused", false}}, "user").ok());
        QVERIFY(host_.of("assignment").isEmpty());
    }

    void aUsedUpBudgetPausesOnceAndContinuesAfterTheUser() {
        start(2);
        QStringList ids;
        for (int index = 0; index < 4; ++index)
            ids << task(QStringLiteral("Task %1").arg(index));
        QVERIFY(teams_->assignTask(team_, ids.at(0), "dev1", "lead").ok());
        QVERIFY(teams_->assignTask(team_, ids.at(1), "dev2", "lead").ok());
        QCOMPARE(host_.messages.size(), 2);
        QVERIFY(teams_->assignTask(team_, ids.at(2), "dev1", "lead").ok());
        QVERIFY(teams_->assignTask(team_, ids.at(3), "dev2", "lead").ok());
        QCOMPARE(host_.messages.size(), 2);
        QVERIFY(team().paused);
        QCOMPARE(team().pausedReason, QStringLiteral("budget"));
        QCOMPARE(team().held.size(), 2);
        int budget = 0;
        for (const Decision& decision : team().decisions)
            budget += decision.kind == "budget" && decision.state == "open" ? 1 : 0;
        QCOMPARE(budget, 1);
        QCOMPARE(team().decisions.first().choices.first(),
                 QStringLiteral("Continue (2 more turns)"));
        // The user continues: the count starts again and the held turns run in order.
        QVERIFY(teams_->update(team_, {{"paused", false}}, "user").ok());
        QCOMPARE(host_.messages.size(), 4);
        QCOMPARE(host_.messages.at(2).taskId, ids.at(2));
        QCOMPARE(host_.messages.at(3).taskId, ids.at(3));
        QCOMPARE(team().automaticTurns, 2);
        QCOMPARE(team().decisions.first().state, QStringLiteral("withdrawn"));
        QVERIFY(!team().paused);
    }
    // ADR 2026-12-09, 2026-12-30: a question is never held; it wakes the idle leader itself.
    void aBlockedQuestionWakesTheLeaderAtOnceEndToEnd() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open(true, true));
        const QString repository = fixture.directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        for (const QStringList& arguments :
             {QStringList{"init", "-q", "-b", "integration"},
              QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                          "--allow-empty", "-m", "start"}}) {
            QProcess process;
            process.setWorkingDirectory(repository);
            process.start("git", arguments);
            QVERIFY(process.waitForFinished(15000) && process.exitCode() == 0);
        }
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QJsonObject created = command(
            "team.create",
            {{"repository", repository},
             {"name", "Shop"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        const QString teamId = created.value("team").toObject().value("id").toString();
        const QString leader = members.at(0).toObject().value("session_id").toString();
        const QString developer = members.at(1).toObject().value("session_id").toString();
        QVERIFY(command("team.task.create", {{"team_id", teamId}, {"title", "Cart"}})
                    .value("ok")
                    .toBool());
        QVERIFY(command("team.task.assign",
                        {{"team_id", teamId}, {"task_id", "T-1"}, {"owner", developer}})
                    .value("ok")
                    .toBool());
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "turn.completed") >= 1, 8000);
        QVERIFY(fixture
                    .agents(developer, "agents.team_task_update",
                            {{"task_id", "T-1"}, {"state", "in_progress"}})
                    .value("ok")
                    .toBool());
        const auto delivered = [&](const bool digest) {
            QList<qint64> turns;
            for (const auto& message : fixture.journal->agentMessagesOf(leader, 1, 20))
                // A request the leader has answered since was delivered too.
                if (message.toSession == leader && message.deliveredTurn > 0 &&
                    (message.kind == QStringLiteral("digest")) == digest)
                    turns.append(message.deliveredTurn);
            return turns;
        };
        const int before = fixture.count(leader, "turn.completed");
        const qsizetype digests = delivered(true).size();
        // An actionable question reaches the idle leader at once, in a digest of its own turn.
        QElapsedTimer clock;
        clock.start();
        QVERIFY(fixture
                    .agents(developer, "agents.team_task_update",
                            {{"task_id", "T-1"}, {"state", "blocked"}, {"question", "EUR?"}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(delivered(true).size(), digests + 1, 10000);
        QVERIFY2(clock.elapsed() < 5000, qPrintable(QString::number(clock.elapsed())));
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") > before, 10000);
        // A later request is delivered by itself; the question is not sent again.
        QVERIFY(fixture
                    .agents(developer, "agents.send",
                            {{"to", "leader"}, {"text", "Hello?"}, {"expect_reply", true}})
                    .value("ok")
                    .toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!delivered(false).isEmpty(), 10000);
        QTest::qWait(500);
        QCOMPARE(delivered(true).size(), digests + 1);
    }
};

QTEST_GUILESS_MAIN(TeamFlowTest)
#include "TeamFlowTest.moc"
