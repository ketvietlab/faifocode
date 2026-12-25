#include "providers/AntigravityAdapter.h"
#include "FakeAntigravity.h"
#include "agents/ReviewerPolicy.h"
#include "providers/AntigravityCatalog.h"
#include "runtime/ProviderErrorCode.h"

#include <QDateTime>
#include <QDir>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>

using namespace faifocode::daemon;
namespace {
QJsonObject params(const QString& permission = QStringLiteral("workspace-write")) {
    return {{"sessionId", "test-session"},
            {"cwd", QDir::tempPath()},
            {"prompt", "run"},
            {"permission", permission}};
}
QList<QJsonObject> logEntries(const QString& path) {
    QFile file(path);
    QList<QJsonObject> entries;
    if (!file.open(QIODevice::ReadOnly))
        return entries;
    for (const auto& line : file.readAll().split('\n')) {
        const auto entry = QJsonDocument::fromJson(line);
        if (entry.isObject())
            entries.append(entry.object());
    }
    return entries;
}
QList<QJsonObject> requests(const QString& log, const QString& method) {
    QList<QJsonObject> found;
    for (const auto& entry : logEntries(log))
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
compat::Runtime runtimeOf(AntigravityAdapter& adapter) {
    compat::Runtime answer;
    bool settled = false;
    adapter.runtimeStatus([&](const compat::Runtime& runtime) {
        answer = runtime;
        settled = true;
    });
    if (!QTest::qWaitFor([&] { return settled; }, 10000))
        qWarning("runtimeStatus did not settle");
    return answer;
}
// The CLI's own updater replaced it on disk. The probe notices a changed file; on Windows the
// fixture's executable is a launcher that stays the same, so its time is moved too.
bool replaceCli(const QString& path, const QString& log, const QString& version) {
    if (!writeFakeAntigravity(path, log, QStringLiteral("version:") + version))
        return false;
    QFile executable(path);
    return executable.open(QIODevice::ReadWrite) &&
           executable.setFileTime(QDateTime::currentDateTimeUtc().addSecs(60),
                                  QFileDevice::FileModificationTime);
}
int acpLaunches(const QString& log) {
    const auto entries = logEntries(log);
    return int(std::count_if(entries.cbegin(), entries.cend(), [](const QJsonObject& entry) {
        return entry.value("argv").toArray() == QJsonArray({"acp"});
    }));
}
bool completed(const QSignalSpy& events) {
    for (const auto& event : events)
        if (event[1].toString() == "turn.completed")
            return true;
    return false;
}
QString runFailing(const QString& mode) {
    QTemporaryDir dir;
    const QString path = dir.filePath(fixtureName("agy"));
    if (!writeFakeAntigravity(path, dir.filePath("log"), mode))
        return QStringLiteral("fixture not written");
    AntigravityAdapter adapter(path);
    QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
    QString failure;
    bool settled = false;
    adapter.call("turn/start", params(), [&](const QJsonObject&, const QString& error) {
        failure = error;
        settled = true;
    });
    if (!QTest::qWaitFor([&] { return settled; }, 10000))
        return QStringLiteral("turn did not settle");
    if (failure.isEmpty() && !QTest::qWaitFor([&] { return completed(events); }, 10000))
        return QStringLiteral("turn did not complete");
    return failure + errors(events);
}
} // namespace

class AntigravityAdapterTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
#ifdef Q_OS_WIN
        QSKIP("POSIX executable fixtures");
#endif
    }

    void groupsEffortVariantsIntoOneModel() {
        const auto models =
            antigravity_catalog::parseModelList("Fetching available models...\n"
                                                "gemini-test-high\tGemini Test (High)\n"
                                                "gemini-test-xhigh\tGemini Test (XHigh)\n"
                                                "gemini-test-low\tGemini Test (Low)\n"
                                                "bad id;rm\tIgnored\n");
        QCOMPARE(models.size(), 1);
        const auto model = models.first().toObject();
        QCOMPARE(model.value("id").toString(), "gemini-test");
        QCOMPARE(model.value("label").toString(), "Gemini Test");
        QCOMPARE(model.value("provider").toString(), "antigravity");
        QCOMPARE(model.value("default_effort").toString(), "high");
        QStringList efforts;
        for (const auto& effort : model.value("efforts").toArray())
            efforts.append(effort.toObject().value("id").toString());
        QCOMPARE(efforts, QStringList({"low", "high", "xhigh"}));
        QVERIFY(model.value("isDefault").toBool());
        QStringList permissions;
        for (const auto& permission : model.value("permissions").toArray())
            permissions.append(permission.toObject().value("id").toString());
        // Antigravity's plan mode still edits, so there is no read-only profile.
        QCOMPARE(permissions, QStringList({"workspace-write", "danger-full-access"}));
        QVERIFY(antigravity_catalog::parseModelList("Not signed in\n").isEmpty());
    }

    void selectsOnlyWhatTheSessionOffers() {
        const QJsonObject session{
            {"configOptions",
             QJsonArray{QJsonObject{{"id", "model"},
                                    {"currentValue", "gemini-test"},
                                    {"options", QJsonArray{QJsonObject{{"value", "gemini-test"}}}}},
                        QJsonObject{{"id", "thought_level"},
                                    {"currentValue", "high"},
                                    {"options", QJsonArray{QJsonObject{{"value", "low"}},
                                                           QJsonObject{{"value", "high"}}}}}}}};
        auto chosen = antigravity_catalog::selection("gemini-test", "low", session);
        QVERIFY(chosen.error.isEmpty());
        QCOMPARE(chosen.options.size(), 1);
        QCOMPARE(chosen.options.first(), qMakePair(QString("thought_level"), QString("low")));
        // A variant id carries its effort; the current values need no call.
        chosen = antigravity_catalog::selection("gemini-test-high", {}, session);
        QVERIFY(chosen.error.isEmpty());
        QVERIFY(chosen.options.isEmpty());
        QVERIFY(antigravity_catalog::selection("default", "low", session).options.isEmpty());
        QVERIFY(!antigravity_catalog::selection("other-model", {}, session).error.isEmpty());
        QCOMPARE(antigravity_catalog::permissionMode("workspace-write"), "default");
        QCOMPARE(antigravity_catalog::permissionMode("danger-full-access"), "auto");
    }

    void runsATurnWithTheChosenModelAndMode() {
        QTemporaryDir dir;
        const QString path = dir.filePath(fixtureName("agy")), log = dir.filePath("log");
        QVERIFY(writeFakeAntigravity(path, log));
        AntigravityAdapter adapter(path);
        QCOMPARE(adapter.name(), "antigravity");
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        auto input = params("danger-full-access");
        input.insert("model", "gemini-test");
        input.insert("effort", "xhigh");
        QString failure;
        adapter.call("turn/start", input,
                     [&](const QJsonObject&, const QString& error) { failure = error; });
        QTRY_VERIFY(completed(events));
        QVERIFY2(failure.isEmpty(), qPrintable(failure));
        QString text;
        for (const auto& event : events)
            if (event[1].toString() == "item.completed")
                text += event[2].toJsonObject()["item"].toObject()["text"].toString();
        QVERIFY2(text.contains("hello world"), qPrintable(text));
        const auto launches = logEntries(log);
        QVERIFY(!launches.isEmpty());
        for (const auto& entry : launches)
            if (entry.contains("argv"))
                QCOMPARE(entry.value("auto_update_off").toString(), QStringLiteral("true"));
        QVERIFY(std::any_of(launches.cbegin(), launches.cend(), [](const QJsonObject& launch) {
            return launch.value("argv").toArray() == QJsonArray({"acp"});
        }));
        const auto configs = requests(log, "session/set_config_option");
        QCOMPARE(configs.size(), 1);
        QCOMPARE(configs.first().value("configId").toString(), "thought_level");
        QCOMPARE(configs.first().value("value").toString(), "xhigh");
        const auto modes = requests(log, "session/set_mode");
        QCOMPARE(modes.size(), 1);
        QCOMPARE(modes.first().value("modeId").toString(), "auto");
    }

    // `agy usage --json` (no quota) gives each model group a 5-hour and a weekly limit; a turn
    // reports them to its session as the other providers report theirs.
    void reportsTheAccountsLimitsAroundATurn() {
        QTemporaryDir dir;
        const QString path = dir.filePath(fixtureName("agy")), log = dir.filePath("log");
        QVERIFY(writeFakeAntigravity(path, log));
        AntigravityAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        adapter.call("turn/start", params(), [](const QJsonObject&, const QString&) {});
        QTRY_VERIFY(completed(events));
        QJsonArray limits;
        QTRY_VERIFY(std::any_of(events.cbegin(), events.cend(), [&](const QList<QVariant>& event) {
            if (event[1].toString() != "usage.limits" ||
                event[0].toString() != params().value("sessionId").toString())
                return false;
            limits = event[2].toJsonObject().value("limits").toArray();
            return true;
        }));
        QCOMPARE(limits.size(), 4);
        const QJsonObject session = limits.at(0).toObject();
        QCOMPARE(session.value("id").toString(), "gemini-5h");
        QCOMPARE(session.value("label").toString(), "Session · 5 hours · Gemini");
        QCOMPARE(session.value("usedPercent").toDouble(), 60.0);
        QCOMPARE(session.value("resetsAt").toInteger(),
                 QDateTime::fromString("2099-01-01T05:00:00Z", Qt::ISODate).toSecsSinceEpoch());
        QCOMPARE(limits.at(1).toObject().value("label").toString(), "Weekly · Gemini");
        QCOMPARE(limits.at(1).toObject().value("usedPercent").toDouble(), 25.0);
        QCOMPARE(limits.at(2).toObject().value("label").toString(),
                 "Session · 5 hours · Claude and GPT");
        QCOMPARE(limits.at(3).toObject().value("resetsAt").toInteger(), 0);
        // One read serves the turn's start and its end.
        int reads = 0;
        for (const QJsonObject& entry : logEntries(log))
            reads += entry.value("argv").toArray() == QJsonArray({"usage", "--json"});
        QCOMPARE(reads, 1);
    }

    void aFailedUsageReadReportsNothing() {
        QVERIFY(antigravity_catalog::usageLimits("not json").isEmpty());
        QVERIFY(antigravity_catalog::usageLimits(R"({"command":{"data":{"groups":[{"name":"G",
            "buckets":[{"id":"bad id!","window":"5h","remaining_fraction":0.5},
                       {"id":"ok","window":"5h","remaining_fraction":"half"}]}]}}})")
                    .isEmpty());
        QTemporaryDir dir;
        const QString path = dir.filePath(fixtureName("agy")), log = dir.filePath("log");
        QVERIFY(writeFakeAntigravity(path, log, "usage-fails"));
        AntigravityAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        adapter.call("turn/start", params(), [](const QJsonObject&, const QString&) {});
        QTRY_VERIFY(completed(events));
        const auto usageReads = [&] {
            const QList<QJsonObject> entries = logEntries(log);
            return std::count_if(entries.cbegin(), entries.cend(), [](const QJsonObject& entry) {
                return entry.value("argv").toArray() == QJsonArray({"usage", "--json"});
            });
        };
        QTRY_VERIFY(usageReads() >= 1);
        QTest::qWait(200);
        for (const auto& event : events)
            QVERIFY(event[1].toString() != "usage.limits");
    }

    void refusesAModelTheAccountDoesNotOffer() {
        QTemporaryDir dir;
        const QString path = dir.filePath(fixtureName("agy")), log = dir.filePath("log");
        QVERIFY(writeFakeAntigravity(path, log));
        AntigravityAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        auto input = params();
        input.insert("model", "gemini-other");
        QString failure;
        bool settled = false;
        adapter.call("turn/start", input, [&](const QJsonObject&, const QString& error) {
            failure = error;
            settled = true;
        });
        QTRY_VERIFY(settled);
        if (failure.isEmpty())
            QTRY_VERIFY(completed(events));
        const QString explanation = failure + errors(events);
        QVERIFY2(explanation.contains("does not offer the model gemini-other"),
                 qPrintable(explanation));
        QVERIFY(requests(log, "session/prompt").isEmpty());
    }

    void listsModelsFromTheCli() {
        QTemporaryDir dir;
        const QString path = dir.filePath(fixtureName("agy")), log = dir.filePath("log");
        QVERIFY(writeFakeAntigravity(path, log));
        AntigravityAdapter adapter(path);
        QJsonArray models;
        adapter.call("model/list", {}, [&](const QJsonObject& result, const QString&) {
            models = result.value("data").toArray();
        });
        QTRY_VERIFY(!models.isEmpty());
        QCOMPARE(models.first().toObject().value("id").toString(), "gemini-test");
        QCOMPARE(logEntries(log).first().value("argv").toArray(), QJsonArray({"models"}));
    }

    void signInStaysWithTheCli_data() {
        QTest::addColumn<QString>("mode");
        QTest::newRow("initialize") << "init-auth";
        QTest::newRow("prompt") << "prompt-auth";
    }
    void signInStaysWithTheCli() {
        QFETCH(QString, mode);
        const QString explanation = runFailing(mode);
        QVERIFY2(explanation.contains("agy login"), qPrintable(explanation));
        QCOMPARE(providerErrorCode("antigravity", {}, explanation), "auth_required");
    }

    void reportsQuotaAndHidesSecrets() {
        const QString quota = runFailing("quota");
        QVERIFY2(quota.contains("Google Antigravity usage limit reached"), qPrintable(quota));
        QCOMPARE(providerErrorCode("antigravity", {}, quota), "limit_reached");
        const QString secret = runFailing("secret");
        QVERIFY2(secret.contains("Network failed"), qPrintable(secret));
        QVERIFY(!secret.contains("AIzaSyFixtureSecretValue"));
        QVERIFY(!secret.contains("ya29.fixture-token"));
    }

    // It has no read-only mode, so it reviews as Cursor does: with Full access, and the daemon
    // checks the reviewed branch afterwards.
    void reviewsOnlyWithFullAccess() {
        namespace reviewer = faifocode::daemon::reviewer;
        QVERIFY(reviewer::checksBranch("antigravity"));
        QVERIFY(reviewer::supported("antigravity", "full"));
        QVERIFY(!reviewer::supported("antigravity", "ask"));
        QVERIFY(!reviewer::supported("antigravity", {}));
        QCOMPARE(reviewer::teamReviewerPolicy("antigravity", "full"), QStringLiteral("full"));
        QVERIFY(reviewer::teamReviewerPolicy("antigravity", "ask").isEmpty());
        QCOMPARE(reviewer::unsupportedMessage("antigravity"),
                 QStringLiteral("Antigravity can review only with Full access."));
        QVERIFY(!reviewer::supported("copilot", "full"));
    }

    void reportsWhereTheInstalledVersionStands_data() {
        QTest::addColumn<QString>("version");
        QTest::addColumn<QString>("status");
        QTest::addColumn<QString>("againstTested");
        QTest::addColumn<QString>("update");
        QTest::newRow("too old") << "1.5.29" << "outdated" << "older" << "agy update";
        QTest::newRow("older") << "1.5.30" << "supported" << "older" << "agy update";
        // `agy update` installs the latest release: from the tested one on, it is not offered.
        QTest::newRow("tested") << "1.6.4" << "supported" << "same" << "";
        QTest::newRow("newer") << "1.6.5" << "newer" << "newer" << "";
    }

    void reportsWhereTheInstalledVersionStands() {
        QFETCH(QString, version);
        QTemporaryDir dir;
        const QString path = dir.filePath(fixtureName("agy")), log = dir.filePath("log");
        QVERIFY(writeFakeAntigravity(path, log, "version:" + version));
        AntigravityAdapter adapter(path);
        const compat::Runtime runtime = runtimeOf(adapter);
        QCOMPARE(runtime.version, version);
        QTEST(compat::statusName(runtime.status), "status");
        QTEST(runtime.againstTested, "againstTested");
        QTEST(runtime.updateCommand, "update");
        QCOMPARE(runtime.newestTested, QStringLiteral("1.6.4"));
        QCOMPARE(runtime.message.isEmpty(), runtime.status == compat::SupportStatus::Supported);
        for (const auto& entry : logEntries(log))
            QCOMPARE(entry.value("auto_update_off").toString(), QStringLiteral("true"));
    }

    void reportsAMissingCli() {
        QTemporaryDir dir;
        AntigravityAdapter adapter(dir.filePath("not-installed"));
        const compat::Runtime runtime = runtimeOf(adapter);
        QCOMPARE(runtime.status, compat::SupportStatus::Missing);
        QCOMPARE(runtime.newestTested, QStringLiteral("1.6.4"));
        QVERIFY(runtime.message.contains("latest release"));
    }

    void followsAnUpgradeBehindItsBack() {
        QTemporaryDir dir;
        const QString path = dir.filePath(fixtureName("agy")), log = dir.filePath("log");
        QVERIFY(writeFakeAntigravity(path, log));
        AntigravityAdapter adapter(path);
        QCOMPARE(runtimeOf(adapter).status, compat::SupportStatus::Supported);
        QVERIFY(replaceCli(path, log, "1.7.0"));
        const compat::Runtime runtime = runtimeOf(adapter);
        QCOMPARE(runtime.status, compat::SupportStatus::Newer);
        QVERIFY2(runtime.message.contains("1.7.0") && runtime.message.contains("1.6.4"),
                 qPrintable(runtime.message));
    }

    void doesNotStartAReleaseBelowTheMinimum() {
        QTemporaryDir dir;
        const QString path = dir.filePath(fixtureName("agy")), log = dir.filePath("log");
        QVERIFY(writeFakeAntigravity(path, log, "version:1.5.29"));
        AntigravityAdapter adapter(path);
        QSignalSpy events(&adapter, &ProviderAdapter::canonicalEvent);
        QString failure;
        adapter.call("turn/start", params(),
                     [&](const QJsonObject&, const QString& error) { failure += error; });
        QTRY_VERIFY((failure + errors(events)).contains("oldest version FaifoCode supports"));
        QCOMPARE(acpLaunches(log), 0);
        // Time for a command started beside the refused turn to write its line.
        QTest::qWait(500);
        for (const auto& entry : logEntries(log))
            QVERIFY(entry.value("argv").toArray() != QJsonArray({"usage", "--json"}));
    }

    void startsAcpWithPlainOutputAndSelfUpdateOff() {
        QTemporaryDir dir;
        const QString path = dir.filePath(fixtureName("agy")), log = dir.filePath("log");
        QVERIFY(writeFakeAntigravity(path, log));
        AntigravityAdapter adapter(path);
        adapter.call("turn/start", params(), [](const QJsonObject&, const QString&) {});
        QTRY_COMPARE(acpLaunches(log), 1);
        for (const auto& entry : logEntries(log)) {
            if (entry.value("argv").toArray() != QJsonArray({"acp"}))
                continue;
            QCOMPARE(entry.value("no_color").toString(), QStringLiteral("1"));
            QCOMPARE(entry.value("term").toString(), QStringLiteral("dumb"));
            QCOMPARE(entry.value("auto_update_off").toString(), QStringLiteral("true"));
        }
    }

    void findsTheCliThroughTheEnvironment() {
        QTemporaryDir dir;
        const QString path = dir.filePath(fixtureName("agy"));
        QVERIFY(writeFakeAntigravity(path, dir.filePath("log")));
        const auto previous = qgetenv("FAIFOCODE_ANTIGRAVITY_CLI");
        const auto restore = qScopeGuard([&] {
            if (previous.isNull())
                qunsetenv("FAIFOCODE_ANTIGRAVITY_CLI");
            else
                qputenv("FAIFOCODE_ANTIGRAVITY_CLI", previous);
        });
        qputenv("FAIFOCODE_ANTIGRAVITY_CLI", path.toUtf8());
        QCOMPARE(AntigravityAdapter::findExecutable(), QFileInfo(path).absoluteFilePath());
        AntigravityAdapter missing(dir.filePath("not-installed"));
        QVERIFY(!missing.isAvailable());
        QVERIFY(missing.missingMessage().contains("Google Antigravity CLI was not found"));
    }
};
QTEST_GUILESS_MAIN(AntigravityAdapterTest)
#include "AntigravityAdapterTest.moc"
