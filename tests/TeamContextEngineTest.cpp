// New team and a team's Context… settings against a real faifoengine process, over the socket and
// the client the app uses. The engine has its own data folder, and scripted fake providers stand
// in for the agents, so no provider is reached. With an engine from before
// teams.context_limits/1 the dialogs must say so and still create and change the team: name one
// in FAIFOCODE_TEAM_CONTEXT_ENGINE to run this against it.
#include "DaemonClient.h"
#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "FaifoTextField.h"
#include "daemon/AgentTestFixture.h"
#include "teams/NewTeamForm.h"
#include "teams/TeamContextLimitField.h"
#include "teams/TeamContextSettings.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMembersFields.h"

#include <QApplication>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QUuid>
#include <QtTest>

using namespace faifocode;
using team_context::Kind;

namespace {

const QVariantList models{
    QVariantMap{
        {"provider", "claude"}, {"model", "opus"}, {"displayName", "Opus"}, {"isDefault", true}},
    QVariantMap{
        {"provider", "codex"}, {"model", "gpt-5"}, {"displayName", "GPT-5"}, {"isDefault", true}}};

// By key, since the field reports only what is typed: Save turns on by it.
void type(TeamContextLimitField* limit, const QString& number) {
    limit->choice()->setCurrentIndex(limit->choice()->count() - 1);
    limit->field()->selectAll();
    QTest::keyClicks(limit->field(), number);
}

void choose(TeamContextLimitField* limit, const QString& label) {
    const int index = limit->choice()->findText(label);
    QVERIFY2(index >= 0, qPrintable(label));
    limit->choice()->setCurrentIndex(index);
}

} // namespace

class TeamContextEngineTest final : public QObject {
    Q_OBJECT

  private:
    std::unique_ptr<QTemporaryDir> folder_;
    std::unique_ptr<QProcess> engine_;
    std::unique_ptr<remote::DaemonClient> client_;
    std::unique_ptr<TeamDirectory> teams_;
    std::unique_ptr<QWidget> window_;
    bool limits_{false};
    QString refused_;

    QString file(const QString& name) const { return folder_->filePath(name); }
    QString repository() const { return file(QStringLiteral("shop")); }

