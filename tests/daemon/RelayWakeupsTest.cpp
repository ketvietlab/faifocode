#include "cloud/RelayWakeups.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QPointer>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QtTest>

#include <functional>
#include <memory>
#include <utility>

using namespace faifocode::daemon;

namespace {

// Stands in for the relay's /v2/relay: accepts sockets and remembers how they asked.
class FakeRelay final : public QObject {
    Q_OBJECT

  public:
    explicit FakeRelay(const QStringList& protocols = {QStringLiteral("ketplus.control.v2")})
        : server_(QStringLiteral("relay"), QWebSocketServer::NonSecureMode) {
        server_.setSupportedSubprotocols(protocols);
        QVERIFY(server_.listen(QHostAddress::LocalHost));
        connect(&server_, &QWebSocketServer::newConnection, this, [this] {
            while (QWebSocket* socket = server_.nextPendingConnection()) {
                socket->setParent(this);
                authorizations.append(
                    QString::fromUtf8(socket->request().rawHeader("Authorization")));
                paths.append(socket->request().url().path());
                sockets.append(socket);
                emit accepted(socket);
            }
        });
    }

    [[nodiscard]] QUrl baseUrl() const {
        return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort()));
    }

    [[nodiscard]] QWebSocket* last() const { return sockets.isEmpty() ? nullptr : sockets.last(); }

    QStringList authorizations;
    QStringList paths;
    QList<QPointer<QWebSocket>> sockets;

  signals:
    void accepted(QWebSocket* socket);

  private:
    QWebSocketServer server_;
};

std::unique_ptr<RelayWakeups> wakeups(const QUrl& base, QStringList* tokens) {
    auto result =
        std::make_unique<RelayWakeups>(base, [tokens](std::function<void(const QString&)> answer) {
            answer(tokens->isEmpty() ? QString() : tokens->takeFirst());
        });
    result->setWaits({.initialRetry = 20, .maximumRetry = 100, .maximumShortOpenRetry = 100});
    return result;
}

// Between the client and a relay. Frozen, it keeps every TCP connection and passes nothing on,
// as a path that died without a word does.
class Path final : public QTcpServer {
  public:
    explicit Path(const QUrl& relay) : relay_(relay) {
        if (!listen(QHostAddress::LocalHost))
            qFatal("path did not listen");
    }
    [[nodiscard]] QUrl baseUrl() const {
        return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(serverPort()));
    }
    bool frozen{false};
    int connections{0};
    std::function<void()> afterNextRelayWrite;

  protected:
    void incomingConnection(qintptr descriptor) override {
        ++connections;
        auto* client = new QTcpSocket(this);
        client->setSocketDescriptor(descriptor);
        if (frozen)
            return;
        auto* relay = new QTcpSocket(this);
        relay->connectToHost(relay_.host(), quint16(relay_.port()));
        const auto pass = [this](QTcpSocket* from, QTcpSocket* to, bool towardClient) {
            connect(from, &QTcpSocket::readyRead, to, [this, from, to, towardClient] {
                const QByteArray bytes = from->readAll();
                if (frozen)
                    return;
                to->write(bytes);
                if (towardClient && afterNextRelayWrite) {
                    to->flush();
                    std::exchange(afterNextRelayWrite, {})();
                }
            });
            connect(from, &QTcpSocket::disconnected, to, [this, to] {
                if (!frozen)
                    to->disconnectFromHost();
            });
        };
        pass(client, relay, false);
        pass(relay, client, true);
    }

  private:
    QUrl relay_;
};

RelayWakeups::CredentialSource always(const QString& token) {
    return [token](const std::function<void(const QString&)>& answer) { answer(token); };
}

QStringList& logged() {
    static QStringList lines;
    return lines;
}

// Collects the log lines of a test instead of printing them.
auto captureLog() {
    logged().clear();
    const auto previous =
        qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& message) {
            logged().append(message);
        });
    return qScopeGuard([previous] { qInstallMessageHandler(previous); });
}

} // namespace

class RelayWakeupsTest final : public QObject {
    Q_OBJECT

