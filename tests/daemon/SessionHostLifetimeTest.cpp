// A provider keeps a call's callback until it answers, and answers on its own time, so the host
// that made the call can be gone by then (agent_test::Fixture::restart does exactly that).
#include "FakeClaude.h"
#include "FakeCodex.h"
#include "FakeCursor.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/CursorAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QTemporaryDir>
#include <QtTest>

#include <cstring>
#include <new>

using namespace faifocode::daemon;

namespace {

// Owns the host's memory, so that a callback which still reaches a destroyed host reads garbage
// and crashes on every run, not only when the allocator happens to have reused the block.
class PoisonableHost final {
  public:
    PoisonableHost(LocalJournal* journal, CodexAdapter* codex, ClaudeAdapter* claude,
                   CursorAdapter* cursor)
        : storage_(::operator new(sizeof(SessionHost))),
          host_(new (storage_) SessionHost(journal, codex, claude, cursor)) {}
    ~PoisonableHost() {
        destroy();
        ::operator delete(storage_);
    }
    Q_DISABLE_COPY_MOVE(PoisonableHost)

    SessionHost* operator->() const { return host_; }

    void destroy() {
        if (host_ == nullptr)
            return;
        std::exchange(host_, nullptr)->~SessionHost();
        std::memset(storage_, 0xA5, sizeof(SessionHost));
    }

  private:
    void* storage_;
    SessionHost* host_;
};

QJsonObject command(const QString& type, const QJsonObject& payload, const QString& session = {}) {
    return {{"message_type", type},
            {"message_id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {"session_id", session},
            {"session_generation", session.isEmpty() ? -1 : 1},
            {"payload", payload}};
}

QByteArray logText(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

// The call whose answer the destroyed host no longer waits for.
enum class Pending {
    threadStart,
    threadResume,
    turnStart,
    compaction,
    interrupt,
    steer,
    models,
    claudeTurn,
    cursorTurn
};

} // namespace

class SessionHostLifetimeTest : public QObject {
    Q_OBJECT
  private slots:
    void replyAfterTheHostIsGoneIsDropped_data() {
        QTest::addColumn<Pending>("pending");
        QTest::newRow("codex thread/start") << Pending::threadStart;
        QTest::newRow("codex thread/resume") << Pending::threadResume;
        QTest::newRow("codex turn/start") << Pending::turnStart;
        QTest::newRow("codex thread/compact/start") << Pending::compaction;
        QTest::newRow("codex turn/interrupt") << Pending::interrupt;
        QTest::newRow("codex turn/steer") << Pending::steer;
        QTest::newRow("codex model/list") << Pending::models;
        QTest::newRow("claude turn/start") << Pending::claudeTurn;
        QTest::newRow("cursor turn/start") << Pending::cursorTurn;
    }

    void replyAfterTheHostIsGoneIsDropped() {
        QFETCH(Pending, pending);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto codexLog = directory.filePath("codex.log");
        const auto codexPath = directory.filePath(fixtureName("fake-codex"));
        const auto claudePath = directory.filePath(fixtureName("fake-claude"));
        const auto cursorPath = directory.filePath(fixtureName("fake-cursor"));
        QVERIFY(writeFakeCodex(codexPath, codexLog));
        QVERIFY(writeFakeClaude(claudePath, directory.filePath("claude.log")));
        QVERIFY(writeFakeCursor(cursorPath, directory.filePath("cursor.log")));
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        CodexAdapter codex(codexPath);
        ClaudeAdapter claude(claudePath);
        CursorAdapter cursor(cursorPath);
        PoisonableHost host(&journal, &codex, &claude, &cursor);

        QString session;
        const auto send = [&](const QString& type, const QJsonObject& payload) {
            const auto result =
                host->handleCommand(command(type, payload, session), "desktop-test");
            if (session.isEmpty())
                session = result.value("session_id").toString();
            return result.value("ok").toBool();
        };
        const auto start = [&](const QString& provider, const QString& prompt,
                               QJsonObject options = {}) {
            options.insert("provider", provider);
            return send(
                "session.start_turn",
                {{"worktree_path", directory.path()}, {"prompt", prompt}, {"options", options}});
        };
        const auto state = [&] {
            const auto sessions = journal.sessions();
            return sessions.size() == 1 ? sessions.first().state : QString{};
        };
        bool answered = false;
        // Each case ends right after a call, without running the event loop again, so the
        // answer is still to come. A finished first turn leaves the thread attached, which
        // makes the next call leave at once.
        switch (pending) {
        case Pending::threadStart:
            QVERIFY(start("codex", "hello"));
            break;
        case Pending::threadResume:
        case Pending::turnStart:
        case Pending::compaction:
            QVERIFY(start("codex", "hello"));
            QTRY_COMPARE_WITH_TIMEOUT(state(), QStringLiteral("ready"), 10000);
            QTRY_VERIFY_WITH_TIMEOUT(codex.isIdle(), 10000);
            if (pending == Pending::compaction)
                QVERIFY(send("session.compact", {}));
            else if (pending == Pending::threadResume)
                // Another compaction window makes the host attach the thread again.
                QVERIFY(start("codex", "again", {{"compactWindow", 300000}}));
            else
                QVERIFY(start("codex", "again"));
            break;
        case Pending::interrupt:
        case Pending::steer:
            QVERIFY(start("codex", "hang"));
            QTRY_COMPARE_WITH_TIMEOUT(state(), QStringLiteral("running"), 10000);
            QVERIFY(pending == Pending::steer ? send("session.steer", {{"prompt", "more"}})
                                              : send("session.interrupt", {}));
            break;
        case Pending::models:
            host->handleProviderQuery(
                command("provider.models", {}),
                [&answered](const QJsonObject&, const QString&) { answered = true; });
            break;
        case Pending::claudeTurn:
            QVERIFY(start("claude", "hello"));
            break;
        case Pending::cursorTurn:
            QVERIFY(start("cursor", "hello"));
            QTRY_COMPARE_WITH_TIMEOUT(state(), QStringLiteral("ready"), 10000);
            QVERIFY(start("cursor", "again"));
            break;
        }
        // A row whose call already had its answer would pass without testing anything.
        if (pending != Pending::claudeTurn && pending != Pending::cursorTurn)
            QVERIFY(!codex.isIdle());

        host.destroy();
        const auto journaled = [&] {
            return session.isEmpty() ? QJsonArray{} : journal.eventsAfter(session, 1, 0);
        };
        const auto before = journaled();
        // Stopping an adapter answers every call it still holds with a failure.
        codex.stop();
        claude.stop();
        cursor.stop();
        // The version probes a turn asked for answer in order; wait for them too.
        int probes = 0;
        codex.runtimeStatus([&probes](const auto&) { ++probes; });
        cursor.runtimeStatus([&probes](const auto&) { ++probes; });
        QTRY_COMPARE_WITH_TIMEOUT(probes, 2, 30000);

        QCOMPARE(journaled(), before);
        QVERIFY(!answered);
    }
};

QTEST_GUILESS_MAIN(SessionHostLifetimeTest)
#include "SessionHostLifetimeTest.moc"
