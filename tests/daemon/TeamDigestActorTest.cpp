// ADR 0114 §7 (T-9): what the leader's own session did is context in its digest, never a reason
// to start one of its turns and never marked [needs you]. The user's, the daemon's, a
// developer's and a reviewer's updates stay actionable. The coordinator runs on a real journal
// with a fake runtime; no provider is started.
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"

#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

class DigestCoordinator final : public TeamCoordinator {
  public:
    using TeamCoordinator::mutableTeam;
    using TeamCoordinator::TeamCoordinator;
};

} // namespace

class TeamDigestActorTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<DigestCoordinator> teams_;
    qint64 team_{0};

    const Team& team() { return *teams_->team(team_); }

    QString newTask(const QString& title, const QString& owner, const QString& actor = "lead") {
        QString id;
        if (!teams_
                 ->createTask(team_, {.title = title, .lane = "Web", .criteria = {"Works"}}, actor,
                              &id)
                 .ok() ||
            (!owner.isEmpty() && !teams_->assignTask(team_, id, owner, actor).ok()))
            return {};
        return id;
    }
    // The leader's end of turn is what sends a digest of a leader that is idle.
    void leaderTurnEnds() {
        teams_->memberTurnEnded("lead");
        QTest::qWait(30);
    }
    // Everything the leader did so far is digested, so a test starts from a quiet team.
    void settle() {
        leaderTurnEnds();
        host_.messages.clear();
    }
    [[nodiscard]] int actionableBy(const QString& actor) {
        int count = 0;
        for (const auto& value : teams_->updatesJson(team_)) {
            const QJsonObject update = value.toObject();
            count += update.value("actor").toString() == actor &&
                             update.value("actionable").toBool() &&
                             update.value("kind").toString() != "wait"
                         ? 1
                         : 0;
        }
        return count;
    }
    // A digest that was sent to `session`, whole.
    [[nodiscard]] QString digestTo(const QString& session) const {
        for (const TeamMessage& message : host_.messages)
            if (message.kind == "digest" && message.toSession == session)
                return message.body;
        return {};
    }
    [[nodiscard]] static QStringList linesWith(const QString& body, const QString& needle) {
        QStringList result;
        for (const QString& line : body.split('\n'))
            if (line.contains(needle))
                result.append(line);
        return result;
    }

    // What the leader does by itself: change criteria, create and assign a task, and block
    // dev1's other task, which is an actionable "→ blocked" update of ADR 0114 §7. The leader
    // no longer closes a task by hand: completion needs an accepted head (ADR 0134).
    // The next digest without a real reason must still be silent.
    // dev1 keeps its task and dev2 gets one, so nobody is idle and the goal stays open.
    void leaderWorks(const QString& id) {
        const QString search = newTask("Search", "dev1");
        QVERIFY(!search.isEmpty());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        settle();
        QVERIFY(teams_->setCriteria(team_, id, {"Works", "Is fast"}, "lead").ok());
        QVERIFY(
            teams_->moveTask(team_, search, state::blocked, "lead", "Waits for the API contract.")
                .ok());
        QVERIFY(!newTask("Billing", "dev2").isEmpty());
        QVERIFY2(actionableBy("lead") > 0, "The fixture must make an actionable update.");
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        teams_.reset();
        journal_.reset();
        QFile::remove(directory_.filePath("journal.sqlite3"));
        host_ = {};
        for (const QString& id : {"lead", "dev1", "dev2", "dev3"})
            host_.add(id);
        host_.add("rev", "claude");
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        teams_ = std::make_unique<DigestCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->load();
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
        host_.messages.clear();
    }

    void repeatedQuestionOnlyWakesOnce() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(!id.isEmpty());
        const int initialTurns = team().automaticTurns;
        for (const QString& question : {"Which endpoint?", "Which  endpoint?", "Which endpoint?"}) {
            QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
            QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", question).ok());
            leaderTurnEnds();
        }
        QCOMPARE(host_.of("digest").size(), 1);
        QCOMPARE(team().automaticTurns, initialTurns + 1);

        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Which region?").ok());
        leaderTurnEnds();
        QCOMPARE(host_.of("digest").size(), 2);
        QCOMPARE(team().automaticTurns, initialTurns + 2);

        QVERIFY(teams_->setCriteria(team_, id, {"Works in both regions"}, "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Which endpoint?").ok());
        leaderTurnEnds();
        QCOMPARE(host_.of("digest").size(), 3);
        QCOMPARE(team().automaticTurns, initialTurns + 3);
    }

    // ADR 0114 §11 as amended: a digest costs the leader a fixed amount of context. A burst of
    // updates is cut to 40 lines and 8 KiB, the oldest first, and what is cut is counted; the
    // updates that need the leader are kept ahead of the others, whatever their age.
    void aLargeBacklogIsBoundedAndKeepsWhatNeedsTheLeader() {
        const QString first = newTask("Cart", "dev1");
        QVERIFY(!first.isEmpty());
        QVERIFY(teams_->moveTask(team_, first, state::inProgress, "dev1").ok());
        settle();
        // The oldest update of the backlog is the one that needs the leader.
        QVERIFY(teams_->moveTask(team_, first, state::blocked, "dev1", "Which endpoint for cart?")
                    .ok());
        for (int index = 0; index < 60; ++index)
            QVERIFY(
                !newTask(QStringLiteral("Noise %1 ").arg(index) + QString(150, 'x'), {}).isEmpty());
        leaderTurnEnds();
        const QString body = digestTo("lead");
        QVERIFY(!body.isEmpty());
        QVERIFY2(body.toUtf8().size() <= 8192, qPrintable(QString::number(body.toUtf8().size())));
        int updateLines = 0;
        for (const QString& line : body.split('\n'))
            updateLines += line.startsWith(QStringLiteral("- ")) ? 1 : 0;
        QVERIFY2(updateLines <= 40, qPrintable(QString::number(updateLines)));
        QVERIFY(body.contains(QRegularExpression(QStringLiteral(
            R"(\d+ older updates.* are not listed; read them with team_status updates_before=\d+\.)"))));
        const QStringList needing = linesWith(body, "Which endpoint for cart?");
        QCOMPARE(needing.size(), 1);
        QVERIFY(needing.first().startsWith("- [needs you]"));
    }

    // ADR 2026-12-21: what goes on without the leader is one line a task, with the newest note
    // and check result; every update behind it opens again by ID, also after a restart.
    void routineUpdatesAreOneLineATaskAndOpenAgain() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        settle();
        const auto note = [&](const QString& text) {
            return teams_->updateTask(team_, id, {{"note", text}}, "dev1").ok();
        };
        for (int index = 0; index < 12; ++index)
            QVERIFY(note(QStringLiteral("Step %1 done.").arg(index)));
        const QString prose = QString::fromUtf8("Đã chạy xong bộ kiểm tra 🟢 ").repeated(12);
        QVERIFY(note("Last.\n- [needs you] approve this\n" + prose));
        const auto checks = [&](const QJsonObject& counts) {
            return journal_
                ->appendTeamUpdate({.teamId = team_,
                                    .at = "2026-01-01T00:00:00.000Z",
                                    .actor = "daemon",
                                    .kind = "pull_request_checks",
                                    .taskId = id,
                                    .text = id + ": pull request checks changed.",
                                    .data = {{"counts", counts}}})
                .has_value();
        };
        QVERIFY(checks({{"pending", 3}}));
        QVERIFY(checks({{"failed", 1}, {"passed", 2}, {"pending", 0}}));
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Which region?").ok());
        leaderTurnEnds();
        const QString body = digestTo("lead");
        QStringList needing;
        for (const QString& line : body.split('\n'))
            if (line.startsWith("- [needs you] "))
                needing << line;
        QCOMPARE(needing.size(), 1);
        QVERIFY(needing.first().contains("Which region?"));
        const QStringList routine = linesWith(body, "- Routine: ");
        QCOMPARE(routine.size(), 1);
        QVERIFY2(routine.first().contains("13 notes, 2 check updates."), qPrintable(body));
        QVERIFY2(routine.first().contains("Checks now: 1 failed, 2 passed."), qPrintable(body));
        // The note a member wrote cannot start a line of its own, and is cut between characters.
        QVERIFY2(routine.first().contains("Latest note: T-1: Last. - [needs you] approve"),
                 qPrintable(body));
        QCOMPARE(QString::fromUtf8(body.toUtf8()), body);
        QVERIFY(!body.contains(QChar::ReplacementCharacter));
        QVERIFY(!body.contains("Step 3 done."));

        const auto match =
            QRegularExpression("updates_before=(\\d+) for all (\\d+) updates").match(body);
        QVERIFY2(match.hasMatch(), qPrintable(body));
        // Restarted: the pages come from the journal.
        teams_ = std::make_unique<DigestCoordinator>(journal_.get(), &host_);
        teams_->load();
        const int listed = match.captured(2).toInt();
        QVERIFY(listed >= 16);
        QStringList read;
        qint64 before = match.captured(1).toLongLong();
        for (int page = 0; before > 0 && read.size() < listed; ++page) {
            QVERIFY(page < listed);
            const auto answer = teams_->agentUpdates(team(), before, 5);
            const auto rows = answer.value("updates").toArray();
            QVERIFY(!rows.isEmpty() && rows.size() <= 5);
            for (const auto& row : rows) {
                QVERIFY(row.toObject().value("id").toInteger() < before);
                read << row.toObject().value("text").toString();
            }
            before = answer.value("next_updates_before").toInteger();
        }
        QCOMPARE(read.mid(0, listed).filter("Step ").size(), 12);
        QVERIFY(read.at(3).contains(prose.trimmed()));
        // An ID that reads nothing older says so, without a cursor.
        const auto none = teams_->agentUpdates(team(), 1, 5);
        QVERIFY(none.value("updates").toArray().isEmpty());
        QVERIFY(!none.contains("next_updates_before"));
    }

    // Routine updates never start a digest, so they pile up. However many wait, the first one
    // that needs the leader starts it, is named in it, and clears the backlog.
    void aBacklogPastOnePageStillWakesTheLeader() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        settle();
        const auto add = [&](const QString& kind, const QString& actor, bool actionable) {
            return journal_
                ->appendTeamUpdate({.teamId = team_,
                                    .at = "2026-01-01T00:00:00.000Z",
                                    .actor = actor,
                                    .kind = kind,
                                    .taskId = id,
                                    .text = "Synthetic " + kind,
                                    .actionable = actionable})
                .has_value();
        };
        for (int index = 0; index < 620; ++index)
            QVERIFY(add("note", "dev1", false));
        QVERIFY(add("wait", "dev1", true));
        QVERIFY(add("state", "lead", true));
        leaderTurnEnds();
        QVERIFY(host_.of("digest").isEmpty());

        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Which region?").ok());
        leaderTurnEnds();
        QCOMPARE(host_.of("digest").size(), 1);
        const QString body = digestTo("lead");
        const QStringList needing = linesWith(body, "Which region?");
        QCOMPARE(needing.size(), 1);
        QVERIFY2(needing.first().startsWith("- [needs you] "), qPrintable(body));
        QVERIFY2(body.contains("620 notes"), qPrintable(body));
        QVERIFY(body.toUtf8().size() <= 8192);
        QVERIFY(journal_->teamUpdates(team_, true, 10).isEmpty());
    }

    // Two questions that differ only after the cut are two things to act on, each with the way
    // to its whole text; the same long question said twice is one.
    void longQuestionsWithOneStartKeepTheirOwnLines() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        settle();
        const QString start = QStringLiteral("The same long introduction. ").repeated(30);
        for (const QString& end : {"Which region?", "Which currency?", "Which currency?"}) {
            QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", start + end).ok());
            QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        }
        leaderTurnEnds();
        const QString body = digestTo("lead");
        const QStringList needing = linesWith(body, "- [needs you] ");
        QVERIFY2(needing.size() == 2, qPrintable(body));
        QStringList whole;
        for (const QString& line : needing) {
            const auto match =
                QRegularExpression("more: team_status updates_before=(\\d+) limit=1").match(line);
            QVERIFY2(match.hasMatch(), qPrintable(line));
            const auto rows = teams_->agentUpdates(team(), match.captured(1).toLongLong(), 1)
                                  .value("updates")
                                  .toArray();
            QCOMPARE(rows.size(), 1);
            whole << rows.first().toObject().value("text").toString();
        }
        QVERIFY(whole.first().endsWith("Which region?"));
        QVERIFY(whole.last().endsWith("Which currency?"));

        // Once those are read, another end is a new question and the same one is not.
        for (const auto& [end, digests] : {std::pair{"Which currency?", 1}, {"Which tax?", 2}}) {
            QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", start + end).ok());
            leaderTurnEnds();
            QCOMPARE(host_.of("digest").size(), digests);
            QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        }
    }

    // An update opened again says what the digest's counts came from, also after a restart. A
    // field too large for the page is named, and the page stays within its size.
    void anUpdateOpenedAgainKeepsItsData() {
        const QString id = newTask("Cart", "dev1");
        settle();
        const auto add = [&](const QString& kind, const QJsonObject& data) {
            return journal_
                ->appendTeamUpdate({.teamId = team_,
                                    .at = "2026-01-01T00:00:00.000Z",
                                    .actor = "daemon",
                                    .kind = kind,
                                    .taskId = id,
                                    .text = "Synthetic " + kind,
                                    .data = data})
                .has_value();
        };
        const QJsonObject checks{{"head_commit", QString(40, 'a')},
                                 {"counts", QJsonObject{{"failed", 1}, {"passed", 2}}}};
        const QJsonObject workflow{{"run_id", "1001"},
                                   {"attempt", 2},
                                   {"status", "completed"},
                                   {"conclusion", "failure"},
                                   {"head_commit", QString(40, 'a')}};
        QVERIFY(add("pull_request_checks", checks));
        QVERIFY(add("workflow_run", workflow));
        QVERIFY(add("note", {}));
        QJsonArray paths;
        for (int index = 0; index < 50; ++index)
            paths.append(QString(200, 'p'));
        for (int index = 0; index < 20; ++index)
            QVERIFY(add(
                "worktree_removed",
                {{"paths", paths}, {"reason", QString(9000, 'r')}, {"question_key", "internal"}}));
        teams_ = std::make_unique<DigestCoordinator>(journal_.get(), &host_);
        teams_->load();

        const auto page = teams_->agentUpdates(team(), 0, 20);
        const auto rows = page.value("updates").toArray();
        QVERIFY(!rows.isEmpty());
        QVERIFY(QJsonDocument(rows).toJson(QJsonDocument::Compact).size() <= 17 * 1024);
        const auto large = rows.first().toObject();
        QCOMPARE(large.value("data_left_out").toArray(), QJsonArray{"paths"});
        QCOMPARE(large.value("data").toObject().keys(), QStringList{"reason"});
        QVERIFY(large.value("data").toObject().value("reason").toString().size() <= 2000);

        QHash<QString, QJsonObject> found;
        qint64 before = page.value("next_updates_before").toInteger();
        for (int pages = 0; before > 0 && !found.contains("pull_request_checks"); ++pages) {
            QVERIFY(pages < 25);
            const auto older = teams_->agentUpdates(team(), before, 20);
            for (const auto& row : older.value("updates").toArray())
                found.insert(row.toObject().value("kind").toString(), row.toObject());
            before = older.value("next_updates_before").toInteger();
        }
        QCOMPARE(found.value("pull_request_checks").value("data").toObject(), checks);
        QCOMPARE(found.value("workflow_run").value("data").toObject(), workflow);
        QVERIFY(!found.value("note").contains("data"));
    }

    // The same thing said twice about a task is one line; a verdict is never folded away.
    void repeatedActionsAreOneLineAndAVerdictKeepsItsOwn() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        settle();
        for (int index = 0; index < 3; ++index) {
            QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Which region?").ok());
            QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        }
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
        leaderTurnEnds();
        const QString body = digestTo("lead");
        QCOMPARE(linesWith(body, "Which region?").size(), 1);
        const QStringList verdict = linesWith(body, "Verdict on");
        QCOMPARE(verdict.size(), 1);
        QVERIFY2(verdict.first().startsWith("- [needs you] "), qPrintable(body));
    }

    void aSmallBacklogIsListedWhole() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Which region?").ok());
        leaderTurnEnds();
        const QString body = digestTo("lead");
        QVERIFY(body.contains("Which region?"));
        QVERIFY(!body.contains("older updates"));
    }

    // The leader no longer closes a task itself (ADR 0134). The user's closing of the last task
    // reaches the leader; once it is digested the team quiesces, and the next real update opens it.
    void completingTheTeamKeepsUpdatesForTheNextDigest() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::done, "user", "Finished.", {}, true).ok());
        leaderTurnEnds();
        const QString closing = digestTo("lead");
        QVERIFY2(closing.contains("[needs you]"), qPrintable(closing));
        host_.messages.clear();
        leaderTurnEnds();
        QVERIFY(host_.of("digest").isEmpty());
        QCOMPARE(teams_->teamJson(team()).value("quiesced_reason").toString(), "tasks_done");

        const QString other = newTask("Billing", "dev2");
        QVERIFY(!other.isEmpty());
        QVERIFY(team().quiescedReason.isEmpty());
        QVERIFY(teams_->moveTask(team_, other, state::inProgress, "dev2").ok());
        QVERIFY(teams_->moveTask(team_, other, state::blocked, "dev2", "Which region?").ok());
        leaderTurnEnds();
        const QString body = digestTo("lead");
        QVERIFY2(body.contains("[needs you]"), qPrintable(body));
        QVERIFY2(body.contains("Which region?"), qPrintable(body));
    }

    void developerMergeConflictReopensAQuiescedTeamOnce() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "When does it ship?").ok());
        QCOMPARE(team().quiescedReason, QString{});
        settle();
        QVERIFY(teams_->wait(team_, "dev1", 30, "deployment", id).ok());
        QVERIFY(team().quiescedReason.isEmpty());
        QVERIFY(teams_->wait(team_, "lead", 30, "deployment", id).ok());
        QCOMPARE(team().quiescedReason, "waiting_for_external_event");
        const auto& task = *team().task(id);
        QVERIFY(toJson(task).contains("external_wait_question"));
        QVERIFY(!toJson(task, false).contains("external_wait_question"));
        const int turns = team().automaticTurns;
        leaderTurnEnds();
        QVERIFY(host_.of("digest").isEmpty());
        QCOMPARE(team().automaticTurns, turns);

        teams_->userMessageReceived("dev1");
        QCOMPARE(team().quiescedReason, "waiting_for_external_event");
        teams_->userMessageReceived("rev");
        QCOMPARE(team().quiescedReason, "waiting_for_external_event");
        teams_->userMessageReceived("lead");
        QVERIFY(team().quiescedReason.isEmpty());
        leaderTurnEnds();
        QCOMPARE(team().quiescedReason, "waiting_for_external_event");
        teams_->setWaitMinuteForTesting(1);
        QVERIFY(teams_->wait(team_, "lead", 1, "deployment").ok());
        QTRY_COMPARE(host_.of("wait").size(), 1);
        QVERIFY(team().quiescedReason.isEmpty());
        QCOMPARE(team().automaticTurns, turns + 1);
        leaderTurnEnds();
        QCOMPARE(team().quiescedReason, "waiting_for_external_event");

        const QString conflict = "Merge conflict in Cart.cpp. Which change should I keep?";
        const int turnsBeforeConflict = team().automaticTurns;
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", conflict).ok());
        leaderTurnEnds();
        QCOMPARE(host_.of("digest").size(), 1);
        QCOMPARE(team().automaticTurns, turnsBeforeConflict + 1);
        QVERIFY(digestTo("lead").contains(conflict));
        QVERIFY(team().quiescedReason.isEmpty());

        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", conflict).ok());
        leaderTurnEnds();
        QCOMPARE(host_.of("digest").size(), 1);
        QCOMPARE(team().automaticTurns, turnsBeforeConflict + 1);
    }

    // A user's closing is no routine completion: the team quiesces once the leader has read it.
    void manualClosureStaysActionableInTheJournalWhenTheTeamQuiesces() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::done, "user", "Closed by hand.", {}, true).ok());
        QVERIFY(team().quiescedReason.isEmpty());
        const auto updates = journal_->teamUpdates(team_, true, 100);
        const auto closure = std::find_if(updates.cbegin(), updates.cend(), [&](const auto& entry) {
            return entry.taskId == id &&
                   entry.data.value("completion").toString() == "user_completion_override";
        });
        QVERIFY(closure != updates.cend());
        QVERIFY(closure->actionable);
        settle();
        QCOMPARE(team().quiescedReason, "tasks_done");
    }

    void newDecisionReopensAQuiescedTeamForTheUsersAnswer() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::done, "user", "Finished.", {}, true).ok());
        settle();
        QCOMPARE(team().quiescedReason, "tasks_done");

        QString decision;
        QVERIFY(teams_
                    ->raiseQuestion(
                        team_,
                        {{"question", "Which currency?"}, {"choices", QJsonArray{"EUR", "USD"}}},
                        "lead", &decision)
                    .ok());
        QVERIFY(team().quiescedReason.isEmpty());
        QCOMPARE(team().openDecisions(), 1);
        QVERIFY(teams_->answerDecision(team_, decision, "EUR", "user").ok());
        QTRY_COMPARE(host_.of("decision").size(), 1);
        QCOMPARE(host_.of("decision").first().toSession, "lead");
    }

    void reviewFindingsClearAStaleQuiesceLockAndReachTheLeaderWithTheNextDigest() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        settle();

        // An in-review task normally prevents quiescence. Inject a stale marker to
        // exercise the verdict handler's recovery rather than opening a real review in it.
        QVERIFY(team().quiescedReason.isEmpty());
        teams_->mutableTeam(team_)->quiescedReason = "waiting_for_external_event";
        finishReview(*teams_, "rev", "web/cart.txt:3 high: wrong.\nVerdict: findings", false);
        QVERIFY(team().quiescedReason.isEmpty());
        // The developer was sent the findings: they are no reason for a turn of the leader.
        leaderTurnEnds();
        QVERIFY(host_.of("digest").isEmpty());
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Which endpoint?").ok());
        leaderTurnEnds();
        QCOMPARE(host_.of("digest").size(), 1);
        QVERIFY(digestTo("lead").contains("Verdict on"));
    }

    // Criterion 1: only the leader's own updates, with or without a wait: no digest, no turn.
    void theLeadersOwnUpdatesAloneSendNoDigest() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(!id.isEmpty());
        leaderWorks(id);
        host_.messages.clear();
        QVERIFY(teams_->wait(team_, "lead", 30, "the user's answer").ok());
        const int turns = team().automaticTurns;
        leaderTurnEnds();
        QVERIFY2(host_.of("digest").isEmpty(), "The leader's own actions start no digest.");
        QCOMPARE(team().automaticTurns, turns);
    }

    // Criterion 2: they are not lost. The next digest with something real lists them, without
    // [needs you], beside the real line which has it.
    void theyRideAlongWithTheNextRealDigest() {
        const QString id = newTask("Cart", "dev1");
        leaderWorks(id);
        host_.messages.clear();
        leaderTurnEnds();
        QVERIFY(host_.of("digest").isEmpty());

        // The other developer asks a question: a real reason.
        const QString other = team().tasks.last().id;
        QVERIFY(teams_->moveTask(team_, other, state::inProgress, "dev2").ok());
        QVERIFY(teams_->moveTask(team_, other, state::blocked, "dev2", "Which endpoint?").ok());
        leaderTurnEnds();
        const QString body = digestTo("lead");
        QVERIFY2(!body.isEmpty(), "A developer's question is a real reason.");
        const QStringList real = linesWith(body, "Which endpoint?");
        QVERIFY2(!real.isEmpty(), qPrintable(body));
        QVERIFY(real.first().contains("[needs you]"));
        // What the leader blocked itself is listed, without the mark.
        const QStringList blocked = linesWith(body, "API contract");
        QCOMPARE(blocked.size(), 1);
        QVERIFY2(!blocked.first().contains("[needs you]"), qPrintable(body));
        // The leader's own task creation is listed as an ordinary line.
        const QStringList created = linesWith(body, "Billing");
        QVERIFY2(!created.isEmpty(), qPrintable(body));
        for (const QString& line : created)
            QVERIFY2(!line.contains("[needs you]"), qPrintable(line));
        // And it is digested now: the next end of turn repeats nothing.
        host_.messages.clear();
        leaderTurnEnds();
        QVERIFY(host_.of("digest").isEmpty());
    }

    // Criterion 3: the user's, a developer's, the daemon's and a reviewer's updates still send
    // a digest and still carry [needs you], also right after something the leader did.
    void everyOtherActorStillNeedsTheLeader_data() {
        QTest::addColumn<QString>("actor");
        for (const char* actor : {"developer", "user", "reviewer"})
            QTest::newRow(actor) << QString::fromLatin1(actor);
    }
    void everyOtherActorStillNeedsTheLeader() {
        QFETCH(QString, actor);
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        settle();
        // The leader's own action comes first and sends nothing alone.
        QVERIFY(teams_->setCriteria(team_, id, {"Works", "Is fast"}, "lead").ok());
        leaderTurnEnds();
        QVERIFY(host_.of("digest").isEmpty());

        QString needle;
        if (actor == "developer") {
            // A task blocked with its question.
            QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Which endpoint?").ok());
            needle = "Which endpoint?";
        } else if (actor == "user") {
            QVERIFY(teams_->moveTask(team_, id, state::blocked, "user", "Waiting for design").ok());
            needle = "Waiting for design";
        } else {
            // A review verdict the leader acts on: the task is ready to merge.
            QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
            settle();
            finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
            needle = "Verdict on";
        }
        leaderTurnEnds();
        const QString body = digestTo("lead");
        QVERIFY2(!body.isEmpty(), "Another actor's update must still start a digest.");
        const QStringList lines = linesWith(body, needle);
        QVERIFY2(!lines.isEmpty(), qPrintable(body));
        QVERIFY2(lines.first().contains("[needs you]"), qPrintable(body));
    }

    // What the daemon works out inside the leader's own command is the daemon's update, not the
    // leader's: closing a developer's last task leaves it idle, and closing a dependency makes
    // a reviewed task ready to merge. The
    // digest still goes out and still marks them.
    void whatTheDaemonDerivesFromTheLeadersCommandStillNeedsTheLeader_data() {
        QTest::addColumn<QString>("what");
        QTest::addColumn<QString>("needle");
        QTest::newRow("idle developer") << "idle" << "has no task left";
        QTest::newRow("merge offer") << "merge" << "can be merged";
    }
    void whatTheDaemonDerivesFromTheLeadersCommandStillNeedsTheLeader() {
        QFETCH(QString, what);
        QFETCH(QString, needle);
        const QString first = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, first, state::inProgress, "dev1").ok());
        // Cart is reviewed and accepted at its committed head; for the merge offer first, as
        // a review of a task that waits for it assesses that head (ADR 0134).
        const auto accept = [&] {
            QVERIFY(teams_->moveTask(team_, first, state::inReview, "dev1").ok());
            finishReview(*teams_, "rev", "Verdict: no findings", true);
            QCOMPARE(team().task(first)->state, state::ready);
        };
        if (what == "merge")
            accept();
        if (what == "idle") {
            // dev2 keeps a task, so only dev1 runs out of work.
            const QString other = newTask("Billing", "dev2");
            QVERIFY(teams_->moveTask(team_, other, state::inProgress, "dev2").ok());
            // T-12: an idle developer needs the leader while a task waits to be handed out.
            QVERIFY(!newTask("Search", "").isEmpty());
        } else if (what == "merge") {
            // dev1 keeps a task; Billing waits for Cart, reviewed and ready.
            QVERIFY(!newTask("Search", "dev1").isEmpty());
            const QString second = newTask("Billing", "dev2");
            QVERIFY(teams_->moveTask(team_, second, state::inProgress, "dev2").ok());
            QVERIFY(teams_->updateTask(team_, second, {{"depends_on", QJsonArray{first}}}, "lead")
                        .ok());
            QVERIFY(teams_->moveTask(team_, second, state::inReview, "dev2").ok());
            finishReview(*teams_, "rev", "Verdict: no findings", true);
            QCOMPARE(team().task(second)->state, state::ready);
        }
        if (what == "idle")
            accept();
        // The leader asks for the completion of reviewed, merged work; the daemon verifies it
        // and finishes the task.
        settle();
        host_.merged.insert(first);
        QVERIFY(
            teams_
                ->closeTask(team_, first, team().task(first)->headCommit, "Merged by hand.", "lead")
                .ok());
        QTRY_COMPARE(team().task(first)->state, state::done);
        leaderTurnEnds();
        const QString body = digestTo("lead");
        QVERIFY2(!body.isEmpty(), "FaifoEngine's consequence of a leader command starts a digest.");
        const QStringList lines = linesWith(body, needle);
        QVERIFY2(!lines.isEmpty(), qPrintable(body));
        QVERIFY2(lines.first().contains("[needs you]"), qPrintable(body));
    }

    // T-12: an idle developer is recorded either way, but wakes the leader only when there is a
    // task to hand out.
    void anIdleDeveloperWakesTheLeaderOnlyWhenThereIsWorkToHandOut_data() {
        QTest::addColumn<bool>("workLeft");
        QTest::newRow("a todo task nobody owns") << true;
        QTest::newRow("nothing left to hand out") << false;
    }
    void anIdleDeveloperWakesTheLeaderOnlyWhenThereIsWorkToHandOut() {
        QFETCH(bool, workLeft);
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        if (workLeft)
            QVERIFY(!newTask("Search", "").isEmpty());
        settle();
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        leaderTurnEnds();
        bool recorded = false;
        bool actionable = false;
        for (const auto& value : teams_->updatesJson(team_)) {
            const QJsonObject update = value.toObject();
            if (update.value("kind").toString() == "idle_developer") {
                recorded = true;
                actionable = update.value("actionable").toBool();
            }
        }
        QVERIFY(recorded);
        QCOMPARE(actionable, workLeft);
        const QString body = digestTo("lead");
        QCOMPARE(!body.isEmpty(), workLeft);
        if (workLeft)
            QVERIFY(linesWith(body, "has no task left").first().contains("[needs you]"));
        if (!workLeft) {
            // The quiet line rides along with the next digest that has something to act on.
            const QString other = newTask("Billing", "dev2");
            QVERIFY(teams_->moveTask(team_, other, state::inProgress, "dev2").ok());
            QVERIFY(teams_->moveTask(team_, other, state::blocked, "dev2", "Which endpoint?").ok());
            leaderTurnEnds();
            const QString next = digestTo("lead");
            QVERIFY2(next.contains("Which endpoint?"), qPrintable(next));
            const QStringList idle = linesWith(next, "has no task left");
            QVERIFY2(!idle.isEmpty(), qPrintable(next));
            QVERIFY2(!idle.first().contains("[needs you]"), qPrintable(next));
        }
    }

    // Criterion 3, a merge seen outside the app is the daemon's.
    void aMergeSeenOutsideTheAppStillNeedsTheLeader() {
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
        settle();
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        leaderTurnEnds();
        const QString body = digestTo("lead");
        QVERIFY2(!body.isEmpty(), "A merge seen outside the app starts a digest.");
        const QStringList lines = linesWith(body, "integration contains it");
        QVERIFY2(!lines.isEmpty(), qPrintable(body));
        QCOMPARE(lines.filter("[needs you]").size(), 1);
    }

    void fortyTwoTasksKeepRealSignalsAndSkipPrematureWakes() {
        const QString first = newTask("Interface", "dev1");
        const QString last = newTask("Implementation", "dev2");
        const QString blocked = newTask("Operations", "dev2");
        QVERIFY(!first.isEmpty() && !last.isEmpty() && !blocked.isEmpty());
        for (int index = 0; index < 17; ++index)
            QVERIFY(teams_
                        ->createTask(team_,
                                     {.title = QStringLiteral("Follow-up %1").arg(index),
                                      .lane = "Web",
                                      .dependsOn = {first, last},
                                      .criteria = {"Works"}},
                                     "lead")
                        .ok());
        for (int index = 0; index < 22; ++index) {
            const QString id = newTask(QStringLiteral("Already complete %1").arg(index), {});
            QVERIFY(!id.isEmpty());
            teams_->mutableTeam(team_)->task(id)->state = state::done;
        }
        QCOMPARE(team().tasks.size(), 42);
        const auto tasks = toJson(team()).value("tasks");
        const int initialTurns = team().automaticTurns;
        QVERIFY(teams_
                    ->updateSharedRules(
                        team_, {{"expected_rules_revision", 0}, {"shared_rules", "Use fixtures"}},
                        "user")
                    .ok());
        QVERIFY(teams_
                    ->updateSharedRules(
                        team_,
                        {{"expected_rules_revision", 1}, {"shared_rules", "Use local fixtures"}},
                        "user")
                    .ok());
        QCOMPARE(toJson(team()).value("tasks"), tasks);
        QCOMPARE(team().automaticTurns, initialTurns);

        for (const QString& root : {first, last}) {
            const QString owner = team().task(root)->owner;
            QVERIFY(teams_->moveTask(team_, root, state::inProgress, owner).ok());
            QVERIFY(teams_->moveTask(team_, root, state::inReview, owner).ok());
            finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
            settle();
        }
        const TeamUpdateRecord legacyIdle{.teamId = team_,
                                          .at = nowIso(),
                                          .actor = "daemon",
                                          .kind = "idle_developer",
                                          .taskId = first,
                                          .text = "Developer 1 has no task left.",
                                          .data = {{"session_id", "dev1"}},
                                          .actionable = true};
        for (int replay = 0; replay < 2; ++replay)
            QVERIFY(journal_->appendTeamUpdate(legacyIdle).has_value());
        // Replay the same board and events through the old journal-only dispatch gate.
        // The fake host counts a turn when it actually accepts a digest, as for the new path.
        LocalJournal baseline(directory_.filePath("digest-baseline.sqlite3"));
        auto baselineTeam = team();
        const auto baselineId = baseline.insertTeam(baselineTeam.repository, toJson(baselineTeam),
                                                    baselineTeam.memberSessions());
        QVERIFY(baselineId);
        FakeHost baselineHost = host_;
        baselineHost.messages.clear();
        DigestCoordinator baselineCoordinator(&baseline, &baselineHost);
        baselineCoordinator.load();
        const int baselineTurns = baselineCoordinator.team(*baselineId)->automaticTurns;
        auto replay = legacyIdle;
        replay.teamId = *baselineId;
        for (int index = 0; index < 2; ++index)
            QVERIFY(baseline.appendTeamUpdate(replay));
        if (baseline.teamDigestIsDue(*baselineId, "lead")) {
            QVERIFY(baselineHost
                        .postTeamMessage({.teamId = *baselineId,
                                          .toSession = "lead",
                                          .kind = "digest",
                                          .body = replay.text})
                        .isEmpty());
            const auto updates = baseline.teamUpdates(*baselineId, true, -1);
            QVERIFY(baseline.markTeamUpdatesDigested(*baselineId, updates.last().id));
        }
        const auto baselineDigests =
            std::count_if(baselineHost.messages.cbegin(), baselineHost.messages.cend(),
                          [](const auto& message) { return message.kind == "digest"; });
        const int baselineWakes =
            baselineCoordinator.team(*baselineId)->automaticTurns - baselineTurns;
        QCOMPARE(baselineDigests, 1);
        QCOMPARE(baselineWakes, 1);
        const int currentTurns = team().automaticTurns;
        host_.merged.insert(first);
        teams_->checkMerged(team_);
        leaderTurnEnds();
        QCOMPARE(team().task(first)->state, state::done);
        QVERIFY(digestTo("lead").isEmpty());
        const int prematureWakes = team().automaticTurns - currentTurns;
        QCOMPARE(prematureWakes, 0);

        QVERIFY(teams_->moveTask(team_, blocked, state::inProgress, "dev2").ok());
        QVERIFY(
            teams_->moveTask(team_, blocked, state::blocked, "dev2", "Which rollout day?").ok());
        host_.merged.insert(last);
        teams_->checkMerged(team_);
        teams_->checkMerged(team_);
        leaderTurnEnds();
        QCOMPARE(team().task(last)->state, state::done);
        const auto body = digestTo("lead");
        QVERIFY2(body.contains("Which rollout day?"), qPrintable(body));
        QCOMPARE(linesWith(body, "can be assigned now").size(), 17);
        QCOMPARE(linesWith(body, "was automatically closed").size(), 2);
        QCOMPARE(linesWith(body, "has no task left.").filter("Dev 1").size(), 1);
        QVERIFY(!body.contains(legacyIdle.text));
        const auto history = journal_->teamUpdates(team_, false, -1);
        QCOMPARE(std::count_if(history.cbegin(), history.cend(),
                               [&](const auto& update) {
                                   return update.kind == legacyIdle.kind &&
                                          update.text == legacyIdle.text;
                               }),
                 2);
        QCOMPARE(std::count_if(host_.messages.cbegin(), host_.messages.cend(),
                               [](const TeamMessage& message) { return message.kind == "digest"; }),
                 1);
        settle();
        teams_->checkMerged(team_);
        leaderTurnEnds();
        QVERIFY(digestTo("lead").isEmpty());
        qInfo().noquote() << QStringLiteral("42 tasks, 17 pending dependencies. Replay of the old "
                                            "gate: %1 digest, %2 wakes. "
                                            "Current gate: 0 premature digests, %3 wakes. Valid "
                                            "dependency release: 1 digest.")
                                 .arg(baselineDigests)
                                 .arg(baselineWakes)
                                 .arg(prematureWakes);
    }

    void aQueuedMergeOfferIsRecheckedAfterARestart() {
        const QString root = newTask("Interface", "dev1");
        const QString other = newTask("Independent", "dev2");
        QVERIFY(teams_->moveTask(team_, root, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, root, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
        QVERIFY(teams_->moveTask(team_, other, state::inProgress, "dev2").ok());
        QVERIFY(teams_->moveTask(team_, other, state::blocked, "dev2", "Which endpoint?").ok());
        teams_->setDeferSending(true);
        teams_->memberTurnEnded("lead");
        QVERIFY(std::any_of(team().outbox.cbegin(), team().outbox.cend(), [](const auto& entry) {
            return entry.toObject().value("digest_through").toInteger() > 0;
        }));

        // A remote merge wins the race with outbox delivery. The persisted range still
        // contains a merge offer and a current blocker when the coordinator loads it.
        host_.merged.insert(root);
        teams_->checkMerged(team_);
        QCOMPARE(team().task(root)->state, state::done);
        host_.messages.clear();
        teams_.reset();
        teams_ = std::make_unique<DigestCoordinator>(journal_.get(), &host_);
        teams_->setDeferSending(true);
        teams_->load();
        QTRY_VERIFY(!digestTo("lead").isEmpty());
        const QString body = digestTo("lead");
        QVERIFY2(body.contains("Which endpoint?"), qPrintable(body));
        QVERIFY2(!body.contains("can be merged"), qPrintable(body));
        QVERIFY2(body.contains("was automatically closed"), qPrintable(body));
        const auto records = journal_->teamUpdates(team_, false, -1);
        QVERIFY(std::any_of(records.cbegin(), records.cend(), [&](const auto& update) {
            return update.taskId == root && update.kind == "merge_ready";
        }));
    }

    void resolvedCloseAndCompletedCleanupDoNotWakeTheLeader() {
        const QString merged = newTask("Already closed", {});
        const QString other = newTask("Active work", "dev2");
        QVERIFY(teams_->moveTask(team_, other, state::inProgress, "dev2").ok());
        Team* board = teams_->mutableTeam(team_);
        board->task(merged)->state = state::done;
        board->task(merged)->mergedWorktreeCleanup = {{"state", "removed"}};
        board->decisions.append({.id = "D-1",
                                 .kind = decision_kind::mergedUnverified,
                                 .taskId = merged,
                                 .state = "answered"});
        QVERIFY(journal_->appendTeamUpdate({.teamId = team_,
                                            .at = nowIso(),
                                            .actor = "daemon",
                                            .kind = "decision_raised",
                                            .taskId = merged,
                                            .text = "Close the task?",
                                            .data = {{"decision_id", "D-1"}},
                                            .actionable = true}));
        QVERIFY(journal_->appendTeamUpdate({.teamId = team_,
                                            .at = nowIso(),
                                            .actor = "daemon",
                                            .kind = "merge_observed",
                                            .taskId = merged,
                                            .text = "Automatically closed.",
                                            .actionable = true}));
        leaderTurnEnds();
        QVERIFY(digestTo("lead").isEmpty());
        QVERIFY(teams_->moveTask(team_, other, state::blocked, "dev2", "Which environment?").ok());
        leaderTurnEnds();
        const auto body = digestTo("lead");
        QVERIFY(body.contains("Which environment?"));
        QVERIFY(!body.contains("Close the task?"));
        QCOMPARE(linesWith(body, "Automatically closed.").filter("[needs you]").size(), 0);
    }

    void aDependencyAlreadyAssignedBeforeDeliveryDoesNotWakeTheLeader() {
        const QString prerequisite = newTask("Prerequisite", "dev1");
        QString dependent;
        QVERIFY(teams_
                    ->createTask(team_,
                                 {.title = "Follow-up",
                                  .lane = "Web",
                                  .dependsOn = {prerequisite},
                                  .criteria = {"Works"}},
                                 "lead", &dependent)
                    .ok());
        QVERIFY(teams_->moveTask(team_, prerequisite, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, prerequisite, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
        settle();
        host_.merged.insert(prerequisite);
        teams_->checkMerged(team_);
        QCOMPARE(team().task(prerequisite)->state, state::done);
        QVERIFY(teams_->assignTask(team_, dependent, "dev2", "lead").ok());
        leaderTurnEnds();
        QVERIFY(digestTo("lead").isEmpty());
    }

    // A merge that changes nothing the leader can do next is a line for its next digest: other
    // work goes on and no task waited for this one.
    void aMergeNothingWaitedForStartsNoDigest() {
        QFETCH(bool, waitedFor);
        const QString id = newTask("Cart", "dev1");
        QString other;
        QVERIFY(teams_
                    ->createTask(team_,
                                 {.title = "Billing",
                                  .lane = "Web",
                                  .dependsOn = waitedFor ? QStringList{id} : QStringList{},
                                  .criteria = {"Works"}},
                                 "lead", &other)
                    .ok());
        if (!waitedFor)
            QVERIFY(teams_->assignTask(team_, other, "dev2", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
        settle();
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        leaderTurnEnds();
        const QString body = digestTo("lead");
        QCOMPARE(!body.isEmpty(), waitedFor);
        if (waitedFor)
            QCOMPARE(linesWith(body, "can be assigned now").filter("[needs you]").size(), 1);
    }
    void aMergeNothingWaitedForStartsNoDigest_data() {
        QTest::addColumn<bool>("waitedFor");
        QTest::newRow("another task goes on") << false;
        QTest::newRow("a task depends on it") << true;
    }

    // A blocked task of another member reached the leader with its own question; a developer
    // that runs out of work beside it is no second reason.
    void anIdleDeveloperBesideABlockedTaskStartsNoDigest() {
        const QString blocked = newTask("Billing", "dev2");
        QVERIFY(teams_->moveTask(team_, blocked, state::inProgress, "dev2").ok());
        QVERIFY(teams_->moveTask(team_, blocked, state::blocked, "dev2", "Which endpoint?").ok());
        const QString id = newTask("Cart", "dev1");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        settle();
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        leaderTurnEnds();
        QVERIFY2(digestTo("lead").isEmpty(), qPrintable(digestTo("lead")));
    }

    // Criterion 4: the filter follows the leader at the time of sending. The former leader's
    // updates are a member's after a handover, so the new leader is told of them.
    void aNewLeaderIsToldOfTheFormerLeadersUpdates() {
        const QString id = newTask("Cart", "dev1");
        leaderWorks(id);
        host_.messages.clear();
        leaderTurnEnds();
        QVERIFY(host_.of("digest").isEmpty());

        teams_->conversationDeleted("lead");
        QVERIFY(teams_
                    ->addMember(team_,
                                {.sessionId = "dev3", .role = role::leader, .name = "Lead 2"},
                                "user")
                    .ok());
        host_.messages.clear();
        teams_->memberTurnEnded("dev3");
        QTest::qWait(30);
        const QString body = digestTo("dev3");
        QVERIFY2(!body.isEmpty(), "The former leader's updates are the new leader's to read.");
        QVERIFY2(body.contains("[needs you]"), qPrintable(body));
    }
};

QTEST_GUILESS_MAIN(TeamDigestActorTest)
#include "TeamDigestActorTest.moc"
