#include "providers/AntigravityAdapter.h"
#include "FakeAntigravity.h"
#include "providers/AntigravityCatalog.h"
#include "runtime/ProviderErrorCode.h"

#include <QDir>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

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
        QCOMPARE(launches.first().value("argv").toArray(), QJsonArray({"acp"}));
        const auto configs = requests(log, "session/set_config_option");
        QCOMPARE(configs.size(), 1);
        QCOMPARE(configs.first().value("configId").toString(), "thought_level");
        QCOMPARE(configs.first().value("value").toString(), "xhigh");
        const auto modes = requests(log, "session/set_mode");
        QCOMPARE(modes.size(), 1);
        QCOMPARE(modes.first().value("modeId").toString(), "auto");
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
