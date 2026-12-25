#include "ipc/LocalIpcServer.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include "DaemonWireClient.h"

#include "FaifoCodeProductVersion.h"
#include "FakeCodex.h"

#include <QDir>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode::daemon;

using namespace daemon_wire;

class DaemonUpgradeTest final : public QObject {
    Q_OBJECT

  private slots:
    void idleDaemonAdvertisesVersionAndAllowsReplacement_data() {
        QTest::addColumn<QString>("operation");
        QTest::newRow("upgrade") << QStringLiteral("daemon.prepare_upgrade");
        QTest::newRow("consented-uninstall") << QStringLiteral("daemon.stop_if_idle");
    }
    void idleDaemonAdvertisesVersionAndAllowsReplacement() {
        QFETCH(QString, operation);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        LocalJournal journal(directory.filePath(QStringLiteral("journal.sqlite3")));
        CodexAdapter adapter(QStringLiteral("/nonexistent/faifocode-codex"));
        SessionHost host(&journal, &adapter);
        const QByteArray token("local-test-token-with-at-least-32-bytes");
        LocalIpcServer server(&host, directory.filePath(QStringLiteral("daemon.sock")), token);
        QVERIFY(server.listen());
        QSignalSpy shutdown(&server, &LocalIpcServer::shutdownRequested);

        WireClient client;
        authenticate(client, server.serverName(), token);
        const QJsonObject hello = client.takeResponse(QStringLiteral("hello"))
                                      .value(QStringLiteral("payload"))
                                      .toObject();
        QCOMPARE(hello.value(QStringLiteral("daemon_version")).toString(),
                 QStringLiteral(FAIFOCODE_PRODUCT_VERSION));

        client.send(request(
            QStringLiteral("daemon.prepare_upgrade"), QStringLiteral("same-version"),
            {{QStringLiteral("replacement_version"), QStringLiteral(FAIFOCODE_PRODUCT_VERSION)}}));
        QTRY_VERIFY_WITH_TIMEOUT(client.hasResponse(QStringLiteral("same-version")), 1000);
        QCOMPARE(client.takeResponse(QStringLiteral("same-version"))
                     .value(QStringLiteral("payload"))
                     .toObject()
                     .value(QStringLiteral("error_code"))
                     .toString(),
                 QStringLiteral("invalid_replacement_version"));
        QCOMPARE(shutdown.size(), 0);

        client.send(request(operation, QStringLiteral("replace"),
                            {{QStringLiteral("replacement_version"), QStringLiteral("999.0.0")}}));
        QTRY_VERIFY_WITH_TIMEOUT(client.hasResponse(QStringLiteral("replace")), 1000);
        QVERIFY(client.takeResponse(QStringLiteral("replace"))
                    .value(QStringLiteral("payload"))
                    .toObject()
                    .value(QStringLiteral("ok"))
                    .toBool());
        QCOMPARE(shutdown.size(), 1);

        client.send(request(QStringLiteral("session.start_turn"), QStringLiteral("late-turn"),
                            {{QStringLiteral("worktree_path"), directory.path()},
                             {QStringLiteral("prompt"), QStringLiteral("too late")}}));
        QTRY_VERIFY_WITH_TIMEOUT(client.hasResponse(QStringLiteral("late-turn")), 1000);
        QCOMPARE(client.takeResponse(QStringLiteral("late-turn"))
                     .value(QStringLiteral("payload"))
                     .toObject()
                     .value(QStringLiteral("error_code"))
                     .toString(),
                 QStringLiteral("daemon_restarting"));
        QVERIFY(!host.hasActiveSessions());
    }

    void activeTurnDefersReplacement_data() {
        QTest::addColumn<QString>("operation");
        QTest::newRow("upgrade") << QStringLiteral("daemon.prepare_upgrade");
        QTest::newRow("consented-uninstall") << QStringLiteral("daemon.stop_if_idle");
    }
    void activeTurnDefersReplacement() {
        QFETCH(QString, operation);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(QDir().mkpath(directory.filePath(QStringLiteral("worktree"))));
        const QString executable = directory.filePath(fixtureName(QStringLiteral("fake-codex")));
        QVERIFY(writeFakeCodex(executable, directory.filePath(QStringLiteral("provider.log"))));
        LocalJournal journal(directory.filePath(QStringLiteral("journal.sqlite3")));
        CodexAdapter adapter(executable);
        SessionHost host(&journal, &adapter);
        const QByteArray token("local-test-token-with-at-least-32-bytes");
        LocalIpcServer server(&host, directory.filePath(QStringLiteral("daemon.sock")), token);
        QVERIFY(server.listen());
        QSignalSpy shutdown(&server, &LocalIpcServer::shutdownRequested);

        WireClient client;
        authenticate(client, server.serverName(), token);
        client.takeResponse(QStringLiteral("hello"));
        client.send(request(
            QStringLiteral("session.start_turn"), QStringLiteral("turn"),
            {{QStringLiteral("worktree_path"), directory.filePath(QStringLiteral("worktree"))},
             {QStringLiteral("prompt"), QStringLiteral("approve")}}));
        QTRY_VERIFY_WITH_TIMEOUT(client.hasResponse(QStringLiteral("turn")), 2000);
        QVERIFY(host.hasActiveSessions());

        client.send(request(operation, QStringLiteral("replace"),
                            {{QStringLiteral("replacement_version"), QStringLiteral("999.0.0")}}));
        QTRY_VERIFY_WITH_TIMEOUT(client.hasResponse(QStringLiteral("replace")), 1000);
        const QJsonObject payload = client.takeResponse(QStringLiteral("replace"))
                                        .value(QStringLiteral("payload"))
                                        .toObject();
        QCOMPARE(payload.value(QStringLiteral("error_code")).toString(),
                 QStringLiteral("daemon_busy"));
        QCOMPARE(shutdown.size(), 0);
        adapter.stop();
    }
};

QTEST_GUILESS_MAIN(DaemonUpgradeTest)
#include "DaemonUpgradeTest.moc"
