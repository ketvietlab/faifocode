// The window's side of fs.watch (ADR 0144) over a DaemonClient and a fake daemon.
#include "app/MachineWatch.h"

#include "DaemonClient.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <algorithm>
#include <memory>

namespace {

// DaemonClient gives up on an fs.* call after 20 seconds.
constexpr int patience = 40'000;

class FakeDaemon final : public QObject {
  public:
    explicit FakeDaemon(const QString& path) {
        connect(&server, &QLocalServer::newConnection, this, [this] {
            while (QLocalSocket* socket = server.nextPendingConnection()) {
                ++connections;
                buffer.clear();
                connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QLocalSocket::readyRead, this, [this, socket] { answer(socket); });
            }
        });
        listening = server.listen(path);
    }
    [[nodiscard]] int count(const QString& type) const {
        return static_cast<int>(
            std::count_if(requests.cbegin(), requests.cend(), [&type](const auto& request) {
                return request.value("message_type").toString() == type;
            }));
    }

    QLocalServer server;
    bool listening{false};
    int connections{0};
    // How many of the next fs.watch requests get no answer.
    int ignoredWatches{0};
    QList<QJsonObject> requests;

  private:
    void answer(QLocalSocket* socket) {
        buffer.append(socket->readAll());
        while (buffer.size() >= 4) {
            const auto size = qsizetype(qFromBigEndian<quint32>(buffer.constData()));
            if (buffer.size() < size + 4)
                return;
            const auto request = QJsonDocument::fromJson(buffer.mid(4, size)).object();
            buffer.remove(0, size + 4);
            requests.append(request);
            const auto type = request.value("message_type").toString();
            if (type == "fs.watch" && ignoredWatches > 0) {
                --ignoredWatches;
                continue;
            }
            QJsonObject payload{{"ok", true}};
            if (type == "daemon.hello") {
                payload.insert("protocol_minor", 1);
                payload.insert("features", QJsonArray{"fs.watch/1"});
            }
            const QByteArray body =
                QJsonDocument(QJsonObject{{"correlation_id", request.value("message_id")},
                                          {"payload", payload}})
                    .toJson(QJsonDocument::Compact);
            QByteArray frame(4, Qt::Uninitialized);
            qToBigEndian<quint32>(static_cast<quint32>(body.size()), frame.data());
            socket->write(frame + body);
        }
    }
    QByteArray buffer;
};

} // namespace

class MachineWatchTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(directory_.isValid());
        const QString token = directory_.filePath("local.token");
        QFile file(token);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        QCOMPARE(file.write(QByteArray(43, 'k')), qint64(43));
        file.close();
        qputenv("FAIFOCODE_DAEMON_SOCKET", directory_.filePath("fake.sock").toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", token.toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }

    void anUnansweredWatchIsSentAgain() {
        FakeDaemon daemon(directory_.filePath("fake.sock"));
        QVERIFY(daemon.listening);
        daemon.ignoredWatches = 1;
        faifocode::remote::DaemonClient client;
        faifocode::MachineWatch watch(&client);
        QSignalSpy everything(&watch, &faifocode::MachineWatch::everythingChanged);
        watch.setDirectories({"/srv/repo"});
        client.call("remote.status", {}, {}, -1, {});
        QTRY_COMPARE(daemon.count("fs.watch"), 1);
        QVERIFY(everything.isEmpty());

        // The same connection gets it again, and what the window shows is read once.
        QTRY_COMPARE_WITH_TIMEOUT(everything.size(), 1, patience);
        QCOMPARE(daemon.count("fs.watch"), 2);
        QCOMPARE(daemon.connections, 1);
        const auto again = daemon.requests.last().value("payload").toObject();
        QCOMPARE(again.value("directories").toArray(), QJsonArray{"/srv/repo"});
        QVERIFY(again.value("reread").toBool());
        // An answered request is not repeated.
        QTest::qWait(faifocode::MachineWatch::retryMs + 1'000);
        QCOMPARE(daemon.count("fs.watch"), 2);
        QCOMPARE(everything.size(), 1);
    }

    // Only the reply was lost: the daemon watches, and the connection outlives the window.
    void aWindowClosedBeforeTheRetryStopsItsWatch() {
        FakeDaemon daemon(directory_.filePath("fake.sock"));
        QVERIFY(daemon.listening);
        daemon.ignoredWatches = 2;
        faifocode::remote::DaemonClient client;
        auto watch = std::make_unique<faifocode::MachineWatch>(&client);
        watch->setDirectories({"/srv/repo"});
        client.call("remote.status", {}, {}, -1, {});
        QTRY_COMPARE(daemon.count("fs.watch"), 1);
        // The window's request came first, so it was given up on once this one is.
        bool givenUp = false;
        client.call("fs.watch", {}, {}, -1,
                    [&givenUp](const QJsonObject&, const QString&) { givenUp = true; });
        QTRY_VERIFY_WITH_TIMEOUT(givenUp, patience);
        QCOMPARE(daemon.count("fs.watch"), 2);
        watch.reset();
        QTRY_COMPARE(daemon.count("fs.unwatch"), 1);
        QCOMPARE(daemon.connections, 1);
    }

    void aSetLargerThanAFrameKeepsTheConnection() {
        FakeDaemon daemon(directory_.filePath("fake.sock"));
        QVERIFY(daemon.listening);
        faifocode::remote::DaemonClient client;
        faifocode::MachineWatch watch(&client);
        QSignalSpy everything(&watch, &faifocode::MachineWatch::everythingChanged);
        QSignalSpy unavailable(&watch, &faifocode::MachineWatch::unavailable);
        // Fewer folders than the daemon accepts, but over 1 MiB of paths.
        QStringList folders;
        for (int index = 0; index < 1'800; ++index)
            folders.append("/srv/repo/" + QString(590, 'd') + QString::number(index));
        watch.setDirectories(folders);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_COMPARE(unavailable.size(), 1);
        QTRY_COMPARE(everything.size(), 1);
        QCOMPARE(daemon.count("fs.watch"), 0);
        QCOMPARE(daemon.count("fs.unwatch"), 1);
        QTest::qWait(1'500);
        QVERIFY(client.isReady());
        QCOMPARE(daemon.connections, 1);
        QCOMPARE(daemon.count("fs.unwatch"), 1);

        // Once the set fits, it is watched.
        watch.setDirectories(folders.first(10));
        QTRY_COMPARE(daemon.count("fs.watch"), 1);
        QCOMPARE(daemon.connections, 1);
        QCOMPARE(unavailable.size(), 1);
    }

    // The open Atlases are watched beside the Explorer, and what both show counts once.
    void atlasesAreWatchedBesideTheExplorer() {
        FakeDaemon daemon(directory_.filePath("fake.sock"));
        QVERIFY(daemon.listening);
        faifocode::remote::DaemonClient client;
        faifocode::MachineWatch watch(&client);
        watch.setDirectories({"/srv/repo", "/srv/repo/a.ketatlas"});
        watch.setAtlases({"/srv/repo/a.ketatlas", "/srv/repo/a.ketatlas/screens"},
                         {"/srv/repo/a.ketatlas/atlas.json"});
        client.call("remote.status", {}, {}, -1, {});
        QTRY_COMPARE(daemon.count("fs.watch"), 1);
        const auto sent = daemon.requests.last().value("payload").toObject();
        QCOMPARE(sent.value("directories").toArray(),
                 (QJsonArray{"/srv/repo", "/srv/repo/a.ketatlas", "/srv/repo/a.ketatlas/screens"}));
        QCOMPARE(sent.value("files").toArray(), QJsonArray{"/srv/repo/a.ketatlas/atlas.json"});

        watch.setAtlases({}, {});
        QTRY_COMPARE(daemon.count("fs.watch"), 2);
        const auto later = daemon.requests.last().value("payload").toObject();
        QCOMPARE(later.value("directories").toArray(),
                 (QJsonArray{"/srv/repo", "/srv/repo/a.ketatlas"}));
        QVERIFY(later.value("files").toArray().isEmpty());
    }

  private:
    QTemporaryDir directory_;
};

QTEST_GUILESS_MAIN(MachineWatchTest)
#include "MachineWatchTest.moc"
