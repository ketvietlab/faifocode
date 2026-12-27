#include "runtime/ProviderReadiness.h"
#include "protocol/DaemonProtocol.h"
#include "providers/AntigravityAdapter.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/CopilotAdapter.h"
#include "providers/CursorAdapter.h"
#include "providers/GrokAdapter.h"
#include "providers/GrokCli.h"
#include "runtime/ProviderErrorCode.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <optional>

using faifocode::daemon::ProviderReadiness;
namespace compat = faifocode::daemon::compat;

namespace {
compat::Runtime runtime(const QString& provider, compat::SupportStatus status,
                        const QString& message = {}) {
    compat::Runtime value;
    value.provider = provider;
    value.status = status;
    value.message = message;
    value.updateCommand = provider == QStringLiteral("claude")
                              ? QString()
                              : QStringLiteral("npm install -g @openai/codex@latest");
    return value;
}

QString state(const QJsonObject& readiness) {
    return readiness.value(QStringLiteral("state")).toString();
}

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
} // namespace

class ProviderReadinessTest final : public QObject {
    Q_OBJECT

  private slots:
    void versionCheckComesFirst() {
        ProviderReadiness readiness;
        const ProviderReadiness::Probe signedIn{QStringLiteral("ready"), {}};
        QCOMPARE(state(readiness.compose(runtime("cursor", compat::SupportStatus::Missing),
                                         signedIn, 100)),
                 QStringLiteral("missing"));
        // The Claude sidecar ships inside FaifoCode: when it is missing the install is damaged.
        const QJsonObject claude =
            readiness.compose(runtime("claude", compat::SupportStatus::Missing,
                                      QStringLiteral("Claude Agent SDK sidecar was not found.")),
                              {}, 100);
        QCOMPARE(state(claude), QStringLiteral("runtime_missing"));
        QCOMPARE(claude.value(QStringLiteral("message")).toString(),
                 QStringLiteral("Claude Agent SDK sidecar was not found."));
        const QJsonObject codex = readiness.compose(
            runtime("codex", compat::SupportStatus::Outdated, QStringLiteral("too old")), signedIn,
            100);
        QCOMPARE(state(codex), QStringLiteral("outdated"));
        QCOMPARE(codex.value(QStringLiteral("update_command")).toString(),
                 QStringLiteral("npm install -g @openai/codex@latest"));
#if defined(Q_OS_WIN)
        // PowerShell picks npm's `.ps1` for a bare name and refuses it by default.
        QCOMPARE(codex.value(QStringLiteral("login_command")).toString(),
                 QStringLiteral("codex.cmd login"));
        QCOMPARE(codex.value(QStringLiteral("install_command")).toString(),
                 QStringLiteral("npm.cmd install -g @openai/codex@0.180.0"));
#else
        QCOMPARE(codex.value(QStringLiteral("login_command")).toString(),
                 QStringLiteral("codex login"));
        QCOMPARE(codex.value(QStringLiteral("install_command")).toString(),
                 QStringLiteral("npm install -g @openai/codex@0.180.0"));
#endif
    }

    // Only Claude's key lives in FaifoCode, and only a macOS engine can store it.
    void claudeSaysWhenTheEngineCannotStoreAnApiKey() {
        ProviderReadiness readiness;
        const QJsonObject claude =
            readiness.compose(runtime("claude", compat::SupportStatus::Bundled), {}, 100);
#if defined(Q_OS_MACOS)
        QVERIFY(!claude.contains(QStringLiteral("api_key_storage")));
#else
        QCOMPARE(claude.value(QStringLiteral("api_key_storage")), QJsonValue(false));
#endif
        QVERIFY(!readiness.compose(runtime("codex", compat::SupportStatus::Supported), {}, 100)
                     .contains(QStringLiteral("api_key_storage")));
    }

    // The app shows the daemon's command, so it must be the manifest's.
    void installCommandsComeFromTheManifest() {
        for (const char* provider : {"codex", "copilot", "grok"}) {
            const QString expected =
                compat::policy(QString::fromLatin1(provider)).installCommandForHost();
            QVERIFY(!expected.isEmpty());
            QCOMPARE(ProviderReadiness::commands(runtime(provider, compat::SupportStatus::Missing))
                         .value(QStringLiteral("install_command"))
                         .toString(),
                     expected);
        }
    }

