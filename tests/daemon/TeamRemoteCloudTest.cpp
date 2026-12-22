// ADR 0116: team commands from paired phones at the cloud layer. The associated data matches
// the contract's vectors, the result opens only with the requesting phone's key and carries
// no team content the relay can read, the scope and the pairing are checked, changes are
// audited with their team, and the heartbeat advertises the capability. The relay is an
// in-memory fake; credentials are in memory; no real provider is started.
#include "AgentTestFixture.h"
#include "cloud-privacy/CloudPrivacyTestAccess.h"
#include "cloud-privacy/FakeTransport.h"
#include "cloud-privacy/MemoryCredentials.h"
#include "cloud/CloudCrypto.h"
#include "cloud/RemoteAudit.h"

#include <QFile>
#include <QFileInfo>
#include <QPair>
#include <QProcess>
#include <QStandardPaths>
#include <QTest>

using namespace agent_test;
using Access = faifocode::daemon::CloudPrivacyTestAccess;
using faifocode::daemon::CloudControlClient;
using faifocode::daemon::CloudCrypto;
using faifocode::daemon::CredentialStore;

namespace {

QJsonObject contract() {
    QFile file(QStringLiteral(FAIFOCODE_TEST_FIXTURES "/team-remote-v1.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

void git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git", arguments);
    QVERIFY(process.waitForFinished(15000));
    QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
}

// As the relay hands a claimed command to the daemon.
QJsonObject claimed(QJsonObject request, const QString& owner) {
    request.insert("sessionId", "");
    request.insert("sessionGeneration", 0);
    request.insert("ownerSubjectId", owner);
    request.insert("attempt", 1);
    return request;
}

struct Relay final {
    Fixture fixture;
    r03::Transport transport;
    std::unique_ptr<CloudControlClient> client;
    CredentialStore phoneStore{"team-phone"};
    QJsonObject phoneKeys;
    QString team;
    QString leader;
    QString developer;

    bool open() {
        r03::resetCredentials();
        if (!fixture.open())
            return false;
        client = std::make_unique<CloudControlClient>(fixture.journal.get(), fixture.host.get());
        Access::configure(*client, transport);
        Access::machineKeyVersion(*client, 1);
        phoneKeys = CloudCrypto(&phoneStore).publicKeys();
        return !phoneKeys.isEmpty();
    }

    QByteArray phoneAgreementKey() const {
        return CloudCrypto::fromBase64Url(phoneKeys.value("agreementPublicKey").toString());
    }

    QJsonObject command(const QString& id, const QString& kind, const QString& capability) const {
        return {{"id", id},
                {"kind", kind},
                {"capability", capability},
                {"attempt", 1},
                {"idempotencyKey", "phone-action-" + id},
                {"workspaceId", "workspace-synthetic"},
                {"machineId", "machine-synthetic"},
                {"sessionId", ""},
                {"sessionGeneration", 0},
                {"ownerSubjectId", "owner-synthetic"},
                {"content", QJsonObject{{"recipientDeviceId", "machine-synthetic"},
                                        {"recipientKeyVersion", 1},
                                        {"senderDeviceId", "team-phone"},
                                        {"senderKeyVersion", 1}}}};
    }

    // The acknowledgement the relay received for `id`, or an empty object.
    QJsonObject acknowledgement(const QString& id) const {
        const QString path = QStringLiteral("/v2/commands/%1/ack").arg(id);
        for (qsizetype index = 0; index < transport.requests.size(); ++index)
            if (transport.requests.at(index).url().path() == path)
                return QJsonDocument::fromJson(transport.bodies.at(index)).object();
        return {};
    }

    QByteArray acknowledgementBytes(const QString& id) const {
        const QString path = QStringLiteral("/v2/commands/%1/ack").arg(id);
        for (qsizetype index = 0; index < transport.requests.size(); ++index)
            if (transport.requests.at(index).url().path() == path)
                return transport.bodies.at(index);
        return {};
    }

    // Runs the command and opens its result as the phone does.
    QJsonObject run(const QJsonObject& command, const QJsonObject& payload) {
        const QString id = command.value("id").toString();
        Access::teamCommand(*client, command, payload, phoneAgreementKey());
        [&] { QTRY_VERIFY_WITH_TIMEOUT(!acknowledgement(id).isEmpty(), 10000); }();
        return opened(command);
    }

    // The acknowledged result of `command` as the phone's keys open it; empty if they cannot.
    QJsonObject opened(const QJsonObject& command) {
        const QString id = command.value("id").toString();
        const QJsonObject ack = acknowledgement(id);
        const QJsonObject sealed = ack.value("encryptedResult").toObject();
        const QJsonObject shell{{"keyId", sealed.value("keyId")},
                                {"keyEpoch", sealed.value("keyEpoch")},
                                {"senderDeviceId", sealed.value("senderDeviceId")},
                                {"senderKeyVersion", sealed.value("senderKeyVersion")}};
        const QByteArray aad =
            Access::resultAad(*client, command, 1, ack.value("status").toString(),
                              ack.value("resultCode").toString(), shell);
        const QByteArray macSigning = CloudCrypto::fromBase64Url(
            Access::crypto(*client).publicKeys().value("signingPublicKey").toString());
        QString error;
        const QByteArray plaintext =
            CloudCrypto(&phoneStore)
                .decryptSealedAs(sealed, aad, macSigning, id, "team-result:" + id, &error);
        return QJsonDocument::fromJson(plaintext).object();
    }

    bool createTeam(const QString& reviewerProvider = QStringLiteral("claude")) {
        const QString repository = fixture.directory.filePath("shop");
        QDir().mkpath(repository);
        git(repository, {"init", "-q", "-b", "integration"});
        git(repository, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                         "--allow-empty", "-m", "start"});
        QJsonObject payload{
            {"repository", repository},
            {"name", "Secret shop"},
            {"goal", "A goal the relay never reads"},
            {"integration_branch", "integration"},
            {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                 {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                 {"reviewer", QJsonObject{{"provider", reviewerProvider}}}}}};
        if (reviewerProvider == QStringLiteral("codex")) {
            payload.insert("execution_policy", "full");
            payload.insert("risk_acknowledged", true);
        }
        const QJsonObject created =
            fixture.host->handleCommand(request("team.create", payload), "desktop-test");
        team = created.value("team").toObject().value("id").toString();
        for (const QJsonValue& value :
             created.value("team").toObject().value("members").toArray()) {
            if (value.toObject().value("role") == QJsonValue("leader"))
                leader = value.toObject().value("session_id").toString();
            if (value.toObject().value("role") == QJsonValue("developer"))
                developer = value.toObject().value("session_id").toString();
        }
        return !team.isEmpty();
    }

    qint64 revision() const {
        return fixture.host->teamMetadata().value(developer).value("revision").toInteger();
    }
};

} // namespace

class TeamRemoteCloudTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // §2: the associated data of a team command and of its result, as the contract's vectors.
    void theAssociatedDataMatchesTheContract() {
        const QJsonObject fixtureJson = contract();
        QVERIFY(!fixtureJson.isEmpty());
        Relay relay;
        QVERIFY(relay.open());
        for (const QString& name :
             {QStringLiteral("snapshot"), QStringLiteral("answeredDecision"),
              QStringLiteral("refusal"), QStringLiteral("createAssociatedData")}) {
            const QJsonObject entry = fixtureJson.value(name).toObject();
            const QJsonObject command = claimed(entry.value("request").toObject(),
                                                entry.value("ownerSubjectId").toString());
            QCOMPARE(QString::fromUtf8(Access::commandAad(*relay.client, command)),
                     entry.value("associatedData").toString());
            const QJsonObject sealed = entry.value("sealedResult").toObject();
            if (sealed.isEmpty())
                continue;
            const QString code =
                entry.value("resultCode").toString(name == "snapshot" ? "ok" : QString{});
            const QString status = entry.value("status").toString(
                code == QStringLiteral("ok") ? "completed" : "rejected");
            QCOMPARE(QString::fromUtf8(Access::resultAad(
                         *relay.client, command, 1, status, code,
                         {{"keyId", sealed.value("keyId")},
                          {"keyEpoch", sealed.value("keyEpoch")},
                          {"senderDeviceId", sealed.value("senderDeviceId")},
                          {"senderKeyVersion", sealed.value("senderKeyVersion")}})),
                     sealed.value("associatedData").toString());
        }
    }