  private slots:
    void wakeUpUrlFollowsTheControlScheme() {
        QStringList none;
        // A relay served under a tenant path keeps that path.
        QCOMPARE(
            wakeups(QUrl(QStringLiteral("https://relay.example/native/faifocode")), &none)->url(),
            QUrl(QStringLiteral("wss://relay.example/native/faifocode/v2/relay")));
        QCOMPARE(wakeups(QUrl(QStringLiteral("http://127.0.0.1:8790")), &none)->url(),
                 QUrl(QStringLiteral("ws://127.0.0.1:8790/v2/relay")));
    }

    void connectsWithTheDaemonCredentialAndWakesOnCommands() {
        FakeRelay relay;
        QStringList tokens{QStringLiteral("daemon-token")};
        auto client = wakeups(relay.baseUrl(), &tokens);
        QSignalSpy open(client.get(), &RelayWakeups::openChanged);
        QSignalSpy wake(client.get(), &RelayWakeups::wake);
        client->start();

        QTRY_VERIFY(client->isOpen());
        QCOMPARE(open.size(), 1);
        QCOMPARE(relay.authorizations, QStringList{QStringLiteral("Bearer daemon-token")});
        QCOMPARE(relay.paths, QStringList{QStringLiteral("/v2/relay")});

        relay.last()->sendTextMessage(QStringLiteral(R"({"type":"ready","role":"daemon"})"));
        QTRY_COMPARE(wake.size(), 1);
        // Hints for the phone are not the daemon's business.
        relay.last()->sendTextMessage(QStringLiteral(R"({"type":"sessions"})"));
        relay.last()->sendTextMessage(QStringLiteral("not json"));
        relay.last()->sendTextMessage(QStringLiteral(R"({"type":"commands"})"));
        QTRY_COMPARE(wake.size(), 2);
        relay.last()->sendTextMessage(QStringLiteral(R"({"type":"resync"})"));
        QTRY_COMPARE(wake.size(), 3);

        client->stop();
        QVERIFY(!client->isOpen());
        QCOMPARE(open.size(), 2);
        QCOMPARE(open.last().first().toBool(), false);
    }

    void carriesSignalingAndReportsRevocation() {
        FakeRelay relay;
        QStringList tokens{QStringLiteral("synthetic")};
        auto client = wakeups(relay.baseUrl(), &tokens);
        QSignalSpy messages(client.get(), &RelayWakeups::message);
        QSignalSpy revoked(client.get(), &RelayWakeups::authorizationRevoked);
        QVERIFY(!client->send({{"type", "signal.answer"}}));
        client->start();
        QTRY_VERIFY(client->isOpen());
        QSignalSpy inbound(relay.last(), &QWebSocket::textMessageReceived);
        const QJsonObject answer{{"type", "signal.answer"}, {"connectionId", "synthetic"}};
        QVERIFY(client->send(answer));
        QTRY_COMPARE(inbound.size(), 1);
        QCOMPARE(QJsonDocument::fromJson(inbound.first().first().toString().toUtf8()).object(),
                 answer);
        relay.last()->sendTextMessage(
            QStringLiteral(R"({"type":"signal.offer","connectionId":"synthetic"})"));
        QTRY_COMPARE(messages.size(), 1);
        QVERIFY(!client->send({{"type", "signal.offer"}, {"sdp", QString(65 * 1024, 'x')}}));
        relay.last()->close(QWebSocketProtocol::CloseCode(4003), "revoked");
        QTRY_COMPARE(revoked.size(), 1);
        client->stop();
    }

