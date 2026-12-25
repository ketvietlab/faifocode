#include "providers/GrokAdapter.h"
#include "FakeGrok.h"
#include "providers/GrokCli.h"
#include "providers/compat/ProviderCompatibility.h"
#include "runtime/ProviderErrorCode.h"

#include <QDir>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode::daemon;
namespace {
QJsonObject params(const QString& text = "run", const QString& permission = "workspace-write") {
    return {{"sessionId", "test-session"},
            {"cwd", QDir::tempPath()},
            {"prompt", text},
            {"permission", permission}};
}
QList<QJsonObject> logEntries(const QString& path) {
    QFile file(path);
    QList<QJsonObject> entries;
    if (!file.open(QIODevice::ReadOnly))
        return entries;
    for (const auto& line : file.readAll().split('\n'))
        if (const auto entry = QJsonDocument::fromJson(line); entry.isObject())
            entries.append(entry.object());
    return entries;
}
QList<QJsonObject> received(const QString& path, const QString& method) {
    QList<QJsonObject> found;
    for (const auto& entry : logEntries(path))
        if (entry.value("method") == method)
            found.append(entry.value("params").toObject());
    return found;
}
QString errors(const QSignalSpy& events) {
    QString text;
    for (const auto& event : events)
        if (event[1].toString() == "runtime.error")
            text += event[2].toJsonObject()["message"].toString();
    return text;
}
QString answer(const QSignalSpy& events) {
    QString text;
    for (const auto& event : events)
        if (event[1].toString() == "assistant.delta")
            text += event[2].toJsonObject()["delta"].toString();
    return text;
}
QString status(const QSignalSpy& events) {
    for (const auto& event : events)
        if (event[1].toString() == "turn.completed")
            return event[2].toJsonObject()["status"].toString();
    return {};
}
// A started turn: what the start call answered, empty when it was accepted.
struct Start {
    bool settled{false};
    QString error;
};
std::shared_ptr<Start> start(GrokAdapter& adapter, const QJsonObject& input) {
    auto result = std::make_shared<Start>();
    adapter.call("turn/start", input, [result](const QJsonObject&, const QString& error) {
        result->settled = true;
        result->error = error;
    });
    return result;
}
compat::Runtime runtimeOf(GrokAdapter& adapter) {
    std::optional<compat::Runtime> found;
    adapter.runtimeStatus([&](const compat::Runtime& runtime) { found = runtime; });
    if (!QTest::qWaitFor([&] { return found.has_value(); }, 20000))
        return {};
    return *found;
}
} // namespace

class GrokAdapterTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
#ifdef Q_OS_WIN
        QSKIP("POSIX executable fixtures");