    // §2, §5: the result is sealed to the phone that asked; the relay reads only the outcome.
    void theResultOpensOnlyForThePhoneAndHidesTheTeam() {
        Relay relay;
        QVERIFY(relay.open());
        QVERIFY(relay.createTeam());
        const QJsonObject command = relay.command("team-read-1", "team.list", "teams.read");
        const QJsonObject result = relay.run(command, {});
        QVERIFY2(result.value("ok").toBool(), qPrintable(text(result)));
        QCOMPARE(result.value("teams").toArray().first().toObject().value("name"),
                 QJsonValue("Secret shop"));
        const QJsonObject sealed =
            relay.acknowledgement("team-read-1").value("encryptedResult").toObject();
        QCOMPARE(sealed.value("keyId"), QJsonValue("team-result:team-read-1"));
        QCOMPARE(sealed.value("recipientDeviceId"), QJsonValue("team-phone"));
        QCOMPARE(sealed.value("senderDeviceId"), QJsonValue("machine-synthetic"));
        // Another device's key does not open it.
        CredentialStore otherStore("other-phone");
        (void)CloudCrypto(&otherStore).publicKeys();
        QVERIFY(CloudCrypto(&otherStore)
                    .decryptSealedAs(sealed, "x", "x", "team-read-1", "team-result:team-read-1")
                    .isEmpty());

        // A change: what the relay receives holds no team content.
        const QJsonObject change = relay.command("team-write-1", "team.update", "teams.write");
        const QJsonObject paused = relay.run(
            change,
            {{"team_id", relay.team}, {"paused", true}, {"expected_revision", relay.revision()}});
        QVERIFY2(paused.value("ok").toBool(), qPrintable(text(paused)));
        for (const QString& id : {QStringLiteral("team-read-1"), QStringLiteral("team-write-1")}) {
            const QByteArray bytes = relay.acknowledgementBytes(id);
            QVERIFY(!bytes.isEmpty());
            for (const QByteArray& secret :
                 {QByteArray("Secret shop"), QByteArray("A goal the relay never reads"),
                  QByteArray("integration"), relay.developer.toUtf8(), QByteArray("\"team\""),
                  QByteArray("paused")})
                QVERIFY2(!bytes.contains(secret), secret.constData());
        }
    }