    // Without npm an npm command cannot run, so the card asks for Node.js first.
    void nodeIsAskedForOnlyWhenNpmCannotRun() {
        QVERIFY(!ProviderReadiness::commands(runtime("codex", compat::SupportStatus::Supported))
                     .contains(QStringLiteral("node_missing")));
        if (!QStandardPaths::findExecutable(QStringLiteral("npm")).isEmpty())
            QVERIFY(!ProviderReadiness::commands(runtime("codex", compat::SupportStatus::Missing))
                         .contains(QStringLiteral("node_missing")));
    }

    // The command names what the terminal has to run for the CLI that was found.
    void signInCommandsFollowTheInstalledProgram() {
        const auto login = [](const char* provider, const QString& executable) {
            compat::Runtime value = runtime(provider, compat::SupportStatus::Supported);
            value.executable = executable;
            return ProviderReadiness::commands(value)
                .value(QStringLiteral("login_command"))
                .toString();
        };
#if defined(Q_OS_WIN)
        QCOMPARE(login("codex", "C:/Users/k/AppData/Roaming/npm/codex.CMD"),
                 QStringLiteral("codex.cmd login"));
        QCOMPARE(login("codex", "C:/tools/codex.exe"), QStringLiteral("codex login"));
        QCOMPARE(login("cursor", "C:/Users/k/AppData/Local/cursor-agent/agent.cmd"),
                 QStringLiteral("agent.cmd login"));
        QCOMPARE(login("cursor", {}), QStringLiteral("agent.cmd login"));
        QCOMPARE(login("cursor", "C:/tools/agent.exe"), QStringLiteral("agent login"));
        QCOMPARE(login("copilot", "C:/Users/k/AppData/Roaming/npm/copilot.cmd"),
                 QStringLiteral("copilot.cmd login"));
        // Nothing installed yet: the offered npm install leaves a `.cmd` beside a `.ps1`.
        QCOMPARE(login("copilot", {}), QStringLiteral("copilot.cmd login"));
        QCOMPARE(login("copilot", "C:/tools/copilot.exe"), QStringLiteral("copilot login"));
        QCOMPARE(compat::policy(QStringLiteral("codex")).updateCommandFor("C:/x/codex.cmd"),
                 QStringLiteral("npm.cmd install -g @openai/codex@0.180.0"));
        QCOMPARE(compat::policy(QStringLiteral("cursor")).updateCommandFor("C:/x/agent.cmd"),
                 QStringLiteral("agent.cmd update"));
        QCOMPARE(compat::policy(QStringLiteral("cursor")).updateCommandFor("C:/x/agent.exe"),
                 QStringLiteral("agent update"));
#else
        QCOMPARE(login("codex", "/usr/local/bin/codex"), QStringLiteral("codex login"));
        QCOMPARE(login("cursor", {}), QStringLiteral("agent login"));
        QCOMPARE(login("copilot", "/usr/local/bin/copilot"), QString());
        QCOMPARE(compat::policy(QStringLiteral("cursor")).updateCommandFor("/x/agent"),
                 QStringLiteral("agent update"));
#endif
    }

