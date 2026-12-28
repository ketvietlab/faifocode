// Sealed worktree names on the wire: which requests carry them, and what the daemon does when a
// relay refuses them or predates them.
#include "../WorktreeCatalogReader.h"
#include "CloudPrivacyTestAccess.h"
#include "FakeTransport.h"
#include "MemoryCredentials.h"
#include "cloud/CloudControlSupport.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode::daemon;

namespace {
using Access = CloudPrivacyTestAccess;
const QString heartbeatRoute = QStringLiteral("/v2/daemon/heartbeat");
const QString devicesRoute = QStringLiteral("/v2/devices");
const QString keyRoute = QStringLiteral("/v2/worktree-keys:append");
constexpr qint64 now = 1'800'000'000;

QByteArray json(const QJsonObject& object) { return QJsonDocument(object).toJson(); }
QByteArray refusal(const QString& code) { return json({{"code", code}, {"message", code}}); }

struct Fixture {
    QTemporaryDir directory;
    QDir root{QFileInfo(directory.path()).canonicalFilePath()};
    LocalJournal journal{root.filePath("journal.sqlite")};
    CodexAdapter provider{root.filePath("no-provider")};
    SessionHost host{&journal, &provider};
    r03::Transport transport;
    std::unique_ptr<CloudControlClient> client;
    CredentialStore phoneStore{QStringLiteral("phone")};
    QJsonObject phone;
    qint64 steady{1'000'000};

    explicit Fixture(const bool sealedRelay = true, const bool withCheckout = true) {
        if (withCheckout && (!root.mkpath("checkout") || !root.mkpath("other") ||
                             !journal.rememberWorktree(root.filePath("checkout")) ||
                             !journal.rememberWorktree(root.filePath("other"))))
            qFatal("Synthetic checkout setup failed");
        client = std::make_unique<CloudControlClient>(&journal, &host);
        Access::configure(*client, transport);
        Access::pathSalt(*client, QByteArray(32, 's'));
        Access::worktreeCatalogKey(*client).setClock(
            {[] { return now; }, [this] { return steady; }});
        phone = {{"id", "phone"},
                 {"keyVersion", 1},
                 {"status", "active"},
                 {"keys", CloudCrypto(&phoneStore).publicKeys()}};
        Access::pinDevice(*client, "phone", 1, phone.value("keys").toObject());
        QJsonArray capabilities{"events.forward_only/1"};
        if (sealedRelay)
            capabilities.append("worktrees.sealed/1");
        reply(heartbeatRoute, 202,
              json({{"compatibility", QJsonObject{{"capabilities", capabilities}}}}));
        reply(devicesRoute, 200, QJsonDocument(QJsonArray{phone}).toJson());
        reply(keyRoute, 202, json({{"generation", now}, {"skippedDeviceIds", QJsonArray{}}}));
    }

