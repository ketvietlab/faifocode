// An adapter keeps each call's reply callback until its provider answers. A SessionHost can be
// destroyed before that while the adapter lives on, so no reply may reach the destroyed host.
#include "AgentTestFixture.h"

#include <QCoreApplication>
#include <QtTest>

#include <cstring>
#include <new>
#include <optional>

using namespace faifocode::daemon;

namespace {

constexpr int waitMs = 10'000;

// Stands in for Claude or an ACP provider and answers only when the test says so.
class HeldAdapter final : public ProviderAdapter {
  public:
    HeldAdapter(QString name, QObject* parent = nullptr)
        : ProviderAdapter(parent), name_(std::move(name)) {}

    QString name() const override { return name_; }
    bool isAvailable() const override { return true; }
    bool isReady() const override { return true; }
    QString executable() const override { return QStringLiteral("held"); }
    QString missingMessage() const override { return QStringLiteral("missing"); }
    bool supports(const QString&) const override { return true; }
    void runtimeStatus(std::function<void(const compat::Runtime&)> callback) override {
        runtimes.append(std::move(callback));
    }
    void call(const QString& method, const QJsonObject&, Callback callback,
              DispatchGuard) override {
        replies.append({method, std::move(callback)});
    }
    void configurationCatalog(Callback callback) override {
        replies.append({QStringLiteral("catalog"), std::move(callback)});
    }
    void respond(const QJsonValue&, const QJsonObject&) override {}
    void stopStartingTurn(const QString&) override { ++startsGivenUp; }
    void respondError(const QJsonValue&, const QString&, const QString&) override {}
    void stop() override {}

    bool holds(const QString& method) const {
        return std::any_of(replies.cbegin(), replies.cend(),
                           [&method](const auto& reply) { return reply.first == method; });
    }
    std::optional<Callback> take(const QString& method) {
        for (qsizetype i = 0; i < replies.size(); ++i)
            if (replies.at(i).first == method)
                return replies.takeAt(i).second;
        return std::nullopt;
    }
    void answerAll(const QString& error) {
        compat::Runtime runtime;
        runtime.provider = name_;
        runtime.status = compat::SupportStatus::Unknown;
        for (const auto& callback : std::exchange(runtimes, {}))
            callback(runtime);
        for (const auto& reply : std::exchange(replies, {}))
            reply.second({{"thread", QJsonObject{{"id", "late-thread"}}},
                          {"turn", QJsonObject{{"id", "late-turn"}}}},
                         error);
    }

    QList<QPair<QString, Callback>> replies;
    int startsGivenUp = 0;
    QList<std::function<void(const compat::Runtime&)>> runtimes;

  private:
    QString name_;
};

// Owns the host's memory, so that a reply which still reaches a destroyed host reads garbage and
// crashes on every run, not only when the allocator happens to have reused the block.
class PoisonedHost final {
  public:
    PoisonedHost(LocalJournal* journal, CodexAdapter* codex)
        : storage_(::operator new(sizeof(SessionHost))),
          host_(new (storage_) SessionHost(journal, codex, QList<ProviderAdapter*>{})) {}
    ~PoisonedHost() {
        destroy();
        ::operator delete(storage_);
    }
    Q_DISABLE_COPY_MOVE(PoisonedHost)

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

// The Codex call, after the thread exists, whose answer the destroyed host no longer waits for.
enum class Pending { threadResume, turnStart, compaction, interrupt };

} // namespace

class SessionHostReplyLifetimeTest final : public QObject {
    Q_OBJECT

  private slots:
    // The crash of planningHandoverRecoversOnTheBoundBranch: thread/start is answered after the
    // host that asked is gone.
    void codexSetupAnswersAfterTheHostIsGone() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QString id = fixture.start("codex", "hold");
        QVERIFY(!id.isEmpty());
        QCOMPARE(fixture.journal->sessions().size(), 1);
        fixture.host.reset();

        // The adapter still launches the provider, sends the setup and takes its answer.
        QTRY_VERIFY_WITH_TIMEOUT(agent_test::logText(fixture.codexLog).contains("setup:"), waitMs);
        bool settled = false;
        fixture.codex->call("model/list", {},
                            [&settled](const QJsonObject&, const QString&) { settled = true; });
        QTRY_VERIFY_WITH_TIMEOUT(settled, waitMs);