    // Signaling, revocations and job changes are passed on in order; ready, resync and commands
    // wake the poll; anything else is dropped.
    void passesOnSignalingRevocationsAndJobChanges() {
        FakeRelay relay;
        QStringList tokens{QStringLiteral("synthetic")};
        auto client = wakeups(relay.baseUrl(), &tokens);
        QSignalSpy messages(client.get(), &RelayWakeups::message);
        QSignalSpy wake(client.get(), &RelayWakeups::wake);
        client->start();
        QTRY_VERIFY(client->isOpen());
        const QList<QJsonObject> passed{{{"type", "job.changed"}, {"jobId", "job-1"}},
                                        {{"type", "device.revoked"}, {"deviceId", "device-1"}},
                                        {{"type", "signal.candidate"}, {"connectionId", "pc-1"}},
                                        {{"type", "job.changed"}}};
        const QList<QJsonObject> sent{passed[0],
                                      {{"type", "ready"}},
                                      passed[1],
                                      {{"type", "job.updated"}, {"jobId", "job-1"}},
                                      {{"type", "resync"}},
                                      passed[2],
                                      {{"type", "something.else"}},
                                      {{"type", "commands"}},
                                      passed[3],
                                      {{"kind", "job.changed"}},
                                      {{"type", "commands"}}};
        for (const QJsonObject& message : sent)
            relay.last()->sendTextMessage(
                QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
        // The last wake is delivered after every frame under test.
        QTRY_COMPARE(wake.size(), 4);
        QCOMPARE(messages.size(), passed.size());
        for (int i = 0; i < passed.size(); ++i)
            QCOMPARE(messages.at(i).first().toJsonObject(), passed.at(i));
        client->stop();
    }

    void expiredCredentialIsDroppedAndTheSocketReopens() {
        FakeRelay relay;
        QStringList tokens{QStringLiteral("first"), QStringLiteral("second")};
        auto client = wakeups(relay.baseUrl(), &tokens);
        QSignalSpy expired(client.get(), &RelayWakeups::credentialExpired);
        client->start();
        QTRY_VERIFY(client->isOpen());

        relay.last()->close(QWebSocketProtocol::CloseCode(RelayWakeups::closeCredentialExpired),
                            QStringLiteral("credential_expired"));
        QTRY_COMPARE(expired.size(), 1);
        QTRY_COMPARE(relay.authorizations.size(), 2);
        QCOMPARE(relay.authorizations.last(), QStringLiteral("Bearer second"));
        QTRY_VERIFY(client->isOpen());
    }

    void reconnectsWhenTheRelayGoesAway() {
        FakeRelay relay;
        QStringList tokens{QStringLiteral("a"), QStringLiteral("b")};
        auto client = wakeups(relay.baseUrl(), &tokens);
        QSignalSpy expired(client.get(), &RelayWakeups::credentialExpired);
        client->start();
        QTRY_VERIFY(client->isOpen());

        relay.last()->close(QWebSocketProtocol::CloseCodeGoingAway);
        QTRY_COMPARE(relay.sockets.size(), 2);
        QTRY_VERIFY(client->isOpen());
        QCOMPARE(expired.size(), 0);
    }

    void waitsForACredential() {
        FakeRelay relay;
        int asked = 0;
        RelayWakeups client(relay.baseUrl(), [&asked](std::function<void(const QString&)> answer) {
            answer(++asked < 3 ? QString() : QStringLiteral("late"));
        });
        client.setWaits({.initialRetry = 10, .maximumRetry = 40});
        client.start();
        QTRY_VERIFY(client.isOpen());
        QCOMPARE(asked, 3);
        QCOMPARE(relay.authorizations, QStringList{QStringLiteral("Bearer late")});
    }

    void refusesARelayThatDoesNotSpeakTheProtocol() {
        FakeRelay relay(QStringList{});
        QStringList tokens{QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("z")};
        auto client = wakeups(relay.baseUrl(), &tokens);
        QSignalSpy open(client.get(), &RelayWakeups::openChanged);
        client->start();
        QTRY_VERIFY(relay.sockets.size() >= 2);
        QCOMPARE(open.size(), 0);
        client->stop();
    }

    // A dead path is found within 35 s with the waits the engine uses.
    void theDefaultWaitsKeepTheirPromises() {
        const RelayWakeups::Waits waits;
        // Qt may fire timers this long 5% late.
        QVERIFY((waits.ping + waits.pong) * 105 / 100 <= 35'000);
        QVERIFY(waits.handshake * 105 / 100 <= 15'000);
        QVERIFY(waits.maximumShortOpenRetry * 3 / 2 < waits.maximumRetry / 2);
    }

    void aDeadPathThatKeepsTcpOpenIsReplaced_data() {
        QTest::addColumn<bool>("stallAfterPong");
        QTest::newRow("normal") << false;
        QTest::newRow("pong-buffered-during-stall") << true;
    }

    void aDeadPathThatKeepsTcpOpenIsReplaced() {
        QFETCH(bool, stallAfterPong);
        FakeRelay relay;
        Path path(relay.baseUrl());
        RelayWakeups client(path.baseUrl(), always(QStringLiteral("token")));
        const RelayWakeups::Waits waits{.initialRetry = 20, .maximumRetry = 100, .ping = 100};
        auto shortPongWaits = waits;
        shortPongWaits.pong = 200;
        const auto restore = captureLog();
        QSignalSpy open(&client, &RelayWakeups::openChanged);
        if (stallAfterPong) {
            connect(&client, &RelayWakeups::openChanged, &path, [&path](bool isOpen) {
                if (isOpen && path.connections == 1) {
                    path.afterNextRelayWrite = [] {
                        // The pong is in TCP. Service the overdue timer before the socket read.
                        QTest::qSleep(275);
                        QCoreApplication::processEvents(QEventLoop::ExcludeSocketNotifiers);
                    };
                }
            });
        }
        client.setWaits(stallAfterPong ? shortPongWaits : waits);
        client.start();
        auto* socket = client.findChild<QWebSocket*>();
        QVERIFY(socket);
        QSignalSpy pong(socket, &QWebSocket::pong);
        QTRY_VERIFY(!pong.isEmpty() || open.size() > 1);
        QVERIFY(!pong.isEmpty());
        QCOMPARE(open.size(), 1);
        QCOMPARE(relay.sockets.size(), 1);

        connect(&client, &RelayWakeups::openChanged, &path, [&](bool isOpen) {
            if (!isOpen) {
                path.frozen = false;
                client.setWaits(waits);
            }
        });
        path.frozen = true;
        client.setWaits(shortPongWaits);
        QTRY_COMPARE(open.size(), 3);
        QCOMPARE(open.at(1).first().toBool(), false);
        QVERIFY(client.isOpen());
        QCOMPARE(path.connections, 2);
        QCOMPARE(relay.sockets.size(), 2);
        const QStringList ends = logged().filter(QStringLiteral("relay socket closed: "));
        QVERIFY(!ends.isEmpty());
        QVERIFY2(ends.first().startsWith(QStringLiteral("relay socket closed: ping unanswered, ")),
                 qUtf8Printable(ends.first()));
    }

    // Before, a handshake that was never answered stayed the only attempt for good.
    void aHandshakeThatIsNeverAnsweredIsDropped() {
        FakeRelay relay;
        Path path(relay.baseUrl());
        path.frozen = true;
        const RelayWakeups::Waits waits{.initialRetry = 20, .maximumRetry = 100};
        bool firstAttempt = true;
        RelayWakeups client(path.baseUrl(), [&](const auto& answer) {
            if (!std::exchange(firstAttempt, false)) {
                path.frozen = false;
                client.setWaits(waits);
            }
            answer(QStringLiteral("token"));
        });
        auto firstWaits = waits;
        firstWaits.handshake = 200;
        client.setWaits(firstWaits);
        const auto restore = captureLog();
        client.start();
        QTRY_VERIFY(client.isOpen());
        QCOMPARE(path.connections, 2);
        QCOMPARE(relay.sockets.size(), 1);
        QVERIFY2(logged().first().startsWith(
                     QStringLiteral("relay socket not opened: handshake timed out after ")),
                 qUtf8Printable(logged().first()));
    }

    // checkNow() is what a wake or another network calls.
    void checkNowDropsTheRemainingWait() {
        FakeRelay relay;
        int asked = 0;
        RelayWakeups client(relay.baseUrl(), [&](std::function<void(const QString&)> answer) {
            answer(++asked == 1 ? QString() : QStringLiteral("token"));
        });
        client.setWaits({.initialRetry = 600'000, .maximumRetry = 600'000});
        client.checkNow(); // not running: nothing to check
        QCOMPARE(asked, 0);
        client.start();
        QCOMPARE(asked, 1);
        QTest::qWait(100);
        QCOMPARE(asked, 1);
        client.checkNow();
        QTRY_VERIFY(client.isOpen());
    }

    void checkNowReplacesAHandshakeOnTheOldPath() {
        FakeRelay relay;
        Path path(relay.baseUrl());
        path.frozen = true;
        RelayWakeups client(path.baseUrl(), always(QStringLiteral("token")));
        client.start();
        QTRY_COMPARE(path.connections, 1);
        path.frozen = false;
        client.checkNow();
        QTRY_VERIFY_WITH_TIMEOUT(client.isOpen(), 2'000);
        QCOMPARE(path.connections, 2);
    }

    void checkNowMakesAnOpenSocketProveItself() {
        FakeRelay relay;
        Path path(relay.baseUrl());
        RelayWakeups client(path.baseUrl(), always(QStringLiteral("token")));
        // Keep the normal handshake and probe deadlines on the healthy path. No periodic
        // heartbeat should account for the pong this test observes.
        RelayWakeups::Waits waits{.initialRetry = 20, .maximumRetry = 100, .ping = 600'000};
        client.setWaits(waits);
        QSignalSpy open(&client, &RelayWakeups::openChanged);
        client.start();
        QTRY_VERIFY(client.isOpen());
        auto* socket = client.findChild<QWebSocket*>();
        QVERIFY(socket);
        QSignalSpy pong(socket, &QWebSocket::pong);
        client.checkNow();
        QTRY_COMPARE(pong.size(), 1);
        // Let the first probe's deadline pass before a second probe can replace it.
        QVERIFY2(!open.wait(waits.probe + 500), "The answered probe changed the socket state");
        QCOMPARE(open.size(), 1);
        QCOMPARE(path.connections, 1); // it answered: nothing to replace
        QVERIFY(client.isOpen());

        waits.probe = 200;
        client.setWaits(waits);
        connect(&client, &RelayWakeups::openChanged, &path, [&path](bool isOpen) {
            if (!isOpen)
                path.frozen = false;
        });
        path.frozen = true;
        client.checkNow();
        QTRY_COMPARE(open.size(), 3);
        QCOMPARE(open.at(1).first().toBool(), false);
        QVERIFY(client.isOpen());
        QCOMPARE(path.connections, 2);
    }

    // A relay that takes every socket and ends it early is reachable. The waits stay short, and
    // still differ from one another.
    void shortSocketsDoNotGrowTheWaitToTheMaximum() {
        FakeRelay relay;
        QList<qint64> gaps;
        QElapsedTimer sinceClose;
        connect(&relay, &FakeRelay::accepted, this, [&](QWebSocket* socket) {
            if (sinceClose.isValid())
                gaps.append(sinceClose.elapsed());
            QTimer::singleShot(5, socket, [&sinceClose, socket] {
                sinceClose.start();
                socket->close(QWebSocketProtocol::CloseCodeGoingAway);
            });
        });
        RelayWakeups client(relay.baseUrl(), always(QStringLiteral("token")));
        client.setWaits({.initialRetry = 10, .maximumRetry = 60'000, .maximumShortOpenRetry = 40});
        client.start();
        // Doubling from 10 ms would wait 40 s before the thirteenth.
        QTRY_VERIFY_WITH_TIMEOUT(gaps.size() >= 14, 10'000);
        client.stop();
        QVERIFY(QSet<qint64>(gaps.cbegin(), gaps.cend()).size() > 1);
    }

    // A revoked machine is not taken, although its handshake succeeds.
    void aRevokedMachineBacksOffAllTheWay() {
        FakeRelay relay;
        connect(&relay, &FakeRelay::accepted, this, [](QWebSocket* socket) {
            socket->close(QWebSocketProtocol::CloseCode(RelayWakeups::closeAuthorizationRevoked));
        });
        RelayWakeups client(relay.baseUrl(), always(QStringLiteral("token")));
        client.setWaits({.initialRetry = 10, .maximumRetry = 60'000, .maximumShortOpenRetry = 10});
        client.start();
        QTRY_VERIFY(!relay.sockets.isEmpty());
        QTest::qWait(1'500);
        client.stop();
        QVERIFY2(relay.sockets.size() <= 9, qUtf8Printable(QString::number(relay.sockets.size())));
    }

    void logsOpeningClosingAndTheNextAttempt() {
        FakeRelay relay;
        RelayWakeups client(relay.baseUrl(), always(QStringLiteral("secret-token")));
        client.setWaits({.initialRetry = 20, .maximumRetry = 100});
        const auto restore = captureLog();
        client.start();
        QTRY_VERIFY(client.isOpen());
        relay.last()->sendTextMessage(
            QStringLiteral(R"({"type":"signal.offer","deviceId":"device-1","sdp":"v=0 secret"})"));
        relay.last()->close(QWebSocketProtocol::CloseCodeGoingAway,
                            QStringLiteral("text of the relay"));
        QTRY_COMPARE(relay.sockets.size(), 2);
        QTRY_VERIFY(client.isOpen());
        client.stop();

        const QStringList patterns{
            QStringLiteral("^relay socket open: handshake \\d+ ms, attempt 1$"),
            QStringLiteral("^relay socket closed: close code 1001, open \\d+ ms; "
                           "next attempt in \\d+ ms$"),
            QStringLiteral("^relay socket open: handshake \\d+ ms, attempt 2$"),
            QStringLiteral("^relay socket closed: stopped by the engine, open \\d+ ms$")};
        QCOMPARE(logged().size(), patterns.size());
        for (int i = 0; i < patterns.size(); ++i)
            QVERIFY2(QRegularExpression(patterns.at(i)).match(logged().at(i)).hasMatch(),
                     qUtf8Printable(logged().at(i)));
        // No credential, address, device, SDP or text from the other end.
        const QString all = logged().join('\n');
        for (const char* absent : {"token", "127.0.0.1", "ws://", "device", "v=0", "text of"})
            QVERIFY2(!all.contains(QLatin1String(absent)), absent);
    }

    void aLostConnectionIsNamedWithoutItsAddress() {
        quint16 port = 0;
        {
            QTcpServer closed;
            QVERIFY(closed.listen(QHostAddress::LocalHost));
            port = closed.serverPort();
        }
        RelayWakeups client(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(port)),
                            always(QStringLiteral("token")));
        client.setWaits({.initialRetry = 600'000, .maximumRetry = 600'000});
        const auto restore = captureLog();
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(logged().size(), 1, 10'000);
        static const QRegularExpression line(
            QStringLiteral("^relay socket not opened: ConnectionRefusedError after \\d+ ms; "
                           "next attempt in \\d+ ms$"));
        QVERIFY2(line.match(logged().first()).hasMatch(), qUtf8Printable(logged().first()));
    }

    // A relay that stays away is worth a few lines, not one for every attempt.
    void repeatedFailuresDoNotFloodTheLog() {
        FakeRelay relay;
        int asked = 0;
        bool ready = false;
        RelayWakeups client(relay.baseUrl(), [&](std::function<void(const QString&)> answer) {
            ++asked;
            answer(ready ? QStringLiteral("token") : QString());
        });
        client.setWaits({.initialRetry = 1, .maximumRetry = 2, .healthy = 100});
        const auto restore = captureLog();
        client.start();
        QTRY_VERIFY_WITH_TIMEOUT(asked >= 40, 10'000);
        QCOMPARE(logged().size(), 3);
        ready = true;
        QTRY_VERIFY(client.isOpen());
        // It opened unseen; once it lasts, the log says so and what it left out.
        QTRY_COMPARE(logged().size(), 4);
        QVERIFY2(QRegularExpression(
                     QStringLiteral("^relay socket stays open \\(\\d+ attempts not logged\\)$"))
                     .match(logged().last())
                     .hasMatch(),
                 qUtf8Printable(logged().last()));
    }
};

QTEST_GUILESS_MAIN(RelayWakeupsTest)
#include "RelayWakeupsTest.moc"
