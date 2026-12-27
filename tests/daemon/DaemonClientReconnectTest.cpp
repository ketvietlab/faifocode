// DaemonClient connects on a new socket for every attempt. Reusing a named-pipe socket after
// abort() was seen on Windows to connect without ever delivering a reply (AgentMessagingTest);
// these cases do not reproduce that hang, they check that each attempt gets a new socket and
// that replies arrive after a reconnect. They run against a local fake daemon that answers every
// request.
#include "DaemonClient.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <chrono>
#include <functional>
#include <memory>

namespace faifocode::remote {
class DaemonClientTestAccess {
  public:
    // A Git command whose time ran out while it waited for a slot, before its timer was handled.
    static void queueExpiredGit(DaemonClient& client, DaemonClient::ResponseCallback callback) {
        client.queued_.append({.type = "git.run",
                               .payload = {{"path", "/repo"}},
                               .callback = std::move(callback),
                               .sequence = expiredSequence,
                               .deadline = QDeadlineTimer(0)});
    }
    static void expire(DaemonClient& client) { client.expireTranscriptCall(expiredSequence); }
    static void useClock(DaemonClient& client, std::function<std::chrono::milliseconds()> clock) {
        client.clockNow_ = std::move(clock);
    }

  private:
    static constexpr quint64 expiredSequence = 1'000'000;
};
} // namespace faifocode::remote

namespace {

using faifocode::remote::DaemonClient;
using faifocode::remote::DaemonClientTestAccess;

class FakeDaemon final : public QObject {
  public:
    explicit FakeDaemon(const QString& path) {
        connect(&server, &QLocalServer::newConnection, this, [this] {
            while (QLocalSocket* socket = server.nextPendingConnection()) {
                ++connections;
                current = socket;
                connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QLocalSocket::readyRead, this,
                        [this, socket, buffer] { answerAll(socket, *buffer); });
            }
        });
        listening = server.listen(path);
    }

    static void send(QLocalSocket* socket, const QJsonObject& envelope) {
        const QByteArray body = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
        QByteArray frame(4, Qt::Uninitialized);
        qToBigEndian<quint32>(static_cast<quint32>(body.size()), frame.data());
        frame.append(body);
        socket->write(frame);
    }

    QLocalServer server;
    QPointer<QLocalSocket> current;
    bool listening{false};
    int connections{0};
    QList<QJsonObject> requests;
    QJsonArray features;
    // Set, every answer carries it.
    std::function<qint64()> clock;
    bool clockRequestsHeld{false};
    QList<QJsonObject> held;

    [[nodiscard]] QStringList types() const {
        QStringList names;
        for (const QJsonObject& request : requests)
            names.append(request.value("message_type").toString());
        return names;
    }
    void answer(QLocalSocket* socket, const QJsonObject& request, const QJsonObject& payload) {
        QJsonObject envelope{{"correlation_id", request.value("message_id")}, {"payload", payload}};
        if (clock)
            envelope.insert("clock_ms", clock());
        send(socket, envelope);
    }

  private:
    void answerAll(QLocalSocket* socket, QByteArray& buffer) {
        buffer.append(socket->readAll());
        while (buffer.size() >= 4) {
            const quint32 size = qFromBigEndian<quint32>(buffer.constData());
            if (buffer.size() < static_cast<qsizetype>(size) + 4)
                return;
            const QJsonObject request = QJsonDocument::fromJson(buffer.mid(4, size)).object();
            buffer.remove(0, static_cast<qsizetype>(size) + 4);
            requests.append(request);
            const bool hello = request.value(QStringLiteral("message_type")).toString() ==
                               QStringLiteral("daemon.hello");
            QJsonObject payload{{QStringLiteral("ok"), true}, {QStringLiteral("answered"), true}};
            if (hello) {
                payload.insert(QStringLiteral("protocol_minor"), 1);
                payload.insert(QStringLiteral("features"), features);
            }
            if (request.value("message_type") == "daemon.clock") {
                if (clockRequestsHeld) {
                    held.append(request);
                    continue;
                }
            }
            answer(socket, request, payload);
        }
    }
};