        // A reply that reached the dead host would have gone on to start the turn.
        QVERIFY(!agent_test::logText(fixture.codexLog).contains("turn-start:"));
        QVERIFY(fixture.journal->sessions().constFirst().threadId.isEmpty());
    }

    void codexReplyAfterTheHostIsGone_data() {
        QTest::addColumn<Pending>("pending");
        QTest::newRow("thread/resume") << Pending::threadResume;
        QTest::newRow("turn/start") << Pending::turnStart;
        QTest::newRow("thread/compact/start") << Pending::compaction;
        QTest::newRow("turn/interrupt") << Pending::interrupt;
    }

    void codexReplyAfterTheHostIsGone() {
        QFETCH(Pending, pending);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString codexPath = directory.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(codexPath, directory.filePath("codex.log")));
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        CodexAdapter codex(codexPath);
        PoisonedHost host(&journal, &codex);

        QString id;
        const auto send = [&](const QString& type, const QJsonObject& payload) {
            const QJsonObject answer = host->handleCommand(
                agent_test::request(type, payload, id, id.isEmpty() ? -1 : 1), "desktop-test");
            if (id.isEmpty())
                id = answer.value("session_id").toString();
            return answer.value("ok").toBool();
        };
        const auto start = [&](const QString& prompt, const QJsonObject& options = {}) {
            return send(
                "session.start_turn",
                {{"worktree_path", directory.path()}, {"prompt", prompt}, {"options", options}});
        };
        const auto state = [&journal] {
            const auto sessions = journal.sessions();
            return sessions.size() == 1 ? sessions.first().state : QString{};
        };
        // Each row ends right after its call, without running the event loop again, so the
        // answer is still to come. A finished first turn leaves the thread attached, which
        // makes the next call leave at once.
        if (pending == Pending::interrupt) {
            QVERIFY(start("hang"));
            QTRY_COMPARE_WITH_TIMEOUT(state(), QStringLiteral("running"), waitMs);
            QVERIFY(send("session.interrupt", {}));
        } else {
            QVERIFY(start("hello"));
            QTRY_COMPARE_WITH_TIMEOUT(state(), QStringLiteral("ready"), waitMs);
            QTRY_VERIFY_WITH_TIMEOUT(codex.isIdle(), waitMs);
            if (pending == Pending::compaction)
                QVERIFY(send("session.compact", {}));
            else if (pending == Pending::threadResume)
                // Another compaction window makes the host attach the thread again.
                QVERIFY(start("again", {{"compactWindow", 300000}}));
            else
                QVERIFY(start("again"));
        }
        // A row whose call already had its answer would pass without testing anything.
        QVERIFY(!codex.isIdle());