#endif
    }
    void reportsVersionStates_data() {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("update");
        QTest::newRow("tested") << "" << "supported" << "@xai-official/grok@";
        QTest::newRow("unified") << "unified" << "supported" << "grok update";
        QTest::newRow("too old") << "old" << "outdated" << "@xai-official/grok@";
        QTest::newRow("another program") << "other-program" << "missing" << "@xai-official/grok@";
        QTest::newRow("refuses the flags") << "refuses-flags" << "missing" << "@xai-official/grok@";
        QTest::newRow("newer than tested") << "newer" << "newer" << "@xai-official/grok@";
    }
    void reportsVersionStates() {
        QFETCH(QString, mode);
        QFETCH(QString, state);
        QFETCH(QString, update);
        QTemporaryDir dir;
        const auto path = dir.filePath("grok"), log = dir.filePath("log");
        QVERIFY(writeFakeGrok(path, log, mode));
        GrokAdapter adapter(path);
        const auto runtime = runtimeOf(adapter);
        QCOMPARE(compat::statusName(runtime.status), state);
        QVERIFY2(runtime.updateCommand.contains(update), qPrintable(runtime.updateCommand));
        // A program that is not a usable Grok Build is never started as an agent.
        QCOMPARE(logEntries(log).isEmpty(), runtime.blocksLaunch());
        if (runtime.blocksLaunch()) {
            const auto turn = start(adapter, params());
            QTRY_VERIFY(turn->settled);
            QCOMPARE(turn->error, runtime.message);
            QVERIFY(logEntries(log).isEmpty());
        }
    }
    void reportsAProgramThatIsNotInstalled() {
        QTemporaryDir dir;
        GrokAdapter adapter(dir.filePath("grok"));
        const auto runtime = runtimeOf(adapter);
        QCOMPARE(compat::statusName(runtime.status), "missing");
        QVERIFY2(runtime.message.contains(grok_cli::installCommand()), qPrintable(runtime.message));
        QVERIFY2(runtime.message.contains("20 or newer"), qPrintable(runtime.message));
    }
    void noticesThatTheProgramUpdatedItself() {
        QTemporaryDir dir;
        const auto path = dir.filePath("grok"), log = dir.filePath("log");
        QVERIFY(writeFakeGrok(path, log));
        GrokAdapter adapter(path);
        QCOMPARE(compat::statusName(runtimeOf(adapter).status), "supported");
        QVERIFY(writeFakeGrok(path, log, "newer"));
        const auto runtime = runtimeOf(adapter);
        QCOMPARE(compat::statusName(runtime.status), "newer");
        QCOMPARE(runtime.version, "1.0.130");
        QVERIFY(!runtime.blocksLaunch());
        QVERIFY(grok_cli::agentArguments().contains("--no-auto-update"));
    }
    void reportsSignInStates_data() {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("account");
        QTest::newRow("signed in") << "" << "ready" << "";
        QTest::newRow("API key") << "api-key" << "ready" << "API key";
        QTest::newRow("signed out") << "signed-out" << "signed_out" << "";
    }
    void reportsSignInStates() {
        QFETCH(QString, mode);
        QFETCH(QString, state);
        QFETCH(QString, account);
        QTemporaryDir dir;
        const auto path = dir.filePath("grok");
        QVERIFY(writeFakeGrok(path, dir.filePath("log"), mode));
        GrokAdapter adapter(path);
        runtimeOf(adapter);
        QCOMPARE(adapter.signInState(), state);
        QCOMPARE(adapter.signInAccount(), account);
    }
    void listsTheAccountsModels() {
        QTemporaryDir dir;
        const auto path = dir.filePath("grok"), log = dir.filePath("log");
        QVERIFY(writeFakeGrok(path, log));
        GrokAdapter adapter(path);
        std::optional<QJsonArray> models;
        adapter.call("model/list", {}, [&](const QJsonObject& result, const QString&) {
            models = result.value("data").toArray();
        });
        QTRY_VERIFY_WITH_TIMEOUT(models.has_value(), 20000);
        QCOMPARE(models->size(), 2);
        const auto first = models->first().toObject();
        QCOMPARE(first.value("provider").toString(), "grok");
        QCOMPARE(first.value("model").toString(), "grok-4.6");
        QCOMPARE(first.value("efforts").toArray().first().toObject().value("id").toString(), "low");
        // The list comes from initialize alone: no session and no prompt.
        QVERIFY(received(log, "session/new").isEmpty());
    }
    void offersNoModelsWhenItCannotStart_data() {
        QTest::addColumn<QString>("mode");
        QTest::newRow("too old") << "old";
        QTest::newRow("another program") << "other-program";
        QTest::newRow("refuses the flags") << "refuses-flags";
    }
    void offersNoModelsWhenItCannotStart() {
        QFETCH(QString, mode);
        QTemporaryDir dir;
        const auto path = dir.filePath("grok");
        QVERIFY(writeFakeGrok(path, dir.filePath("log"), mode));
        GrokAdapter adapter(path);
        std::optional<QJsonArray> models;
        adapter.call("model/list", {}, [&](const QJsonObject& result, const QString&) {
            models = result.value("data").toArray();
        });
        QTRY_VERIFY_WITH_TIMEOUT(models.has_value(), 20000);
        QVERIFY(models->isEmpty());
    }
    void checkAgainSeesASignInMadeSince() {
        QTemporaryDir dir;
        const auto path = dir.filePath("grok"), log = dir.filePath("log");
        QVERIFY(writeFakeGrok(path, log, "signed-out"));
        GrokAdapter adapter(path);
        runtimeOf(adapter);
        QCOMPARE(adapter.signInState(), "signed_out");
        QVERIFY(writeFakeGrok(path, log));
        adapter.rediscoverExecutable();
        runtimeOf(adapter);
        QCOMPARE(adapter.signInState(), "ready");
    }
    // Real turns run on a session worker, and an expired token still names a sign-in method.
    void keepsARefusedSignInUntilATurnWorksOrCheckAgain_data() {
        QTest::addColumn<bool>("checkAgain");
        QTest::newRow("check again") << true;
        QTest::newRow("a turn works") << false;
    }
    void keepsARefusedSignInUntilATurnWorksOrCheckAgain() {
        QFETCH(bool, checkAgain);
        QTemporaryDir dir;
        const auto path = dir.filePath("grok"), log = dir.filePath("log");
        QVERIFY(writeFakeGrok(path, log, "unauthorized"));
        GrokAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        auto input = params();
        input.insert("managedTransportEpoch", "epoch-1");
        start(adapter, input);
        QTRY_COMPARE(status(events), "failed");
        runtimeOf(adapter);
        QCOMPARE(adapter.signInState(), "signed_out");
        QVERIFY(writeFakeGrok(path, log));
        if (checkAgain) {
            adapter.rediscoverExecutable();
        } else {
            events.clear();
            input.insert("managedTransportEpoch", "epoch-2");
            start(adapter, input);
            QTRY_COMPARE(status(events), "completed");
        }
        runtimeOf(adapter);
        QCOMPARE(adapter.signInState(), "ready");
    }
    void startsStreamsAndCancels() {
        QTemporaryDir dir;
        const auto path = dir.filePath("grok"), log = dir.filePath("log");
        QVERIFY(writeFakeGrok(path, log));
        GrokAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        const auto turn = start(adapter, params());
        QTRY_VERIFY(!status(events).isEmpty());
        QVERIFY2(turn->error.isEmpty(), qPrintable(turn->error));
        QCOMPARE(answer(events), "hello world");
        const auto launch = logEntries(log).first();
        QCOMPARE(launch.value("argv").toArray(),
                 QJsonArray::fromStringList(grok_cli::agentArguments()));
        QCOMPARE(launch.value("trust").toString(), "1");
        events.clear();
        const auto held = start(adapter, params("hold"));
        QTRY_COMPARE(answer(events), "waiting");
        adapter.call("turn/interrupt", {{"sessionId", "test-session"}},
                     [](const QJsonObject&, const QString&) {});
        QTRY_COMPARE(status(events), "interrupted");
    }
    void asksForPermissionUnlessFullAccess_data() {
        QTest::addColumn<QString>("permission");
        QTest::addColumn<bool>("asks");
        QTest::addColumn<bool>("allow");
        QTest::addColumn<QString>("outcome");
        QTest::newRow("allowed") << "workspace-write" << true << true << "ran";
        QTest::newRow("denied") << "workspace-write" << true << false << "refused";
        QTest::newRow("full access") << "danger-full-access" << false << false << "ran";
    }
    void asksForPermissionUnlessFullAccess() {
        QFETCH(QString, permission);
        QFETCH(bool, asks);
        QFETCH(bool, allow);
        QFETCH(QString, outcome);
        QTemporaryDir dir;
        const auto path = dir.filePath("grok");
        QVERIFY(writeFakeGrok(path, dir.filePath("log")));
        GrokAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        QSignalSpy requests(&adapter, &ProviderAdapter::requestReceived);
        start(adapter, params("tool", permission));
        if (asks) {
            QTRY_COMPARE(requests.size(), 1);
            QCOMPARE(requests[0][2].toJsonObject()["tool"].toString(), "Run tests");
            adapter.respond(requests[0][0].toJsonValue(), {{"allow", allow}});
        }
        QTRY_COMPARE(status(events), "completed");
        QCOMPARE(answer(events), outcome);
        QCOMPARE(requests.size(), asks ? 1 : 0);
    }
    void endsTheTurnWhenARequestIsRefused() {
        QTemporaryDir dir;
        const auto path = dir.filePath("grok");
        QVERIFY(writeFakeGrok(path, dir.filePath("log"), "reject-ends"));
        GrokAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        QSignalSpy requests(&adapter, &ProviderAdapter::requestReceived);
        start(adapter, params("tool"));
        QTRY_COMPARE(requests.size(), 1);
        adapter.respond(requests[0][0].toJsonValue(), {{"allow", false}});
        QTRY_COMPARE(status(events), "interrupted");
    }
    void keepsPartialOutputAndLoadsTheSessionAfterADeadProcess() {
        QTemporaryDir dir;
        const auto path = dir.filePath("grok"), log = dir.filePath("log");
        QVERIFY(writeFakeGrok(path, log));
        GrokAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        QSignalSpy stopped(&adapter, &ProviderAdapter::stopped);
        start(adapter, params("die"));
        QTRY_COMPARE(stopped.size(), 1);
        QCOMPARE(answer(events), "partial");
        events.clear();
        auto again = params();
        again.insert("resume", "grok-session");
        const auto turn = start(adapter, again);
        QTRY_COMPARE(status(events), "completed");
        QVERIFY2(turn->error.isEmpty(), qPrintable(turn->error));
        QCOMPARE(received(log, "session/load").size(), 1);
    }
    void saysWhenTheProgramDoesNotAnswer() {
        QTemporaryDir dir;
        const auto path = dir.filePath("grok");
        QVERIFY(writeFakeGrok(path, dir.filePath("log"), "hang"));
        GrokAdapter adapter(path);
        const auto turn = start(adapter, params());
        QTRY_VERIFY_WITH_TIMEOUT(turn->settled, 45000);
        QVERIFY2(turn->error.contains("Grok Build") && turn->error.contains("timed out"),
                 qPrintable(turn->error));
    }
    void resumesWithTheChosenModelAndEffort() {
        QTemporaryDir dir;
        const auto path = dir.filePath("grok"), log = dir.filePath("log");
        QVERIFY(writeFakeGrok(path, log));
        GrokAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        auto input = params();
        input.insert("resume", "grok-session");
        input.insert("model", "grok-4.5");
        input.insert("effort", "low");
        const auto turn = start(adapter, input);
        QTRY_COMPARE(status(events), "completed");
        QVERIFY2(turn->error.isEmpty(), qPrintable(turn->error));
        QVERIFY(received(log, "session/new").isEmpty());
        QCOMPARE(received(log, "session/load").size(), 1);
        const auto chosen = received(log, "session/set_config_option");
        QCOMPARE(chosen.size(), 2);
        QCOMPARE(chosen[0].value("value").toString(), "grok-4.5");
        QCOMPARE(chosen[1].value("configId").toString(), "reasoning_effort");
        QCOMPARE(chosen[1].value("value").toString(), "low");
    }
    void signsInWithTheCachedTokenOnce() {
        QTemporaryDir dir;
        const auto path = dir.filePath("grok"), log = dir.filePath("log");
        QVERIFY(writeFakeGrok(path, log, "cached-token"));
        GrokAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        const auto turn = start(adapter, params());
        QTRY_COMPARE(status(events), "completed");
        QVERIFY2(turn->error.isEmpty(), qPrintable(turn->error));
        QCOMPARE(received(log, "authenticate").size(), 1);
        QCOMPARE(received(log, "authenticate")[0].value("methodId").toString(), "cached_token");
        QCOMPARE(received(log, "session/new").size(), 2);
    }
    void signsInBeforeLoadingAPreviousSession_data() {
        QTest::addColumn<QString>("epoch");
        QTest::newRow("shared process") << "";
        QTest::newRow("session worker") << "epoch-1";
    }
    void signsInBeforeLoadingAPreviousSession() {
        QFETCH(QString, epoch);
        QTemporaryDir dir;
        const auto path = dir.filePath("grok"), log = dir.filePath("log");
        QVERIFY(writeFakeGrok(path, log, "cached-token"));
        GrokAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        auto input = params();
        input.insert("resume", "grok-session");
        if (!epoch.isEmpty())
            input.insert("managedTransportEpoch", epoch);
        const auto turn = start(adapter, input);
        QTRY_COMPARE(status(events), "completed");
        QVERIFY2(turn->error.isEmpty(), qPrintable(turn->error));
        QCOMPARE(received(log, "authenticate").size(), 1);
        QCOMPARE(received(log, "session/load").size(), 2);
        QVERIFY(received(log, "session/new").isEmpty());
    }
    void explainsFailures_data() {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<QString>("words");
        QTest::addColumn<QString>("code");
        QTest::newRow("signed out") << "signed-out" << "needs sign-in" << "auth_required";
        QTest::newRow("sign-in refused") << "auth-refused" << "needs sign-in" << "auth_required";
        QTest::newRow("token refused") << "unauthorized" << "needs sign-in" << "auth_required";
        QTest::newRow("limit") << "limit" << "usage limit reached" << "limit_reached";
        QTest::newRow("service error") << "failure" << "upstream broke" << "";
        QTest::newRow("process ended") << "exit" << "exited" << "";
        QTest::newRow("other ACP version") << "acp-2" << "does not speak" << "";
    }
    void explainsFailures() {
        QFETCH(QString, mode);
        QFETCH(QString, words);
        QFETCH(QString, code);
        QTemporaryDir dir;
        const auto path = dir.filePath("grok"), log = dir.filePath("log");
        QVERIFY(writeFakeGrok(path, log, mode));
        GrokAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        const auto turn = start(adapter, params());
        QTRY_VERIFY(turn->settled);
        if (turn->error.isEmpty())
            QTRY_VERIFY(!status(events).isEmpty());
        const auto explanation = turn->error + errors(events);
        QVERIFY2(explanation.contains(words), qPrintable(explanation));
        QVERIFY(!explanation.contains("xai-fixtureSecret123"));
        QCOMPARE(providerErrorCode("grok", {}, explanation), code);
        QVERIFY(received(log, "authenticate").size() <= 1);
    }
    void showsRetriesAndLetsStopEndThem() {
        QTemporaryDir dir;
        const auto path = dir.filePath("grok");
        QVERIFY(writeFakeGrok(path, dir.filePath("log"), "retry"));
        GrokAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        start(adapter, params());
        QTRY_VERIFY(errors(events).contains("attempt 2 of 25"));
        QVERIFY(status(events).isEmpty());
        adapter.call("turn/interrupt", {{"sessionId", "test-session"}},
                     [](const QJsonObject&, const QString&) {});
        QTRY_COMPARE(status(events), "interrupted");
    }
};

QTEST_GUILESS_MAIN(GrokAdapterTest)
#include "GrokAdapterTest.moc"