    // §5: a command outside this Mac's owner, capability or mailbox is refused, as is a
    // device that is not, or no longer, paired here.
    void aReviewerRoleReachesTheAuthenticatedEncryptedReply() {
        Relay relay;
        QVERIFY(relay.open());
        QVERIFY(relay.createTeam());
        const auto result =
            relay.run(relay.command("add-reviewer", "team.member.add", "teams.write"),
                      {{"team_id", relay.team},
                       {"role", "reviewer"},
                       {"name", "Second reviewer"},
                       {"provider", "claude"},
                       {"expected_revision", relay.revision()}});
        QVERIFY2(result.value("ok").toBool(), qPrintable(text(result)));
        int matched = 0;
        for (const auto& value : result.value("team").toObject().value("members").toArray()) {
            const auto member = value.toObject();
            // A phone sees a member's name as its title (T-10).
            if (member.value("title") == "Second reviewer") {
                QCOMPARE(member.value("role").toString(), QString("reviewer"));
                ++matched;
            }
        }
        QCOMPARE(matched, 1);
    }

    void anOutOfScopeOrUnpairedDeviceIsRefused_data() {
        QTest::addColumn<QString>("commandKind");
        QTest::addColumn<QString>("memberRole");
        QTest::newRow("settings") << QString("team.update") << QString{};
        QTest::newRow("developer") << QString("team.member.add") << QString("developer");
        QTest::newRow("reviewer") << QString("team.member.add") << QString("reviewer");
    }

