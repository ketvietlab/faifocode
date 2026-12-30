// Grok Build installs itself as `agent`, the name Cursor's CLI also uses. Offline: fake programs
// in a temporary HOME.
#include "providers/CursorAdapter.h"

#include "FakeCursor.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/ProviderErrorCode.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include "RetiredProviders.h"
#include <memory>
#include <optional>

using namespace faifocode::daemon;

namespace {

// A temporary HOME with `bin` as the only PATH folder that holds agent commands.
struct Machine final {
    QTemporaryDir directory;
    QByteArray path = qgetenv("PATH");
    QByteArray home = qgetenv("HOME");
    QByteArray override_ = qgetenv("FAIFOCODE_CURSOR_AGENT");

    Machine() {
        QDir().mkpath(at("bin"));
        qputenv("PATH", QFile::encodeName(at("bin")) + ":/usr/bin:/bin");
        qputenv("HOME", QFile::encodeName(directory.path()));
        qunsetenv("FAIFOCODE_CURSOR_AGENT");
    }
    ~Machine() {
        qputenv("PATH", path);
        qputenv("HOME", home);
        if (override_.isNull())
            qunsetenv("FAIFOCODE_CURSOR_AGENT");
        else
            qputenv("FAIFOCODE_CURSOR_AGENT", override_);
    }
    QString at(const char* relative) const {
        return directory.filePath(QString::fromLatin1(relative));
    }
    bool shellScript(const QString& file, const QByteArray& body) const {
        QDir().mkpath(QFileInfo(file).path());
        QFile script(file);
        if (!script.open(QIODevice::WriteOnly))
            return false;
        const QByteArray source = "#!/bin/sh\n" + body;
        if (script.write(source) != source.size())
            return false;
        script.close();
        return script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                     QFileDevice::ExeOwner);
    }
    // Records every run, so a test can tell that Grok Build was never started as Cursor.
    bool grok(const QString& file, const QByteArray& body = {}) const {
        return shellScript(
            file,
            "echo \"$*\" >> \"" + QFile::encodeName(at("grok.log")) + "\"\n" +
                (body.isEmpty() ? QByteArray("echo 'grok 2.0.25 (d45bc0d) [unified]'\n") : body));
    }
    bool cursor(const QString& file) const {
        QDir().mkpath(QFileInfo(file).path());
        return writeFakeCursor(file, at("cursor.log"));
    }
    bool link(const QString& target, const QString& name) const {
        QFile::remove(name);
        return QFile::link(target, name);
    }
    QByteArray grokRuns() const {
        QFile log(at("grok.log"));
        return log.open(QIODevice::ReadOnly) ? log.readAll() : QByteArray{};
    }
};

compat::Runtime statusOf(CursorAdapter& adapter) {
    auto result = std::make_shared<std::optional<compat::Runtime>>();
    adapter.runtimeStatus([result](const compat::Runtime& runtime) { *result = runtime; });
    QTest::qWaitFor([result] { return result->has_value(); }, 10000);
    return result->value_or(compat::Runtime{});
}

QString turnError(CursorAdapter& adapter, const QString& directory) {
    auto error = std::make_shared<std::optional<QString>>();
    adapter.call(
        QStringLiteral("turn/start"),
        {{QStringLiteral("threadId"), QStringLiteral("t")}, {QStringLiteral("cwd"), directory}},
        [error](const QJsonObject&, const QString& said) { *error = said; });
    QTest::qWaitFor([error] { return error->has_value(); }, 10000);
    return error->value_or(QString());
}

QString modelList(CursorAdapter& adapter) {
    auto error = std::make_shared<std::optional<QString>>();
    adapter.call(QStringLiteral("model/list"), {},
                 [error](const QJsonObject&, const QString& said) { *error = said; });
    QTest::qWaitFor([error] { return error->has_value(); }, 10000);
    return error->value_or(QStringLiteral("no answer"));
}

