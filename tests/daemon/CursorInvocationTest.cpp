// How the Cursor CLI is started. Runs on every host, including Windows, where the rest of the
// Cursor suite is disabled because its provider fixtures are shell scripts.
#include "providers/CursorAdapter.h"

#include <QDir>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <optional>

// In the daemon's namespace: CursorAdapter names this class a friend.
namespace faifocode::daemon {

class CursorInvocationTest final : public QObject {
    Q_OBJECT
  private slots:
    void aModelIdThatCouldReachAShellIsRefused_data() {
        QTest::addColumn<QString>("model");
        QTest::newRow("quote") << QStringLiteral("x\" & calc");
        QTest::newRow("percent") << QStringLiteral("%COMSPEC%");
        QTest::newRow("space") << QStringLiteral("two words");
        QTest::newRow("newline") << QStringLiteral("a\nb");
        QTest::newRow("ampersand") << QStringLiteral("a&b");
        QTest::newRow("leading-dash") << QStringLiteral("-c");
    }

    void aModelIdThatCouldReachAShellIsRefused() {
        QFETCH(QString, model);
        const auto invocation =
            CursorAdapter::processInvocation(QStringLiteral("/opt/cursor/agent"), model);
        QVERIFY(!invocation.error.isEmpty());
        QVERIFY(invocation.program.isEmpty());
    }

    void aPlainModelIdIsPassedAsAnArgument() {
        const auto invocation = CursorAdapter::processInvocation(
            QDir::tempPath() + QStringLiteral("/agent.exe"), QStringLiteral("composer-2.5"));
        QVERIFY2(invocation.error.isEmpty(), qPrintable(invocation.error));
        QCOMPARE(invocation.arguments,
                 (QStringList{QStringLiteral("--model"), QStringLiteral("composer-2.5"),
                              QStringLiteral("acp")}));
        QVERIFY(invocation.nativeArguments.isEmpty());
    }

    void trustGoesBeforeTheAcpCommand() {
        const auto invocation = CursorAdapter::processInvocation(
            QDir::tempPath() + QStringLiteral("/agent.exe"), QStringLiteral("composer-2.5"), true);
        QVERIFY2(invocation.error.isEmpty(), qPrintable(invocation.error));
        QCOMPARE(invocation.arguments,
                 (QStringList{QStringLiteral("--model"), QStringLiteral("composer-2.5"),
                              QStringLiteral("--trust"), QStringLiteral("acp")}));
    }

#if defined(Q_OS_WIN)
    // An install with only a real program has no agent.cmd for the guidance to name.
    void signInGuidanceNamesTheProgramThatWasFound() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        // Not a program Windows can start, so the model list is the built-in one.
        const QString agent = directory.filePath(QStringLiteral("agent.exe"));
        QFile file(agent);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        CursorAdapter adapter(agent);

        std::optional<QJsonObject> catalog;
        adapter.call(QStringLiteral("model/list"), {},
                     [&catalog](const QJsonObject& result, const QString&) { catalog = result; });
        QTRY_VERIFY(catalog.has_value());
        const QString description = catalog->value(QStringLiteral("data"))
                                        .toArray()
                                        .first()
                                        .toObject()
                                        .value(QStringLiteral("description"))
                                        .toString();
        const QString listed = CursorAdapter::parseModelList(QStringLiteral("auto - Auto"), agent)
                                   .first()
                                   .toObject()
                                   .value(QStringLiteral("description"))
                                   .toString();

        for (const QString& text :
             {description, listed, adapter.sessionError(QStringLiteral("not authenticated")),
              adapter.turnFailureMessage(QStringLiteral("not authenticated")),
              adapter.turnFailureMessage(QStringLiteral("Named models unavailable"))}) {
            QVERIFY2(text.contains(QStringLiteral("agent login")), qPrintable(text));
            QVERIFY2(!text.contains(QStringLiteral("agent.cmd")), qPrintable(text));
        }
        QVERIFY(adapter.sessionError(QStringLiteral("not authenticated"))
                    .contains(QStringLiteral("\\cursor-agent\\agent.exe\" login")));
    }

    void aCmdWrapperRunsThroughCmdExeWithNativeArguments() {
        const QString system = QDir::cleanPath(qEnvironmentVariable("SystemRoot")) + "/System32";
        const auto cmd = CursorAdapter::processInvocation(
            QStringLiteral("C:/Users/dev/AppData/Local/cursor-agent/agent.cmd"));
        QVERIFY2(cmd.error.isEmpty(), qPrintable(cmd.error));
        QCOMPARE(cmd.program, system + "/cmd.exe");
        QCOMPARE(cmd.arguments, (QStringList{QStringLiteral("/d"), QStringLiteral("/v:off"),
                                             QStringLiteral("/s"), QStringLiteral("/c")}));
        QCOMPARE(
            cmd.nativeArguments,
            QStringLiteral("\"\"C:\\Users\\dev\\AppData\\Local\\cursor-agent\\agent.cmd\" acp\""));
    }

    void aCmdWrapperWithAPathCmdExeWouldExpandIsRefusedNotRun() {
        const auto cmd = CursorAdapter::processInvocation(QStringLiteral("C:/100%/agent.cmd"));
        QVERIFY(!cmd.error.isEmpty());
        QVERIFY(cmd.program.isEmpty()); // not the .cmd itself, which Windows would run via cmd
    }

    void aPowerShellScriptRunsThroughPowerShell() {
        const auto ps1 = CursorAdapter::processInvocation(
            QStringLiteral("C:/Users/dev/AppData/Local/cursor-agent/agent.ps1"));
        QVERIFY(ps1.program.endsWith(QStringLiteral("/WindowsPowerShell/v1.0/powershell.exe")));
        QVERIFY(ps1.arguments.contains(QStringLiteral("-File")));
        QCOMPARE(ps1.arguments.last(), QStringLiteral("acp"));
    }
#endif
};

} // namespace faifocode::daemon

QTEST_GUILESS_MAIN(faifocode::daemon::CursorInvocationTest)
#include "CursorInvocationTest.moc"