    void anOutOfScopeOrUnpairedDeviceIsRefused() {
        QFETCH(QString, commandKind);
        QFETCH(QString, memberRole);
        Relay relay;
        QVERIFY(relay.open());
        QVERIFY(relay.createTeam());
        const auto read = [&] {
            return relay.fixture.host
                ->handleCommand(request("team.get", {{"team_id", relay.team}}), "desktop-test")
                .value("team")
                .toObject();
        };
        const QJsonObject before = read();
        QCOMPARE(before.value("language").toString(), QString("auto"));
        // The asynchronous pairing check may also finish a fake leader bootstrap.
        // Fence the settings mutation domain, rather than unrelated team lifecycle events.
        QVERIFY(before.value("settings_revision").toInteger() > 0);
        const auto identities = [](const QJsonObject& team) {
            QJsonArray result;
            for (const auto& value : team.value("members").toArray()) {
                const auto member = value.toObject();
                result.append(QJsonArray{member.value("session_id"), member.value("role")});
            }
            return result;
        };
        const auto sessionCount = [&] {
            return relay.fixture.host->handleCommand(request("session.list", {}), "desktop-test")
                .value("sessions")
                .toArray()
                .size();
        };
        const int beforeSessions = sessionCount();
        const auto unchanged = [&] {
            const auto after = read();
            QCOMPARE(identities(after), identities(before));
            QCOMPARE(sessionCount(), beforeSessions);
            for (const QString& key : {QString("language"), QString("paused"), QString("goal"),
                                       QString("settings_revision")})
                QCOMPARE(after.value(key), before.value(key));
        };
        const QJsonObject payload =
            commandKind == "team.member.add"
                ? QJsonObject{{"team_id", relay.team},
                              {"role", memberRole},
                              {"name", "Scoped member"},
                              {"provider", memberRole == "reviewer" ? "claude" : "codex"},
                              {"expected_revision", relay.revision()}}
                : QJsonObject{{"team_id", relay.team},
                              {"paused", true},
                              {"language", "vi"},
                              {"expected_revision", relay.revision()}};
        const auto code = [&](const QString& id, const std::function<void(QJsonObject&)>& change) {
            QJsonObject command = relay.command(id, commandKind, "teams.write");
            change(command);
            return relay.run(command, payload).value("error_code").toString();
        };
        QCOMPARE(code("scope-1", [](QJsonObject& c) { c.insert("capability", "teams.read"); }),
                 QStringLiteral("team_scope_forbidden"));
        QCOMPARE(code("scope-2", [](QJsonObject& c) { c.insert("ownerSubjectId", ""); }),
                 QStringLiteral("team_scope_forbidden"));
        QCOMPARE(code("scope-3",
                      [](QJsonObject& c) {
                          QJsonObject content = c.value("content").toObject();
                          content.insert("recipientKeyVersion", 2);
                          c.insert("content", content);
                      }),
                 QStringLiteral("team_scope_forbidden"));
        QCOMPARE(code("scope-4", [](QJsonObject& c) { c.insert("sessionId", "conversation"); }),
                 QStringLiteral("team_scope_forbidden"));
        unchanged();

        // A device this Mac never paired, or unpaired since, gets nothing done.
        QVERIFY(Access::pins(*relay.client).reset());
        relay.transport.statusForPath.insert("/v2/device-keys/team-phone/1", 200);
        relay.transport.responseForPath.insert(
            "/v2/device-keys/team-phone/1",
            QJsonDocument(QJsonObject{{"keys", relay.phoneKeys}}).toJson());
        QJsonObject unpaired = relay.command("unpaired-1", commandKind, "teams.write");
        Access::execute(*relay.client, unpaired);
        QTRY_VERIFY([&] {
            const auto audit = relay.fixture.journal->remoteCommands("team-phone", 10);
            return audit && !audit->isEmpty() &&
                   audit->first().resultCode == QStringLiteral("sender_key_unavailable");
        }());
        // The relay is told the outcome, so it stops leasing the command, but the result is
        // sealed to a key nobody holds: the unpaired phone reads nothing from it.
        QTRY_VERIFY(!relay.acknowledgement("unpaired-1").isEmpty());
        const QJsonObject refusal = relay.acknowledgement("unpaired-1");
        QCOMPARE(refusal.value("status"), QJsonValue("rejected"));
        QCOMPARE(refusal.value("resultCode"), QJsonValue("sender_key_unavailable"));
        QVERIFY(!refusal.value("encryptedResult").toObject().isEmpty());
        QVERIFY(relay.opened(unpaired).isEmpty());
        unchanged();
    }