    // Check again right after an install must not wait out the discovery interval.
    void checkAgainFindsACliInstalledAMomentAgo() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QList<QByteArray> names{"FAIFOCODE_ANTIGRAVITY_CLI", "FAIFOCODE_COPILOT",
                                      "FAIFOCODE_CURSOR_AGENT", "FAIFOCODE_CLAUDE_SIDECAR",
                                      "FAIFOCODE_GROK"};
        QList<std::pair<QByteArray, QByteArray>> previous;
        for (const QByteArray& name : names)
            previous.append({name, qgetenv(name)});
        const auto restore = qScopeGuard([&] {
            for (const auto& [name, value] : previous)
                value.isNull() ? (void)qunsetenv(name) : (void)qputenv(name, value);
        });
#if defined(Q_OS_WIN)
        const QString suffix = QStringLiteral(".exe");
#else
        const QString suffix;
#endif
        const QString agy = directory.filePath(QStringLiteral("agy") + suffix);
        const QString copilot = directory.filePath(QStringLiteral("copilot") + suffix);
        const QString agent = directory.filePath(QStringLiteral("agent") + suffix);
        const QString grok = directory.filePath(QStringLiteral("grok") + suffix);
        const QString sidecar = directory.filePath(QStringLiteral("index.mjs"));
        qputenv("FAIFOCODE_ANTIGRAVITY_CLI", agy.toLocal8Bit());
        qputenv("FAIFOCODE_COPILOT", copilot.toLocal8Bit());
        qputenv("FAIFOCODE_CURSOR_AGENT", agent.toLocal8Bit());
        qputenv("FAIFOCODE_CLAUDE_SIDECAR", sidecar.toLocal8Bit());
        qputenv("FAIFOCODE_GROK", grok.toLocal8Bit());

        faifocode::daemon::LocalJournal journal(QStringLiteral(":memory:"));
        faifocode::daemon::CodexAdapter codex(directory.filePath(QStringLiteral("no-codex")));
        faifocode::daemon::AntigravityAdapter antigravity;
        faifocode::daemon::CopilotAdapter copilotAdapter;
        faifocode::daemon::CursorAdapter cursor;
        faifocode::daemon::ClaudeAdapter claude;
        faifocode::daemon::GrokAdapter grokAdapter;
        faifocode::daemon::SessionHost host(
            &journal, &codex, {&claude, &cursor, &antigravity, &copilotAdapter, &grokAdapter});
        // Each looks its CLI up once, before any of these exist.
        QVERIFY(antigravity.executable() != QFileInfo(agy).absoluteFilePath());
        QVERIFY(!copilotAdapter.isAvailable());
        QVERIFY(cursor.executable() != QFileInfo(agent).absoluteFilePath());
        QVERIFY(claude.executable() != QFileInfo(sidecar).absoluteFilePath());
        QVERIFY(grokAdapter.executable() != QFileInfo(grok).absoluteFilePath());

