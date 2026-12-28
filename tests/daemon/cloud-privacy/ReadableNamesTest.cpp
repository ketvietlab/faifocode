#include "CloudPrivacyTestAccess.h"
#include "FakeTransport.h"
#include "MemoryCredentials.h"
#include "cloud/CloudControlSupport.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode::daemon;

// No conversation title, folder, repository or worktree name leaves this machine readable: every
// request to the hosted service is searched for the sample names, and so is the log.

namespace {
using Access = CloudPrivacyTestAccess;
const QString heartbeatRoute = QStringLiteral("/v2/daemon/heartbeat");
const QByteArray pathSalt(32, 's');
// In every sample name, and in nothing else.
const QByteArray marker = QByteArrayLiteral("qzname");
QByteArrayList logged;

void capture(QtMsgType, const QMessageLogContext&, const QString& message) {
    logged.append(message.toUtf8());
}

bool git(const QString& directory, const QStringList& arguments) {
    return QProcess::execute(QStringLiteral("git"),
                             QStringList{QStringLiteral("-C"), directory, QStringLiteral("-c"),
                                         QStringLiteral("user.name=Test"), QStringLiteral("-c"),
                                         QStringLiteral("user.email=test@example.invalid")} +
                                 arguments) == 0;
}

// Where a request carries a sample name, or nothing.
QByteArray leak(const r03::Transport& relay) {
    for (qsizetype i = 0; i < relay.requests.size(); ++i) {
        const auto& request = relay.requests.at(i);
        QByteArray sent = request.url().toEncoded() + '\n' + relay.bodies.value(i);
        for (const auto& header : request.rawHeaderList())
            sent += '\n' + header + ": " + request.rawHeader(header);
        if (sent.toLower().contains(marker))
            return request.url().path().toUtf8() + ' ' + relay.bodies.value(i);
    }
    return {};
}
} // namespace

class ReadableNamesTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() { r03::resetCredentials(); }

    void nothingSentNamesAnything_data() {
        QTest::addColumn<bool>("sealedRelay");
        QTest::addColumn<QString>("refusal");
        QTest::newRow("sealed-names-taken") << true << QString();
        QTest::newRow("no-sealed-worktrees") << false << QString();
        QTest::newRow("conversation-names-refused")
            << true << QStringLiteral("invalid_session_metadata");
        QTest::newRow("worktree-names-refused")
            << true << QStringLiteral("invalid_worktree_metadata");
    }

    void nothingSentNamesAnything() {
        QFETCH(bool, sealedRelay);
        QFETCH(QString, refusal);
        QTemporaryDir directory;
        const QDir root(QFileInfo(directory.path()).canonicalFilePath());
        QVERIFY(root.mkpath("repo-qzname"));
        const auto repository = root.filePath("repo-qzname");
        const auto worktree = root.filePath("work-qzname");
        QVERIFY(git(repository, {"init", "-q", "-b", "main"}));
        QVERIFY(git(repository, {"commit", "-q", "--allow-empty", "-m", "start"}));
        QVERIFY(git(repository, {"worktree", "add", "-q", "-b", "taken-qzname", worktree}));

        LocalJournal journal(root.filePath("journal.sqlite"));
        QVERIFY(journal.rememberWorktree(repository));
        StoredSession session;
        session.id = "conversation";
        session.worktreePath = worktree;
        session.adapter = "codex";
        session.state = "ready";
        session.generation = 1;
        session.title = "Title qzname";
        QVERIFY(journal.upsertSession(session));
        CodexAdapter provider(root.filePath("no-provider"));
        SessionHost host(&journal, &provider);
        r03::Transport relay;
        relay.status = 202;
        CloudControlClient client(&journal, &host);
        Access::configure(client, relay);
        Access::machineKeyVersion(client, 1);
        Access::pathSalt(client, pathSalt);
        // The relay takes the catalogue's key, so worktree names are sealed from then on.
        constexpr qint64 now = 1'800'000'000;
        Access::worktreeCatalogKey(client).setClock(
            {[] { return now; }, [] { return qint64{1'000'000}; }});
        relay.statusForPath.insert("/v2/worktree-keys:append", 202);
        relay.responseForPath.insert(
            "/v2/worktree-keys:append",
            QJsonDocument(QJsonObject{{"generation", now}, {"skippedDeviceIds", QJsonArray{}}})
                .toJson());

        CredentialStore phoneStore(QStringLiteral("phone"));
        const auto phoneKeys = CloudCrypto(&phoneStore).publicKeys();
        const auto phoneKey =
            CloudCrypto::fromBase64Url(phoneKeys.value("agreementPublicKey").toString());
        Access::pinDevice(client, "phone", 1, phoneKeys);
        const QJsonObject phone{
            {"id", "phone"}, {"keyVersion", 1}, {"status", "active"}, {"keys", phoneKeys}};
        relay.statusForPath.insert("/v2/devices", 200);
        relay.responseForPath.insert("/v2/devices", QJsonDocument(QJsonArray{phone}).toJson());
        QJsonArray capabilities{"events.forward_only/1"};
        if (sealedRelay)
            capabilities.append("worktrees.sealed/1");
        relay.responseForPath.insert(
            heartbeatRoute,
            QJsonDocument(
                QJsonObject{{"compatibility", QJsonObject{{"capabilities", capabilities}}}})
                .toJson());

        logged.clear();
        const auto previous = qInstallMessageHandler(capture);
        const auto restore = qScopeGuard([previous] { qInstallMessageHandler(previous); });

        const auto beat = [&client] {
            Access::publishHeartbeat(client);
            QTRY_VERIFY_WITH_TIMEOUT(Access::heartbeatIdle(client), 10000);
            QTest::qWait(20);
        };
        const auto heartbeats = [&relay] {
            QList<QJsonObject> found;
            for (qsizetype i = 0; i < relay.requests.size(); ++i)
                if (relay.requests.at(i).url().path() == heartbeatRoute)
                    found.append(QJsonDocument::fromJson(relay.bodies.at(i)).object());
            return found;
        };
        const auto ack = [&relay](const QString& id) {
            for (qsizetype i = 0; i < relay.requests.size(); ++i)
                if (relay.requests.at(i).url().path() == "/v2/commands/" + id + "/ack")
                    return QJsonDocument::fromJson(relay.bodies.at(i)).object();
            return QJsonObject();
        };
        const auto acknowledged = [&ack](const QString& id) { return !ack(id).isEmpty(); };
        const auto command = [&](const QString& id, const QString& kind, const QString& path) {
            const auto scope = cloud_control::sourceContext(path, pathSalt);
            return QJsonObject{{"id", id},
                               {"kind", kind},
                               {"workspaceId", "workspace-synthetic"},
                               {"machineId", "machine-synthetic"},
                               {"sessionId", ""},
                               {"sessionGeneration", 0},
                               {"repositoryId", scope.value("repositoryId")},
                               {"worktreeId", scope.value("worktreeId")},
                               {"expectedCatalogRevision", 0},
                               {"expectedLifecycleRevision", 0},
                               {"attempt", 1},
                               {"claimToken", id + "-claim"},
                               {"content", QJsonObject{{"senderDeviceId", "phone"},
                                                       {"senderKeyVersion", 1},
                                                       {"recipientDeviceId", "machine-synthetic"},
                                                       {"recipientKeyVersion", 1}}}};
        };

        beat();
        beat();
        if (!refusal.isEmpty()) {
            // Something changed, so the next heartbeat carries the names again.
            session.title = "Changed qzname";
            session.lastCursor = 1;
            QVERIFY(journal.upsertSession(session));
            QVERIFY(root.mkpath("extra-qzname"));
            QVERIFY(journal.rememberWorktree(root.filePath("extra-qzname")));
            relay.queuedForPath[heartbeatRoute].append(
                {400, QJsonDocument(QJsonObject{{"code", refusal}}).toJson()});
            beat();
            beat();
            // Still online, and the reason is there to show.
            QCOMPARE(Access::status(client).value("names_refused").toBool(), true);
            QCOMPARE(Access::status(client).value("last_error").toString(), QString());
        } else {
            QVERIFY(!Access::status(client).contains("names_refused"));
        }

        // A draft, announced before its first message.
        auto before = heartbeats().size();
        Access::worktreeCommand(client, command("prepare", "session.prepare", worktree),
                                {{"client_request_id", "draft"}}, phoneKey);
        QTRY_VERIFY_WITH_TIMEOUT(acknowledged("prepare"), 10000);
        QVERIFY(heartbeats().size() > before);
        QCOMPARE(heartbeats().last().value("sessions").toArray().first().toObject().value("state"),
                 QJsonValue("prepared"));
        // A conversation in a new worktree, then one whose branch is taken.
        const auto known = journal.sessions().size();
        for (const auto& [id, branch] :
             {std::pair{"create", "new-qzname"}, std::pair{"create-again", "taken-qzname"}}) {
            Access::worktreeCommand(
                client, command(id, "session.create", repository),
                {{"prompt", "go"},
                 {"new_worktree", QJsonObject{{"branch", branch}, {"base", "main"}}}},
                phoneKey);
            QTRY_VERIFY_WITH_TIMEOUT(acknowledged(id), 15000);
        }
        QCOMPARE(ack("create").value("status").toString(), QString("completed"));
        QCOMPARE(ack("create-again").value("status").toString(), QString("rejected"));
        QCOMPARE(ack("create-again").value("resultCode").toString(), QString("branch_exists"));
        QString created;
        for (const auto& stored : journal.sessions())
            if (stored.id != session.id && !stored.worktreePath.isEmpty() &&
                stored.worktreePath != worktree && stored.worktreePath != repository)
                created = stored.id;
        QVERIFY(!created.isEmpty());
        QVERIFY(journal.sessions().size() > known);
        // Renamed, and a command that failed with names in what it says.
        session.title = "Renamed qzname";
        session.lastCursor = 2;
        QVERIFY(journal.upsertSession(session));
        beat();
        auto rename = command("rename", "session.rename", worktree);
        rename.insert("sessionId", session.id);
        rename.insert("sessionGeneration", 1);
        rename.insert("content", QJsonObject{{"senderDeviceId", "phone"}, {"senderKeyVersion", 1}});
        Access::acknowledge(client, rename,
                            {{"ok", false},
                             {"error_code", "rename_failed"},
                             {"error_message", "Could not rename Title qzname in " + worktree}});
        QTRY_VERIFY(acknowledged("rename"));
        // The picker page publishes the worktrees before it answers.
        before = heartbeats().size();
        auto listing = rename;
        listing.insert("id", "worktrees");
        listing.insert("kind", "session.worktrees");
        Access::answerWorktrees(
            client, listing,
            {{"ok", true},
             {"worktree_path", worktree},
             {"worktrees", QJsonArray{QJsonObject{{"worktree_path", worktree}}}}});
        QTRY_VERIFY_WITH_TIMEOUT(acknowledged("worktrees"), 10000);
        QVERIFY(heartbeats().size() > before);
        beat();

        const QByteArray sent = leak(relay);
        QVERIFY2(sent.isEmpty(), sent.constData());
        for (const auto& line : std::as_const(logged))
            QVERIFY2(!line.toLower().contains(marker), line.constData());

        // What did go: the empty title, ids, and the sealed copies where the relay takes them.
        bool conversationSeen = false;
        bool worktreesSeen = false;
        bool worktreesSealed = false;
        bool createdSeen = false;
        for (const auto& heartbeat : heartbeats()) {
            for (const auto& value : heartbeat.value("sessions").toArray()) {
                const auto row = value.toObject();
                QVERIFY(!row.contains("workspaceLabel") && !row.contains("repositoryLabel") &&
                        !row.contains("worktreeLabel"));
                createdSeen |= row.value("id") == QJsonValue(created);
                if (row.value("id") != QJsonValue("conversation"))
                    continue;
                conversationSeen = true;
                QCOMPARE(row.value("title"), QJsonValue(QString()));
            }
            for (const auto& value : heartbeat.value("worktrees").toArray()) {
                const auto row = value.toObject();
                worktreesSeen = true;
                worktreesSealed |= row.contains("encryptedMetadata");
                QCOMPARE(row.value("worktreeId").toString().size(), 64);
                QVERIFY(!row.contains("repositoryLabel") && !row.contains("worktreeLabel"));
            }
        }
        QVERIFY(conversationSeen && createdSeen && worktreesSeen);
        QCOMPARE(worktreesSealed, sealedRelay);
        const auto last = heartbeats().first().value("sessions").toArray();
        QVERIFY(last.first().toObject().contains("encryptedMetadata"));
    }
};

QTEST_GUILESS_MAIN(ReadableNamesTest)
#include "ReadableNamesTest.moc"