    // §4: a new team names its repository by the catalog's id, at the catalog revision the
    // phone drew it from; a moved revision is the repository no longer being where it was.
    void aNewTeamNeedsTheCurrentCatalogRevision() {
        Relay relay;
        QVERIFY(relay.open());
        QVERIFY(relay.createTeam());
        QVERIFY(relay.fixture.journal->rememberWorktree(
            QFileInfo(relay.fixture.directory.filePath("shop")).canonicalFilePath()));
        QString repositoryId = QStringLiteral("not-in-the-catalog");
        const QJsonObject payload{
            {"name", "Second shop"},
            {"integration_branch", "integration"},
            {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                 {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                 {"reviewer", QJsonObject{{"provider", "claude"}}}}}};
        const auto create = [&](const QString& id, qint64 catalogRevision) {
            QJsonObject command = relay.command(id, "team.create", "teams.write");
            command.insert("repositoryId", repositoryId);
            command.insert("expectedCatalogRevision", catalogRevision);
            return relay.run(command, payload);
        };
        QCOMPARE(create("create-unknown", 0).value("error_code").toString(),
                 QStringLiteral("repository_not_found"));
        // The catalog's ids are read once the path salt exists, as the phone reads them.
        repositoryId.clear();
        for (const QJsonValue& entry : Access::worktreeSnapshots(*relay.client))
            if (repositoryId.isEmpty())
                repositoryId = entry.toObject().value("repositoryId").toString();
        QVERIFY(!repositoryId.isEmpty());
        QCOMPARE(create("create-moved", 7).value("error_code").toString(),
                 QStringLiteral("repository_not_found"));
        QCOMPARE(create("create-unnamed", -1).value("error_code").toString(),
                 QStringLiteral("repository_not_found"));
        QVERIFY(create("create-current", 0).value("error_code").toString() !=
                QStringLiteral("repository_not_found"));
    }

    // §5: every change is audited with its device, key version, result and team; reads are not.
    void changesAreAuditedWithTheirTeam() {
        Relay relay;
        QVERIFY(relay.open());
        QVERIFY(relay.createTeam());
        (void)relay.run(relay.command("audit-read", "team.get", "teams.read"),
                        {{"team_id", relay.team}});
        (void)relay.run(
            relay.command("audit-write", "team.update", "teams.write"),
            {{"team_id", relay.team}, {"paused", true}, {"expected_revision", relay.revision()}});
        (void)relay.run(relay.command("audit-stale", "team.update", "teams.write"),
                        {{"team_id", relay.team},
                         {"paused", false},
                         {"expected_revision", relay.revision() - 1}});
        const auto audit = relay.fixture.journal->remoteCommands("team-phone", 10);
        QVERIFY(audit);
        QHash<QString, faifocode::daemon::RemoteCommandAudit> byId;
        for (const auto& entry : *audit)
            byId.insert(entry.commandId, entry);
        QVERIFY(!byId.contains("audit-read"));
        QCOMPARE(byId.value("audit-write").kind, QStringLiteral("team.update"));
        QCOMPARE(byId.value("audit-write").teamId, relay.team);
        QCOMPARE(byId.value("audit-write").deviceKeyVersion, 1);
        QCOMPARE(byId.value("audit-write").resultCode, QStringLiteral("ok"));
        QCOMPARE(byId.value("audit-stale").resultCode, QStringLiteral("stale_team"));
        const QJsonArray listed = faifocode::daemon::remoteAuditJson(*audit);
        QCOMPARE(listed.first().toObject().value("team_id"), QJsonValue(relay.team));
    }