        for (const QString& path : {agy, copilot, agent, grok, sidecar}) {
            QVERIFY(writeFile(path, "not run"));
            QVERIFY(QFile::setPermissions(path,
                                          QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        }
        std::optional<QJsonObject> answer;
        host.handleProviderQuery(
            {{QStringLiteral("protocol_version"), faifocode::daemon::protocol::currentVersion},
             {QStringLiteral("message_id"), QStringLiteral("recheck")},
             {QStringLiteral("message_type"), QStringLiteral("provider.runtime_status")},
             {QStringLiteral("sent_at"), faifocode::daemon::protocol::timestamp()},
             {QStringLiteral("payload"), QJsonObject{{QStringLiteral("recheck"), true}}}},
            [&answer](const QJsonObject& result, const QString&) { answer = result; });
        QTRY_VERIFY(answer.has_value());
        QCOMPARE(QFileInfo(antigravity.executable()), QFileInfo(agy));
        QCOMPARE(QFileInfo(copilotAdapter.executable()), QFileInfo(copilot));
        QCOMPARE(QFileInfo(cursor.executable()), QFileInfo(agent));
        QCOMPARE(QFileInfo(claude.executable()), QFileInfo(sidecar));
        QCOMPARE(QFileInfo(grokAdapter.executable()), QFileInfo(grok));
        // The files are not programs, as after a cut download: found, and reported as unusable.
        QHash<QString, QString> states;
        QHash<QString, QString> messages;
        for (const QJsonValue& value : answer->value(QStringLiteral("providers")).toArray()) {
            const QJsonObject provider = value.toObject();
            states.insert(provider.value(QStringLiteral("provider")).toString(),
                          state(provider.value(QStringLiteral("readiness")).toObject()));
            messages.insert(provider.value(QStringLiteral("provider")).toString(),
                            provider.value(QStringLiteral("message")).toString());
        }
        QCOMPARE(states.value(QStringLiteral("copilot")), QStringLiteral("missing"));
        QCOMPARE(states.value(QStringLiteral("grok")), QStringLiteral("missing"));
        QCOMPARE(states.value(QStringLiteral("antigravity")), QStringLiteral("missing"));
#if defined(Q_OS_WIN)
        QCOMPARE(messages.value(QStringLiteral("grok")),
                 compat::brokenProgramMessage(compat::policy(QStringLiteral("grok")).name));
#else
        QVERIFY2(messages.value(QStringLiteral("grok"))
                     .startsWith(QStringLiteral("Grok Build could not be started: ")),
                 qPrintable(messages.value(QStringLiteral("grok"))));
#endif
        // Nothing asks the broken file for models either.
        std::optional<QJsonArray> models;
        grokAdapter.call(QStringLiteral("model/list"), {},
                         [&models](const QJsonObject& result, const QString&) {
                             models = result.value(QStringLiteral("data")).toArray();
                         });
        QTRY_VERIFY(models.has_value());
        QVERIFY(models->isEmpty());
        // This process leaves Windows' own box on, so starting the file would block right here.
        bool answered = false;
        antigravity.call(QStringLiteral("model/list"), {},
                         [&answered](const QJsonObject&, const QString&) { answered = true; });
        QTRY_VERIFY(answered);
    }

    // An npm shim whose package is gone: there is nothing to start, and that reason is shown.
    void aRefusedGrokShimReportsWhyItCannotStart() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString shim = directory.filePath(QStringLiteral("grok.cmd"));
        QVERIFY(writeFile(shim, "@echo off\r\n"));
        const QString reason = faifocode::daemon::grok_cli::processInvocation(shim, {}).error;
        QVERIFY(reason.contains(shim));

        faifocode::daemon::GrokAdapter grok(shim);
        std::optional<compat::Runtime> found;
        grok.runtimeStatus([&found](const compat::Runtime& value) { found = value; });
        QTRY_VERIFY(found.has_value());
        QCOMPARE(found->status, compat::SupportStatus::Missing);
        QCOMPARE(found->message, reason);
        QVERIFY(found->blocksLaunch());
    }

#if defined(Q_OS_WIN)
    // FaifoEngine started before the install: the installers' folders are not on its PATH.
    void clisInstalledAfterStartupAreFoundWhereInstallersPutThem() {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        const QDir root(profile.path());
        const QList<QByteArray> names{"PATH", "APPDATA", "LOCALAPPDATA", "USERPROFILE",
                                      "FAIFOCODE_ANTIGRAVITY_CLI"};
        QList<std::pair<QByteArray, QByteArray>> previous;
        for (const QByteArray& name : names)
            previous.append({name, qgetenv(name)});
        const auto restore = qScopeGuard([&] {
            for (const auto& [name, value] : previous)
                value.isNull() ? (void)qunsetenv(name) : (void)qputenv(name, value);
        });
        const auto native = [&](const char* relative) {
            return QDir::toNativeSeparators(root.filePath(QLatin1String(relative))).toLocal8Bit();
        };
        qputenv("PATH", native("nothing"));
        qputenv("APPDATA", native("Roaming"));
        qputenv("LOCALAPPDATA", native("Local"));
        qputenv("USERPROFILE", native("home"));
        qunsetenv("FAIFOCODE_ANTIGRAVITY_CLI");

        faifocode::daemon::CodexAdapter codex;
        QVERIFY(!codex.isAvailable());
        QVERIFY(faifocode::daemon::AntigravityAdapter::findExecutable().isEmpty());

        faifocode::daemon::CursorAdapter cursor;
        QVERIFY(!cursor.isAvailable());

        QVERIFY(root.mkpath(QStringLiteral("Roaming/npm")));
        QVERIFY(root.mkpath(QStringLiteral("Local/agy/bin")));
        QVERIFY(root.mkpath(QStringLiteral("Local/cursor-agent")));
        const QString agent = root.filePath(QStringLiteral("Local/cursor-agent/agent.cmd"));
        QVERIFY(writeFile(agent, "@echo off\r\n"));
        const QString shim = root.filePath(QStringLiteral("Roaming/npm/codex.cmd"));
        const QString agy = root.filePath(QStringLiteral("Local/agy/bin/agy.exe"));
        QVERIFY(writeFile(shim, "@echo off\r\n"));
        QVERIFY(writeFile(agy, "not run"));
        // What Check again does: no waiting for the next discovery interval.
        codex.rediscoverExecutable();
        cursor.rediscoverExecutable();
        QCOMPARE(QFileInfo(codex.executable()), QFileInfo(shim));
        QCOMPARE(QFileInfo(cursor.executable()), QFileInfo(agent));
        QCOMPARE(QFileInfo(faifocode::daemon::AntigravityAdapter::findExecutable()),
                 QFileInfo(agy));
        QCOMPARE(faifocode::daemon::AntigravityAdapter::installCommand(),
                 QStringLiteral("irm https://antigravity.google/cli/install.ps1 | iex"));
    }
#endif

