// Which agent each role of a team starts on (ADR 0114), from the fixture the phone apps share,
// and what a change of provider fills in the chooser. Run with QT_QPA_PLATFORM=offscreen.
#include "teams/TeamAgentRules.h"
#include "FaifoProfile.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "RetiredProviders.h"

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QtTest>

using namespace faifocode;

namespace {

QJsonArray cases() {
    QFile file(QStringLiteral(FAIFOCODE_SOURCE_DIR "/tests/fixtures/team-role-agents-v1.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object().value("cases").toArray();
}

QString text(const TeamAgent& agent) {
    return QStringLiteral("%1 %2 %3").arg(agent.provider, agent.model, agent.effort);
}

QString text(const QJsonValue& value) {
    const QJsonObject agent = value.toObject();
    return text(TeamAgent{agent.value("provider").toString(), agent.value("model").toString(),
                          agent.value("effort").toString()});
}

QVariantList modelsNamed(const QString& name) {
    for (const QJsonValue& value : cases())
        if (value.toObject().value("name").toString() == name)
            return value.toObject().value("models").toArray().toVariantList();
    return {};
}

} // namespace

class TeamAgentRulesTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    }

    void eachRoleStartsOnItsAgent_data() {
        QTest::addColumn<QJsonObject>("expected");
        QTest::addColumn<QVariantList>("models");
        QTest::addColumn<bool>("fullAccess");
        QTest::addColumn<QStringList>("retired");
        const QJsonArray all = cases();
        QVERIFY(all.size() > 15);
        for (const QJsonValue& value : all) {
            const QJsonObject item = value.toObject();
            QTest::newRow(qPrintable(item.value("name").toString()))
                << item.value("expected").toObject()
                << item.value("models").toArray().toVariantList()
                << item.value("fullAccess").toBool()
                << (item.contains("retired") ? item.value("retired").toVariant().toStringList()
                                             : QStringList{"cursor"});
        }
    }
    void eachRoleStartsOnItsAgent() {
        QFETCH(QJsonObject, expected);
        QFETCH(QVariantList, models);
        QFETCH(bool, fullAccess);
        QFETCH(QStringList, retired);
        const QStringList offered = retired_providers::list();
        const auto restore = qScopeGuard([&] { retired_providers::list() = offered; });
        retired_providers::list() = retired;
        const auto defaults = team_agents::defaults(models, fullAccess);
        QCOMPARE(text(defaults.leader), text(expected.value("leader")));
        QCOMPARE(text(defaults.developer), text(expected.value("developer")));
        QCOMPARE(text(defaults.reviewer), text(expected.value("reviewer")));
    }

    void anotherProviderFillsTheMembersRole() {
        const QVariantList models = modelsNamed("claude and codex");
        QVERIFY(!models.isEmpty());
        TeamAgentChooser chooser(models, {"claude", "sonnet", "medium"}, AgentChoice::member,
                                 nullptr, TeamAgentRole::developer);
        chooser.providers()->setCurrentIndex(chooser.providers()->findData("codex"));
        QCOMPARE(text(chooser.agent()), QStringLiteral("codex gpt-6.1-terra medium"));
    }

    // Change provider, of a team and of a conversation, names no role.
    void changeProviderStartsOnTheProvidersDefault() {
        const QVariantList models = modelsNamed("claude and codex");
        QVERIFY(!models.isEmpty());
        TeamAgentChooser chooser(models, {"claude", "opus", "medium"}, AgentChoice::team);
        chooser.providers()->setCurrentIndex(chooser.providers()->findData("codex"));
        QCOMPARE(text(chooser.agent()), QStringLiteral("codex gpt-6.3-astra medium"));
        QCOMPARE(text(team_agents::defaultFor(models, "codex")),
                 QStringLiteral("codex gpt-6.3-astra medium"));
    }

    // Only "-fast" efforts: a role names none, Change provider keeps the list's own.
    void aRoleNeverStartsOnAFastEffort() {
        const auto model = [](const QString& id, const QStringList& efforts) {
            QVariantList supported;
            for (const QString& effort : efforts)
                supported.append(QVariantMap{{"reasoningEffort", effort}});
            return QVariantMap{{"provider", "codex"},
                               {"model", id},
                               {"defaultReasoningEffort", efforts.first()},
                               {"supportedReasoningEfforts", supported}};
        };
        const QVariantList models{model("gpt-6-terra", {"low-fast", "high-fast"}),
                                  model("gpt-6-sol", {"low-fast", "high"})};
        TeamAgentChooser chooser(models, {}, AgentChoice::member, nullptr,
                                 TeamAgentRole::developer);
        QCOMPARE(text(chooser.agent()), QStringLiteral("codex gpt-6-terra "));
        chooser.modelSelect()->setCurrentIndex(chooser.modelSelect()->findData("gpt-6-sol"));
        QCOMPARE(text(chooser.agent()), QStringLiteral("codex gpt-6-sol high"));
        chooser.modelSelect()->setCurrentIndex(chooser.modelSelect()->findData("gpt-6-terra"));
        QCOMPARE(text(chooser.agent()), QStringLiteral("codex gpt-6-terra "));
        chooser.setModels(models);
        QCOMPARE(text(chooser.agent()), QStringLiteral("codex gpt-6-terra "));

        TeamAgentChooser change(models, {"codex", "gpt-6-terra", ""}, AgentChoice::team);
        QCOMPARE(text(change.agent()), QStringLiteral("codex gpt-6-terra low-fast"));
    }

    // A chosen model that left the list gives way to the role's model of the same provider.
    void aChosenModelThatLeftTakesTheRolesModel() {
        const QVariantList models = modelsNamed("claude and codex");
        QHash<QString, TeamAgent> agents{{"developer", {"codex", "gpt-4", "high"}}};
        team_agents::follow(agents, {"developer"}, models, false);
        QCOMPARE(text(agents.value("developer")), QStringLiteral("codex gpt-6.1-terra medium"));
    }
};

QTEST_MAIN(TeamAgentRulesTest)
#include "TeamAgentRulesTest.moc"