QString updatable(CursorAdapter& adapter) {
    auto result = std::make_shared<std::optional<QString>>();
    adapter.resolveUpdatable([result](const QString& path) { *result = path; });
    QTest::qWaitFor([result] { return result->has_value(); }, 10000);
    return result->value_or(QStringLiteral("no answer"));
}

QString codeOf(const QString& message) {
    return providerErrorCode(QStringLiteral("cursor"), {}, message);
}

} // namespace

class CursorGrokTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        // Cursor is retired; this covers the code that stays.
        faifocode::retired_providers::list().clear();
#if defined(Q_OS_WIN)
        QSKIP("The fake CLIs are shell scripts.");
#endif
    }

    void usesCursorAgentWhenGrokOwnsAgent() {
        Machine machine;
        QVERIFY(machine.grok(machine.at(".grok/bin/agent")));
        QVERIFY(machine.link(machine.at(".grok/bin/agent"), machine.at("bin/agent")));
        const QString cursorPath = machine.at("bin/cursor-agent");
        // This case only asks for a version. Keep Python startup outside the probe deadline.
        QVERIFY(machine.shellScript(cursorPath,
                                    "[ \"$#\" -eq 1 ] && [ \"$1\" = --version ] || exit 2\n"
                                    "printf '%s\\n' '2026.09.18-test'\n"));

        CursorAdapter cursor;
        QCOMPARE(cursor.executable(), cursorPath);
        QCOMPARE(CursorAdapter::loginCommand(), QStringLiteral("cursor-agent login"));
        const compat::Runtime runtime = statusOf(cursor);
        QCOMPARE(runtime.executable, cursorPath);
        QCOMPARE(runtime.version, QStringLiteral("2026.9.18"));
        QCOMPARE(runtime.updateCommand, CursorAdapter::installCommand());
        QCOMPARE(machine.grokRuns(), QByteArray{});
    }

    void usesTheVersionFolderWhenBothCommandsAreGrok() {
        Machine machine;
        QVERIFY(machine.grok(machine.at(".grok/bin/agent")));
        QVERIFY(machine.link(machine.at(".grok/bin/agent"), machine.at("bin/agent")));
        QVERIFY(machine.link(machine.at(".grok/bin/agent"), machine.at("bin/cursor-agent")));
        const QString releases = machine.at(".local/share/cursor-agent/versions/");
        QVERIFY(machine.cursor(releases + "2026.06.29-old/cursor-agent"));
        QVERIFY(machine.cursor(releases + "2026.12.23-new/cursor-agent"));

        CursorAdapter cursor;
        QCOMPARE(cursor.executable(), releases + "2026.12.23-new/cursor-agent");
        QCOMPARE(CursorAdapter::loginCommand(),
                 QStringLiteral("\"%1\" login").arg(cursor.executable()));
    }

    void saysAgentIsGrokWhenNoCursorIsLeft() {
        Machine machine;
        // A Grok that hangs on --version must not be run at all.
        QVERIFY(machine.grok(machine.at(".grok/bin/agent"), "sleep 30\n"));
        QVERIFY(machine.link(machine.at(".grok/bin/agent"), machine.at("bin/agent")));

        CursorAdapter cursor;
        QVERIFY(!cursor.isAvailable());
        const compat::Runtime runtime = statusOf(cursor);
        QVERIFY(runtime.status == compat::SupportStatus::Missing);
        QVERIFY2(runtime.message.contains("Grok Build"), qPrintable(runtime.message));
        QVERIFY(runtime.message.contains(CursorAdapter::installCommand()));
        QVERIFY(runtime.updateCommand.isEmpty());
        for (const QString& said : {runtime.message, turnError(cursor, machine.directory.path())}) {
            QVERIFY2(said.contains("Grok Build"), qPrintable(said));
            QVERIFY2(!said.contains("older") && !said.contains("agent update"), qPrintable(said));
            QCOMPARE(codeOf(said), QStringLiteral("provider_unavailable"));
        }
        QCOMPARE(machine.grokRuns(), QByteArray{});

        // Reinstalling Cursor points `agent` back at it.
        QVERIFY(machine.cursor(machine.at("releases/cursor-agent")));
        QVERIFY(machine.link(machine.at("releases/cursor-agent"), machine.at("bin/agent")));
        QTRY_COMPARE_WITH_TIMEOUT(cursor.executable(), machine.at("bin/agent"), 5000);
        QCOMPARE(CursorAdapter::loginCommand(), QStringLiteral("agent login"));
    }

    void leavesGrokAsSoonAsAgentIsSwitchedWhileRunning() {
        Machine machine;
        QVERIFY(machine.cursor(machine.at("releases/cursor-agent")));
        QVERIFY(machine.link(machine.at("releases/cursor-agent"), machine.at("bin/agent")));
        QVERIFY(machine.link(machine.at("releases/cursor-agent"), machine.at("bin/cursor-agent")));
        LocalJournal journal(machine.at("journal.sqlite3"));
        QVERIFY2(journal.isOpen(), qPrintable(journal.errorString()));
        CodexAdapter codex(QStringLiteral("/missing-codex-for-cursor-test"));
        CursorAdapter cursor;
        SessionHost host(&journal, &codex, nullptr, &cursor);
        const auto stop = qScopeGuard([&cursor] { cursor.stop(); });
        QCOMPARE(cursor.executable(), machine.at("bin/agent"));

        QVERIFY(machine.grok(machine.at(".grok/bin/agent")));
        QVERIFY(machine.link(machine.at(".grok/bin/agent"), machine.at("bin/agent")));
        const QJsonObject started = host.handleCommand(
            {{"protocol_version", protocol::currentVersion},
             {"message_id", "switched"},
             {"message_type", "session.start_turn"},
             {"sent_at", protocol::timestamp()},
             {"payload", QJsonObject{{"worktree_path", machine.directory.path()},
                                     {"prompt", "Inspect the tree"},
                                     {"options", QJsonObject{{"provider", "cursor"},
                                                             {"model", "auto"},
                                                             {"permission", "workspace-write"}}}}}},
            QStringLiteral("desktop-test"));
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(QJsonDocument(started).toJson(QJsonDocument::Compact)));
        const QString session = started.value("session_id").toString();
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                for (const QJsonValue& event : journal.eventsAfter(session, 1, 0)) {
                    if (event.toObject().value("event_type").toString() == "turn.completed")
                        return true;
                }
                return false;
            }(),
            10000);
        QCOMPARE(cursor.executable(), machine.at("bin/cursor-agent"));
        QCOMPARE(machine.grokRuns(), QByteArray{});
    }

    void recognisesGrokOutsideItsFolderByItsVersionLine() {
        Machine machine;
        QVERIFY(machine.grok(machine.at("bin/agent")));
        QVERIFY(machine.cursor(machine.at("bin/cursor-agent")));

        CursorAdapter cursor;
        const compat::Runtime runtime = statusOf(cursor);
        QCOMPARE(runtime.executable, machine.at("bin/cursor-agent"));
        QVERIFY(!runtime.blocksLaunch());
        QCOMPARE(cursor.executable(), machine.at("bin/cursor-agent"));
        QCOMPARE(machine.grokRuns(), QByteArray("--version\n"));
    }

    // The model list and a first turn run the CLI before any status check has.
    void asksTheVersionBeforeAnythingElseRuns_data() {
        QTest::addColumn<bool>("turn");
        QTest::newRow("model list") << false;
        QTest::newRow("first turn") << true;
    }
    void asksTheVersionBeforeAnythingElseRuns() {
        QFETCH(bool, turn);
        Machine machine;
        QVERIFY(machine.grok(machine.at("bin/agent")));
        QVERIFY(machine.cursor(machine.at("bin/cursor-agent")));

        CursorAdapter cursor;
        const auto stop = qScopeGuard([&cursor] { cursor.stop(); });
        if (turn)
            turnError(cursor, machine.directory.path());
        else
            QCOMPARE(modelList(cursor), QString());
        QCOMPARE(cursor.executable(), machine.at("bin/cursor-agent"));
        QCOMPARE(machine.grokRuns(), QByteArray("--version\n"));
    }

    void updatesOnlyAProgramThatSaysItIsCursor() {
        Machine machine;
        QVERIFY(machine.grok(machine.at("bin/agent")));
        {
            CursorAdapter cursor;
            QCOMPARE(updatable(cursor), QString());
        }
        QCOMPARE(machine.grokRuns(), QByteArray("--version\n"));
        QVERIFY(machine.cursor(machine.at("bin/cursor-agent")));
        CursorAdapter cursor;
        QCOMPARE(updatable(cursor), machine.at("bin/cursor-agent"));
    }

    // Check again looks the program up anew: it must pass over Grok Build, known by its folder
    // or by its version line, and find Cursor again after a reinstall.
    void checkAgainPassesOverGrok_data() {
        QTest::addColumn<QString>("grok");
        QTest::newRow("install folder") << QStringLiteral(".grok/bin/agent");
        QTest::newRow("version line") << QStringLiteral("elsewhere/agent");
    }
    void checkAgainPassesOverGrok() {
        QFETCH(QString, grok);
        Machine machine;
        QVERIFY(machine.cursor(machine.at("releases/cursor-agent")));
        QVERIFY(machine.link(machine.at("releases/cursor-agent"), machine.at("bin/agent")));
        QVERIFY(machine.link(machine.at("releases/cursor-agent"), machine.at("bin/cursor-agent")));
        CursorAdapter cursor;
        QCOMPARE(cursor.executable(), machine.at("bin/agent"));

        const QString program = machine.at(grok.toLatin1().constData());
        QVERIFY(machine.grok(program));
        QVERIFY(machine.link(program, machine.at("bin/agent")));
        cursor.rediscoverExecutable();
        QCOMPARE(statusOf(cursor).executable, machine.at("bin/cursor-agent"));
        cursor.rediscoverExecutable();
        QCOMPARE(cursor.executable(), machine.at("bin/cursor-agent"));

        QVERIFY(machine.link(machine.at("releases/cursor-agent"), machine.at("bin/agent")));
        cursor.rediscoverExecutable();
        QCOMPARE(cursor.executable(), machine.at("bin/agent"));
        QVERIFY(!statusOf(cursor).blocksLaunch());
    }

    void keepsAnOverrideThatNamesGrokAndSaysSo() {
        Machine machine;
        QVERIFY(machine.grok(machine.at(".grok/bin/agent")));
        QVERIFY(machine.cursor(machine.at("bin/cursor-agent")));
        qputenv("FAIFOCODE_CURSOR_AGENT", QFile::encodeName(machine.at(".grok/bin/agent")));

        CursorAdapter cursor;
        QCOMPARE(cursor.executable(), machine.at(".grok/bin/agent"));
        QVERIFY(CursorAdapter::isGrokBuild(cursor.executable()));
        QVERIFY(!cursor.isAvailable());
        const compat::Runtime runtime = statusOf(cursor);
        QVERIFY(runtime.status == compat::SupportStatus::Missing);
        const QString error = turnError(cursor, machine.directory.path());
        for (const QString& said : {runtime.message, error})
            QVERIFY2(said.contains("Grok Build") && said.contains("FAIFOCODE_CURSOR_AGENT"),
                     qPrintable(said));
        QCOMPARE(codeOf(error), QStringLiteral("provider_unavailable"));
        QCOMPARE(machine.grokRuns(), QByteArray{});
    }
};

QTEST_GUILESS_MAIN(CursorGrokTest)

#include "CursorGrokTest.moc"