    void probesAnswerWhenNothingWasReported() {
        ProviderReadiness readiness;
        const auto supported = runtime("codex", compat::SupportStatus::Supported);
        QJsonObject result =
            readiness.compose(supported, {QStringLiteral("ready"), QStringLiteral("a@b.c")}, 100);
        QCOMPARE(state(result), QStringLiteral("ready"));
        QCOMPARE(result.value(QStringLiteral("account")).toString(), QStringLiteral("a@b.c"));
        QCOMPARE(result.value(QStringLiteral("since")).toInteger(), 100);
        // `since` stays while the state lasts and moves when it changes.
        QCOMPARE(readiness.compose(supported, {QStringLiteral("ready"), {}}, 200)
                     .value(QStringLiteral("since"))
                     .toInteger(),
                 100);
        result = readiness.compose(supported, {QStringLiteral("signed_out"), {}}, 300);
        QCOMPARE(state(result), QStringLiteral("signed_out"));
        QCOMPARE(result.value(QStringLiteral("since")).toInteger(), 300);
        QVERIFY(!result.contains(QStringLiteral("account")));
        // A probe that cannot tell, with nothing reported, is unknown.
        QCOMPARE(state(readiness.compose(supported, {}, 400)), QStringLiteral("unknown"));
    }

    void reportedFailuresOutrankAnAccountUntilCleared() {
        ProviderReadiness readiness;
        const auto claude = runtime("claude", compat::SupportStatus::Bundled);
        QCOMPARE(state(readiness.compose(claude, {}, 100)), QStringLiteral("unknown"));
        // A subscription sign-in reports "none" as well, so it changes nothing.
        readiness.observeClaudeSource(QStringLiteral("none"));
        QCOMPARE(state(readiness.compose(claude, {}, 100)), QStringLiteral("unknown"));
        readiness.observe(QStringLiteral("claude"), QStringLiteral("ready"));
        readiness.observeClaudeSource(QStringLiteral("none"));
        QCOMPARE(state(readiness.compose(claude, {}, 100)), QStringLiteral("ready"));
        readiness.observe(QStringLiteral("claude"), QStringLiteral("signed_out"));
        readiness.observeClaudeSource(QStringLiteral("/login managed key"));
        QCOMPARE(state(readiness.compose(claude, {}, 100)), QStringLiteral("ready"));
        const QString expired = QStringLiteral(
            "Failed to authenticate: OAuth session expired and could not be refreshed");
        readiness.observe(QStringLiteral("claude"), QStringLiteral("expired"), expired);
        // The next query still finds a source; the expired sign-in stays until a turn works.
        readiness.observeClaudeSource(QStringLiteral("/login managed key"));
        QJsonObject result = readiness.compose(claude, {}, 100);
        QCOMPARE(state(result), QStringLiteral("expired"));
        QCOMPARE(result.value(QStringLiteral("message")).toString(), expired);
        QCOMPARE(result.value(QStringLiteral("login_command")).toString(),
                 QStringLiteral("claude"));
        readiness.observe(QStringLiteral("claude"), QStringLiteral("ready"));
        QCOMPARE(state(readiness.compose(claude, {}, 100)), QStringLiteral("ready"));
        // Unknown states are not recorded.
        readiness.observe(QStringLiteral("claude"), QStringLiteral("model_capacity"));
        QCOMPARE(state(readiness.compose(claude, {}, 100)), QStringLiteral("ready"));
    }

