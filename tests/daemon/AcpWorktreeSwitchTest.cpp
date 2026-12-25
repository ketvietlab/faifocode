// A Cursor conversation that moves to another worktree starts a fresh native context there: Cursor
// is told its working directory once, when its session starts. Only the scripted fake Cursor runs;
// no quota is spent.
#include "FakeCodex.h"
#include "FakeCursor.h"
#include "TestPaths.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "providers/CursorAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include "RetiredProviders.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode::daemon;

namespace {

bool git(const QString& root, const QStringList& args) {
    QProcess process;
    process.start("git", QStringList{"-C", root} + args);
    return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit &&
           process.exitCode() == 0;
}

QJsonObject request(const QString& type, const QString& id, const QJsonObject& payload = {}) {
    return {{"protocol_version", 0},   {"message_type", type},
            {"message_id", id},        {"session_id", "conversation"},
            {"session_generation", 1}, {"sent_at", protocol::timestamp()},
            {"payload", payload}};
}

struct Fixture {
    QTemporaryDir directory{QDir::tempPath() + "/kp-acpwt-XXXXXX"};
    QString a{directory.filePath("repo")};
    QString b{directory.filePath("feature")};
    QString log{directory.filePath("cursor.log")};
    std::unique_ptr<LocalJournal> journal;
    std::unique_ptr<CodexAdapter> codex;
    std::unique_ptr<CursorAdapter> cursor;
    std::unique_ptr<SessionHost> host;

    bool initialize() {
        if (!directory.isValid() || !QDir().mkpath(a) || !git(a, {"init", "-b", "main"}) ||
            !git(a, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                     "commit.gpgsign=false", "commit", "--allow-empty", "-m", "fixture"}) ||
            !git(a, {"worktree", "add", "-b", "feature", b}))
            return false;
        a = QFileInfo(a).canonicalFilePath();
        b = QFileInfo(b).canonicalFilePath();
        const QString fakeCodex = directory.filePath(fixtureName("fake-codex"));
        const QString fakeCursor = directory.filePath(fixtureName("fake-cursor"));
        if (!writeFakeCodex(fakeCodex, directory.filePath("codex.log")) ||
            !writeFakeCursor(fakeCursor, log))
            return false;
        journal = std::make_unique<LocalJournal>(directory.filePath("journal.sqlite"));
        StoredSession session;
        session.id = "conversation";
        session.worktreePath = a;
        session.adapter = "cursor";
        session.state = "ready";
        if (!journal->isOpen() || !journal->upsertSession(session))
            return false;
        codex = std::make_unique<CodexAdapter>(fakeCodex);
        cursor = std::make_unique<CursorAdapter>(fakeCursor);
        host = std::make_unique<SessionHost>(journal.get(), codex.get(), nullptr, cursor.get());
        return true;
    }

    QJsonObject call(const QString& type, const QString& id, const QJsonObject& payload = {}) {
        return host->handleCommand(request(type, id, payload), "acp-worktree-test");
    }

    StoredSession stored() const { return journal->sessions().first(); }

    QStringList lines(const QString& prefix) const {
        QFile file(log);
        QStringList found;
        if (!file.open(QIODevice::ReadOnly))
            return found;
        // The fake writes text mode, so its lines end in CRLF on Windows.
        for (const QByteArray& line : file.readAll().replace("\r\n", "\n").split('\n'))
            if (line.startsWith(prefix.toUtf8()))
                found.append(QString::fromUtf8(line.mid(prefix.size())));
        return found;
    }

    QStringList resetReasons() const {
        QStringList reasons;
        for (const QJsonValue& entry : journal->eventsAfter("conversation", 1, 0, 200)) {
            const QJsonObject event = entry.toObject();
            if (event.value("event_type") == "session.context_reset")
                reasons.append(event.value("payload").toObject().value("reason").toString());
        }
        return reasons;
    }
};

} // namespace

class AcpWorktreeSwitchTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        // Cursor is retired; this covers the code that stays.
        faifocode::retired_providers::list().clear();
    }

    // The move is accepted between turns. The next turn opens a new Cursor session in the new
    // worktree, told where the transcript is, and never loads the session it left, which the
    // running Cursor process still holds.
    void aMoveStartsAFreshContextInTheNewWorktree() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.call("session.start_turn", "turn-a", {{"prompt", "hello"}}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.stored().state, QStringLiteral("ready"), 10000);
        const QString first = f.stored().threadId;
        QVERIFY(!first.isEmpty());
        QCOMPARE(f.lines("session/new:"), QStringList{f.a});

        const QJsonObject moved =
            f.call("session.worktree.switch", "switch-b",
                   {{"worktree_path", f.b}, {"expected_context_revision", 1}});
        QVERIFY2(moved.value("ok").toBool(), qPrintable(moved.value("error_message").toString()));
        QCOMPARE(f.stored().worktreePath, f.b);
        QVERIFY(f.stored().threadId.isEmpty());
        QCOMPARE(f.resetReasons(), QStringList{QStringLiteral("worktree_changed")});

        QVERIFY(f.call("session.start_turn", "turn-b",
                       {{"prompt", "carry on"}, {"expected_context_revision", 2}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.stored().state, QStringLiteral("ready"), 10000);
        QCOMPARE(f.lines("session/new:"), (QStringList{f.a, f.b}));
        QVERIFY(f.lines("session/load:").isEmpty());
        QVERIFY(!f.stored().threadId.isEmpty());
        QVERIFY(f.stored().threadId != first);
        const QStringList prompts = f.lines("prompt:");
        QCOMPARE(prompts.size(), 2);
        // The note comes first, the message after it (a prompt's later lines log on their own).
        QVERIFY(prompts.last().contains("[FaifoCode context reset]"));

        // Back in the first worktree: a fresh context again, once.
        QVERIFY(f.call("session.worktree.switch", "switch-a",
                       {{"worktree_path", f.a}, {"expected_context_revision", 2}})
                    .value("ok")
                    .toBool());
        QCOMPARE(f.resetReasons().size(), 2);
        // Choosing the worktree it is in changes nothing.
        QVERIFY(f.call("session.worktree.switch", "switch-a-again",
                       {{"worktree_path", f.a}, {"expected_context_revision", 3}})
                    .value("ok")
                    .toBool());
        QCOMPARE(f.resetReasons().size(), 2);
    }

    // A conversation that moved while on Codex takes a handoff to Cursor, which starts in the
    // worktree the conversation is in now.
    void aHandoffToCursorStartsWhereTheConversationIs() {
        Fixture f;
        QVERIFY(f.initialize());
        f.host.reset();
        StoredSession session = f.stored();
        session.adapter = "codex";
        QVERIFY(f.journal->upsertSession(session));
        f.host =
            std::make_unique<SessionHost>(f.journal.get(), f.codex.get(), nullptr, f.cursor.get());
        QVERIFY(f.call("session.start_turn", "turn-a", {{"prompt", "hello"}}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.stored().state, QStringLiteral("ready"), 10000);
        QVERIFY(f.call("session.worktree.switch", "switch-b",
                       {{"worktree_path", f.b}, {"expected_context_revision", 1}})
                    .value("ok")
                    .toBool());
        const QJsonObject started = f.call("session.start_turn", "turn-b",
                                           {{"prompt", "on cursor"},
                                            {"expected_context_revision", 2},
                                            {"options", QJsonObject{{"provider", "cursor"}}}});
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(started.value("error_message").toString()));
        QTRY_COMPARE_WITH_TIMEOUT(f.stored().state, QStringLiteral("ready"), 10000);
        QCOMPARE(f.stored().adapter, QStringLiteral("cursor"));
        QCOMPARE(f.lines("session/new:"), QStringList{f.b});
    }
};

QTEST_GUILESS_MAIN(AcpWorktreeSwitchTest)
#include "AcpWorktreeSwitchTest.moc"
