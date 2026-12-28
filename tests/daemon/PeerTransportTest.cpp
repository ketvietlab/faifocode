#include "cloud-privacy/CloudPrivacyTestAccess.h"
#include "cloud-privacy/FakeTransport.h"
#include "cloud-privacy/MemoryCredentials.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "transport/SelectedPath.h"
#include "transport/Signaling.h"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>
#include <atomic>
#include <rtc/rtc.hpp>

using namespace faifocode::daemon;
using namespace faifocode::daemon::transport;
using Access = CloudPrivacyTestAccess;

namespace {
class Link final : public PeerLink {
  public:
    QList<Packet> sent;
    bool blocked{false};
    bool stopped{false};
    bool send(const Packet& packet) override {
        if (blocked)
            return false;
        sent.append(packet);
        return true;
    }
    quint64 buffered(Channel) const override { return blocked ? SendQueue::highWater : 0; }
    void close() override { stopped = true; }
    void frame(const QJsonObject& frame) {
        emit received(Channel::Control, QJsonDocument(frame).toJson(QJsonDocument::Compact), false);
    }
    void hello(const QString& id) {
        frame({{"type", "hello"},
               {"connectionId", id},
               {"capabilities", QJsonArray{"transport.webrtc/1"}}});
    }
};
QJsonObject grant(const QString& id = "one", const QString& device = "device") {
    const auto now = QDateTime::currentDateTimeUtc();
    return {{"connectionId", id},
            {"deviceId", device},
            {"machineId", "machine-synthetic"},
            {"workspaceId", "workspace-synthetic"},
            {"ownerSubjectId", "owner"},
            {"credentialEpoch", 1},
            {"issuedAt", now.toString(Qt::ISODateWithMs)},
            {"expiresAt", now.addSecs(600).toString(Qt::ISODateWithMs)},
            {"capabilities", QJsonArray{"session.read", "session.rename", "session.delete"}}};
}
QJsonObject command() {
    return {{"id", "command-one"},
            {"idempotencyKey", "command-one"},
            {"kind", "session.rename"},
            {"capability", "session.rename"},
            {"workspaceId", "workspace-synthetic"},
            {"machineId", "machine-synthetic"},
            {"sessionId", "session"},
            {"sessionGeneration", 1},
            {"content", QJsonObject{{"senderDeviceId", "device"}, {"senderKeyVersion", 1}}}};
}
EventPage empty(const QString&, qint64 generation, qint64 cursor, qsizetype) {
    return {{}, cursor, generation, true, false};
}
} // namespace