    // §1, §3: the heartbeat advertises the capability; a team change asks for a heartbeat,
    // at most one every two seconds; the member's metadata carries its team.
    void theHeartbeatCarriesTeams() {
        Relay relay;
        QVERIFY(relay.open());
        Access::heartbeat(*relay.client, {QJsonArray{}});
        QTRY_VERIFY(std::any_of(
            relay.transport.requests.cbegin(), relay.transport.requests.cend(),
            [](const auto& request) { return request.url().path().endsWith("/heartbeat"); }));
        bool advertised = false;
        for (qsizetype index = 0; index < relay.transport.requests.size(); ++index)
            if (relay.transport.requests.at(index).url().path().endsWith("/heartbeat"))
                advertised = QJsonDocument::fromJson(relay.transport.bodies.at(index))
                                 .object()
                                 .value("capabilities")
                                 .toArray()
                                 .contains(QJsonValue("teams.remote/1"));
        QVERIFY(advertised);

        QVERIFY(relay.createTeam());
        QVERIFY(Access::teamSyncPending(*relay.client));
        QTRY_VERIFY_WITH_TIMEOUT(!Access::teamSyncPending(*relay.client), 3000);
        // A second change right after the heartbeat waits for the rest of the interval.
        (void)relay.fixture.host->handleCommand(
            request("team.update", {{"team_id", relay.team}, {"paused", true}}), "desktop-test");
        QVERIFY(Access::teamSyncPending(*relay.client));
        QTest::qWait(1000);
        QVERIFY(Access::teamSyncPending(*relay.client));

        const auto sessions = relay.fixture.journal->sessions();
        const auto member = std::find_if(sessions.cbegin(), sessions.cend(),
                                         [&](const auto& s) { return s.id == relay.developer; });
        QVERIFY(member != sessions.cend());
        const QJsonObject sealed = Access::metadata(
            *member, {{relay.developer,
                       {{"team", relay.fixture.host->teamMetadata().value(relay.developer)}}}});
        QCOMPARE(sealed.value("team").toObject().value("role"), QJsonValue("developer"));
        QCOMPARE(sealed.value("team").toObject().value("id"), QJsonValue(relay.team));

        // What the relay reads: the member's team reaches it only inside sealed metadata,
        // never as a plaintext id, role or revision in a heartbeat.
        QTRY_VERIFY_WITH_TIMEOUT(!Access::teamSyncPending(*relay.client), 3000);
        bool sealedForMember = false;
        for (qsizetype index = 0; index < relay.transport.requests.size(); ++index) {
            if (!relay.transport.requests.at(index).url().path().endsWith("/heartbeat"))
                continue;
            const QJsonObject body =
                QJsonDocument::fromJson(relay.transport.bodies.at(index)).object();
            QVERIFY2(!hasTeamField(body), relay.transport.bodies.at(index).constData());
            for (const QJsonValue& session : body.value("sessions").toArray())
                if (session.toObject().value("id") == QJsonValue(relay.developer) &&
                    session.toObject().value("encryptedMetadata").isObject())
                    sealedForMember = true;
        }
        QVERIFY(sealedForMember);
    }