// Points DaemonClient at `directory` with a valid token and without starting a real daemon.
class Environment {
  public:
    explicit Environment(const QTemporaryDir& directory)
        : socket(directory.filePath(QStringLiteral("fake.sock"))) {
        const QString tokenPath = directory.filePath(QStringLiteral("local.token"));
        QFile token(tokenPath);
        ok = token.open(QIODevice::WriteOnly) &&
             token.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
             token.write(QByteArray(43, 'k')) == 43;
        token.close();
        for (const char* key : {"FAIFOCODE_DAEMON_SOCKET", "FAIFOCODE_DAEMON_TOKEN_FILE",
                                "FAIFOCODE_DISABLE_DAEMON_AUTOSTART"})
            saved.insert(key, qgetenv(key));
        qputenv("FAIFOCODE_DAEMON_SOCKET", socket.toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", tokenPath.toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }
    ~Environment() {
        for (auto it = saved.cbegin(); it != saved.cend(); ++it)
            it.value().isNull() ? qunsetenv(it.key().constData())
                                : qputenv(it.key().constData(), it.value());
    }
    Environment(const Environment&) = delete;
    Environment& operator=(const Environment&) = delete;

    QString socket;
    bool ok{false};

  private:
    QMap<QByteArray, QByteArray> saved;
};

bool callAnswered(faifocode::remote::DaemonClient& client) {
    bool answered = false;
    client.call(QStringLiteral("remote.status"), {}, {}, -1,
                [&answered](const QJsonObject& payload, const QString& error) {
                    answered =
                        error.isEmpty() && payload.value(QStringLiteral("answered")).toBool();
                });
    return QTest::qWaitFor([&answered] { return answered; }, 10'000);
}

} // namespace

class DaemonClientReconnectTest final : public QObject {
    Q_OBJECT

  private slots:
    void aLostConnectionIsReplacedByANewSocketThatStillGetsReplies() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-reconnect-XXXXXX");
        QVERIFY(directory.isValid());
        const Environment environment(directory);
        QVERIFY(environment.ok);
        FakeDaemon daemon(environment.socket);
        QVERIFY(daemon.listening);

        faifocode::remote::DaemonClient client;
        QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 10'000);
        QVERIFY(callAnswered(client));
        QPointer<QLocalSocket> first = client.findChild<QLocalSocket*>();
        QVERIFY(first);

        daemon.current->disconnectFromServer();
        QTRY_COMPARE_WITH_TIMEOUT(daemon.connections, 2, 10'000);
        QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 10'000);
        const auto* second = client.findChild<QLocalSocket*>();
        QVERIFY(second);
        // Not the same socket reconnected: the old one is destroyed and cannot call back into the
        // client. (A pointer comparison could be fooled by a new object at the old address.)
        QTRY_VERIFY(first.isNull());
        QTRY_COMPARE(client.findChildren<QLocalSocket*>().size(), 1);
        QVERIFY(callAnswered(client));
    }

    // The call connects at once, before the client is done with the old connection. The
    // daemon.hello of the new one must not be dropped with the calls of the old one.
    void aCallMadeWhenToldOfALostConnectionIsAnswered() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-reconnect-XXXXXX");
        QVERIFY(directory.isValid());
        const Environment environment(directory);
        QVERIFY(environment.ok);
        FakeDaemon daemon(environment.socket);
        QVERIFY(daemon.listening);

        faifocode::remote::DaemonClient client;
        QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 10'000);
        int lost = 0;
        bool answered = false;
        connect(&client, &faifocode::remote::DaemonClient::readyChanged, this,
                [&](const bool ready) {
                    if (ready || ++lost > 1)
                        return;
                    client.call(QStringLiteral("remote.status"), {}, {}, -1,
                                [&answered](const QJsonObject& payload, const QString& error) {
                                    answered = error.isEmpty() &&
                                               payload.value(QStringLiteral("answered")).toBool();
                                });
                });
        daemon.current->disconnectFromServer();
        QTRY_VERIFY_WITH_TIMEOUT(answered, 10'000);
        QVERIFY(client.isReady());
        QCOMPARE(lost, 1);
    }

    // The machine holds a Git command that has to wait only for as long as the client listens.
    void aGitCommandNamesTheTimeLeftForItsAnswer() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-git-time-XXXXXX");
        QVERIFY(directory.isValid());
        const Environment environment(directory);
        QVERIFY(environment.ok);
        faifocode::remote::DaemonClient client;
        bool answered = false;
        client.call("git.run", {{"path", "/repo"}}, {}, -1,
                    [&answered](const QJsonObject&, const QString&) { answered = true; });
        // Time spent waiting for the connection counts too.
        QTest::qWait(300);
        FakeDaemon daemon(environment.socket);
        QVERIFY(daemon.listening);
        QTRY_VERIFY_WITH_TIMEOUT(answered, 10'000);
        QVERIFY(callAnswered(client));

        QCOMPARE(daemon.requests.size(), 3);
        const auto git = daemon.requests.at(1).value("payload").toObject();
        QCOMPARE(git.value("path").toString(), QString("/repo"));
        const int left = git.value("timeout_ms").toInt();
        QVERIFY2(left > 15'000 && left <= 29'700, qPrintable(QString::number(left)));
        const auto other = daemon.requests.at(2).value("payload").toObject();
        QVERIFY(!other.contains("timeout_ms"));
    }

    // The user is about to read that Git did not answer, so the command must not run after that.
    void aGitCommandWhoseTimeIsUpIsNotSent() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-git-late-XXXXXX");
        QVERIFY(directory.isValid());
        const Environment environment(directory);
        QVERIFY(environment.ok);
        FakeDaemon daemon(environment.socket);
        QVERIFY(daemon.listening);
        faifocode::remote::DaemonClient client;
        QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 10'000);

        using Access = faifocode::remote::DaemonClientTestAccess;
        QStringList errors;
        Access::queueExpiredGit(
            client, [&errors](const QJsonObject&, const QString& error) { errors.append(error); });
        // The next call is sent past it.
        QVERIFY(callAnswered(client));
        QVERIFY(errors.isEmpty());
        Access::expire(client);
        QCOMPARE(errors.size(), 1);
        QVERIFY(!errors.first().isEmpty());
        QVERIFY(callAnswered(client));
        for (const QJsonObject& request : std::as_const(daemon.requests))
            QVERIFY(request.value("message_type").toString() != QString("git.run"));
        QCOMPARE(daemon.requests.size(), 3);
    }

    // git.sent_clock/1 and fs.sent_clock/1: what must not run late says when it left, by the
    // daemon's clock.
    void aChangeSaysWhenItLeftOnlyToADaemonThatCounts_data() {
        QTest::addColumn<QStringList>("features");
        QTest::addColumn<QStringList>("types");
        QTest::addColumn<bool>("counts");
        const QStringList git{"git.run", "git.discard"};
        const QStringList both{"git.sent_clock/1", "fs.sent_clock/1"};
        QTest::newRow("Git, current daemon") << both << git << true;
        QTest::newRow("Git, older daemon") << QStringList{} << git << false;
        for (const QString type : {"fs.write", "fs.write_begin", "fs.write_part", "fs.write_commit",
                                   "fs.mkdir", "fs.rename", "fs.remove"}) {
            const QStringList types{type, type};
            QTest::addRow("%s, current daemon", qPrintable(type)) << both << types << true;
            QTest::addRow("%s, daemon that counts for Git only", qPrintable(type))
                << QStringList{"git.sent_clock/1"} << types << false;
        }
    }
    void aChangeSaysWhenItLeftOnlyToADaemonThatCounts() {
        QFETCH(QStringList, features);
        QFETCH(QStringList, types);
        QFETCH(bool, counts);
        QTemporaryDir directory(QDir::tempPath() + "/kp-reconnect-XXXXXX");
        QVERIFY(directory.isValid());
        const Environment environment(directory);
        QVERIFY(environment.ok);
        FakeDaemon daemon(environment.socket);
        QVERIFY(daemon.listening);
        qint64 now = 10'000'000; // This computer's clock.
        daemon.features = QJsonArray::fromStringList(features);
        if (!features.isEmpty())
            daemon.clock = [&now] { return now - 9'000'000; };
        DaemonClient client;
        DaemonClientTestAccess::useClock(client, [&now] { return std::chrono::milliseconds(now); });
        QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 10'000);
        int answered = 0;
        const auto change = [&client, &answered](const QString& type) {
            client.call(type, {{"path", "/repo"}}, {}, -1,
                        [&answered](const QJsonObject&, const QString& error) {
                            answered += error.isEmpty() ? 1 : 0;
                        });
        };
        now += 2'000;
        change(types.constFirst());
        QVERIFY(callAnswered(client));
        QTRY_COMPARE(answered, 1);
        const QJsonObject sent = daemon.requests.at(1).value("payload").toObject();
        QVERIFY(sent.contains("timeout_ms"));
        QCOMPARE(sent.contains("sent_clock_ms"), counts);
        if (counts) // 2 ms are set aside for drift.
            QCOMPARE(sent.value("sent_clock_ms").toInteger(), qint64(1'001'998));
        QVERIFY(!daemon.requests.at(2).value("payload").toObject().contains("sent_clock_ms"));

        // After hours without a word, only a daemon that counts is asked for its clock.
        now += 4 * 3'600'000;
        change(types.constLast());
        QTRY_COMPARE(answered, 2);
        QCOMPARE(daemon.types().contains("daemon.clock"), counts);
        if (counts)
            QCOMPARE(daemon.requests.constLast().value("payload").toObject().value("sent_clock_ms"),
                     QJsonValue(now - 9'000'000));

        // A new connection may lead to another daemon: nothing of the old clock is left.
        daemon.features = {};
        daemon.clock = nullptr;
        daemon.current->abort();
        QTRY_COMPARE_WITH_TIMEOUT(daemon.connections, 2, 10'000);
        QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 10'000);
        now += 4 * 3'600'000;
        change(types.constFirst());
        QTRY_COMPARE(answered, 3);
        QVERIFY(!daemon.requests.constLast().value("payload").toObject().contains("sent_clock_ms"));
    }

    void changesWaitForTheClockInOrderAndNothingElseDoes_data() {
        QTest::addColumn<QString>("outcome");
        QTest::newRow("answered") << "answered";
        QTest::newRow("refused") << "refused";
        QTest::newRow("connection lost") << "lost";
    }
    void changesWaitForTheClockInOrderAndNothingElseDoes() {
        QFETCH(QString, outcome);
        QTemporaryDir directory(QDir::tempPath() + "/kp-reconnect-XXXXXX");
        QVERIFY(directory.isValid());
        const Environment environment(directory);
        QVERIFY(environment.ok);
        FakeDaemon daemon(environment.socket);
        QVERIFY(daemon.listening);
        qint64 now = 10'000'000;
        daemon.features = {"git.sent_clock/1", "fs.sent_clock/1"};
        daemon.clock = [&now] { return now; };
        DaemonClient client;
        DaemonClientTestAccess::useClock(client, [&now] { return std::chrono::milliseconds(now); });
        QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 10'000);
        now += 1'000'000;
        daemon.clockRequestsHeld = true;
        QStringList answered;
        const auto change = [&client, &answered](const QString& type) {
            client.call(type, {{"path", "/repo"}}, {}, -1,
                        [&answered, type](const QJsonObject&, const QString& error) {
                            answered.append(error.isEmpty() ? type : error);
                        });
        };
        change("git.run");
        change("fs.remove");
        QVERIFY(callAnswered(client));
        change("git.branches");
        QTest::qWait(200);
        QCOMPARE(daemon.types(), QStringList({"daemon.hello", "daemon.clock", "remote.status"}));

        daemon.clockRequestsHeld = false;
        if (outcome == "lost") {
            daemon.current->abort(); // They had not left, so they go out on the next connection.
        } else {
            QCOMPARE(daemon.held.size(), 1);
            daemon.answer(daemon.current, daemon.held.constFirst(),
                          {{"ok", outcome == "answered"}});
        }
        const QStringList order{"git.run", "fs.remove", "git.branches"};
        QTRY_COMPARE_WITH_TIMEOUT(answered, order, 10'000);
        QCOMPARE(daemon.types().mid(outcome == "lost" ? 4 : 3), order);
        QCOMPARE(daemon.types().count("daemon.clock"), 1);
    }

    void aDaemonThatAppearsAfterRefusedAttemptsGetsRepliesToo() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-reconnect-XXXXXX");
        QVERIFY(directory.isValid());
        const Environment environment(directory);
        QVERIFY(environment.ok);

        faifocode::remote::DaemonClient client;
        // No daemon yet: each attempt fails on its own socket, and none is left behind.
        QTest::qWait(500);
        QVERIFY(!client.isReady());
        QVERIFY(client.findChildren<QLocalSocket*>().size() <= 2);

        FakeDaemon daemon(environment.socket);
        QVERIFY(daemon.listening);
        QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 15'000);
        QVERIFY(callAnswered(client));
        QTRY_COMPARE(client.findChildren<QLocalSocket*>().size(), 1);
    }

    // Every client of the app finds the engine gone at once. One engine is started for all of
    // them, and another only when that one had time to answer and did not.
    // What the daemon pushes without being asked reaches the window by its type.
    void noticesReachTheClient() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-notices-XXXXXX");
        const Environment environment(directory);
        QVERIFY(environment.ok);
        FakeDaemon daemon(environment.socket);
        QVERIFY(daemon.listening);
        faifocode::remote::DaemonClient client;
        QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 10'000);
        QVERIFY(callAnswered(client));
        QStringList received;
        connect(&client, &faifocode::remote::DaemonClient::noticeReceived, this,
                [&received](const QString& type, const QJsonObject& payload) {
                    received.append(type + ' ' + payload.value("path").toString());
                });
        QStringList expected;
        for (const auto* type :
             {"tags.changed", "runner.pairing.changed", "workspace.repository.changed",
              "workspace.git.changed", "pull_requests.changed", "session.compact_support",
              "fs.changed", "fs.watch.state"}) {
            FakeDaemon::send(daemon.current, {{"message_type", type},
                                              {"payload", QJsonObject{{"path", "/srv/repo"}}}});
            expected.append(QString::fromLatin1(type) + " /srv/repo");
        }
        QTRY_COMPARE(received, expected);
    }

    void severalClientsStartOneEngineAndTryAgainLater() {
#ifdef Q_OS_WIN
        QSKIP("The fake engine is a shell script.");
#else
        QTemporaryDir directory(QDir::tempPath() + "/kp-reconnect-XXXXXX");
        QVERIFY(directory.isValid());
        const Environment environment(directory);
        QVERIFY(environment.ok);
        const QString launches = directory.filePath(QStringLiteral("launches"));
        const QString engine = directory.filePath(QStringLiteral("engine"));
        QFile script(engine);
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\necho started >> '" + launches.toUtf8() + "'\n");
        script.close();
        QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ExeOwner));
        const QByteArray previous = qgetenv("FAIFOCODE_DAEMON_EXECUTABLE");
        const auto restore = qScopeGuard([&previous] {
            previous.isNull() ? qunsetenv("FAIFOCODE_DAEMON_EXECUTABLE")
                              : qputenv("FAIFOCODE_DAEMON_EXECUTABLE", previous);
        });
        qputenv("FAIFOCODE_DAEMON_EXECUTABLE", engine.toUtf8());
        // `environment` puts this back.
        qunsetenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART");
        const auto started = [&launches] {
            QFile file(launches);
            return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
        };

        faifocode::remote::DaemonClient first;
        faifocode::remote::DaemonClient second;
        faifocode::remote::DaemonClient third;
        QTRY_COMPARE_WITH_TIMEOUT(started(), 1, 10'000);
        QTest::qWait(3'000);
        QCOMPARE(started(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(started(), 2, 20'000);
#endif
    }
};

QTEST_MAIN(DaemonClientReconnectTest)
#include "DaemonClientReconnectTest.moc"