    void reply(const QString& route, const int status, const QByteArray& body) {
        transport.statusForPath.insert(route, status);
        transport.responseForPath.insert(route, body);
    }
    void refuseOnce(const int status, const QString& code) {
        transport.queuedForPath[heartbeatRoute].append({status, refusal(code)});
    }
    // One heartbeat, and the key distribution after it.
    void beat(const QList<QJsonArray>& batches = {QJsonArray{}}) {
        Access::heartbeat(*client, batches);
        QTRY_VERIFY(Access::heartbeatIdle(*client));
        QTest::qWait(20);
    }
    // The first heartbeat gives the key, and the second is the first to use it.
    void sealing() {
        beat();
        beat();
        QVERIFY(WorktreeCatalogKey::isSealed(worktrees()));
        transport.requests.clear();
        transport.bodies.clear();
    }
    QList<QJsonObject> sent(const QString& route) const {
        QList<QJsonObject> found;
        for (qsizetype i = 0; i < transport.requests.size(); ++i)
            if (transport.requests.at(i).url().path() == route)
                found.append(QJsonDocument::fromJson(transport.bodies.at(i)).object());
        return found;
    }
    // The worktrees of the last heartbeat that named them.
    QJsonArray worktrees() const {
        const auto heartbeats = sent(heartbeatRoute);
        for (auto it = heartbeats.crbegin(); it != heartbeats.crend(); ++it)
            if (it->contains("worktrees"))
                return it->value("worktrees").toArray();
        return {};
    }
    QString firstLabel(const QJsonArray& rows, const QJsonObject& wrapped) {
        const CatalogMachine machine{
            "workspace-synthetic", "machine-synthetic", 1,
            CloudCrypto::fromBase64Url(
                Access::crypto(*client).publicKeys().value("signingPublicKey").toString()),
            now};
        WorktreeCatalogReader reader(&phoneStore, "phone", 1);
        QString failed = reader.acceptKey(machine, wrapped);
        QJsonObject names;
        const auto row = rows.at(0).toObject();
        if (failed.isEmpty())
            failed = reader.open(machine, row.value("repositoryId").toString(),
                                 row.value("worktreeId").toString(),
                                 row.value("encryptedMetadata").toObject(), &names);
        return failed.isEmpty() ? names.value("worktreeLabel").toString() : "refused: " + failed;
    }
};
} // namespace

class WorktreeCatalogUploadTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() { r03::resetCredentials(); }

    void theHeartbeatAfterTheKeyCarriesNamesThePhoneOpens() {
        Fixture f;
        f.beat();
        const auto announced = f.sent(heartbeatRoute).at(0);
        QVERIFY(announced.value("capabilities").toArray().contains("worktrees.sealed/1"));
        const auto first = announced.value("worktrees").toArray();
        QVERIFY(!WorktreeCatalogKey::isSealed(first));
        QCOMPARE(first.size(), 2);
        const auto keys = f.sent(keyRoute);
        QCOMPARE(keys.size(), 1);
        QCOMPARE(keys.at(0).value("machineId").toString(), QString("machine-synthetic"));
        const auto envelopes = keys.at(0).value("envelopes").toArray();
        QCOMPARE(envelopes.size(), 1);
        // The names follow at once, in a heartbeat of their own.
        QTRY_VERIFY(WorktreeCatalogKey::isSealed(f.worktrees()));
        QTRY_VERIFY(Access::heartbeatIdle(*f.client));

        const auto rows = f.worktrees();
        // The rows carry ids only; the readable names stay on this machine.
        const auto known = Access::worktreeSnapshots(*f.client);
        auto unnamed = known;
        for (qsizetype i = 0; i < unnamed.size(); ++i) {
            auto row = unnamed.at(i).toObject();
            row.remove("repositoryLabel");
            row.remove("worktreeLabel");
            unnamed.replace(i, row);
        }
        QCOMPARE(WorktreeCatalogKey::withoutSealed(rows), unnamed);
        for (const auto& row : rows)
            QVERIFY(row.toObject().contains("encryptedMetadata"));
        QCOMPARE(f.firstLabel(rows, envelopes.at(0).toObject()),
                 known.at(0).toObject().value("worktreeLabel").toString());
        QCOMPARE(f.sent(keyRoute).size(), 1);
    }

    void anUnchangedCatalogKeepsTheHeartbeatShort() {
        Fixture f;
        f.sealing();
        f.beat();
        f.beat();
        QList<QJsonArray> named;
        for (const auto& heartbeat : f.sent(heartbeatRoute))
            if (heartbeat.contains("worktrees"))
                named.append(heartbeat.value("worktrees").toArray());
        for (const auto& rows : named)
            QCOMPARE(rows, named.constFirst());
    }

    void aRelayWithoutTheCapabilityGetsNothingNew() {
        Fixture f(false);
        f.beat();
        f.beat();
        QCOMPARE(f.sent(keyRoute).size(), 0);
        QVERIFY(!WorktreeCatalogKey::isSealed(f.worktrees()));
        QVERIFY(!r03::credentials.contains("dev.faifocode.daemon.control/worktree-catalog-key"));
    }

    void refusedNamesLeaveTheMachineOnline_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("code");
        QTest::addColumn<bool>("retryAccepted");
        QTest::addColumn<int>("requests");
        QTest::addColumn<bool>("paused");
        QTest::newRow("named") << 400 << "invalid_worktree_metadata" << true << 2 << true;
        QTest::newRow("another-code") << 400 << "invalid_request" << true << 2 << true;
        QTest::newRow("unprocessable") << 422 << "invalid_heartbeat" << true << 2 << true;
        // Refused without them as well: the names were not the reason.
        QTest::newRow("another-cause") << 400 << "invalid_request" << false << 2 << false;
        // The sealed names of conversations have their own answer.
        QTest::newRow("session-names") << 400 << "invalid_session_metadata" << true << 1 << false;
        QTest::newRow("unavailable") << 503 << "unavailable" << true << 1 << false;
    }
    void refusedNamesLeaveTheMachineOnline() {
        QFETCH(int, status);
        QFETCH(QString, code);
        QFETCH(bool, retryAccepted);
        QFETCH(int, requests);
        QFETCH(bool, paused);
        Fixture f;
        f.sealing();
        // Something changed, so the heartbeat names its worktrees.
        QVERIFY(f.root.mkpath("third"));
        QVERIFY(f.journal.rememberWorktree(f.root.filePath("third")));
        f.refuseOnce(status, code);
        if (!retryAccepted)
            f.refuseOnce(status, code);
        f.beat();
        const auto heartbeats = f.sent(heartbeatRoute);
        QCOMPARE(heartbeats.size(), requests);
        QVERIFY(WorktreeCatalogKey::isSealed(heartbeats.at(0).value("worktrees").toArray()));
        if (requests == 2) {
            auto expected = heartbeats.at(0);
            expected.insert("worktrees", WorktreeCatalogKey::withoutSealed(
                                             expected.value("worktrees").toArray()));
            QCOMPARE(heartbeats.at(1), expected);
        }

        QVERIFY(f.root.mkpath("fourth"));
        QVERIFY(f.journal.rememberWorktree(f.root.filePath("fourth")));
        f.beat();
        QCOMPARE(WorktreeCatalogKey::isSealed(f.worktrees()), !paused);
        f.steady += WorktreeCatalogKey::pauseMilliseconds;
        f.beat();
        QVERIFY(WorktreeCatalogKey::isSealed(f.worktrees()));
    }

    void aRefusalAppliesToEveryBatchOfTheHeartbeat() {
        Fixture f;
        f.sealing();
        f.refuseOnce(400, "invalid_worktree_metadata");
        const auto session = [](const QString& id) {
            return QJsonArray{QJsonObject{{"sessionId", id}, {"generation", 1}}};
        };
        f.beat({session("one"), session("two")});
        const auto heartbeats = f.sent(heartbeatRoute);
        QCOMPARE(heartbeats.size(), 3);
        QVERIFY(!WorktreeCatalogKey::isSealed(heartbeats.at(1).value("worktrees").toArray()));
        // Rows with and without names must not mix in one snapshot.
        QCOMPARE(heartbeats.at(2).value("worktrees"), heartbeats.at(1).value("worktrees"));
    }

    void anUnreadableStoreDefersTheHeartbeat() {
        Fixture f;
        f.sealing();
        r03::failReadsOf = "worktree-catalog-key";
        f.beat();
        QCOMPARE(f.sent(heartbeatRoute).size(), 0);
        QVERIFY(!Access::error(*f.client).isEmpty());
        // Nor does a phone's request send the rows without their names.
        f.reply("/v2/commands/command-worktrees/ack", 200, "{}");
        Access::answerWorktrees(*f.client,
                                {{"id", "command-worktrees"}, {"kind", "session.worktrees"}},
                                {{"ok", true}});
        QTest::qWait(20);
        QCOMPARE(f.sent(heartbeatRoute).size(), 0);
        r03::failReadsOf.clear();
        f.beat();
        QCOMPARE(f.sent(heartbeatRoute).size(), 1);
    }

    void aPhoneListingWorktreesKeepsTheirNames() {
        Fixture f;
        f.sealing();
        Access::answerWorktrees(*f.client,
                                {{"id", "command-worktrees"}, {"kind", "session.worktrees"}},
                                {{"ok", true}, {"worktree_path", f.root.filePath("checkout")}});
        QTRY_COMPARE(f.sent(heartbeatRoute).size(), 1);
        for (const auto& row : f.worktrees())
            QVERIFY(row.toObject().contains("encryptedMetadata"));
        QCOMPARE(f.worktrees().size(), 2);
    }

    // Another heartbeat beginning meanwhile must not cost the phone its second try.
    void aRefusedListIsSentAgainWhileAnotherHeartbeatRuns() {
        Fixture f;
        f.sealing();
        f.refuseOnce(400, "invalid_worktree_metadata");
        f.transport.heldPaths.insert(heartbeatRoute);
        Access::answerWorktrees(*f.client,
                                {{"id", "command-worktrees"}, {"kind", "session.worktrees"}},
                                {{"ok", true}, {"worktree_path", f.root.filePath("checkout")}});
        QTRY_COMPARE(f.sent(heartbeatRoute).size(), 1);
        Access::publishHeartbeat(*f.client);
        QTRY_COMPARE(f.sent(heartbeatRoute).size(), 2);
        f.transport.heldPaths.clear();
        f.transport.release(heartbeatRoute);
        QTRY_COMPARE(f.sent(heartbeatRoute).size(), 3);
        QVERIFY(!WorktreeCatalogKey::isSealed(f.worktrees()));
        QCOMPARE(f.worktrees().size(), 2);
    }

    void aPreparedConversationKeepsTheList_data() {
        QTest::addColumn<int>("conversations");
        QTest::addColumn<bool>("listed");
        QTest::addColumn<bool>("refused");
        QTest::newRow("few-worktrees") << 1 << true << false;
        QTest::newRow("names-refused") << 1 << true << true;
        QTest::newRow("full-list") << 98 << true << false;
        // Conversations come first in the list, so these push out every other worktree.
        QTest::newRow("outside-a-full-list") << 100 << false << false;
    }
    void aPreparedConversationKeepsTheList() {
        QFETCH(int, conversations);
        QFETCH(bool, listed);
        QFETCH(bool, refused);
        Fixture f;
        f.sealing();
        for (int i = 0; i < conversations; ++i) {
            StoredSession session;
            session.id = QStringLiteral("conversation-%1").arg(i);
            session.worktreePath = f.root.filePath(QStringLiteral("work-%1").arg(i, 3, 10, u'0'));
            session.adapter = "codex";
            session.state = "ready";
            session.generation = 1;
            QVERIFY(f.root.mkpath(session.worktreePath));
            QVERIFY(f.journal.rememberWorktree(session.worktreePath));
            QVERIFY(f.journal.upsertSession(session));
        }
        SessionPreparation draft;
        draft.sessionId = "draft-session";
        draft.expiresAt = QDateTime::currentMSecsSinceEpoch() + sessionPreparationTtlMs;
        draft.owner = "relay:phone";
        draft.requestId = "draft-1";
        draft.worktreePath = f.root.filePath("checkout");
        draft.options = {{"provider", "codex"}};
        QString error;
        QVERIFY2(f.journal.prepareSession(draft, &error), qPrintable(error));

        const auto before = Access::worktreeSnapshots(*f.client);
        const auto worktreeIds = [](const QJsonArray& rows) {
            QStringList ids;
            for (const auto& row : rows)
                ids.append(row.toObject().value("worktreeId").toString());
            return ids;
        };
        const QString own = cloud_control::sourceContext(draft.worktreePath, QByteArray(32, 's'))
                                .value("worktreeId")
                                .toString();
        QCOMPARE(worktreeIds(before).contains(own), listed);
        if (refused)
            f.refuseOnce(400, "invalid_worktree_metadata");
        Access::publishPrepared(
            *f.client,
            {{"id", "command-prepare"},
             {"kind", "session.prepare"},
             {"content", QJsonObject{{"senderDeviceId", "phone"}, {"senderKeyVersion", 1}}}},
            {{"ok", true}, {"session_id", draft.sessionId}});
        QTRY_COMPARE(f.sent("/v2/session-keys:append").size(), 1);

        const auto heartbeats = f.sent(heartbeatRoute);
        QCOMPARE(heartbeats.size(), refused ? 2 : 1);
        const auto rows = f.worktrees();
        QCOMPARE(WorktreeCatalogKey::isSealed(rows), !refused);
        if (!refused)
            for (const auto& row : rows)
                QVERIFY(row.toObject().contains("encryptedMetadata"));
        const auto ids = worktreeIds(rows);
        if (listed) {
            QCOMPARE(ids, worktreeIds(before));
        } else {
            QCOMPARE(ids, QStringList{own} + worktreeIds(before).first(99));
        }
        QCOMPARE(heartbeats.last()
                     .value("sessions")
                     .toArray()
                     .at(0)
                     .toObject()
                     .value("worktreeId")
                     .toString(),
                 own);

        // The next heartbeat lists the catalogue alone, so only a place in it lasts.
        f.beat();
        QCOMPARE(worktreeIds(f.worktrees()).contains(own), listed);
    }

    void aRevokedPhoneEndsTheKeyAtOnce() {
        Fixture f;
        f.sealing();
        emit Access::signaling(*f.client).deviceRevoked("phone");
        QVERIFY(Access::stateSyncPending(*f.client));
        QVERIFY(f.root.mkpath("third"));
        QVERIFY(f.journal.rememberWorktree(f.root.filePath("third")));
        f.reply(devicesRoute, 200, "[]");
        f.beat();
        // The known rows keep what the phone could read already; the new one has no name yet.
        int sealed = 0;
        for (const auto& row : f.worktrees())
            sealed += row.toObject().contains("encryptedMetadata");
        QCOMPARE(f.worktrees().size(), 3);
        QCOMPARE(sealed, 2);
        QCOMPARE(f.sent(keyRoute).size(), 0);
    }

    void aFailedDeviceListChangesNoKey() {
        Fixture f;
        f.sealing();
        const auto stored = r03::credentials;
        f.steady += 2 * WorktreeCatalogKey::resendMilliseconds;
        f.reply(devicesRoute, 503, "{}");
        f.beat();
        f.reply(devicesRoute, 200, "{}");
        f.beat();
        QCOMPARE(f.sent(keyRoute).size(), 0);
        QCOMPARE(r03::credentials, stored);
    }

    void anExpiredCredentialIsReplaced() {
        Fixture f;
        f.reply(keyRoute, 401, "{}");
        f.beat();
        QCOMPARE(f.sent(keyRoute).size(), 1);
        QVERIFY(Access::token(*f.client).isEmpty());
    }

    void deletedConversationsDoNotTakeTheKeyWithThem() {
        Fixture f;
        QVERIFY(CredentialStore().write("machine-id", "machine-synthetic"));
        f.sealing();
        const auto before = r03::credentials;
        Access::pruneSessionCredentials(*f.client);
        QCOMPARE(r03::credentials, before);
    }

    void signingOutRemovesTheKey() {
        Fixture f;
        f.sealing();
        const auto mentions = [] {
            int found = 0;
            for (const auto& account : r03::credentials.keys())
                found += account.contains("worktree-catalog");
            return found;
        };
        QVERIFY(mentions() > 0);
        QString failed = "unanswered";
        Access::signOut(*f.client,
                        [&](const QJsonObject&, const QString& error) { failed = error; });
        QTRY_COMPARE(failed, QString());
        QCOMPARE(mentions(), 0);
    }
};

QTEST_GUILESS_MAIN(WorktreeCatalogUploadTest)
#include "WorktreeCatalogUploadTest.moc"