class PeerTransportTest final : public QObject {
    Q_OBJECT
  private slots:
    void selectedPathDecisionTracksReconnectAndCompletedPairChanges() {
        using Type = rtc::Candidate::Type;
        SelectedPathDecision decision;
        QVERIFY(decision.shouldLog(Type::Host, Type::Host, false)); // channel open
        QVERIFY(!decision.shouldLog(Type::Host, Type::Host, false, true));
        QVERIFY(!decision.shouldLog(Type::Relayed, Type::Host, false)); // not Completed yet
        QVERIFY(decision.shouldLog(Type::Relayed, Type::Host, false, true));
        QVERIFY(!decision.shouldLog(Type::Relayed, Type::Host, false, true));
        QVERIFY(decision.shouldLog(Type::Relayed, Type::Host, true)); // real reconnect
        QVERIFY(!decision.shouldLog(Type::Relayed, Type::Host, false, true));
    }
    void selectedPathLogContainsOnlyBoundedTypes() {
        const auto at = QDateTime::fromMSecsSinceEpoch(1000, Qt::UTC);
        QCOMPARE(selectedPathLog(rtc::Candidate::Type::Relayed, rtc::Candidate::Type::Host, 7,
                                 false, at),
                 QString("ice-path local=relay remote=host turn=udp epoch=7 event=open "
                         "at=1970-01-01T00:00:01.000Z"));
        const auto changed = selectedPathLog(rtc::Candidate::Type::Relayed,
                                             rtc::Candidate::Type::Host, 7, false, at, true);
        QVERIFY(changed.contains("event=path-changed"));
        QVERIFY(!changed.contains("event=open"));
        const auto restarted = selectedPathLog(rtc::Candidate::Type::Host,
                                               static_cast<rtc::Candidate::Type>(999), 8, true, at);
        QVERIFY(
            restarted.contains("local=host remote=unknown turn=none epoch=8 event=ice-connected"));
    }
    void init() { r03::resetCredentials(); }
    void transfersAreBoundedOrderedAndExpire() {
        const QJsonObject frame{{"type", "command"}, {"payload", QString(200'000, 'x')}};
        const auto parts = FrameCodec::encode(frame, Channel::Control, 71);
        QVERIFY(parts.size() > 3);
        FrameCodec codec;
        QString error;
        QJsonObject result;
        for (const auto& part : parts) {
            QVERIFY(part.bytes.size() <= FrameCodec::messageLimit);
            result = codec.receive(part, 1, &error);
            QVERIFY2(error.isEmpty(), qPrintable(error));
        }
        QCOMPARE(result, frame);
        QVERIFY(codec.receive(parts[1], 2, &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(codec.receive(parts[0], 3, &error).isEmpty());
        QVERIFY(error.isEmpty());
        QVERIFY(codec.receive(parts[0], 4, &error).isEmpty());
        QVERIFY(!error.isEmpty());
        for (quint64 id = 1; id <= 4; ++id) {
            codec.receive(FrameCodec::encode(frame, Channel::Control, id).first(), 10, &error);
            QVERIFY(error.isEmpty());
        }
        codec.receive(FrameCodec::encode(frame, Channel::Control, 5).first(), 10, &error);
        QVERIFY(!error.isEmpty());
        QVERIFY(codec.expire(30'011));
        QVERIFY(FrameCodec::encode(
                    {{"type", "event"}, {"value", QString(FrameCodec::transferLimit, 'x')}},
                    Channel::Events, 1)
                    .isEmpty());
    }
    void strictPriorityAndAtomicQueueLimit() {
        Link link;
        SendQueue queue;
        QVERIFY(queue.append({{Channel::Bulk, "bulk", true},
                              {Channel::Events, "events", false},
                              {Channel::Control, "control", false}}));
        link.blocked = true;
        queue.flush(link);
        QVERIFY(link.sent.isEmpty());
        link.blocked = false;
        queue.flush(link);
        QCOMPARE(link.sent.size(), 3);
        QCOMPARE(link.sent[0].bytes, QByteArray("control"));
        QCOMPARE(link.sent[1].bytes, QByteArray("events"));
        QVERIFY(!queue.append({{Channel::Control, QByteArray(256 * 1024 + 1, 'x'), false}}));
        QVERIFY(queue.empty());
    }
    void helloEpochSupersedeAndRevocation() {
        RemotePeers peers(empty);
        QVERIFY(!peers.ticking());
        auto* first = new Link;
        QVERIFY(peers.accept("one", "device", 1, grant(), first, 10));
        QVERIFY(peers.ticking());
        first->hello("one");
        QCOMPARE(QJsonDocument::fromJson(first->sent[0].bytes).object().value("epoch").toInteger(),
                 10);
        auto* second = new Link;
        QVERIFY(peers.accept("two", "device", 1, grant("two"), second, 11));
        QVERIFY(!first->stopped);
        second->hello("two");
        QVERIFY(first->stopped);
        QCOMPARE(peers.size(), 1);
        QCOMPARE(QJsonDocument::fromJson(second->sent[0].bytes).object().value("epoch").toInteger(),
                 11);
        peers.revoke("device");
        QVERIFY(second->stopped);
        QCOMPARE(peers.size(), 0);
        QVERIFY(!peers.ticking()); // no peers, no wakeups (#126)
    }
    void grantScopeCapabilityAndExpiry() {
        RemotePeers peers(empty);
        auto* link = new Link;
        QVERIFY(peers.accept("one", "device", 1, grant(), link, 1));
        QVERIFY(!peers.authorized("one", command()));
        link->hello("one");
        QVERIFY(peers.authorized("one", command()));
        auto foreign = command();
        foreign.insert("workspaceId", "foreign");
        QVERIFY(!peers.authorized("one", foreign));
        auto wrong = command();
        wrong.insert("kind", "session.delete");
        wrong.insert("capability", "session.delete");
        QVERIFY(!peers.authorized("one", wrong));
        wrong = command();
        wrong.insert("capability", "session.read");
        QVERIFY(!peers.authorized("one", wrong));
        // Reading a new conversation's settings and preparing its first turn are part of
        // creating it: they carry session.create, as through the relay. The link is another
        // device's, so its hello does not supersede the first.
        auto creating = grant("two", "other");
        creating.insert("capabilities", QJsonArray{"session.read", "session.create"});
        auto* creator = new Link;
        QVERIFY(peers.accept("two", "other", 1, creating, creator, 2));
        creator->hello("two");
        for (const auto* kind :
             {"worktree.branches.read", "worktree.configuration.read", "session.prepare"}) {
            auto worktree = command();
            worktree.insert("kind", QString::fromLatin1(kind));
            worktree.insert("capability", "session.create");
            worktree.insert("sessionId", "");
            worktree.insert("sessionGeneration", 0);
            worktree.insert("content",
                            QJsonObject{{"senderDeviceId", "other"}, {"senderKeyVersion", 1}});
            QVERIFY2(peers.authorized("two", worktree), kind);
            worktree.insert("capability", QString::fromLatin1(kind));
            QVERIFY2(!peers.authorized("two", worktree), kind);
        }
        peers.close("two", "test_done");
        auto expired = grant();
        expired.insert("expiresAt",
                       QDateTime::currentDateTimeUtc().addSecs(-1).toString(Qt::ISODateWithMs));
        QVERIFY(!peers.renew("one", expired));
        auto expiring = grant();
        expiring.insert("expiresAt",
                        QDateTime::currentDateTimeUtc().addMSecs(30).toString(Qt::ISODateWithMs));
        QVERIFY(peers.renew("one", expiring));
        QTRY_COMPARE_WITH_TIMEOUT(peers.size(), 0, 1000);
    }
    void resumeAndLiveSubscribersAreFair() {
        QHash<QString, qint64> cursors;
        RemotePeers peers([&](const QString& session, qint64 generation, qint64 cursor, qsizetype) {
            cursors.insert(session, cursor);
            return EventPage{
                {QJsonObject{{"cursor", cursor + 1}}}, cursor + 1, generation, true, false};
        });
        auto* link = new Link;
        QVERIFY(peers.accept("one", "device", 1, grant(), link, 1));
        link->hello("one");
        link->frame({{"type", "subscribe"},
                     {"sessionId", "a"},
                     {"sessionGeneration", 1},
                     {"afterCursor", 4}});
        link->frame({{"type", "subscribe"},
                     {"sessionId", "b"},
                     {"sessionGeneration", 1},
                     {"afterCursor", 9}});
        peers.tick();
        peers.tick();
        QCOMPARE(cursors.value("a"), 4);
        QCOMPARE(cursors.value("b"), 9);
        peers.tick();
        peers.tick();
        QCOMPARE(cursors.value("a"),
                 4); // A caught-up subscription does no journal reads while idle.
        peers.eventsChanged("a");
        peers.eventsChanged("b");
        peers.tick();
        peers.tick();
        QCOMPARE(cursors.value("a"), 5);
        link->frame({{"type", "unsubscribe"}, {"sessionId", "a"}});
        peers.tick();
        peers.tick();
        QCOMPARE(cursors.value("a"), 5);
    }
    void signaturesBindOfferAnswerAndPairing() {
        CredentialStore store("peer-signature-test");
        CloudCrypto crypto(&store);
        const auto key =
            CloudCrypto::fromBase64Url(crypto.publicKeys().value("signingPublicKey").toString());
        QJsonObject offer{{"connectionId", "pc_abcdefghijklmnopqrstuvwx"},
                          {"deviceId", "device"},
                          {"deviceKeyVersion", 1},
                          {"grant", grant("pc_abcdefghijklmnopqrstuvwx")},
                          {"issuedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                          {"sdp", "fingerprint-original"}};
        const auto signedBytes = Signaling::offerBytes(offer);
        const auto signature = crypto.sign(signedBytes);
        QVERIFY(Signaling::verify(signedBytes, key, signature));
        offer.insert("sdp", "fingerprint-rewritten");
        QVERIFY(!Signaling::verify(Signaling::offerBytes(offer), key, signature));
        const auto answer = Signaling::answerBytes(offer, "answer", 1, "time");
        const auto signedAnswer = crypto.sign(answer);
        offer.insert("sdp", "different-offer");
        QVERIFY(!Signaling::verify(Signaling::answerBytes(offer, "answer", 1, "time"), key,
                                   signedAnswer));
    }
    void invalidOffersAndReplaysNeverCreatePeers() {
        RemotePeers peers(empty);
        int reads = 0;
        std::function<void(const QJsonObject&)> finish;
        Signaling signaling(
            &peers,
            [&](const QString&, int, auto callback) {
                ++reads;
                finish = callback;
            },
            [](const QByteArray&) { return QByteArray{}; });
        signaling.configure("workspace-synthetic", "machine-synthetic", 1, true);
        QSignalSpy sent(&signaling, &Signaling::outgoing);
        const QString id = "pc_abcdefghijklmnopqrstuvwx";
        QJsonObject offer{{"type", "signal.offer"},
                          {"connectionId", id},
                          {"deviceId", "device"},
                          {"deviceKeyVersion", 1},
                          {"grant", grant(id)},
                          {"sdp", "invalid"},
                          {"issuedAt", QDateTime::currentDateTimeUtc().addSecs(-301).toString(
                                           Qt::ISODateWithMs)}};
        signaling.receive(offer);
        QCOMPARE(reads, 0);
        offer.insert("issuedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        signaling.receive(offer);
        QCOMPARE(reads, 1);
        finish(
            {{"id", "device"}, {"keyVersion", 1}, {"status", "active"}, {"keys", QJsonObject{}}});
        QCOMPARE(peers.size(), 0);
        signaling.receive(offer);
        QCOMPARE(reads, 1); // Invalid/replayed offers cannot create additional key fetches.
        QVERIFY(sent.size() >= 3);
    }

    void signedNativePairCarriesFramesAndBulk() {
        // Exercise the real native open callback, not only the formatter.
        QTest::ignoreMessage(
            QtInfoMsg,
            QRegularExpression("^ice-path local=(host|srflx|prflx|relay|unknown) "
                               "remote=(host|srflx|prflx|relay|unknown) turn=(udp|none|unknown) "
                               "epoch=[0-9]+ event=open at=[0-9TZ:.-]+$"));
        const QString id = "pc_abcdefghijklmnopqrstuvwx";
        CredentialStore hostStore("native-host"), deviceStore("native-device");
        CloudCrypto hostCrypto(&hostStore), deviceCrypto(&deviceStore);
        const auto keys = deviceCrypto.publicKeys();
        const auto hostKey = CloudCrypto::fromBase64Url(
            hostCrypto.publicKeys().value("signingPublicKey").toString());
        RemotePeers peers(empty);
        Signaling signaling(
            &peers,
            [&](const QString&, int, auto callback) {
                callback(
                    {{"id", "device"}, {"keyVersion", 1}, {"status", "active"}, {"keys", keys}});
            },
            [&](const QByteArray& bytes) { return hostCrypto.sign(bytes); });
        signaling.configure("workspace-synthetic", "machine-synthetic", 1, true);
        rtc::Configuration config;
        config.disableAutoNegotiation = true;
        config.maxMessageSize = FrameCodec::messageLimit;
        auto client = std::make_shared<rtc::PeerConnection>(config);
        QObject context;
        QJsonObject offer;
        bool answerVerified = false;
        client->onLocalDescription([&](rtc::Description description) {
            const auto sdp = QString::fromStdString(std::string(description));
            QMetaObject::invokeMethod(
                &context,
                [&, sdp] {
                    offer = {
                        {"type", "signal.offer"},
                        {"connectionId", id},
                        {"deviceId", "device"},
                        {"deviceKeyVersion", 1},
                        {"grant", grant(id)},
                        {"sdp", sdp},
                        {"issuedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
                    offer.insert("signature",
                                 QString::fromLatin1(CloudCrypto::base64Url(
                                     deviceCrypto.sign(Signaling::offerBytes(offer)))));
                    signaling.receive(offer);
                },
                Qt::QueuedConnection);
        });
        client->onLocalCandidate([&](rtc::Candidate candidate) {
            const auto text = QString::fromStdString(std::string(candidate));
            const auto mid = QString::fromStdString(candidate.mid());
            QMetaObject::invokeMethod(
                &context,
                [&, text, mid] {
                    signaling.receive({{"type", "signal.candidate"},
                                       {"connectionId", id},
                                       {"candidate", text},
                                       {"sdpMid", mid}});
                },
                Qt::QueuedConnection);
        });
        connect(&signaling, &Signaling::outgoing, &context, [&](const QJsonObject& message) {
            if (message.value("type") == "signal.answer") {
                const auto sdp = message.value("sdp").toString();
                answerVerified = Signaling::verify(
                    Signaling::answerBytes(offer, sdp, 1, message.value("issuedAt").toString()),
                    hostKey, CloudCrypto::fromBase64Url(message.value("signature").toString()));
                if (answerVerified)
                    client->setRemoteDescription(rtc::Description(sdp.toStdString(), "answer"));
            } else if (message.value("type") == "signal.candidate" &&
                       message.value("candidate").isString()) {
                client->addRemoteCandidate(
                    rtc::Candidate(message.value("candidate").toString().toStdString(),
                                   message.value("sdpMid").toString().toStdString()));
            }
        });
        auto control = client->createDataChannel("control");
        auto events = client->createDataChannel("events");
        auto bulk = client->createDataChannel("bulk");
        std::atomic<bool> welcome{false};
        control->onMessage([&](rtc::message_variant value) {
            if (auto text = std::get_if<std::string>(&value))
                if (QJsonDocument::fromJson(QByteArray::fromStdString(*text))
                        .object()
                        .value("type") == "welcome")
                    welcome = true;
        });
        client->setLocalDescription();
        QTRY_VERIFY_WITH_TIMEOUT(answerVerified, 10'000);
        QTRY_VERIFY_WITH_TIMEOUT(control->isOpen() && events->isOpen() && bulk->isOpen(), 10'000);
        control->send(QJsonDocument(QJsonObject{{"type", "hello"},
                                                {"connectionId", id},
                                                {"capabilities", QJsonArray{"transport.webrtc/1"}}})
                          .toJson(QJsonDocument::Compact)
                          .toStdString());
        QTRY_VERIFY_WITH_TIMEOUT(welcome.load(), 3000);
        std::atomic<int> bytes{0};
        bulk->onMessage([&](rtc::message_variant message) {
            if (auto data = std::get_if<rtc::binary>(&message))
                bytes += int(data->size());
        });
        QVERIFY(peers.send(id, {{"type", "command.result"}, {"payload", QString(150'000, 'x')}}));
        QTRY_VERIFY_WITH_TIMEOUT(bytes.load() > 150'000, 3000);
        signaling.receive({{"type", "device.revoked"}, {"deviceId", "device"}});
        QCOMPARE(peers.size(), 0);
        client->resetCallbacks();
        control->resetCallbacks();
        bulk->resetCallbacks();
        events->resetCallbacks();
        client->close();
    }
    void encryptedProjectionAndCrossPathCommandDeduplication() {
        QTemporaryDir dir;
        LocalJournal journal(dir.filePath("journal.sqlite"));
        StoredSession session;
        session.id = "session";
        session.worktreePath = dir.path();
        session.state = "ready";
        session.adapter = "codex";
        QVERIFY(journal.upsertSession(session));
        CodexAdapter provider(dir.filePath("never-run-provider"));
        SessionHost host(&journal, &provider);
        r03::Transport network;
        CloudControlClient cloud(&journal, &host);
        Access::configure(cloud, network);
        CredentialStore deviceStore("peer-device");
        CloudCrypto device(&deviceStore);
        const auto deviceKeys = device.publicKeys();
        Access::pinDevice(cloud, "device", 1, deviceKeys);
        network.statusForPath.insert("/v2/device-keys/device/1", 200);
        network.responseForPath.insert("/v2/device-keys/device/1",
                                       QJsonDocument(QJsonObject{{"keys", deviceKeys}}).toJson());
        const auto machineKey = CloudCrypto::fromBase64Url(
            Access::crypto(cloud).publicKeys().value("signingPublicKey").toString());
        const QJsonObject recipient{{"id", "device"}, {"keyVersion", 1}, {"keys", deviceKeys}};
        auto wrapped = Access::crypto(cloud).wrapSessionKey("session", 1, 1, recipient,
                                                            "machine-synthetic", 1);
        QString error;
        QVERIFY2(device.importSessionKey(wrapped, machineKey, "device", 1, &error),
                 qPrintable(error));
        auto sealed = command();
        auto shell = sealed.value("content").toObject();
        shell.insert("keyId", "session:1:1");
        shell.insert("keyEpoch", 1);
        sealed.insert("content", shell);
        sealed.insert("content", device.encrypt("{\"title\":\"Renamed once\"}",
                                                Access::commandAad(cloud, sealed), "session", 1, 1,
                                                "device", 1, &error));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        auto* link = new Link;
        auto& peers = Access::peers(cloud);
        QVERIFY(peers.accept("one", "device", 1, grant(), link, 1));
        link->hello("one");
        link->frame({{"type", "command"}, {"command", sealed}});
        QTRY_VERIFY_WITH_TIMEOUT(link->sent.size() >= 2, 3000);
        const auto result = QJsonDocument::fromJson(link->sent[1].bytes).object();
        QCOMPARE(result.value("type").toString(), "command.result");
        QCOMPARE(result.value("result").toObject().value("status").toString(), "completed");
        const auto first = journal.eventsAfter("session", 1, 0);
        QVERIFY(!first.isEmpty());
        sealed.insert("attempt", 1);
        sealed.insert("claimToken", "synthetic");
        Access::execute(cloud, sealed); // Same ciphertext delivered by the mailbox after path loss.
        QCOMPARE(journal.eventsAfter("session", 1, 0).size(), first.size());
        const auto page = Access::peerEvents(cloud, "session", 1, 0);
        QVERIFY(!page.reset);
        QVERIFY(page.live);
        QVERIFY(!page.events.isEmpty());
        QVERIFY(!QJsonDocument(page.events).toJson().contains("Renamed once"));
        const auto event = page.events.last().toObject();
        const auto content = event.value("content").toObject();
        const auto local = first.last().toObject();
        const auto plaintext = device.decrypt(content, Access::aad(cloud, local, content),
                                              machineKey, "session", 1, &error);
        QVERIFY2(!plaintext.isEmpty(), qPrintable(error));
        QVERIFY(Access::peerEvents(cloud, "session", 2, 0).reset);
        peers.closeAll();
    }
    // A phone restores history only over its WebRTC link. A page of 128 large events sealed
    // to more than the relay's 512 KiB was refused ("Conversation unavailable"); over the link
    // the whole page comes back in one sealed command result, up to 5 MiB, with no relay upload.
    void restoreOverAPeerReturnsTheWholePageInOneSealedResult() {
        QTemporaryDir dir;
        LocalJournal journal(dir.filePath("journal.sqlite"));
        StoredSession session;
        session.id = "session";
        session.worktreePath = dir.path();
        session.state = "ready";
        session.adapter = "codex";
        QVERIFY(journal.upsertSession(session));
        QVERIFY(journal.appendEvent("session", 1, "user.message", {{"text", "prompt"}}) > 0);
        for (int index = 0; index < 140; ++index)
            QVERIFY(journal.appendEvent(
                        "session", 1, "item.completed",
                        {{"item", QJsonObject{{"id", QString::number(index)},
                                              {"type", "agentMessage"},
                                              {"text", QString(3400, QChar('a' + index % 26))}}}}) >
                    0);
        const qint64 head = journal.sessions().first().lastCursor;
        CodexAdapter provider(dir.filePath("never-run-provider"));
        SessionHost host(&journal, &provider);
        r03::Transport network;
        CloudControlClient cloud(&journal, &host);
        Access::configure(cloud, network);
        CredentialStore deviceStore("peer-restore-device");
        CloudCrypto device(&deviceStore);
        const auto deviceKeys = device.publicKeys();
        Access::pinDevice(cloud, "device", 1, deviceKeys);
        const auto machineKey = CloudCrypto::fromBase64Url(
            Access::crypto(cloud).publicKeys().value("signingPublicKey").toString());
        const QJsonObject recipient{{"id", "device"}, {"keyVersion", 1}, {"keys", deviceKeys}};
        QString error;
        QVERIFY2(device.importSessionKey(Access::crypto(cloud).wrapSessionKey(
                                             "session", 1, 1, recipient, "machine-synthetic", 1),
                                         machineKey, "device", 1, &error),
                 qPrintable(error));
        auto* link = new Link;
        auto& peers = Access::peers(cloud);
        auto restoring = grant();
        restoring.insert("capabilities", QJsonArray{"session.read", "transcript.restore_window"});
        QVERIFY(peers.accept("one", "device", 1, restoring, link, 1));
        link->hello("one");
        const auto restore = [&](const QString& id, qint64 byteCap) {
            const QJsonObject command{
                {"id", id},
                {"idempotencyKey", id},
                {"kind", "transcript.restore_window"},
                {"capability", "transcript.restore_window"},
                {"workspaceId", "workspace-synthetic"},
                {"machineId", "machine-synthetic"},
                {"sessionId", "session"},
                {"sessionGeneration", 1},
                {"ownerSubjectId", "owner"},
                {"credentialEpoch", 1},
                {"snapshotCursor", head},
                {"requestedByteCap", byteCap},
                {"deadlineAt", QDateTime::currentDateTimeUtc().addSecs(300).toString(Qt::ISODate)},
                {"attempt", 0},
                {"_peerConnection", "one"},
                {"content", QJsonObject{{"senderDeviceId", "device"}, {"senderKeyVersion", 1}}}};
            const auto sent = link->sent.size();
            Access::restore(cloud, command,
                            {{"before_cursor", 0}, {"turn_limit", 3}, {"event_limit", 128}});
            FrameCodec codec;
            QJsonObject frame;
            qsizetype bytes = 0;
            QElapsedTimer timer;
            timer.start();
            for (auto index = sent; frame.isEmpty() && timer.elapsed() < 5000;) {
                if (index == link->sent.size()) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                    continue;
                }
                const auto& packet = link->sent.at(index++);
                bytes += packet.bytes.size();
                frame = codec.receive(packet, 1, &error);
            }
            const auto result = frame.value("result").toObject();
            const auto content = result.value("encryptedResult").toObject();
            const auto plaintext =
                device.decrypt(content,
                               Access::resultAad(cloud, command, result.value("attempt").toInt(),
                                                 result.value("status").toString(),
                                                 result.value("resultCode").toString(), content),
                               machineKey, "session", 1, &error);
            return std::tuple{frame.value("type").toString(),
                              QJsonDocument::fromJson(plaintext).object(), bytes};
        };

        const auto [type, page, bytes] = restore("restore-peer-0001", 5 * 1024 * 1024);
        QCOMPARE(type, QString("command.result"));
        QCOMPARE(page.value("ok").toBool(), true);
        QCOMPARE(page.value("restore_response_version").toInt(), 2);
        QCOMPARE(page.value("snapshot_cursor").toInteger(), head);
        const auto window = page.value("page").toObject();
        QCOMPARE(window.value("events").toArray().size(), 128);
        QCOMPARE(page.value("response_digest").toString(),
                 QString::fromLatin1(
                     QCryptographicHash::hash(QJsonDocument(window).toJson(QJsonDocument::Compact),
                                              QCryptographicHash::Sha256)
                         .toHex()));
        // Beyond what one relay restore could carry, and nothing went to the relay.
        QVERIFY(bytes > 512 * 1024);
        QVERIFY(std::none_of(
            network.requests.cbegin(), network.requests.cend(),
            [](const auto& request) { return request.url().path().contains("restore-requests"); }));
        QVERIFY(Access::error(cloud).isEmpty());

        const auto [refusedType, refused, refusedBytes] =
            restore("restore-peer-0002", CloudControlClient::peerRestoreByteCap + 1);
        Q_UNUSED(refusedBytes);
        QCOMPARE(refusedType, QString("command.result"));
        QCOMPARE(refused.value("ok").toBool(), false);
        QCOMPARE(refused.value("error_code").toString(), QString("transcript_unavailable"));
        peers.closeAll();
    }
    // A new conversation's settings are read, and its first turn prepared, before it exists: a
    // peer link carries those commands with no session instead of closing on them.
    void worktreeCommandsNeedNoSessionOnAPeerLink() {
        QTemporaryDir dir;
        LocalJournal journal(dir.filePath("journal.sqlite"));
        CodexAdapter provider(dir.filePath("never-run-provider"));
        SessionHost host(&journal, &provider);
        r03::Transport network;
        CloudControlClient cloud(&journal, &host);
        Access::configure(cloud, network);
        CredentialStore deviceStore("peer-worktree-device");
        CloudCrypto device(&deviceStore);
        Access::pinDevice(cloud, "device", 1, device.publicKeys());
        auto creating = grant();
        creating.insert("capabilities",
                        QJsonArray{"session.read", "session.create", "session.rename"});
        auto& peers = Access::peers(cloud);
        auto* link = new Link;
        QVERIFY(peers.accept("one", "device", 1, creating, link, 1));
        link->hello("one");
        const auto sessionless = [](const QString& kind, const QString& capability) {
            auto sent = command();
            sent.insert("id", "command-" + kind);
            sent.insert("idempotencyKey", "command-" + kind);
            sent.insert("kind", kind);
            sent.insert("capability", capability);
            sent.insert("sessionId", "");
            sent.insert("sessionGeneration", 0);
            return sent;
        };
        for (const auto* kind : {"worktree.configuration.read", "session.prepare"}) {
            link->frame({{"type", "command"},
                         {"command", sessionless(QString::fromLatin1(kind), "session.create")}});
            QVERIFY2(peers.link("one"), kind);
        }
        // A conversation command still needs the conversation it names.
        link->frame(
            {{"type", "command"}, {"command", sessionless("session.rename", "session.rename")}});
        QVERIFY(!peers.link("one"));
        peers.closeAll();
    }
    // ADR 0116 §2: a team command rides a peer link only under a team capability the grant
    // holds, never under its kind.
    void teamCommandsNeedATeamCapabilityInTheGrant() {
        RemotePeers peers(empty);
        auto* link = new Link;
        auto teams = grant();
        teams.insert("capabilities", QJsonArray{"session.read", "teams.read"});
        QVERIFY(peers.accept("one", "device", 1, teams, link, 1));
        link->hello("one");
        // The welcome tells the phone this link carries teams; another grant's does not.
        const auto welcome = [](const Link& sent) {
            for (const auto& packet : sent.sent) {
                const auto frame = QJsonDocument::fromJson(packet.bytes).object();
                if (frame.value("type") == QJsonValue("welcome"))
                    return frame.value("capabilities").toArray();
            }
            return QJsonArray{};
        };
        QVERIFY(welcome(*link).contains("teams.remote/1"));
        QVERIFY(welcome(*link).contains("teams.refresh/1"));
        auto team = command();
        team.insert("kind", "team.list");
        team.insert("capability", "teams.read");
        team.insert("sessionId", "");
        team.insert("sessionGeneration", 0);
        QVERIFY(peers.authorized("one", team));
        team.insert("capability", "team.list");
        QVERIFY(!peers.authorized("one", team));
        team.insert("kind", "team.create");
        team.insert("capability", "teams.write");
        QVERIFY(!peers.authorized("one", team)); // Not in this grant.
        auto* other = new Link;
        QVERIFY(peers.accept("two", "other", 1, grant("two", "other"), other, 2));
        other->hello("two");
        QVERIFY(!welcome(*other).contains("teams.remote/1"));
        QVERIFY(!welcome(*other).contains("teams.refresh/1"));
        team.insert("kind", "team.list");
        team.insert("capability", "teams.read");
        team.insert("content", QJsonObject{{"senderDeviceId", "other"}, {"senderKeyVersion", 1}});
        QVERIFY(!peers.authorized("two", team)); // A grant without teams.
        peers.closeAll();
    }
    // A team read sent on a peer link reaches the team handler with no conversation, and its
    // answer comes back on the link, sealed to the device that sent it.
    void aTeamReadIsAnsweredOnThePeerLink() {
        QTemporaryDir dir;
        LocalJournal journal(dir.filePath("journal.sqlite"));
        CodexAdapter provider(dir.filePath("never-run-provider"));
        SessionHost host(&journal, &provider);
        r03::Transport network;
        CloudControlClient cloud(&journal, &host);
        Access::configure(cloud, network);
        Access::machineKeyVersion(cloud, 1);
        CredentialStore deviceStore("peer-team-device");
        CloudCrypto device(&deviceStore);
        const auto deviceKeys = device.publicKeys();
        Access::pinDevice(cloud, "device", 1, deviceKeys);
        network.statusForPath.insert("/v2/device-keys/device/1", 200);
        network.responseForPath.insert("/v2/device-keys/device/1",
                                       QJsonDocument(QJsonObject{{"keys", deviceKeys}}).toJson());
        const auto macKeys = Access::crypto(cloud).publicKeys();
        const QString id = QStringLiteral("team-command-peer-one");
        auto team = command();
        team.insert("id", id);
        team.insert("idempotencyKey", "phone-action-" + id);
        team.insert("kind", "team.list");
        team.insert("capability", "teams.read");
        team.insert("sessionId", "");
        team.insert("sessionGeneration", 0);
        // What the daemon sees: the link stamps the grant's owner and attempt 0.
        auto stamped = team;
        stamped.insert("ownerSubjectId", "owner");
        stamped.insert("attempt", 0);
        QString error;
        const auto content = device.encryptSealedBound(
            "{}",
            [&](const QJsonObject& envelope) {
                auto bound = stamped;
                bound.insert("content", envelope);
                return Access::commandAad(cloud, bound);
            },
            CloudCrypto::fromBase64Url(macKeys.value("agreementPublicKey").toString()), id,
            "team-command:" + id, "machine-synthetic", 1, "device", 1, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        team.insert("content", content);
        stamped.insert("content", content);
        auto teams = grant();
        teams.insert("capabilities", QJsonArray{"session.read", "teams.read"});
        auto& peers = Access::peers(cloud);
        auto* link = new Link;
        QVERIFY(peers.accept("one", "device", 1, teams, link, 1));
        link->hello("one");
        link->frame({{"type", "command"}, {"command", team}});
        QVERIFY(peers.link("one"));
        QJsonObject result;
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                for (const auto& packet : link->sent) {
                    const auto frame = QJsonDocument::fromJson(packet.bytes).object();
                    if (frame.value("type") == QJsonValue("command.result"))
                        result = frame.value("result").toObject();
                }
                return !result.isEmpty();
            }(),
            5000);
        QCOMPARE(result.value("id").toString(), id);
        QCOMPARE(result.value("status").toString(), QStringLiteral("completed"));
        QCOMPARE(result.value("attempt").toInt(-1), 0);
        const auto sealed = result.value("encryptedResult").toObject();
        const QJsonObject shell{{"keyId", sealed.value("keyId")},
                                {"keyEpoch", sealed.value("keyEpoch")},
                                {"senderDeviceId", sealed.value("senderDeviceId")},
                                {"senderKeyVersion", sealed.value("senderKeyVersion")}};
        const auto plaintext = device.decryptSealedAs(
            sealed,
            Access::resultAad(cloud, stamped, 0, result.value("status").toString(),
                              result.value("resultCode").toString(), shell),
            CloudCrypto::fromBase64Url(macKeys.value("signingPublicKey").toString()), id,
            "team-result:" + id, &error);
        QVERIFY2(!plaintext.isEmpty(), qPrintable(error));
        const auto answer = QJsonDocument::fromJson(plaintext).object();
        QVERIFY2(answer.value("ok").toBool(), plaintext.constData());
        QVERIFY(answer.value("teams").isArray());
        // Nothing went to the mailbox.
        for (const auto& request : network.requests)
            QVERIFY(!request.url().path().endsWith("/ack"));
        peers.closeAll();
    }
    // The relay's device list is only a hint: a relay link opens for a pinned device alone, and
    // closes when the pin goes away.
    void relayLinksOpenOnlyForPinnedDevices() {
        QTemporaryDir dir;
        LocalJournal journal(dir.filePath("journal.sqlite"));
        CodexAdapter provider(dir.filePath("never-run-provider"));
        SessionHost host(&journal, &provider);
        r03::Transport network;
        CloudControlClient cloud(&journal, &host);
        Access::configure(cloud, network);
        CredentialStore deviceStore("relay-device");
        CloudCrypto device(&deviceStore);
        const auto keys = device.publicKeys();
        const QJsonArray listed{
            QJsonObject{{"id", "device"}, {"keyVersion", 1}, {"status", "active"}, {"keys", keys}}};
        network.statusForPath.insert("/v2/devices", 200);
        network.responseForPath.insert("/v2/devices", QJsonDocument(listed).toJson());
        auto& signaling = Access::signaling(cloud);
        auto& peers = Access::peers(cloud);
        signaling.configure("workspace-synthetic", "machine-synthetic", 1, true);
        signaling.setForwardOnly(true);
        const QJsonObject frame{{"type", "frame"},
                                {"deviceId", "device"},
                                {"frame", QJsonObject{{"type", "subscribe"},
                                                      {"sessionId", "session"},
                                                      {"sessionGeneration", 1},
                                                      {"afterCursor", 0}}}};
        const auto lookups = [&] {
            int count = 0;
            for (const auto& request : std::as_const(network.requests))
                count += request.url().path() == "/v2/devices";
            return count;
        };
        // A second lookup starts only once the first answered, so the refusal is settled.
        QTRY_VERIFY_WITH_TIMEOUT((signaling.receive(frame), lookups() >= 2), 3000);
        QCOMPARE(peers.size(), 0);

        Access::pinDevice(cloud, "device", 1, keys);
        QTRY_VERIFY_WITH_TIMEOUT((signaling.receive(frame), peers.size() == 1), 3000);
        QVERIFY(peers.link(RemotePeers::relayId("device")));

        // Replacing the pin (a device paired again with new keys) closes the link at once, with
        // no device list refresh in between.
        CredentialStore newStore("relay-device-new");
        CloudCrypto newDevice(&newStore);
        const QJsonObject replaced{
            {"id", "device"}, {"keyVersion", 2}, {"keys", newDevice.publicKeys()}};
        network.statusForPath.insert("/v2/pairing/tickets/ticket", 200);
        network.responseForPath.insert(
            "/v2/pairing/tickets/ticket",
            QJsonDocument(QJsonObject{{"id", "ticket"},
                                      {"status", "claimed"},
                                      {"claimedDevice", replaced},
                                      {"claimDigest", DevicePins::claimDigest("ticket", replaced)}})
                .toJson());
        network.statusForPath.insert("/v2/pairing/tickets/ticket/approve", 200);
        network.responseForPath.insert("/v2/pairing/tickets/ticket/approve", "{}");
        bool approved = false;
        cloud.handleLocal("remote.pairing.approve",
                          {{"ticket_id", "ticket"},
                           {"claim_digest", DevicePins::claimDigest("ticket", replaced)}},
                          [&](const QJsonObject&, const QString& error) {
                              QVERIFY2(error.isEmpty(), qPrintable(error));
                              approved = true;
                          });
        QTRY_VERIFY_WITH_TIMEOUT(approved, 3000);
        QCOMPARE(peers.size(), 0);
        network.responseForPath.insert(
            "/v2/devices", QJsonDocument(QJsonArray{QJsonObject{{"id", "device"},
                                                                {"keyVersion", 2},
                                                                {"status", "active"},
                                                                {"keys", replaced.value("keys")}}})
                               .toJson());

        // A link opened for the old key is also closed by a device list that carries another
        // key version for it.
        QTRY_VERIFY_WITH_TIMEOUT((signaling.receive(frame), peers.size() == 1), 3000);
        signaling.refreshDevices(
            QJsonArray{QJsonObject{{"id", "device"}, {"keyVersion", 3}, {"status", "active"}}});
        QCOMPARE(peers.size(), 0);

        // Removing the pin through the client's own revoke path closes it before any refresh.
        QTRY_VERIFY_WITH_TIMEOUT((signaling.receive(frame), peers.size() == 1), 3000);
        network.statusForPath.insert("/v2/devices/device/revoke", 200);
        network.responseForPath.insert("/v2/devices/device/revoke", "{}");
        bool revoked = false;
        cloud.handleLocal("remote.device.revoke", {{"device_id", "device"}},
                          [&](const QJsonObject&, const QString& error) {
                              QVERIFY2(error.isEmpty(), qPrintable(error));
                              revoked = true;
                          });
        QTRY_VERIFY_WITH_TIMEOUT(revoked, 3000);
        QCOMPARE(peers.size(), 0);
        QVERIFY(!Access::pins(cloud).trusts(replaced));
        // With the pin gone, the same subscribe opens nothing.
        const auto after = lookups();
        QTRY_VERIFY_WITH_TIMEOUT((signaling.receive(frame), lookups() > after + 1), 3000);
        QCOMPARE(peers.size(), 0);
    }
    // The host's appended events raise a content-free notice only while events are forwarded.
    void pushSignalsFollowTheForwardOnlyCapability() {
        QTemporaryDir dir;
        LocalJournal journal(dir.filePath("journal.sqlite"));
        CodexAdapter provider(dir.filePath("never-run-provider"));
        SessionHost host(&journal, &provider);
        r03::Transport network;
        CloudControlClient cloud(&journal, &host);
        Access::configure(cloud, network);
        auto& signaling = Access::signaling(cloud);
        auto& notices = Access::pushSignals(cloud);
        const QJsonObject event{{"session_id", "session"},
                                {"cursor", 7},
                                {"event_type", "turn.completed"},
                                {"payload", QJsonObject{{"text", "never sent"}}}};
        signaling.configure("workspace-synthetic", "machine-synthetic", 1, true);
        emit host.eventReady(event); // uploading: no notice
        QCOMPARE(notices.pending(), 0);
        signaling.setForwardOnly(true);
        emit host.eventReady(event); // the relay socket is closed: held, bounded
        QCOMPARE(notices.pending(), 1);
        signaling.setForwardOnly(false);
        emit host.eventReady(event);
        QCOMPARE(notices.pending(), 0);
        signaling.setForwardOnly(true);
        emit host.eventReady(event);
        signaling.configure({}, {}, 1, false); // sign-out drops what waits
        emit host.eventReady(event);
        QCOMPARE(notices.pending(), 0);
    }
    // The heartbeat lists the capability; once the answer lists it too, events leave as frames
    // and notices only, and a withdrawn answer resumes uploads after the journal head.
    void forwardOnlyMovesEventsToFramesAndBack() {
        QTemporaryDir dir;
        LocalJournal journal(dir.filePath("journal.sqlite"));
        StoredSession session;
        session.id = "session";
        session.worktreePath = dir.path();
        session.state = "ready";
        session.adapter = "codex";
        QVERIFY(journal.upsertSession(session));
        CodexAdapter provider(dir.filePath("never-run-provider"));
        SessionHost host(&journal, &provider);
        r03::Transport network;
        network.statusForPath.insert("/v2/events:append", 202);
        CloudControlClient cloud(&journal, &host);
        Access::configure(cloud, network);
        CredentialStore deviceStore("forward-device");
        CloudCrypto device(&deviceStore);
        const auto keys = device.publicKeys();
        auto& signaling = Access::signaling(cloud);
        auto& peers = Access::peers(cloud);
        signaling.configure("workspace-synthetic", "machine-synthetic", 1, true);
        QJsonArray frames;
        signaling.setRelaySender([&](const QJsonObject& message) {
            frames.append(message);
            return true;
        });
        Access::pinDevice(cloud, "device", 1, keys);
        QVERIFY(!Access::crypto(cloud)
                     .wrapSessionKey("session", 1, 1,
                                     {{"id", "device"}, {"keyVersion", 1}, {"keys", keys}},
                                     "machine-synthetic", 1)
                     .isEmpty());
        Access::heartbeatAnswer(
            cloud, {{"compatibility",
                     QJsonObject{{"capabilities", QJsonArray{"events.forward_only/1"}}}}});
        QVERIFY(Access::eventsForwardOnly(cloud));
        // The answer reconfigures signaling from the enrollment, which the test has none of.
        signaling.configure("workspace-synthetic", "machine-synthetic", 1, true);
        signaling.setForwardOnly(true);
        QVERIFY(signaling.forwardOnlyActive());
        const QJsonObject subscribe{{"type", "frame"},
                                    {"deviceId", "device"},
                                    {"frame", QJsonObject{{"type", "subscribe"},
                                                          {"sessionId", "session"},
                                                          {"sessionGeneration", 1},
                                                          {"afterCursor", 0}}}};
        network.statusForPath.insert("/v2/devices", 200);
        network.responseForPath.insert(
            "/v2/devices",
            QJsonDocument(
                QJsonArray{QJsonObject{
                    {"id", "device"}, {"keyVersion", 1}, {"status", "active"}, {"keys", keys}}})
                .toJson());
        QTRY_VERIFY_WITH_TIMEOUT((signaling.receive(subscribe), peers.size() == 1), 3000);
        frames = QJsonArray{};

        QString error;
        const qint64 first =
            journal.appendEvent("session", 1, "turn.completed", {{"text", "synthetic"}}, &error);
        QVERIFY2(first > 0, qPrintable(error));
        emit host.eventReady(QJsonObject{{"session_id", "session"},
                                         {"cursor", first},
                                         {"event_type", "turn.completed"},
                                         {"payload", QJsonObject{{"text", "synthetic"}}}});
        Access::uploadAll(cloud);
        QCoreApplication::processEvents();
        const auto appends = [&] {
            int count = 0;
            for (const auto& request : std::as_const(network.requests))
                count += request.url().path() == "/v2/events:append";
            return count;
        };
        QCOMPARE(appends(), 0);
        // The event reaches the subscriber as a frame (live, or in a page).
        QTRY_VERIFY_WITH_TIMEOUT(
            std::any_of(
                frames.cbegin(), frames.cend(),
                [](const QJsonValue& value) {
                    const auto inner = value.toObject().value("frame").toObject();
                    return inner.value("type") == "events" &&
                           !inner.value("page").toObject().value("events").toArray().isEmpty();
                }),
            3000);
        QCOMPARE(Access::pushSignals(cloud).pending(), 1); // and a content-free notice waits

        Access::heartbeatAnswer(cloud,
                                {{"compatibility", QJsonObject{{"capabilities", QJsonArray{}}}}});
        QVERIFY(!Access::eventsForwardOnly(cloud));
        QVERIFY(!signaling.forwardOnlyActive());
        const qint64 second =
            journal.appendEvent("session", 1, "turn.completed", {{"text", "synthetic"}}, &error);
        QVERIFY2(second > first, qPrintable(error));
        network.responseForPath.insert(
            "/v2/events:append",
            QJsonDocument(
                QJsonObject{{"acceptedThrough", QJsonArray{QJsonObject{{"sessionId", "session"},
                                                                       {"sessionGeneration", 1},
                                                                       {"cursor", second}}}}})
                .toJson(QJsonDocument::Compact));
        Access::noteEvent(cloud, second, "session");
        Access::uploadAll(cloud);
        QTRY_COMPARE_WITH_TIMEOUT(appends(), 1, 3000);
        for (qsizetype i = 0; i < network.requests.size(); ++i) {
            if (network.requests.at(i).url().path() != "/v2/events:append")
                continue;
            const auto events =
                QJsonDocument::fromJson(network.bodies.at(i)).object().value("events").toArray();
            QCOMPARE(events.size(), 1); // only the event journaled after the withdrawal
            QCOMPARE(events.at(0).toObject().value("cursor").toInteger(), second);
        }
    }
    void largeItemsReachThePeerWithTheirChunks() {
        QTemporaryDir dir;
        LocalJournal journal(dir.filePath("journal.sqlite"));
        StoredSession session;
        session.id = "session";
        session.worktreePath = dir.path();
        session.state = "ready";
        session.adapter = "codex";
        QVERIFY(journal.upsertSession(session));
        CodexAdapter provider(dir.filePath("never-run-provider"));
        SessionHost host(&journal, &provider);
        r03::Transport network;
        CloudControlClient cloud(&journal, &host);
        Access::configure(cloud, network);
        CredentialStore deviceStore("peer-device");
        CloudCrypto device(&deviceStore);
        const QJsonObject recipient{
            {"id", "device"}, {"keyVersion", 1}, {"keys", device.publicKeys()}};
        QVERIFY(!Access::crypto(cloud)
                     .wrapSessionKey("session", 1, 1, recipient, "machine-synthetic", 1)
                     .isEmpty());
        QString error;
        const QString text(600 * 1024, 'x');
        QVERIFY2(journal.appendEvent("session", 1, "user.message", {{"text", "write it"}}, &error) >
                     0,
                 qPrintable(error));
        QVERIFY2(
            journal.appendEvent(
                "session", 1, "item.completed",
                {{"item_id", "large"},
                 {"item_type", "agentMessage"},
                 {"item", QJsonObject{{"id", "large"}, {"type", "agentMessage"}, {"text", text}}}},
                &error) > 0,
            qPrintable(error));
        QVERIFY2(journal.appendEvent("session", 1, "turn.completed", {{"status", "completed"}},
                                     &error) > 0,
                 qPrintable(error));
        QList<qint64> journaled;
        int chunks = 0;
        for (qint64 after = 0;;) {
            const auto events = journal.eventsAfter("session", 1, after);
            if (events.isEmpty())
                break;
            for (const auto& value : events) {
                after = value.toObject().value("cursor").toInteger();
                journaled.append(after);
                chunks += value.toObject().value("event_type") == "transcript.large_chunk";
            }
        }
        QVERIFY(chunks > 1);

        // Read as a peer reads: page after page from where the last one ended.
        QList<qint64> sent;
        int pages = 0;
        for (qint64 cursor = 0;;) {
            const auto page = Access::peerEvents(cloud, "session", 1, cursor);
            QVERIFY(!page.reset);
            for (const auto& value : page.events)
                sent.append(value.toObject().value("cursor").toInteger());
            cursor = page.nextCursor;
            ++pages;
            if (page.live)
                break;
            QVERIFY(pages < 50);
        }
        QCOMPARE(sent, journaled);
        QVERIFY(pages > 1); // The item does not fit one page; it continues on the next.
    }
};
QTEST_GUILESS_MAIN(PeerTransportTest)
#include "PeerTransportTest.moc"
