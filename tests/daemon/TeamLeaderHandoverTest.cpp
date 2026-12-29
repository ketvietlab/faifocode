// ADR 2026-12-29: a team leader hands over to a new context when the user asks. Scripted fake
// providers only; the test decides how the handover turn ends.
#include "AgentTestFixture.h"
#include "storage/LocalJournal.h"
#include "teams/LeaderHandover.h"

#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
namespace handover = faifocode::daemon::teams::handover;

class TeamLeaderHandoverTest final : public QObject {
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
    // A second connection, to make the engine's writes fail.
    void sql(const QString& statement) {
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", "probe");
            database.setDatabaseName(fixture_->directory.filePath("journal.sqlite3"));
            QVERIFY(database.open());
            QSqlQuery query(database);
            QVERIFY2(query.exec(statement), qPrintable(query.lastError().text()));
        }
        QSqlDatabase::removeDatabase("probe");
    }
    bool ready(const QString& id) const { return stored(id)->state == QStringLiteral("ready"); }
    QByteArray given() const { return agent_test::logText(fixture_->claudeLog).mid(read_); }
    void mark() { read_ = agent_test::logText(fixture_->claudeLog).size(); }
    void touch(const QString& suffix, const QByteArray& content = {}) {
        QFile file(fixture_->claudeLog + suffix);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    }
    QJsonObject ask() { return command("team.leader_handover", {{"team_id", teamId_}}); }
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
        const QJsonObject asked = ask();
        QVERIFY2(asked.value("ok").toBool(), qPrintable(agent_test::text(asked)));
        QTRY_VERIFY_WITH_TIMEOUT(given().contains("hands this conversation over"), 8000);
        QCOMPARE(state(), handover::writing);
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

    void aStepThatCannotBeStoredIsStoredLater_data() {
        QTest::addColumn<QByteArray>("end");
        QTest::addColumn<QString>("stored");
        QTest::newRow("ready") << QByteArray("completed") << QString(handover::deliver);
        QTest::newRow("failed") << QByteArray("failed") << QString(handover::failed);
    }
    void aStepThatCannotBeStoredIsStoredLater() {
        QFETCH(QByteArray, end);
        QFETCH(QString, stored);
        const QString old = thread();
        writing();
        QVERIFY(write(leader_, "Waiting for T-7.").value("ok").toBool());
        sql("CREATE TRIGGER stuck_team BEFORE UPDATE ON teams BEGIN "
            "SELECT RAISE(ABORT, 'stuck'); END");
        const int turns = fixture_->count(leader_, "turn.completed");
        touch(".end-handover", end);
        QTRY_VERIFY_WITH_TIMEOUT(fixture_->count(leader_, "turn.completed") > turns, 8000);
        // The old context takes nothing more while the end of its turn is not stored.
        mark();
        QVERIFY(fixture_->start("claude", "one more", leader_).isEmpty());
        // Long enough for a retry that fails too.
        QTest::qWait(2500);
        QVERIFY(!given().contains("one more"));
        QCOMPARE(state(), handover::writing);
        QCOMPARE(thread(), old);
        sql("DROP TRIGGER stuck_team");
        QTRY_COMPARE_WITH_TIMEOUT(state(), stored, 8000);
        QCOMPARE(thread().isEmpty(), stored == handover::deliver);
    }

    // The engine restarts before the failure could be stored: the note must not apply.
    void aRestartDoesNotApplyTheNoteOfAFailedTurn_data() {
        QTest::addColumn<QByteArray>("end");
        QTest::newRow("failed") << QByteArray("failed");
        QTest::newRow("stopped") << QByteArray("interrupted");
    }
    void aRestartDoesNotApplyTheNoteOfAFailedTurn() {
        QFETCH(QByteArray, end);
        const QString old = thread();
        writing();
        QVERIFY(write(leader_, "Must not apply").value("ok").toBool());
        sql("CREATE TRIGGER stuck_team BEFORE UPDATE ON teams BEGIN "
            "SELECT RAISE(ABORT, 'stuck'); END");
        const int turns = fixture_->count(leader_, "turn.completed");
        touch(".end-handover", end);
        QTRY_VERIFY_WITH_TIMEOUT(fixture_->count(leader_, "turn.completed") > turns, 8000);
        fixture_->restart();
        sql("DROP TRIGGER stuck_team");
        QTRY_COMPARE_WITH_TIMEOUT(state(), handover::failed, 8000);
        QCOMPARE(thread(), old);
        QCOMPARE(fixture_->count(leader_, "session.context_reset"), 0);
    }

    void aRefusedTurnWhoseFailureCannotBeStoredIsStoredLater() {
        const QString old = thread();
        sql("CREATE TRIGGER stuck_turn BEFORE INSERT ON replay_events WHEN "
            "NEW.event_type = 'user.message' BEGIN SELECT RAISE(ABORT, 'no turn'); END");
        sql("CREATE TRIGGER stuck_failed BEFORE UPDATE ON teams WHEN "
            "instr(NEW.document, '\"state\":\"failed\"') > 0 BEGIN "
            "SELECT RAISE(ABORT, 'stuck'); END");
        QVERIFY(ask().value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(state(), handover::writing, 8000);
        QTest::qWait(2500);
        QCOMPARE(state(), handover::writing);
        sql("DROP TRIGGER stuck_failed");
        QTRY_COMPARE_WITH_TIMEOUT(state(), handover::failed, 8000);
        QCOMPARE(thread(), old);
    }

    void theNoteOpensTheNewContext() {
        const QString old = thread();
        QCOMPARE(write(leader_, "too early").value("error_code").toString(),
                 QStringLiteral("no_handover"));
        writing();
        QCOMPARE(record().value("source").toString(), handover::fromUser);
        QCOMPARE(ask().value("error_code").toString(), QStringLiteral("handover_pending"));
        QVERIFY(!write(developer_, "mine").value("ok").toBool());
        QVERIFY(write(leader_, "Waiting for T-7 from Developer 1.").value("ok").toBool());
        // The note is for the next context, not for clients.
        QVERIFY(!record().contains("note"));
        QCOMPARE(thread(), old);
        touch(".end-handover", "completed");
        QTRY_COMPARE_WITH_TIMEOUT(state(), handover::deliver, 8000);
        QVERIFY(thread().isEmpty());
        QCOMPARE(fixture_->count(leader_, "session.context_reset"), 1);
        mark();
        wake("Report");
        QVERIFY(given().contains("Waiting for T-7 from Developer 1."));
        QVERIFY(given().contains("was handed over"));
        QVERIFY(!thread().isEmpty() && thread() != old);
        QVERIFY(record().isEmpty());
        mark();
        wake("Again");
        QVERIFY(!given().contains("Waiting for T-7"));
    }

    void aBusyLeaderHandsOverWhenItsTurnEnds() {
        const QString old = thread();
        const int turns = fixture_->count(leader_, "turn.completed");
        QVERIFY(!fixture_->start("claude", "please hang", leader_).isEmpty());
        mark();
        QVERIFY(ask().value("ok").toBool());
        QTest::qWait(200);
        QCOMPARE(state(), handover::requested);
        QVERIFY(!given().contains("hands this conversation over"));
        QVERIFY(fixture_->host
                    ->handleCommand(agent_test::request("session.interrupt", {}, leader_, 1),
                                    "desktop-test")
                    .value("ok")
                    .toBool());
        QTRY_VERIFY_WITH_TIMEOUT(fixture_->count(leader_, "turn.completed") > turns, 8000);
        QTRY_COMPARE_WITH_TIMEOUT(state(), handover::writing, 8000);
        QCOMPARE(thread(), old);
    }

    void aTurnWithoutANoteKeepsTheContext_data() {
        QTest::addColumn<QByteArray>("status");
        QTest::addColumn<bool>("noted");
        QTest::newRow("no note") << QByteArray("completed") << false;
        QTest::newRow("failed") << QByteArray("failed") << true;
        QTest::newRow("stopped") << QByteArray("interrupted") << true;
    }

    void aTurnWithoutANoteKeepsTheContext() {
        QFETCH(QByteArray, status);
        QFETCH(bool, noted);
        const QString old = thread();
        writing();
        if (noted)
            QVERIFY(write(leader_, "Half a note").value("ok").toBool());
        touch(".end-handover", status);
        QTRY_COMPARE_WITH_TIMEOUT(state(), handover::failed, 8000);
        QVERIFY(!record().value("error").toString().isEmpty());
        QCOMPARE(thread(), old);
        mark();
        wake("Report");
        QCOMPARE(thread(), old);
        QVERIFY(!given().contains("Half a note"));
        // It can be asked again.
        writing();
    }

    void whatArrivesDuringTheHandoverIsForTheNewContext() {
        const QString old = thread();
        writing();
        mark();
        send(developer_, leader_, "Arrived meanwhile");
        QTest::qWait(300);
        QVERIFY(!given().contains("Arrived meanwhile"));
        QVERIFY(write(leader_, "The note").value("ok").toBool());
        touch(".end-handover", "completed");
        QTRY_VERIFY_WITH_TIMEOUT(given().contains("Arrived meanwhile"), 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(leader_), 8000);
        QVERIFY(given().contains("The note"));
        QVERIFY(thread() != old);
    }

    void aRestartKeepsTheNote_data() {
        QTest::addColumn<bool>("noted");
        QTest::newRow("after the note") << true;
        QTest::newRow("before the note") << false;
    }

    void aRestartKeepsTheNote() {
        QFETCH(bool, noted);
        const QString old = thread();
        writing();
        if (noted)
            QVERIFY(write(leader_, "Survives").value("ok").toBool());
        mark();
        fixture_->restart();
        if (noted) {
            QTRY_COMPARE_WITH_TIMEOUT(state(), handover::deliver, 8000);
            QVERIFY(thread().isEmpty());
            wake("Report");
            QVERIFY(given().contains("Survives"));
            QCOMPARE(fixture_->count(leader_, "session.context_reset"), 1);
        } else {
            // Asked again, on the context that was kept.
            QTRY_VERIFY_WITH_TIMEOUT(given().contains("hands this conversation over"), 8000);
            QCOMPARE(state(), handover::writing);
            QCOMPARE(thread(), old);
        }
    }

    void aLongNoteIsCutBetweenCharacters() {
        writing();
        // Three bytes each: the limit falls inside a character.
        QVERIFY(write(leader_, QString(8000, QChar(0x1EBF))).value("ok").toBool());
        const auto documents = fixture_->journal->teamDocuments();
        const QString note =
            documents.first().value("leader_handover").toObject().value("note").toString();
        QCOMPARE(note.size(), handover::maximumNoteBytes / 3);
        QVERIFY(!note.contains(QChar::ReplacementCharacter));
    }
};

QTEST_GUILESS_MAIN(TeamLeaderHandoverTest)
#include "TeamLeaderHandoverTest.moc"