        host.destroy();
        const auto before = journal.eventsAfter(id, 1, 0);
        // Stopping the adapter answers every call it still holds with a failure.
        codex.stop();
        // The version probe a turn asked for answers first; wait for it too.
        bool probed = false;
        codex.runtimeStatus([&probed](const auto&) { probed = true; });
        QTRY_VERIFY_WITH_TIMEOUT(probed, waitMs);
        QCOMPARE(journal.eventsAfter(id, 1, 0), before);
    }

    void adapterRepliesAfterTheHostIsGone_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<QString>("error");
        for (const char* provider : {"claude", "cursor", "copilot", "antigravity"}) {
            QTest::addRow("%s-accepted", provider) << provider << QString();
            QTest::addRow("%s-refused", provider) << provider << QStringLiteral("late failure");
        }
    }

    // The turn itself, its Stop and the runtime notice, on every adapter reached through call().
    void adapterRepliesAfterTheHostIsGone() {
        QFETCH(QString, provider);
        QFETCH(QString, error);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        QVERIFY(journal.isOpen());
        CodexAdapter codex(directory.filePath("absent-codex"));
        HeldAdapter held(provider);
        auto host = std::make_unique<SessionHost>(&journal, &codex, QList<ProviderAdapter*>{&held});

        const auto send = [&host](const QString& type, const QJsonObject& payload,
                                  const QString& session, const qint64 generation) {
            return host->handleCommand(agent_test::request(type, payload, session, generation),
                                       "desktop-test");
        };
        const QJsonObject started = send(
            "session.start_turn",
            {{"worktree_path", directory.path()},
             {"prompt", "hold"},
             {"options", QJsonObject{{"provider", provider}, {"permission", "workspace-write"}}}},
            {}, -1);
        QVERIFY2(started.value("ok").toBool(), qPrintable(agent_test::text(started)));
        const QString id = started.value("session_id").toString();
        QTRY_VERIFY_WITH_TIMEOUT(held.holds("turn/start"), waitMs);

        // The turn runs, so Stop reaches the provider and its answer is held as well.
        const auto accept = held.take("turn/start");
        QVERIFY(accept);
        (*accept)(
            {{"thread", QJsonObject{{"id", "thread"}}}, {"turn", QJsonObject{{"id", "turn"}}}}, {});
        const QJsonObject stopped = send("session.interrupt", {}, id, 1);
        QVERIFY2(stopped.value("ok").toBool(), qPrintable(agent_test::text(stopped)));
        QVERIFY(held.holds("turn/interrupt"));

        // A second conversation's turn is still waiting for its answer.
        const QJsonObject second = send(
            "session.start_turn",
            {{"worktree_path", directory.path()},
             {"prompt", "hold"},
             {"options", QJsonObject{{"provider", provider}, {"permission", "workspace-write"}}}},
            {}, -1);
        QVERIFY2(second.value("ok").toBool(), qPrintable(agent_test::text(second)));
        const QString waiting = second.value("session_id").toString();
        QTRY_VERIFY_WITH_TIMEOUT(held.holds("turn/start"), waitMs);

        host.reset();
        const auto before = journal.eventsAfter(waiting, 1, 0).size();
        const auto stoppedBefore = journal.eventsAfter(id, 1, 0).size();
        held.answerAll(error);
        QCOMPARE(journal.eventsAfter(waiting, 1, 0).size(), before);
        QCOMPARE(journal.eventsAfter(id, 1, 0).size(), stoppedBefore);
        for (const StoredSession& session : journal.sessions())
            QVERIFY(session.threadId != QStringLiteral("late-thread"));
    }

    void onlyTheRefusalOfEveryInterruptEndsAStop_data() {
        QTest::addColumn<QStringList>("answers");
        QTest::addColumn<bool>("stopped");
        QTest::newRow("open") << QStringList{"open"} << true;
        QTest::newRow("taken") << QStringList{"taken"} << true;
        QTest::newRow("refused") << QStringList{"refused"} << false;
        QTest::newRow("refused, open") << QStringList{"refused", "open"} << true;
        QTest::newRow("refused, taken") << QStringList{"refused", "taken"} << true;
        QTest::newRow("taken, refused") << QStringList{"taken", "refused"} << true;
        QTest::newRow("refused, refused") << QStringList{"refused", "refused"} << false;
        QTest::newRow("answered after its turn") << QStringList{"late", "open"} << true;
    }

    // Stop pressed once per answer. A turn whose Stop stands says at its end that the user
    // stopped it; one whose every interrupt was refused ran on, so its end does not.
    void onlyTheRefusalOfEveryInterruptEndsAStop() {
        QFETCH(QStringList, answers);
        QFETCH(bool, stopped);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        QVERIFY(journal.isOpen());
        CodexAdapter codex(directory.filePath("absent-codex"));
        HeldAdapter held("claude");
        SessionHost host(&journal, &codex, QList<ProviderAdapter*>{&held});

        QString id;
        int turns = 0;
        const auto send = [&](const QString& type, const QJsonObject& payload) {
            const QJsonObject answer = host.handleCommand(
                agent_test::request(type, payload, id, id.isEmpty() ? -1 : 1), "desktop-test");
            if (id.isEmpty())
                id = answer.value("session_id").toString();
            return answer.value("ok").toBool();
        };
        const auto runTurn = [&] {
            const QJsonObject options{{"provider", "claude"}, {"permission", "workspace-write"}};
            if (!send("session.start_turn", {{"worktree_path", directory.path()},
                                             {"prompt", "hold"},
                                             {"options", options}}) ||
                !QTest::qWaitFor([&] { return held.holds("turn/start"); }, waitMs))
                return false;
            const QString turn = QStringLiteral("turn-%1").arg(++turns);
            (*held.take("turn/start"))(
                {{"thread", QJsonObject{{"id", "thread"}}}, {"turn", QJsonObject{{"id", turn}}}},
                {});
            return true;
        };
        const auto stop = [&]() -> std::optional<ProviderAdapter::Callback> {
            if (!send("session.interrupt", {}))
                return std::nullopt;
            return held.take("turn/interrupt");
        };
        const auto end = [&] {
            emit held.canonicalEvent(id, "turn.completed", {{"status", "interrupted"}});
            QJsonObject last;
            for (const QJsonValue& event : journal.eventsAfter(id, 1, 0))
                if (event.toObject().value("event_type").toString() == "turn.completed")
                    last = event.toObject().value("payload").toObject();
            return last;
        };

        QVERIFY(runTurn());
        QList<ProviderAdapter::Callback> callbacks;
        for (const QString& answer : std::as_const(answers)) {
            const auto callback = stop();
            QVERIFY(callback);
            callbacks.append(*callback);
            if (answer == "late") {
                QCOMPARE(end().value("reason").toString(), QStringLiteral("user"));
                QVERIFY(runTurn());
            }
        }
        for (qsizetype i = 0; i < answers.size(); ++i)
            if (answers.at(i) != "open")
                callbacks.at(i)({}, answers.at(i) == "taken" ? QString() : answers.at(i));
        const QJsonObject ended = end();
        QCOMPARE(ended.value("status").toString(), QStringLiteral("interrupted"));
        QCOMPARE(ended.value("reason").toString(), stopped ? QStringLiteral("user") : QString());
    }

    // The Stop kept for turn.started is sent from the event loop. A turn that ends before that
    // takes the Stop with it, so the next turn is neither stopped nor held as stopping.
    void aKeptStopEndsWithItsTurn() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        QVERIFY(journal.isOpen());
        CodexAdapter codex(directory.filePath("absent-codex"));
        HeldAdapter held("claude");
        SessionHost host(&journal, &codex, QList<ProviderAdapter*>{&held});
        QString id;
        const auto send = [&](const QString& type, const QJsonObject& payload) {
            const QJsonObject answer = host.handleCommand(
                agent_test::request(type, payload, id, id.isEmpty() ? -1 : 1), "desktop-test");
            if (id.isEmpty())
                id = answer.value("session_id").toString();
            return answer.value("ok").toBool();
        };
        const QJsonObject turn{
            {"worktree_path", directory.path()},
            {"prompt", "hold"},
            {"options", QJsonObject{{"provider", "claude"}, {"permission", "workspace-write"}}}};
        const auto accept = [&](const QString& turnId) {
            (*held.take("turn/start"))(
                {{"thread", QJsonObject{{"id", "thread"}}}, {"turn", QJsonObject{{"id", turnId}}}},
                {});
            emit held.canonicalEvent(id, "turn.started", {{"turn_id", turnId}});
        };
        const auto end = [&](const QString& turnId) {
            emit held.canonicalEvent(id, "turn.completed",
                                     {{"turn_id", turnId}, {"status", "interrupted"}});
            QJsonObject last;
            for (const QJsonValue& event : journal.eventsAfter(id, 1, 0))
                if (event.toObject().value("event_type").toString() == "turn.completed")
                    last = event.toObject().value("payload").toObject();
            return last.value("reason").toString();
        };

        QVERIFY(send("session.start_turn", turn));
        QTRY_VERIFY_WITH_TIMEOUT(held.holds("turn/start"), waitMs);
        QVERIFY(send("session.interrupt", {}));
        QVERIFY(!held.holds("turn/interrupt"));
        QCOMPARE(held.startsGivenUp, 1);
        accept("turn-1");
        QCOMPARE(end("turn-1"), QStringLiteral("user"));

        QVERIFY(send("session.start_turn", turn));
        QTRY_VERIFY_WITH_TIMEOUT(held.holds("turn/start"), waitMs);
        accept("turn-2");
        QTest::qWait(50);
        QVERIFY(!held.holds("turn/interrupt"));
        QCOMPARE(end("turn-2"), QString());
    }

    // provider.models asks Codex, then the other providers the host knows.
    void modelListAnswersAfterTheHostIsGone() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        int answers = 0;
        fixture.host->handleProviderQuery(
            agent_test::request("provider.models"),
            [&answers](const QJsonObject&, const QString&) { ++answers; });
        fixture.host.reset();
        bool settled = false;
        fixture.codex->call("account/read", {},
                            [&settled](const QJsonObject&, const QString&) { settled = true; });
        QTRY_VERIFY_WITH_TIMEOUT(settled, waitMs);
        QCOMPARE(answers, 0);
    }

    void modelListStopsBetweenProvidersOnceTheHostIsGone_data() {
        QTest::addColumn<bool>("nextProviderGone");
        QTest::newRow("next-provider-alive") << false;
        QTest::newRow("next-provider-gone") << true;
    }

    // Codex has answered and Claude is asked when the host goes: Claude's late answer must not
    // go on to the provider after it, which may be destroyed as well.
    void modelListStopsBetweenProvidersOnceTheHostIsGone() {
        QFETCH(bool, nextProviderGone);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        CodexAdapter codex(directory.filePath("absent-codex"));
        HeldAdapter claude("claude");
        auto cursor = std::make_unique<HeldAdapter>("cursor");
        auto host = std::make_unique<SessionHost>(&journal, &codex,
                                                  QList<ProviderAdapter*>{&claude, cursor.get()});
        int answers = 0;
        host->handleProviderQuery(agent_test::request("provider.models"),
                                  [&answers](const QJsonObject&, const QString&) { ++answers; });
        QTRY_VERIFY_WITH_TIMEOUT(claude.holds("model/list"), waitMs);
        QVERIFY(!cursor->holds("model/list"));

        host.reset();
        if (nextProviderGone)
            cursor.reset();
        (*claude.take("model/list"))({{"data", QJsonArray{QJsonObject{{"id", "late"}}}}}, {});
        QVERIFY(!cursor || !cursor->holds("model/list"));
        QCOMPARE(answers, 0);
    }

    // The same chain with its host alive still reaches every provider, in order.
    void modelListAsksEveryProviderInTurn() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        CodexAdapter codex(directory.filePath("absent-codex"));
        HeldAdapter claude("claude");
        HeldAdapter cursor("cursor");
        SessionHost host(&journal, &codex, QList<ProviderAdapter*>{&claude, &cursor});
        QJsonObject answer;
        host.handleProviderQuery(
            agent_test::request("provider.models"),
            [&answer](const QJsonObject& result, const QString&) { answer = result; });
        for (HeldAdapter* const provider : {&claude, &cursor}) {
            QTRY_VERIFY_WITH_TIMEOUT(provider->holds("model/list"), waitMs);
            (*provider->take("model/list"))(
                {{"data", QJsonArray{QJsonObject{{"id", provider->name()}}}}}, {});
        }
        QCOMPARE(answer.value("data").toArray(),
                 (QJsonArray{QJsonObject{{"id", "claude"}}, QJsonObject{{"id", "cursor"}}}));
    }

    void steerAnswersAfterTheHostIsGone() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        CodexAdapter codex(directory.filePath("absent-codex"));
        HeldAdapter held("claude");
        auto host = std::make_unique<SessionHost>(&journal, &codex, QList<ProviderAdapter*>{&held});
        const QJsonObject started = host->handleCommand(
            agent_test::request("session.start_turn",
                                {{"worktree_path", directory.path()},
                                 {"prompt", "hold"},
                                 {"options", QJsonObject{{"provider", "claude"},
                                                         {"permission", "workspace-write"}}}}),
            "desktop-test");
        const QString id = started.value("session_id").toString();
        QTRY_VERIFY_WITH_TIMEOUT(held.holds("turn/start"), waitMs);
        (*held.take("turn/start"))(
            {{"thread", QJsonObject{{"id", "thread"}}}, {"turn", QJsonObject{{"id", "turn"}}}}, {});
        emit held.canonicalEvent(id, "turn.started", {{"turn_id", "turn"}});

        int answers = 0;
        QJsonObject answer;
        host->handleCommandDeferred(
            agent_test::request("session.steer", {{"prompt", "more"}}, id, 1), "desktop-test",
            [&](const QJsonObject& result) {
                ++answers;
                answer = result;
            });
        QVERIFY2(held.holds("turn/steer"), qPrintable(agent_test::text(answer)));
        host.reset();
        const auto before = journal.eventsAfter(id, 1, 0).size();
        held.answerAll({});
        QCOMPARE(answers, 0);
        QCOMPARE(journal.eventsAfter(id, 1, 0).size(), before);
    }
};

QTEST_GUILESS_MAIN(SessionHostReplyLifetimeTest)
#include "SessionHostReplyLifetimeTest.moc"