    // Starts the engine and connects the app's client to it, as a window does.
    void startEngine() {
        const QString program =
            qEnvironmentVariable("FAIFOCODE_TEAM_CONTEXT_ENGINE", FAIFOCODE_TEST_DAEMON);
        const QString missing = file(QStringLiteral("no-agent"));
        // The one of the last run would let the client in before the engine is up.
        QFile::remove(file("data/daemon/local.token"));
        engine_ = std::make_unique<QProcess>();
        engine_->setProcessChannelMode(QProcess::ForwardedErrorChannel);
        engine_->start(program, {"--codex", file(fixtureName("fake-codex")), "--claude",
                                 file(fixtureName("fake-claude")), "--cursor", missing, "--copilot",
                                 missing, "--antigravity", missing});
        QVERIFY2(engine_->waitForStarted(), qPrintable(program));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(file("data/daemon/local.token")), 20'000);
        client_ = std::make_unique<remote::DaemonClient>();
        QTRY_VERIFY_WITH_TIMEOUT(client_->isReady(), 20'000);
        limits_ = client_->hasFeature(QStringLiteral("teams.context_limits/1"));
        qInfo("engine %s the limits", limits_ ? "with" : "without");
    }

    void stopEngine() {
        client_.reset();
        if (engine_ && engine_->state() != QProcess::NotRunning) {
            engine_->terminate();
            if (!engine_->waitForFinished(5'000)) {
                engine_->kill();
                engine_->waitForFinished(5'000);
            }
        }
        engine_.reset();
    }

    // What the engine keeps, asked again rather than taken from an earlier answer.
    QJsonObject kept() {
        QJsonObject answer;
        bool answered = false;
        client_->call(QStringLiteral("team.list"), {}, {}, -1,
                      [&](const QJsonObject& result, const QString&) {
                          answer = result;
                          answered = true;
                      });
        if (!QTest::qWaitFor([&] { return answered; }, 10'000))
            qFatal("team.list has no answer");
        return answer.value("teams").toArray().first().toObject();
    }

    // Create, Save: the dialog closes once the engine has accepted what it sent.
    void send(const QPointer<faifo::Dialog>& dialog, const char* button) {
        refused_.clear();
        dialog->findChild<faifo::Button*>(button)->click();
        QTRY_VERIFY_WITH_TIMEOUT(!dialog || !refused_.isEmpty(), 20'000);
        QVERIFY2(refused_.isEmpty(), qPrintable(refused_));
        QTRY_VERIFY(!dialog);
    }

    faifo::Dialog* newTeam() {
        auto* dialog = NewTeamForm::present(window_.get(), teams_.get(), repository(), models);
        dialog->findChild<NewTeamForm*>()->nameField()->setText("Checkout");
        return dialog;
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
        QSettings::setDefaultFormat(QSettings::IniFormat);
    }

    void init() {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty())
            QSKIP("git is not installed");
#if defined(Q_OS_WIN)
        folder_ = std::make_unique<QTemporaryDir>();
        const QString socket = "kp-context-" + QUuid::createUuid().toString(QUuid::Id128);
#else
        // Short enough for a Unix socket's path.
        folder_ = std::make_unique<QTemporaryDir>("/tmp/kp-context-XXXXXX");
        const QString socket = file("socket");
#endif
        QVERIFY(folder_->isValid());
        // The engine inherits these, so it and the client share this test's folder only.
        qputenv("FAIFOCODE_DAEMON_DATA_DIR", file("data").toUtf8());
        qputenv("FAIFOCODE_DAEMON_SOCKET", socket.toUtf8());
        qputenv("FAIFOCODE_DAEMON_STATE", file("data/daemon/journal.sqlite3").toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", file("data/daemon/local.token").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, file("settings"));
        QVERIFY(writeFakeCodex(file(fixtureName("fake-codex")), file("codex.log")));
        QVERIFY(writeFakeClaude(file(fixtureName("fake-claude")), file("claude.log")));
        QCOMPARE(QProcess::execute("git", {"init", "--quiet", repository()}), 0);

        startEngine();
        if (QTest::currentTestFailed())
            return;
        teams_ = std::make_unique<TeamDirectory>();
        // As MainWindow::setupTeams joins them.
        teams_->setTransport(
            [this](const QString& type, const QJsonObject& payload, TeamDirectory::Reply reply) {
                client_->call(type, payload, {}, -1,
                              [this, reply](const QJsonObject& result, const QString& error) {
                                  if (!error.isEmpty())
                                      refused_ = error + ' ' + agent_test::text(result);
                                  if (reply)
                                      reply(result, error);
                              });
            });
        teams_->setContextLimitsSupported(limits_);
        teams_->setAvailable(true);
        window_ = std::make_unique<QWidget>();
        window_->resize(1280, 900);
        window_->show();
    }

    void cleanup() {
        window_.reset();
        stopEngine();
        teams_.reset();
        folder_.reset();
    }

    // Untouched, a new team starts with the leader at 150,000 and the others on Native.
    void aNewTeamHasTheDefaults() {
        QPointer<faifo::Dialog> dialog = newTeam();
        send(dialog, "teamCreateButton");
        if (QTest::currentTestFailed())
            return;
        const QJsonObject team = kept();
        QCOMPARE(team.value("name").toString(), QStringLiteral("Checkout"));
        QCOMPARE(team.value("context_reset_turns"), QJsonValue(12));
        QCOMPARE(team.value("context_reset_idle_minutes"), QJsonValue(60));
        if (!limits_)
            return;
        QCOMPARE(team.value("leader_compact_tokens"), QJsonValue(150'000));
        QCOMPARE(team.value("context_reset_tokens"), QJsonValue(0));
        QCOMPARE(team.value("reviewer_compact_tokens"), QJsonValue(0));
    }

    void aNewTeamKeepsTheChosenLimits() {
        QPointer<faifo::Dialog> dialog = newTeam();
        auto* members = dialog->findChild<TeamMembersFields*>();
        if (!limits_) {
            for (const char* role : {"leader", "developer", "reviewer"}) {
                QVERIFY(!members->limit(role)->isEnabled());
                QCOMPARE(members->limit(role)->choice()->currentText(),
                         QStringLiteral("Not available"));
            }
            return;
        }
        choose(members->limit("leader"), "Native");
        type(members->limit("developer"), "175,000");
        choose(members->limit("reviewer"), "200,000 tokens");
        send(dialog, "teamCreateButton");
        if (QTest::currentTestFailed())
            return;
        const QJsonObject team = kept();
        QCOMPARE(team.value("leader_compact_tokens"), QJsonValue(0));
        QCOMPARE(team.value("context_reset_tokens"), QJsonValue(175'000));
        QCOMPARE(team.value("reviewer_compact_tokens"), QJsonValue(200'000));
    }

    // Changed in Context…, kept over an engine restart, and shown when it opens again.
    void contextSettingsAreKept() {
        QPointer<faifo::Dialog> dialog = newTeam();
        send(dialog, "teamCreateButton");
        if (QTest::currentTestFailed())
            return;

        dialog = teamContextSettings(window_.get(), teams_.get(), kept());
        auto* form = dialog->findChild<TeamContextForm*>();
        QCOMPARE(form->limit(Kind::Leader)->isEnabled(), limits_);
        QCOMPARE(form->limit(Kind::Reviewer)->isEnabled(), limits_);
        if (limits_) {
            choose(form->limit(Kind::Leader), "300,000 tokens");
            type(form->limit(Kind::Reviewer), "125000");
        }
        choose(form->limit(Kind::Developer), "200,000 tokens");
        type(form->limit(Kind::Turns), "30");
        choose(form->limit(Kind::Idle), "Off");
        send(dialog, "teamContextSave");
        if (QTest::currentTestFailed())
            return;

        // A new process reads the same data folder; the team directory asks through a new client.
        stopEngine();
        startEngine();
        if (QTest::currentTestFailed())
            return;
        const QJsonObject team = kept();
        QCOMPARE(team.value("context_reset_tokens"), QJsonValue(200'000));
        QCOMPARE(team.value("context_reset_turns"), QJsonValue(30));
        QCOMPARE(team.value("context_reset_idle_minutes"), QJsonValue(0));
        if (limits_) {
            QCOMPARE(team.value("leader_compact_tokens"), QJsonValue(300'000));
            QCOMPARE(team.value("reviewer_compact_tokens"), QJsonValue(125'000));
        }

        dialog = teamContextSettings(window_.get(), teams_.get(), team);
        form = dialog->findChild<TeamContextForm*>();
        const team_context::Limits shown = form->draft();
        for (const Kind kind : team_context::order)
            if (team_context::supported(team, kind))
                QCOMPARE(shown[kind], team.value(team_context::rules(kind).key).toInt());
        QVERIFY(form->changes().isEmpty());

        // Restore defaults is a draft like any other: kept once Save sends it.
        dialog->findChild<faifo::Button*>("teamContextDefaults")->click();
        send(dialog, "teamContextSave");
        if (QTest::currentTestFailed())
            return;
        const QJsonObject standard = kept();
        QCOMPARE(standard.value("context_reset_turns"), QJsonValue(12));
        QCOMPARE(standard.value("context_reset_idle_minutes"), QJsonValue(60));
        if (limits_) {
            QCOMPARE(standard.value("leader_compact_tokens"), QJsonValue(150'000));
            QCOMPARE(standard.value("context_reset_tokens"), QJsonValue(0));
            QCOMPARE(standard.value("reviewer_compact_tokens"), QJsonValue(0));
        }
    }

    // The reset rule is set elsewhere, so the dialog reads it from the engine and a save keeps it.
    void theResetRuleIsReadFromTheEngine() {
        QPointer<faifo::Dialog> dialog = newTeam();
        send(dialog, "teamCreateButton");
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(team_context::reset(kept()), team_context::Reset::TaskAndLimits);
        for (const auto& [rule, read] : {std::pair("threshold", team_context::Reset::Limits),
                                         std::pair("never", team_context::Reset::Never)}) {
            bool answered = false;
            QString failure;
            client_->call(QStringLiteral("team.update"),
                          {{"team_id", kept().value("id")}, {"context_reset", rule}}, {}, -1,
                          [&](const QJsonObject&, const QString& error) {
                              failure = error;
                              answered = true;
                          });
            QTRY_VERIFY_WITH_TIMEOUT(answered, 10'000);
            QCOMPARE(failure, QString{});
            const QJsonObject team = kept();
            QCOMPARE(team_context::reset(team), read);
            dialog = teamContextSettings(window_.get(), teams_.get(), team);
            type(dialog->findChild<TeamContextForm*>()->limit(Kind::Turns),
                 read == team_context::Reset::Never ? "40" : "30");
            send(dialog, "teamContextSave");
            if (QTest::currentTestFailed())
                return;
            QCOMPARE(team_context::reset(kept()), read);
        }
    }
};

QTEST_MAIN(TeamContextEngineTest)
#include "TeamContextEngineTest.moc"
