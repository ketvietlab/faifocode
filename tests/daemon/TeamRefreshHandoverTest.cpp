// ADR 2026-12-29 (refresh handover draft): the user reads and edits the leader's note before a
// team refresh. Scripted fake providers only; the test decides how the writing turn ends.
#include "AgentTestFixture.h"
#include "storage/LocalJournal.h"
#include "teams/LeaderHandover.h"
#include "teams/TeamRemoteView.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
namespace handover = faifocode::daemon::teams::handover;

class TeamRefreshHandoverTest final : public QObject {
    Q_OBJECT

  private:
    std::unique_ptr<agent_test::Fixture> fixture_;
    QString teamId_;
    QString leader_;
    QString developer_;
    qsizetype read_{0};

    QJsonObject command(const QString& type, const QJsonObject& payload) {
        return fixture_->host->handleCommand(agent_test::request(type, payload), "desktop-test");
    }
    QJsonObject team() {
        return command("team.get", {{"team_id", teamId_}}).value("team").toObject();
    }
    QJsonObject record() { return team().value("leader_handover").toObject(); }
    QString state() { return record().value("state").toString(); }
    std::optional<StoredSession> stored(const QString& id) const {
        for (const StoredSession& session : fixture_->journal->sessions())
            if (session.id == id)
                return session;
        return std::nullopt;
    }
    QString thread() const { return stored(leader_)->threadId; }
    bool ready(const QString& id) const { return stored(id)->state == QStringLiteral("ready"); }
    bool idle(const QString& id) const { return stored(id)->state != QStringLiteral("running"); }
    QByteArray given() const { return agent_test::logText(fixture_->claudeLog).mid(read_); }
    void mark() { read_ = agent_test::logText(fixture_->claudeLog).size(); }
    void touch(const QString& suffix, const QByteArray& content = {}) {
        QFile file(fixture_->claudeLog + suffix);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    }
    qint64 revision() { return team().value("revision").toInteger(); }
    QJsonObject prepare() {
        return command("team.refresh_handover.prepare",
                       {{"team_id", teamId_}, {"expected_revision", revision()}});
    }
    QJsonObject get() { return command("team.refresh_handover.get", {{"team_id", teamId_}}); }
    QJsonObject draft() { return get().value("draft").toObject(); }
    QJsonObject save(const QString& note) {
        const QJsonObject current = draft();
        return command("team.refresh_handover.save", {{"team_id", teamId_},
                                                      {"draft_id", current.value("draft_id")},
                                                      {"revision", current.value("revision")},
                                                      {"note", note}});
    }
    QJsonObject discard() {
        return command("team.refresh_handover.discard",
                       {{"team_id", teamId_}, {"draft_id", draft().value("draft_id")}});
    }
    QJsonObject chosen() {
        const QJsonObject current = draft();
        return {{"draft_id", current.value("draft_id")}, {"revision", current.value("revision")}};
    }
    QJsonObject refresh(const QJsonObject& handover = {}, const qint64 seen = -1) {
        QJsonObject payload{{"team_id", teamId_},
                            {"expected_revision", seen < 0 ? revision() : seen}};
        if (!handover.isEmpty())
            payload.insert("handover", handover);
        return command("team.refresh", payload);
    }
    QString code(const QJsonObject& answer) const { return answer.value("error_code").toString(); }
    QJsonObject write(const QString& session, const QString& note) {
        return fixture_->agents(session, "agents.team_leader_handover", {{"note", note}});
    }
    void send(const QString& from, const QString& to, const QString& text) {
        const QJsonObject sent =
            fixture_->agents(from, "agents.send", {{"to", fixture_->number(to)}, {"text", text}});
        QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
    }
    void wake(const QString& text) {
        const int turns = fixture_->count(leader_, "turn.completed");
        send(developer_, leader_, text);
        QTRY_VERIFY_WITH_TIMEOUT(fixture_->count(leader_, "turn.completed") > turns, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(leader_), 8000);
    }
    // Asked and running on the old context.
    void writing() {
        mark();
        const QJsonObject asked = prepare();
        QVERIFY2(asked.value("ok").toBool(), qPrintable(agent_test::text(asked)));
        QTRY_VERIFY_WITH_TIMEOUT(given().contains("hands this conversation over"), 8000);
        QCOMPARE(draft().value("state").toString(), handover::writing);
    }
    // The leader wrote the note and its turn ended.
    void drafted(const QString& note) {
        writing();
        QVERIFY(write(leader_, note).value("ok").toBool());
        touch(".end-handover", "completed");
        QTRY_COMPARE_WITH_TIMEOUT(draft().value("state").toString(), handover::drafted, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(leader_), 8000);
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        fixture_ = std::make_unique<agent_test::Fixture>();
        read_ = 0;
        QVERIFY(fixture_->open());
        touch(".hold-handover");
        const QJsonObject created = command(
            "team.create",
            {{"repository", fixture_->directory.path()},
             {"name", "Handover"},
             {"goal", "Ship it"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "claude"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        teamId_ = created["team"]["id"].toString();
        leader_ = created["team"]["members"][0]["session_id"].toString();
        developer_ = created["team"]["members"][1]["session_id"].toString();
        QTRY_VERIFY_WITH_TIMEOUT(fixture_->count(leader_, "turn.completed") >= 1, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(leader_), 8000);
        QVERIFY(!thread().isEmpty());
    }

    void cleanup() { fixture_.reset(); }

    void theRefreshUsesWhatTheUserReadAndEdited() {
        const QString old = thread();
        drafted("Waiting for T-7.");
        QCOMPARE(draft().value("written_by").toString(), QStringLiteral("leader"));
        QCOMPARE(get().value("note").toString(), QStringLiteral("Waiting for T-7."));
        // The text is in no team a client reads.
        QVERIFY(!QJsonDocument(team()).toJson().contains("Waiting for T-7."));
        QCOMPARE(thread(), old);
        QVERIFY(save("Rules\n- Merge into integration only.").value("ok").toBool());
        QVERIFY(draft().value("edited").toBool());
        QCOMPARE(code(refresh({{"draft_id", draft().value("draft_id")}, {"revision", 1}})),
                 QStringLiteral("stale_draft"));
        mark();
        const QJsonObject done = refresh(chosen());
        QVERIFY2(done.value("ok").toBool(), qPrintable(agent_test::text(done)));
        QVERIFY(thread().isEmpty());
        QCOMPARE(fixture_->count(leader_, "session.context_reset"), 1);
        QCOMPARE(code(get()), QStringLiteral("draft_not_found"));
        const QJsonObject round = command(
            "team.round.get", {{"team_id", teamId_}, {"round", 1}, {"section", "decisions"}});
        const QJsonObject stored = round.value("handover").toObject();
        QCOMPARE(stored.value("note").toString(),
                 QStringLiteral("Rules\n- Merge into integration only."));
        QVERIFY(stored.value("edited").toBool());
        wake("Report");
        QVERIFY(given().contains("Merge into integration only."));
        // The leader is not asked to write again.
        QVERIFY(!given().contains("hands this conversation over"));
        QVERIFY(!thread().isEmpty() && thread() != old);
        QVERIFY(record().isEmpty());
    }

    void theTeamIsHeldAndKeepsWhatArrives() {
        const QString old = thread();
        writing();
        QCOMPARE(code(prepare()), QStringLiteral("handover_pending"));
        QCOMPARE(code(command("team.leader_handover", {{"team_id", teamId_}})),
                 QStringLiteral("handover_pending"));
        QCOMPARE(code(save("too early")), QStringLiteral("draft_writing"));
        QCOMPARE(code(refresh()), QStringLiteral("team_busy"));
        QVERIFY(write(leader_, "The note").value("ok").toBool());
        touch(".end-handover", "completed");
        QTRY_COMPARE_WITH_TIMEOUT(draft().value("state").toString(), handover::drafted, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(leader_), 8000);
        mark();
        send(developer_, leader_, "Arrived meanwhile");
        QVERIFY(fixture_->start("claude", "user turn", leader_).isEmpty());
        QTest::qWait(600);
        QVERIFY(!given().contains("Arrived meanwhile"));
        QVERIFY(!given().contains("user turn"));
        QCOMPARE(thread(), old);
        QVERIFY2(refresh(chosen()).value("ok").toBool(), "refresh with a queued message");
        QTRY_VERIFY_WITH_TIMEOUT(given().contains("Arrived meanwhile"), 8000);
        QVERIFY(given().contains("The note"));
    }

    // A digest, a finished job and a team_wait that come due while the team is held reach
    // their members once it is released.
    void whatComesDueWhileHeldArrivesAfterwards_data() {
        QTest::addColumn<bool>("refreshed");
        QTest::newRow("refreshed") << true;
        QTest::newRow("discarded") << false;
    }
    void whatComesDueWhileHeldArrivesAfterwards() {
        QFETCH(bool, refreshed);
        // A task is assigned in a worktree of the team's repository.
        const QString repository = fixture_->directory.path();
        for (const QStringList& arguments :
             {QStringList{"init", "-q", "-b", "integration"},
              QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                          "--allow-empty", "-m", "start"}}) {
            QProcess git;
            git.setWorkingDirectory(repository);
            git.start("git", arguments);
            QVERIFY(git.waitForFinished() && git.exitCode() == 0);
        }
        drafted("The note");
        mark();
        const auto ok = [this](const QString& member, const QString& tool,
                               const QJsonObject& arguments) {
            const QJsonObject answer = fixture_->agents(member, tool, arguments);
            QVERIFY2(answer.value("ok").toBool(), qPrintable(agent_test::text(answer)));
        };
        ok(developer_, "agents.team_wait", {{"reason", "HeldWait"}, {"minutes", 1}});
        ok(leader_, "agents.team_task_create", {{"title", "Cart"}});
        ok(leader_, "agents.team_task_assign",
           {{"task_id", "T-1"}, {"owner", "#" + fixture_->number(developer_)}});
        ok(developer_, "agents.team_task_update", {{"task_id", "T-1"}, {"state", "in_progress"}});
        ok(developer_, "agents.team_task_update",
           {{"task_id", "T-1"}, {"state", "blocked"}, {"question", "HeldQuestion"}});
        QJsonObject job;
        fixture_->host->handleCommandDeferred(
            agent_test::request(
                "session.task.start",
                {{"client_request_id", "held-job"},
                 {"kind", "process"},
                 {"title", "HeldJob"},
                 {"timeout_ms", 10000},
                 {"execution_spec", QJsonObject{{"argv", QJsonArray{"/bin/echo", "done"}},
                                                {"cwd", stored(leader_)->worktreePath},
                                                {"env_delta", QJsonObject{}}}}},
                leader_, static_cast<int>(stored(leader_)->generation)),
            "desktop-test", [&job](const QJsonObject& reply) { job = reply; });
        QTRY_VERIFY_WITH_TIMEOUT(!job.isEmpty(), 8000);
        QVERIFY2(job.value("ok").toBool(), qPrintable(agent_test::text(job)));
        // Past the wait's minute.
        QTest::qWait(63000);
        for (const char* held : {"HeldWait", "HeldQuestion", "HeldJob"})
            QVERIFY2(!given().contains(held), held);
        QVERIFY2(refreshed ? refresh(chosen()).value("ok").toBool()
                           : discard().value("ok").toBool(),
                 "release");
        for (const char* held : {"HeldWait", "HeldQuestion", "HeldJob"})
            QTRY_VERIFY2_WITH_TIMEOUT(
                given().contains(held),
                qPrintable(QString::fromUtf8(held) + " " +
                           QString::fromUtf8(QJsonDocument(team()).toJson()).left(3000) + " " +
                           QString::fromUtf8(given()).right(3000)),
                30000);
    }

    // The note the user approved is not written over before the leader has it.
    void anApprovedNoteWaitsForTheLeader() {
        drafted("Approved note");
        QVERIFY(refresh(chosen()).value("ok").toBool());
        QCOMPARE(code(prepare()), QStringLiteral("handover_pending"));
        mark();
        wake("Report");
        QVERIFY(given().contains("Approved note"));
    }

    void discardReleasesTheTeam_data() {
        QTest::addColumn<bool>("whileWriting");
        QTest::newRow("writing") << true;
        QTest::newRow("drafted") << false;
    }
    void discardReleasesTheTeam() {
        QFETCH(bool, whileWriting);
        const QString old = thread();
        if (whileWriting)
            writing();
        else
            drafted("Dropped");
        const QJsonObject done = discard();
        QVERIFY2(done.value("ok").toBool(), qPrintable(agent_test::text(done)));
        QVERIFY(record().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(idle(leader_), 8000);
        mark();
        wake("Report");
        QCOMPARE(thread(), old);
        QVERIFY(!given().contains("Dropped"));
    }

    void aFailedDraftOffersThreeWaysOn_data() {
        QTest::addColumn<QString>("way");
        QTest::newRow("try again") << QStringLiteral("retry");
        QTest::newRow("write it myself") << QStringLiteral("own");
        QTest::newRow("board only") << QStringLiteral("board");
    }
    void aFailedDraftOffersThreeWaysOn() {
        QFETCH(QString, way);
        const QString old = thread();
        writing();
        touch(".end-handover", "failed");
        QTRY_COMPARE_WITH_TIMEOUT(draft().value("state").toString(), handover::failed, 8000);
        QVERIFY(!draft().value("error").toString().isEmpty());
        QCOMPARE(draft().value("error_code").toString(), QStringLiteral("turn_failed"));
        QCOMPARE(thread(), old);
        QTRY_VERIFY_WITH_TIMEOUT(idle(leader_), 8000);
        if (way == QStringLiteral("retry")) {
            // The fake may have taken the file already.
            QFile::remove(fixture_->claudeLog + ".end-handover");
            const QString first = draft().value("draft_id").toString();
            drafted("Second try");
            QVERIFY(draft().value("draft_id").toString() != first);
            QVERIFY(refresh(chosen()).value("ok").toBool());
        } else {
            const QString note =
                way == QStringLiteral("own") ? QStringLiteral("My own note") : QString();
            QVERIFY(save(note).value("ok").toBool());
            QCOMPARE(draft().value("state").toString(), handover::drafted);
            QVERIFY(refresh(chosen()).value("ok").toBool());
        }
        QVERIFY(thread().isEmpty());
    }

    void aRestartKeepsTheDraft_data() {
        QTest::addColumn<QString>("at");
        QTest::newRow("writing, no note") << QStringLiteral("writing");
        QTest::newRow("writing, noted") << QStringLiteral("noted");
        QTest::newRow("edited") << QStringLiteral("edited");
        QTest::newRow("failed") << QStringLiteral("failed");
    }
    void aRestartKeepsTheDraft() {
        QFETCH(QString, at);
        const QString old = thread();
        if (at == QStringLiteral("edited")) {
            drafted("First");
            QVERIFY(save("Edited by me").value("ok").toBool());
        } else {
            writing();
            if (at == QStringLiteral("noted"))
                QVERIFY(write(leader_, "Survives").value("ok").toBool());
            if (at == QStringLiteral("failed")) {
                touch(".end-handover", "failed");
                QTRY_COMPARE_WITH_TIMEOUT(draft().value("state").toString(), handover::failed,
                                          8000);
            }
        }
        mark();
        fixture_->restart();
        if (at == QStringLiteral("writing")) {
            // Asked again, on the context that was kept.
            QTRY_VERIFY_WITH_TIMEOUT(given().contains("hands this conversation over"), 8000);
        } else if (at == QStringLiteral("noted")) {
            QTRY_COMPARE_WITH_TIMEOUT(draft().value("state").toString(), handover::drafted, 8000);
            QCOMPARE(get().value("note").toString(), QStringLiteral("Survives"));
        } else if (at == QStringLiteral("edited")) {
            QCOMPARE(get().value("note").toString(), QStringLiteral("Edited by me"));
            QCOMPARE(get().value("written_note").toString(), QStringLiteral("First"));
        } else {
            QCOMPARE(draft().value("state").toString(), handover::failed);
        }
        QCOMPARE(thread(), old);
        // There is always a way out.
        QVERIFY(discard().value("ok").toBool());
        QVERIFY(record().isEmpty());
    }

    void aSaveSentAgainReturnsItsFirstResultAndKeepsNewerText() {
        drafted("First");
        const QJsonObject current = draft();
        const QJsonObject message = agent_test::request("team.refresh_handover.save",
                                                        {{"team_id", teamId_},
                                                         {"draft_id", current.value("draft_id")},
                                                         {"revision", current.value("revision")},
                                                         {"note", "Older"}});
        const QJsonObject first = fixture_->host->handleCommand(message, "desktop-test");
        QVERIFY2(first.value("ok").toBool(), qPrintable(agent_test::text(first)));
        QVERIFY(save("Newer").value("ok").toBool());
        QCOMPARE(fixture_->host->handleCommand(message, "desktop-test"), first);
        fixture_->restart();
        QCOMPARE(fixture_->host->handleCommand(message, "desktop-test"), first);
        QCOMPARE(get().value("note").toString(), QStringLiteral("Newer"));
    }

    // ADR 0116 §6: the largest answer and the largest save.
    void theLargestDraftFitsItsFrames() {
        drafted("x");
        const QString note = QStringLiteral("\"\n").repeated(handover::maximumNoteBytes / 2);
        QVERIFY(save(note).value("ok").toBool());
        QJsonObject answer = get();
        answer.insert("written_note", note);
        const QString title = QString(200, QChar(0x1ec7));
        QJsonArray tasks;
        QJsonArray decisions;
        for (int row = 0; row < 40; ++row) {
            tasks.append(QJsonObject{{"id", "T-10000"},
                                     {"title", title},
                                     {"state", "in_progress"},
                                     {"owner", QString(80, QChar(0x1ec7))}});
            decisions.append(QJsonObject{{"id", "D-10000"}, {"title", title}});
        }
        answer.insert("board", QJsonObject{{"tasks", tasks},
                                           {"decisions", decisions},
                                           {"tasks_total", 10000},
                                           {"decisions_total", 10000}});
        QVERIFY(QJsonDocument(answer).toJson(QJsonDocument::Compact).size() < 384 * 1024);
        const QByteArray payload =
            QJsonDocument(QJsonObject{{"team_id", teamId_},
                                      {"draft_id", draft().value("draft_id")},
                                      {"revision", 2},
                                      {"note", note},
                                      {"expires_at", "2026-12-29T08:09:00Z"}})
                .toJson(QJsonDocument::Compact);
        // Sealed: an authentication tag, then base64.
        QVERIFY((payload.size() + 64) * 4 / 3 < 64 * 1024);
    }

    void anotherHandoverUnderWayLeavesNoDraftToOpen() {
        QVERIFY(command("team.leader_handover", {{"team_id", teamId_}}).value("ok").toBool());
        QCOMPARE(code(prepare()), QStringLiteral("handover_pending"));
        QCOMPARE(code(get()), QStringLiteral("draft_not_found"));
    }

    void aClientWithoutTheDraftStepRefreshesAsBefore() {
        const qint64 before = revision();
        drafted("Read by nobody");
        // It saw the team before the draft: only the draft changed since.
        const QJsonObject done = refresh({}, before);
        QVERIFY2(done.value("ok").toBool(), qPrintable(agent_test::text(done)));
        mark();
        wake("Report");
        QVERIFY(given().contains("Read by nobody"));
    }

    void aPairedDeviceAnswersAsTheContractSays() {
        QFile file(QStringLiteral(FAIFOCODE_TEAM_HANDOVER_FIXTURE));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject contract = QJsonDocument::fromJson(file.readAll()).object();
        const auto expected = [&](const char* name) {
            return contract.value(QLatin1String(name)).toObject().value("result").toObject();
        };
        const auto keys = [](const QJsonObject& object) { return object.keys(); };
        const teams::remote::Ids ids{[](const QString&) { return QStringLiteral("repository-1"); },
                                     [](const QString&) { return QStringLiteral("worktree-1"); }};
        int sent = 0;
        const auto phone = [&](const QString& type, QJsonObject payload) {
            if (!type.endsWith(QStringLiteral(".get")))
                payload.insert("expires_at",
                               QDateTime::currentDateTimeUtc().addSecs(300).toString(Qt::ISODate));
            QJsonObject message = agent_test::request(type, payload);
            message.insert("message_id", QStringLiteral("paired-%1").arg(++sent));
            QJsonObject answer;
            bool answered = false;
            fixture_->host->remoteTeamCommand(message, ids, [&](const QJsonObject& result) {
                answer = result;
                answered = true;
            });
            [&] { QTRY_VERIFY_WITH_TIMEOUT(answered, 10000); }();
            return answer;
        };
        const auto sameDraft = [&](const QJsonObject& answer, const char* name) {
            QCOMPARE(keys(answer), keys(expected(name)));
            QCOMPARE(keys(answer.value("draft").toObject()),
                     keys(expected(name).value("draft").toObject()));
        };
        mark();
        const QJsonObject asked = phone("team.refresh_handover.prepare",
                                        {{"team_id", teamId_}, {"expected_revision", revision()}});
        QVERIFY2(asked.value("ok").toBool(), qPrintable(agent_test::text(asked)));
        sameDraft(asked, "prepare");
        QTRY_VERIFY_WITH_TIMEOUT(given().contains("hands this conversation over"), 8000);
        QVERIFY(write(leader_, "For the phone").value("ok").toBool());
        touch(".end-handover", "completed");
        QTRY_COMPARE_WITH_TIMEOUT(draft().value("state").toString(), handover::drafted, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(leader_), 8000);

        const QJsonObject read = phone("team.refresh_handover.get", {{"team_id", teamId_}});
        QJsonObject wanted = expected("get");
        if (!read.contains("leader_context_tokens"))
            wanted.remove("leader_context_tokens");
        QCOMPARE(keys(read), keys(wanted));
        QCOMPARE(keys(read.value("board").toObject()), keys(wanted.value("board").toObject()));
        // The team summary says that a draft is open, never its text.
        const QJsonObject summary =
            phone("team.get", {{"team_id", teamId_}}).value("team").toObject();
        QCOMPARE(keys(summary.value("refresh_handover").toObject()),
                 keys(expected("save").value("draft").toObject()));
        QVERIFY(!QJsonDocument(summary).toJson().contains("For the phone"));

        const QJsonObject saved =
            phone("team.refresh_handover.save", {{"team_id", teamId_},
                                                 {"draft_id", draft().value("draft_id")},
                                                 {"revision", draft().value("revision")},
                                                 {"note", "From the phone"}});
        QVERIFY2(saved.value("ok").toBool(), qPrintable(agent_test::text(saved)));
        sameDraft(saved, "save");

        const QJsonObject dropped =
            phone("team.refresh_handover.discard",
                  {{"team_id", teamId_}, {"draft_id", draft().value("draft_id")}});
        QVERIFY2(dropped.value("ok").toBool(), qPrintable(agent_test::text(dropped)));
        QCOMPARE(keys(dropped), keys(expected("discard")));
    }
};

QTEST_GUILESS_MAIN(TeamRefreshHandoverTest)
#include "TeamRefreshHandoverTest.moc"
