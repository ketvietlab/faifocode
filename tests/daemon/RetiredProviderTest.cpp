// The retired-provider contract (docs/retired-provider-contract.md), against the fixture the
// phone apps share. Only the scripted fake providers run; no quota is spent.
#include "AgentTestFixture.h"
#include "RetiredProviders.h"

#include <QDir>
#include <QTest>

using namespace agent_test;
namespace retired = faifocode::retired_providers;

namespace {

QJsonObject contract() {
    QFile file(QStringLiteral(FAIFOCODE_SOURCE_DIR "/tests/fixtures/provider-retired-v1.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

QJsonObject expected(const QString& kind) {
    return contract().value(kind).toObject().value("result").toObject();
}

QJsonObject team(const QString& developer) {
    return {{"leader", QJsonObject{{"provider", "claude"}, {"model", "opus"}}},
            {"developers",
             QJsonObject{{"count", 1},
                         {"provider", developer},
                         {"members", QJsonArray{QJsonObject{{"paths", QJsonArray{"apps/web"}}}}}}},
            {"reviewer", QJsonObject{{"provider", "claude"}, {"model", "sonnet"}}}};
}

} // namespace

class RetiredProviderTest final : public QObject {
    Q_OBJECT

  private:
    // A Cursor conversation made while Cursor was offered, then the engine of this version.
    struct Retired final {
        Fixture fixture;
        QString session;
        QString teamId;

        // `withTeam` also makes a team whose developer is Cursor, before it is retired.
        bool open(bool withTeam = false) {
            retired::list().clear();
            if (!fixture.open())
                return false;
            session = fixture.start(QStringLiteral("cursor"), QStringLiteral("hello"));
            if (session.isEmpty() || !QTest::qWaitFor([this] {
                    return fixture.count(session, QStringLiteral("turn.completed")) == 1;
                }))
                return false;
            if (withTeam) {
                const QJsonObject made =
                    command("team.create", {{"repository", fixture.directory.path()},
                                            {"name", "Checkout"},
                                            {"integration_branch", "integration"},
                                            {"merge_policy", "leader"},
                                            {"plan", team("cursor")}});
                teamId = made.value("team").toObject().value("id").toString();
                if (teamId.isEmpty())
                    return false;
            }
            retired::list() = {QStringLiteral("cursor")};
            fixture.cursor->stop();
            fixture.host.reset();
            fixture.cursor.reset();
            fixture.host = std::make_unique<SessionHost>(fixture.journal.get(), fixture.codex.get(),
                                                         fixture.claude.get());
            return true;
        }

        QJsonObject command(const QString& type, const QJsonObject& payload = {},
                            const QString& sessionId = {}) {
            return fixture.host->handleCommand(
                request(type, payload, sessionId, sessionId.isEmpty() ? -1 : 1), "desktop-test");
        }

        QJsonObject turn(const QString& sessionId, const QString& provider) {
            QJsonObject options{{"permission", "workspace-write"}};
            if (!provider.isEmpty())
                options.insert("provider", provider);
            return command("session.start_turn",
                           {{"worktree_path", fixture.directory.path()},
                            {"prompt", "again"},
                            {"options", options}},
                           sessionId);
        }
    };

    static QJsonObject catalog(SessionHost& host, const QString& sessionId) {
        QJsonObject result;
        QString failure = QStringLiteral("no answer");
        host.handleProviderQuery(
            QJsonObject{{"message_type", "provider.configuration_catalog"},
                        {"session_id", sessionId},
                        {"payload", QJsonObject{}}},
            [&result, &failure](const QJsonObject& reply, const QString& error) {
                result = reply;
                failure = error;
            });
        QTest::qWaitFor([&result] { return !result.isEmpty(); }, 30000);
        return failure.isEmpty() ? result : QJsonObject{};
    }

  private slots:
    void cleanup() { retired::list() = {QStringLiteral("cursor")}; }

    void theFixtureSaysWhatTheEngineSays() {
        QCOMPARE(contract().value("error_code").toString(), retired::errorCode());
        QCOMPARE(contract().value("retired_adapters").toArray(),
                 QJsonArray::fromStringList(retired::list()));
        QCOMPARE(expected("refusal_of_a_conversation"), retired::refusal("cursor", true));
        QCOMPARE(expected("refusal_without_a_conversation"), retired::refusal("cursor", false));
        for (const bool conversation : {true, false}) {
            const QString message = retired::message("cursor", conversation);
            QVERIFY(message.size() <= 300);
            QCOMPARE(message.toUtf8().size(), message.size());
        }
    }

    void nothingRunsForARetiredConversation() {
        Retired engine;
        QVERIFY(engine.open());
        const QString id = engine.session;
        const auto events = engine.fixture.events(id).size();
        const auto sessions = engine.fixture.journal->sessions().size();
        const QJsonObject refused = expected("refusal_of_a_conversation");

        QCOMPARE(engine.turn(id, {}), refused);
        QCOMPARE(engine.turn(id, "cursor"), refused);
        QCOMPARE(engine.command("session.steer", {{"prompt", "and this"}}, id), refused);
        // The relay answers a steer through the deferred path, with the same words.
        QJsonObject relayed;
        engine.fixture.host->handleCommandDeferred(
            request("session.steer", {{"prompt", "and this"}}, id, 1), "cloud-control-v2",
            [&relayed](const QJsonObject& result) { relayed = result; });
        QTRY_COMPARE(relayed, refused);
        QCOMPARE(engine.command("session.compact", {}, id), refused);
        QCOMPARE(engine.command("session.configuration.apply",
                                {{"expected_revision", 0}, {"model", "gpt-5"}}, id),
                 refused);
        QCOMPARE(engine.fixture.events(id).size(), events);
        QCOMPARE(engine.fixture.journal->sessions().size(), sessions);
    }

    void nothingNewStartsOnARetiredAgent() {
        Retired engine;
        QVERIFY(engine.open());
        const auto sessions = engine.fixture.journal->sessions().size();
        const QJsonObject refused = expected("refusal_without_a_conversation");

        QCOMPARE(engine.turn({}, "cursor"), refused);
        QCOMPARE(
            engine.command("session.prepare", {{"client_request_id", "one"},
                                               {"worktree_path", engine.fixture.directory.path()},
                                               {"options", QJsonObject{{"provider", "cursor"}}}}),
            refused);
        const QJsonObject created =
            engine.command("team.create", {{"repository", engine.fixture.directory.path()},
                                           {"name", "Checkout"},
                                           {"integration_branch", "integration"},
                                           {"execution_policy", "ask"},
                                           {"plan", team("cursor")}});
        QCOMPARE(created.value("error_code").toString(), retired::errorCode());
        QCOMPARE(engine.fixture.journal->sessions().size(), sessions);
    }

    void aTeamMadeWithCursorStillReads() {
        Retired engine;
        QVERIFY(engine.open(true));
        const auto sessions = engine.fixture.journal->sessions().size();
        const QJsonObject read = engine.command("team.get", {{"team_id", engine.teamId}});
        QVERIFY2(read.value("ok").toBool(), qPrintable(text(read)));
        QVERIFY2(text(read).contains("cursor"), qPrintable(text(read)));
        const QJsonObject added = engine.command("team.member.add", {{"team_id", engine.teamId},
                                                                     {"role", "developer"},
                                                                     {"name", "Nine"},
                                                                     {"provider", "cursor"}});
        QCOMPARE(added.value("error_code").toString(), retired::errorCode());
        QCOMPARE(engine.fixture.journal->sessions().size(), sessions);
    }

    void aRetiredConversationStillReadsAndMoves() {
        Retired engine;
        QVERIFY(engine.open());
        const QString id = engine.session;

        QJsonObject status;
        engine.fixture.host->handleProviderQuery(
            QJsonObject{{"message_type", "provider.runtime_status"}, {"payload", QJsonObject{}}},
            [&status](const QJsonObject& reply, const QString&) { status = reply; });
        QTRY_VERIFY_WITH_TIMEOUT(!status.isEmpty(), 30000);
        for (const QJsonValue& entry : status.value("providers").toArray())
            QVERIFY(entry.toObject().value("provider").toString() != "cursor");

        const QJsonObject listed = engine.command("session.list");
        QVERIFY2(text(listed).contains(id), qPrintable(text(listed)));

        const QJsonObject merged = catalog(*engine.fixture.host, id);
        QVERIFY(!merged.isEmpty());
        const QJsonObject read =
            engine.command("session.configuration.read",
                           {{"provider_catalog", merged.value("catalog").toArray()}}, id);
        const QJsonObject wanted =
            contract().value("configuration_read_of_a_retired_conversation").toObject();
        for (auto field = wanted.constBegin(); field != wanted.constEnd(); ++field)
            QCOMPARE(read.value(field.key()), field.value());
        const QJsonArray agents = read.value("agent_models").toArray();
        QVERIFY(!agents.isEmpty());
        for (const QJsonValue& model : agents)
            QVERIFY(model.toObject().value("provider").toString() != "cursor");
        for (const QJsonValue& model :
             engine.fixture.host->newConversationConfiguration(merged.value("catalog").toArray())
                 .value("models")
                 .toArray())
            QVERIFY(model.toObject().value("provider").toString() != "cursor");

        const QJsonObject moved = engine.turn(id, "claude");
        QVERIFY2(moved.value("ok").toBool(), qPrintable(text(moved)));
        QTRY_COMPARE(engine.fixture.count(id, "turn.completed"), 2);
        QCOMPARE(engine.command("session.configuration.read", {}, id).value("adapter").toString(),
                 QStringLiteral("claude"));
    }
};

QTEST_GUILESS_MAIN(RetiredProviderTest)
#include "RetiredProviderTest.moc"
