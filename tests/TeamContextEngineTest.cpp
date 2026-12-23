// New team and a team's Context… settings against a real engine: the desktop's dialogs send to a
// SessionHost with its journal, and scripted fake providers stand in for the agents. No provider
// is started. With an engine from before teams.context_limits/1 the dialogs must say so and
// still create and change the team; both kinds of engine are read from what the build has.
#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "FaifoTextField.h"
#include "daemon/AgentTestFixture.h"
#include "protocol/DaemonProtocol.h"
#include "teams/NewTeamForm.h"
#include "teams/TeamContextLimitField.h"
#include "teams/TeamContextSettings.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMembersFields.h"

#include <QApplication>
#include <QPointer>
#include <QStandardPaths>
#include <QtTest>

using namespace faifocode;
using team_context::Kind;

namespace {

const QVariantList models{
    QVariantMap{
        {"provider", "claude"}, {"model", "opus"}, {"displayName", "Opus"}, {"isDefault", true}},
    QVariantMap{
        {"provider", "codex"}, {"model", "gpt-5"}, {"displayName", "GPT-5"}, {"isDefault", true}}};

void type(TeamContextLimitField* limit, const QString& number) {
    limit->choice()->setCurrentIndex(limit->choice()->count() - 1);
    limit->field()->setText(number);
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
    std::unique_ptr<agent_test::Fixture> engine_;
    std::unique_ptr<TeamDirectory> teams_;
    std::unique_ptr<QWidget> window_;
    bool limits_{false};
    QString refused_;

    QJsonObject ask(const QString& type, const QJsonObject& payload) {
        return engine_->host->handleCommand(agent_test::request(type, payload),
                                            QStringLiteral("desktop-test"));
    }

    // What the engine keeps, asked again rather than taken from an earlier answer.
    QJsonObject kept() {
        const QJsonArray all = ask(QStringLiteral("team.list"), {}).value("teams").toArray();
        return all.isEmpty() ? QJsonObject{} : all.first().toObject();
    }

    faifo::Dialog* newTeam() {
        auto* dialog =
            NewTeamForm::present(window_.get(), teams_.get(), engine_->directory.path(), models);
        dialog->findChild<NewTeamForm*>()->nameField()->setText("Checkout");
        return dialog;
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
        limits_ = daemon::protocol::features(daemon::protocol::currentMinor)
                      .contains(QStringLiteral("teams.context_limits/1"));
    }

    void init() {
        refused_.clear();
        engine_ = std::make_unique<agent_test::Fixture>();
        QVERIFY(engine_->open());
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport([this](const QString& type, const QJsonObject& payload,
                                    TeamDirectory::Reply reply) {
            const QJsonObject answer = ask(type, payload);
            const bool ok = answer.value("ok").toBool();
            if (!ok)
                refused_ = agent_test::text(answer);
            if (reply)
                reply(answer, ok ? QString{} : answer.value("error_message").toString("refused"));
        });
        teams_->setContextLimitsSupported(limits_);
        teams_->setAvailable(true);
        window_ = std::make_unique<QWidget>();
        window_->resize(1280, 900);
        window_->show();
    }

    void cleanup() {
        window_.reset();
        teams_.reset();
        engine_.reset();
    }

    // Untouched, a new team starts with the leader at 150,000 and the others on Native.
    void aNewTeamHasTheDefaults() {
        QPointer<faifo::Dialog> dialog = newTeam();
        dialog->findChild<faifo::Button*>("teamCreateButton")->click();
        QVERIFY2(refused_.isEmpty(), qPrintable(refused_));
        QTRY_VERIFY(!dialog);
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
        dialog->findChild<faifo::Button*>("teamCreateButton")->click();
        QVERIFY2(refused_.isEmpty(), qPrintable(refused_));
        QTRY_VERIFY(!dialog);
        const QJsonObject team = kept();
        QCOMPARE(team.value("leader_compact_tokens"), QJsonValue(0));
        QCOMPARE(team.value("context_reset_tokens"), QJsonValue(175'000));
        QCOMPARE(team.value("reviewer_compact_tokens"), QJsonValue(200'000));
    }

    // Changed in Context…, kept over an engine restart, and shown when it opens again.
    void contextSettingsAreKept() {
        QPointer<faifo::Dialog> dialog = newTeam();
        dialog->findChild<faifo::Button*>("teamCreateButton")->click();
        QVERIFY2(refused_.isEmpty(), qPrintable(refused_));
        QTRY_VERIFY(!dialog);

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
        dialog->findChild<faifo::Button*>("teamContextSave")->click();
        QVERIFY2(refused_.isEmpty(), qPrintable(refused_));
        QTRY_VERIFY(!dialog);

        engine_->restart();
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
        dialog->reject();
    }
};

QTEST_MAIN(TeamContextEngineTest)
#include "TeamContextEngineTest.moc"