    void aProbeThatFindsAnAccountEndsAReportedSignOut() {
        ProviderReadiness readiness;
        const auto codex = runtime("codex", compat::SupportStatus::Supported);
        readiness.observe(QStringLiteral("codex"), QStringLiteral("signed_out"),
                          QStringLiteral("Not signed in"));
        QCOMPARE(state(readiness.compose(codex, {}, 100)), QStringLiteral("signed_out"));
        // codex login since: the probe wins, and the report is gone for good.
        QCOMPARE(state(readiness.compose(codex, {QStringLiteral("ready"), {}}, 200)),
                 QStringLiteral("ready"));
        QCOMPARE(state(readiness.compose(codex, {}, 300)), QStringLiteral("unknown"));
        // An expired sign-in still outranks it.
        readiness.observe(QStringLiteral("codex"), QStringLiteral("expired"));
        QCOMPARE(state(readiness.compose(codex, {QStringLiteral("ready"), {}}, 400)),
                 QStringLiteral("expired"));
    }

    void aLimitLastsUntilItResets() {
        ProviderReadiness readiness;
        const auto codex = runtime("codex", compat::SupportStatus::Supported);
        readiness.observe(QStringLiteral("codex"), QStringLiteral("limit_reached"),
                          QStringLiteral("You've hit your weekly limit"), 1000);
        QJsonObject result = readiness.compose(codex, {QStringLiteral("ready"), {}}, 999);
        QCOMPARE(state(result), QStringLiteral("limit_reached"));
        QCOMPARE(result.value(QStringLiteral("resets_at")).toInteger(), 1000);
        result = readiness.compose(codex, {QStringLiteral("ready"), {}}, 1000);
        QCOMPARE(state(result), QStringLiteral("ready"));
        QVERIFY(!result.contains(QStringLiteral("resets_at")));
    }