    // B.3: the five owner task control operations execute under teams.write, reject read-only
    // capability, keep local paths out of acknowledgements, and record in RemoteCommandAudit.
    void ownerTaskControlsAreScopedExecutedAndAuditedThroughCloud() {
        for (const char* kind : {"team.task.update", "team.task.close", "team.task.step.add",
                                 "team.task.step.remove", "team.review.decide"})
            QVERIFY(faifocode::daemon::remoteCommandMayChange(QString::fromLatin1(kind)));

        Relay relay;
        QVERIFY(relay.open());
        QVERIFY(relay.createTeam(QStringLiteral("codex")));
        QTRY_VERIFY_WITH_TIMEOUT(relay.fixture.count(relay.leader, "turn.completed") >= 1, 8000);
        QVERIFY(relay
                    .run(relay.command("pause-team", "team.update", "teams.write"),
                         {{"team_id", relay.team},
                          {"paused", true},
                          {"expected_revision", relay.revision()}})
                    .value("ok")
                    .toBool());

        QVERIFY(relay.fixture
                    .agents(relay.leader, "agents.team_task_create",
                            {{"title", "Release checklist"},
                             {"lane", "Mobile"},
                             {"criteria", QJsonArray{"Verified on device"}}})
                    .value("ok")
                    .toBool());

        const auto taskDetail = [&](const QString& taskId) {
            return relay
                .run(relay.command("read-" + taskId + "-" +
                                       QString::number(relay.transport.requests.size()),
                                   "team.task.get", "teams.read"),
                     {{"team_id", relay.team}, {"task_id", taskId}})
                .value("task")
                .toObject();
        };

        // Read-only capability cannot run any mutating owner task control.
        QCOMPARE(relay
                     .run(relay.command("read-cap-update", "team.task.update", "teams.read"),
                          {{"team_id", relay.team},
                           {"task_id", "T-1"},
                           {"title", "Should fail"},
                           {"expected_revision", taskDetail("T-1").value("changed_revision")}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("team_scope_forbidden"));

        const QJsonObject updated =
            relay.run(relay.command("b3-update", "team.task.update", "teams.write"),
                      {{"team_id", relay.team},
                       {"task_id", "T-1"},
                       {"title", "Release checklist v2"},
                       {"note", "Updated via cloud"},
                       {"met", QJsonArray{QJsonObject{{"index", 0}, {"met", true}}}},
                       {"expected_revision", taskDetail("T-1").value("changed_revision")}});
        QVERIFY2(updated.value("ok").toBool(), qPrintable(agent_test::text(updated)));

        const QJsonObject stepAdded =
            relay.run(relay.command("b3-step-add", "team.task.step.add", "teams.write"),
                      {{"team_id", relay.team},
                       {"task_id", "T-1"},
                       {"step", QJsonObject{{"title", "Regression"},
                                            {"kind", "verify"},
                                            {"criteria", QJsonArray{"Suite green"}}}},
                       {"expected_revision", taskDetail("T-1").value("changed_revision")}});
        QVERIFY2(stepAdded.value("ok").toBool(), qPrintable(agent_test::text(stepAdded)));
        QCOMPARE(taskDetail("T-1").value("steps").toArray().size(), 2);

        const QJsonObject stepRemoved =
            relay.run(relay.command("b3-step-remove", "team.task.step.remove", "teams.write"),
                      {{"team_id", relay.team},
                       {"task_id", "T-1"},
                       {"step", 1},
                       {"expected_revision", taskDetail("T-1").value("changed_revision")}});
        QVERIFY2(stepRemoved.value("ok").toBool(), qPrintable(agent_test::text(stepRemoved)));
        QCOMPARE(taskDetail("T-1").value("steps").toArray().size(), 1);

        // Prepare T-2 with structured findings to exercise team.review.decide end-to-end.
        QVERIFY(relay.fixture
                    .agents(relay.leader, "agents.team_task_create",
                            {{"title", "Sync decision"},
                             {"lane", "Mobile"},
                             {"criteria", QJsonArray{"Matches spec"}}})
                    .value("ok")
                    .toBool());
        QVERIFY(relay.fixture
                    .agents(relay.leader, "agents.team_task_assign",
                            {{"task_id", "T-2"}, {"owner", relay.fixture.number(relay.developer)}})
                    .value("ok")
                    .toBool());
        QVERIFY(relay
                    .run(relay.command("b3-answer-d1", "team.decision.answer", "teams.write"),
                         {{"team_id", relay.team},
                          {"decision_id", "D-1"},
                          {"choice", "Start"},
                          {"expected_revision", relay.revision()}})
                    .value("ok")
                    .toBool());
        const auto localT2 = [&] {
            return relay.fixture.host
                ->handleCommand(
                    request("team.task.get", {{"team_id", relay.team}, {"task_id", "T-2"}}),
                    "desktop-test")
                .value("task")
                .toObject();
        };
        QTRY_VERIFY_WITH_TIMEOUT(!localT2().value("worktree").toString().isEmpty(), 10000);
        const QString wt2 = localT2().value("worktree").toString();
        QVERIFY(!wt2.isEmpty());
        QVERIFY(relay.fixture
                    .agents(relay.developer, "agents.team_task_update",
                            {{"task_id", "T-2"},
                             {"state", "in_progress"},
                             {"met", QJsonArray{QJsonObject{{"index", 0}, {"met", true}}}}})
                    .value("ok")
                    .toBool());
        QFile patchFile(QDir(wt2).filePath(QStringLiteral("decision.txt")));
        QVERIFY(patchFile.open(QIODevice::WriteOnly));
        QCOMPARE(patchFile.write("ready\n"), 6);
        patchFile.close();
        git(wt2, {"add", "decision.txt"});
        git(wt2, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-qm",
                  "Implement decision"});
        const QByteArray findingsReply =
            "```faifocode-findings-v1\n" +
            QJsonDocument(
                QJsonObject{{"version", 1},
                            {"findings", QJsonArray{QJsonObject{{"id", "f1"},
                                                                {"severity", "p2"},
                                                                {"impact", "behavior"},
                                                                {"scope", "task"},
                                                                {"evidence", QString(64, 'e')},
                                                                {"close_when", "owner_accepts"},
                                                                {"mandatory_rule", false}}}}})
                .toJson(QJsonDocument::Compact) +
            "\n```\nVerdict: findings";
        QFile replyFile(relay.fixture.codexLog + QStringLiteral(".reply"));
        QVERIFY(replyFile.open(QIODevice::WriteOnly));
        QCOMPARE(replyFile.write(findingsReply), findingsReply.size());
        replyFile.close();
        QVERIFY(relay.fixture
                    .agents(relay.developer, "agents.team_task_update",
                            {{"task_id", "T-2"}, {"state", "in_review"}})
                    .value("ok")
                    .toBool());
        QVERIFY(relay
                    .run(relay.command("resume-for-review", "team.update", "teams.write"),
                         {{"team_id", relay.team},
                          {"paused", false},
                          {"expected_revision", relay.revision()}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(localT2().value("state").toString(),
                                  QStringLiteral("in_progress"), 15000);
        QCOMPARE(taskDetail("T-2").value("state").toString(), QStringLiteral("in_progress"));
        QVERIFY(relay
                    .run(relay.command("pause-after-review", "team.update", "teams.write"),
                         {{"team_id", relay.team},
                          {"paused", true},
                          {"expected_revision", relay.revision()}})
                    .value("ok")
                    .toBool());

        const QJsonObject reviewDecided =
            relay.run(relay.command("b3-review-decide", "team.review.decide", "teams.write"),
                      {{"team_id", relay.team},
                       {"task_id", "T-2"},
                       {"findings", QJsonArray{QJsonObject{{"id", "f1"}, {"status", "accepted"}}}},
                       {"note", "Owner closes finding remotely"},
                       {"expected_revision", taskDetail("T-2").value("changed_revision")}});
        QVERIFY2(reviewDecided.value("ok").toBool(), qPrintable(agent_test::text(reviewDecided)));
        QCOMPARE(taskDetail("T-2").value("state").toString(), QStringLiteral("ready"));

        const QJsonObject taskClosed =
            relay.run(relay.command("b3-task-close", "team.task.close", "teams.write"),
                      {{"team_id", relay.team},
                       {"task_id", "T-1"},
                       {"note", "Closed via cloud owner controls"},
                       {"expected_revision", taskDetail("T-1").value("changed_revision")}});
        QVERIFY2(taskClosed.value("ok").toBool(), qPrintable(agent_test::text(taskClosed)));
        QCOMPARE(taskDetail("T-1").value("state").toString(), QStringLiteral("done"));

        const auto audit = relay.fixture.journal->remoteCommands(QStringLiteral("team-phone"), 20);
        QVERIFY(audit);
        QHash<QString, faifocode::daemon::RemoteCommandAudit> byId;
        for (const auto& entry : *audit)
            byId.insert(entry.commandId, entry);
        for (const auto& [cmdId, kind] : QList<QPair<QString, QString>>{
                 {QStringLiteral("b3-update"), QStringLiteral("team.task.update")},
                 {QStringLiteral("b3-step-add"), QStringLiteral("team.task.step.add")},
                 {QStringLiteral("b3-step-remove"), QStringLiteral("team.task.step.remove")},
                 {QStringLiteral("b3-review-decide"), QStringLiteral("team.review.decide")},
                 {QStringLiteral("b3-task-close"), QStringLiteral("team.task.close")}}) {
            QVERIFY2(byId.contains(cmdId), qPrintable(cmdId));
            QCOMPARE(byId.value(cmdId).kind, kind);
            QCOMPARE(byId.value(cmdId).teamId, relay.team);
            QCOMPARE(byId.value(cmdId).resultCode, QStringLiteral("ok"));
            QVERIFY(!relay.acknowledgementBytes(cmdId).contains(
                relay.fixture.directory.path().toUtf8()));
        }
    }

  private:
    // A plaintext team field anywhere in a JSON value.
    static bool hasTeamField(const QJsonValue& value) {
        if (value.isArray()) {
            const QJsonArray array = value.toArray();
            return std::any_of(array.cbegin(), array.cend(),
                               [](const QJsonValue& item) { return hasTeamField(item); });
        }
        if (!value.isObject())
            return false;
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (it.key() == "encryptedMetadata")
                continue;
            if (it.key() == "team" || it.key() == "role" || it.key() == "teamId" ||
                it.key() == "team_id" || it.key() == "revision" || hasTeamField(it.value()))
                return true;
        }
        return false;
    }
};

QTEST_GUILESS_MAIN(TeamRemoteCloudTest)
#include "TeamRemoteCloudTest.moc"