    void observedStatesSurviveARestartOwnerOnly() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = ProviderReadiness::pathForJournal(
            directory.filePath(QStringLiteral("journal.sqlite3")));
        QCOMPARE(path, directory.filePath(QStringLiteral("provider-readiness.json")));
        QVERIFY(ProviderReadiness::pathForJournal(QStringLiteral(":memory:")).isEmpty());
        qint64 since = 0;
        {
            ProviderReadiness readiness(path);
            readiness.observe(QStringLiteral("claude"), QStringLiteral("key_rejected"),
                              QStringLiteral("Anthropic rejected this API key."));
            since = readiness.compose(runtime("claude", compat::SupportStatus::Bundled), {}, 5)
                        .value(QStringLiteral("since"))
                        .toInteger();
        }
        QVERIFY(since > 5); // the time it was reported, not the time it was read
#if !defined(Q_OS_WIN)      // Windows access is an ACL, not mode bits: see WindowsPlatformTest.
        QCOMPARE(QFile::permissions(path) & (QFileDevice::ReadGroup | QFileDevice::ReadOther |
                                             QFileDevice::WriteGroup | QFileDevice::WriteOther),
                 QFileDevice::Permissions{});
#endif
        ProviderReadiness restarted(path);
        const QJsonObject result =
            restarted.compose(runtime("claude", compat::SupportStatus::Bundled), {}, 10);
        QCOMPARE(state(result), QStringLiteral("key_rejected"));
        QCOMPARE(result.value(QStringLiteral("since")).toInteger(), since);
        QCOMPARE(result.value(QStringLiteral("message")).toString(),
                 QStringLiteral("Anthropic rejected this API key."));
    }

    // Check again forgets only what can be told again (#448/#449 review): a sign-out the probe
    // checks, and a limit with no known reset. An expired sign-in or a rejected key stays until
    // a turn works or the credential changes.
    void checkAgainForgetsFailuresButNotAPendingLimit() {
        ProviderReadiness readiness;
        const auto claude = runtime("claude", compat::SupportStatus::Bundled);
        const auto codex = runtime("codex", compat::SupportStatus::Supported);
        const auto cursor = runtime("cursor", compat::SupportStatus::Supported);
        readiness.observe(QStringLiteral("claude"), QStringLiteral("key_rejected"));
        readiness.observe(QStringLiteral("codex"), QStringLiteral("limit_reached"), {}, 500);
        readiness.observe(QStringLiteral("cursor"), QStringLiteral("signed_out"));
        readiness.recheck(100);
        QCOMPARE(state(readiness.compose(claude, {}, 100)), QStringLiteral("key_rejected"));
        QCOMPARE(state(readiness.compose(codex, {QStringLiteral("ready"), {}}, 100)),
                 QStringLiteral("limit_reached"));
        QCOMPARE(state(readiness.compose(cursor, {QStringLiteral("signed_out"), {}}, 100)),
                 QStringLiteral("signed_out")); // the probe's own answer
        QVERIFY(readiness.reportedState(QStringLiteral("cursor")).isEmpty());
        readiness.recheck(500);
        QCOMPARE(state(readiness.compose(codex, {QStringLiteral("ready"), {}}, 500)),
                 QStringLiteral("ready"));
        // A limit without a reset time ends with Check again instead of never.
        readiness.observe(QStringLiteral("cursor"), QStringLiteral("limit_reached"));
        readiness.recheck(600);
        QVERIFY(readiness.reportedState(QStringLiteral("cursor")).isEmpty());
        // A new key: the rejected one no longer applies.
        readiness.forget(QStringLiteral("claude"));
        QCOMPARE(state(readiness.compose(claude, {}, 700)), QStringLiteral("unknown"));
    }

    void classifiesTurnErrors() {
        using faifocode::daemon::providerErrorCode;
        using faifocode::daemon::readinessForErrorCode;
        const QJsonValue none;
        // Structured fields decide first.
        QCOMPARE(providerErrorCode(QStringLiteral("codex"), QStringLiteral("usageLimitExceeded"),
                                   QStringLiteral("anything")),
                 QStringLiteral("limit_reached"));
        QCOMPARE(providerErrorCode(QStringLiteral("codex"),
                                   QJsonObject{{QStringLiteral("unauthorized"), QJsonObject{}}},
                                   {}),
                 QStringLiteral("auth_required"));
        QCOMPARE(providerErrorCode(QStringLiteral("codex"), QStringLiteral("serverOverloaded"), {}),
                 QStringLiteral("model_capacity"));
        // The messages from #170, as the providers wrote them.
        QCOMPARE(providerErrorCode(QStringLiteral("claude"), none,
                                   QStringLiteral("Failed to authenticate: OAuth session expired "
                                                  "and could not be refreshed")),
                 QStringLiteral("auth_expired"));
        QCOMPARE(providerErrorCode(QStringLiteral("cursor"), none,
                                   QStringLiteral("Authentication required")),
                 QStringLiteral("auth_required"));
        QCOMPARE(providerErrorCode(QStringLiteral("codex"), none,
                                   QStringLiteral("You've hit your weekly limit · resets Nov 13 at "
                                                  "7am")),
                 QStringLiteral("limit_reached"));
        QCOMPARE(providerErrorCode(QStringLiteral("codex"), none,
                                   QStringLiteral("Selected model is at capacity. Please try a "
                                                  "different model.")),
                 QStringLiteral("model_capacity"));
        QCOMPARE(providerErrorCode(QStringLiteral("claude"), none,
                                   QStringLiteral("Anthropic rejected this API key.")),
                 QStringLiteral("key_rejected"));
        QCOMPARE(providerErrorCode(QStringLiteral("cursor"), none,
                                   QStringLiteral("Cursor blocked this model for the Cursor Agent "
                                                  "CLI account.")),
                 QStringLiteral("plan_blocked"));
        QCOMPARE(providerErrorCode(QStringLiteral("cursor"), none,
                                   QStringLiteral("Your team has reached its usage limit Please "
                                                  "reach out to an admin, or return on "
                                                  "11/15/2026 when your limit resets.")),
                 QStringLiteral("limit_reached"));
        QCOMPARE(providerErrorCode(QStringLiteral("claude"), none,
                                   QStringLiteral("Claude Agent SDK sidecar was not found.")),
                 QStringLiteral("provider_unavailable"));
        // Errors about the work itself never change the provider's readiness (#448 review).
        for (const auto* work :
             {"MCP server github: authentication required",
              "Tool failed: session expired while fetching the page",
              "The deploy script says: usage limit for builds reached", "npm ERR! not logged in"})
            QVERIFY2(providerErrorCode(QStringLiteral("claude"), none, QString::fromLatin1(work))
                         .isEmpty(),
                     work);
        // Codex named another failure: its text is not read for the account.
        QVERIFY(providerErrorCode(QStringLiteral("codex"), QStringLiteral("other"),
                                  QStringLiteral("You've hit your usage limit"))
                    .isEmpty());
        QCOMPARE(providerErrorCode(QStringLiteral("claude"), none,
                                   QStringLiteral("Invalid API key · Please run /login")),
                 QStringLiteral("auth_required"));
        QCOMPARE(
            providerErrorCode(QStringLiteral("claude"), none,
                              QStringLiteral("API Error: 529 {\"type\":\"overloaded_error\"}")),
            QStringLiteral("model_capacity"));
        // An error about the work itself has no code.
        QVERIFY(providerErrorCode(QStringLiteral("codex"), none, QStringLiteral("stream failed"))
                    .isEmpty());
        QCOMPARE(readinessForErrorCode(QStringLiteral("auth_required")),
                 QStringLiteral("signed_out"));
        QCOMPARE(readinessForErrorCode(QStringLiteral("auth_expired")), QStringLiteral("expired"));
        QCOMPARE(readinessForErrorCode(QStringLiteral("limit_reached")),
                 QStringLiteral("limit_reached"));
        QVERIFY(readinessForErrorCode(QStringLiteral("model_capacity")).isEmpty());
        QVERIFY(readinessForErrorCode(QStringLiteral("plan_blocked")).isEmpty());
    }

    void codexProbeReadsTheAccount() {
        auto probe = ProviderReadiness::codexProbe(
            {{QStringLiteral("account"),
              QJsonObject{{QStringLiteral("type"), QStringLiteral("chatgpt")},
                          {QStringLiteral("email"), QStringLiteral("dev@example.com")}}},
             {QStringLiteral("requiresOpenaiAuth"), true}});
        QCOMPARE(probe.state, QStringLiteral("ready"));
        QCOMPARE(probe.account, QStringLiteral("dev@example.com"));
        probe = ProviderReadiness::codexProbe(
            {{QStringLiteral("account"),
              QJsonObject{{QStringLiteral("type"), QStringLiteral("apiKey")}}}});
        QCOMPARE(probe.account, QStringLiteral("API key"));
        probe = ProviderReadiness::codexProbe({{QStringLiteral("account"), QJsonValue::Null},
                                               {QStringLiteral("requiresOpenaiAuth"), true}});
        QCOMPARE(probe.state, QStringLiteral("signed_out"));
        // A custom model provider needs no OpenAI account.
        probe = ProviderReadiness::codexProbe({{QStringLiteral("account"), QJsonValue::Null},
                                               {QStringLiteral("requiresOpenaiAuth"), false}});
        QCOMPARE(probe.state, QStringLiteral("ready"));
    }

    void cursorProbeReadsTheCliConfig() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString config = directory.filePath(QStringLiteral("cli-config.json"));
        QCOMPARE(ProviderReadiness::cursorProbe(config, false).state, QStringLiteral("signed_out"));
        QCOMPARE(ProviderReadiness::cursorProbe(config, true).state, QStringLiteral("ready"));
        QVERIFY(writeFile(config, R"({"version":1})"));
        QCOMPARE(ProviderReadiness::cursorProbe(config, false).state, QStringLiteral("signed_out"));
        QVERIFY(writeFile(config, R"({"authInfo":{"email":"dev@example.com"}})"));
        const auto probe = ProviderReadiness::cursorProbe(config, false);
        QCOMPARE(probe.state, QStringLiteral("ready"));
        QCOMPARE(probe.account, QStringLiteral("dev@example.com"));
        QVERIFY(writeFile(config, "not json"));
        QVERIFY(ProviderReadiness::cursorProbe(config, false).state.isEmpty());
    }
};

QTEST_GUILESS_MAIN(ProviderReadinessTest)
#include "ProviderReadinessTest.moc"
