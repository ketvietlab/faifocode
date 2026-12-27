#include "agent/ProviderSetupGuide.h"

#include <QDateTime>
#include <QJsonObject>
#include <QtTest>

using namespace faifocode;

namespace {
QJsonObject provider(const QString& id, const QJsonObject& readiness,
                     const QString& status = QStringLiteral("supported")) {
    return {{"provider", id}, {"status", status}, {"version", "1.0.0"}, {"readiness", readiness}};
}

QStringList commands(const QVariantMap& guide) {
    QStringList result;
    for (const QVariant& step : guide.value("steps").toList())
        if (const QString command = step.toMap().value("command").toString(); !command.isEmpty())
            result << command;
    return result;
}
} // namespace

class ProviderSetupGuideTest final : public QObject {
    Q_OBJECT

  private slots:
    void readyAndUnknownNeedNoGuide() {
        QVERIFY(provider_setup::guide(provider("codex", {{"state", "ready"}})).isEmpty());
        QVERIFY(provider_setup::guide(provider("codex", {{"state", "unknown"}})).isEmpty());
        // An older daemon reports no readiness at all.
        QVERIFY(provider_setup::guide({{"provider", "cursor"}, {"status", "missing"}}).isEmpty());
    }

    // The ids are the mock's Fixtures.providerSetup ids, from a state or a runtime.error code.
    void namesTheMockGuides() {
        QCOMPARE(provider_setup::guideId("cursor", "missing"), QStringLiteral("cli-missing"));
        QCOMPARE(provider_setup::guideId("codex", "outdated"), QStringLiteral("cli-outdated"));
        QCOMPARE(provider_setup::guideId("codex", "signed_out"), QStringLiteral("signed-out"));
        QCOMPARE(provider_setup::guideId("codex", "auth_required"), QStringLiteral("signed-out"));
        QCOMPARE(provider_setup::guideId("claude", "signed_out"),
                 QStringLiteral("claude-signed-out"));
        QCOMPARE(provider_setup::guideId("claude", "runtime_missing"),
                 QStringLiteral("sidecar-missing"));
        QCOMPARE(provider_setup::guideId("claude", "provider_unavailable"),
                 QStringLiteral("sidecar-missing"));
        QCOMPARE(provider_setup::guideId("codex", "provider_unavailable"),
                 QStringLiteral("cli-missing"));
        QCOMPARE(provider_setup::guideId("codex", "auth_expired"), QStringLiteral("expired"));
        QCOMPARE(provider_setup::guideId("claude", "key_rejected"), QStringLiteral("key-rejected"));
        QCOMPARE(provider_setup::guideId("codex", "limit_reached"), QStringLiteral("limit"));
        QCOMPARE(provider_setup::guideId("codex", "model_capacity"), QStringLiteral("capacity"));
        QCOMPARE(provider_setup::guideId("cursor", "plan_blocked"), QStringLiteral("plan-blocked"));
        QVERIFY(provider_setup::guideId("codex", "ready").isEmpty());
    }

    void aMissingCliShowsTheDaemonsCommands() {
        const QVariantMap guide = provider_setup::guide(
            provider("cursor",
                     {{"state", "missing"},
                      {"install_command", "curl https://cursor.com/install -fsS | bash"},
                      {"login_command", "cursor-agent login"}},
                     "missing"));
        QCOMPARE(guide.value("id").toString(), QStringLiteral("cli-missing"));
        QCOMPARE(guide.value("tone").toString(), QStringLiteral("danger"));
        QVERIFY(guide.value("blocking").toBool());
        QCOMPARE(commands(guide), (QStringList{"curl https://cursor.com/install -fsS | bash",
                                               "cursor-agent login"}));
        QVERIFY(guide.value("still").toString().contains("agent --version"));
        // No minimum reported: the Supported row is left out instead of shown empty.
        for (const QVariant& row : guide.value("rows").toList())
            QVERIFY2(!row.toList().value(1).toString().isEmpty(),
                     qPrintable(row.toList().value(0).toString()));
    }

    // The API key line and the probe use the word FaifoEngine's sign-in command names, which
    // on Windows is the `.cmd`; a Linux machine's window keeps the Unix commands.
    void codexCommandsUseTheReportedWord() {
#if defined(Q_OS_WIN)
        const QString word = QStringLiteral("codex.cmd");
        const QString pipe = QStringLiteral("$env:OPENAI_API_KEY | ");
#else
        const QString word = QStringLiteral("codex");
        const QString pipe = QStringLiteral("printenv OPENAI_API_KEY | ");
#endif
        const QString login = word + QStringLiteral(" login");
        const QString withKey = pipe + login + QStringLiteral(" --with-api-key");
        // Reported by the daemon, and the fallback when it reported none.
        for (const QString& reported : {login, QString()}) {
            QJsonObject readiness{{"state", "signed_out"}};
            if (!reported.isEmpty())
                readiness.insert("login_command", reported);
            const QVariantMap guide = provider_setup::guide(provider("codex", readiness));
            QVERIFY2(commands(guide).contains(withKey), qPrintable(commands(guide).join('\n')));
        }
        const QVariantMap missing = provider_setup::guide(
            provider("codex", {{"state", "missing"}, {"login_command", login}}, "missing"));
        QVERIFY(missing.value("still").toString().contains(word + QStringLiteral(" --version")));

        const QVariantMap remote = provider_setup::guide(
            provider("codex", {{"state", "signed_out"}, {"login_command", "codex login"}}), {}, {},
            QStringLiteral("build-host"));
        QVERIFY(commands(remote).contains(
            QStringLiteral("printenv OPENAI_API_KEY | codex login --with-api-key")));
    }

    // Grok Build answers to `agent` too, so the guide checks `cursor-agent` instead, even when
    // the reported sign-in command predates the switch.
    void aGrokBuildMessageChecksCursorAgent() {
        const QVariantMap guide = provider_setup::guide(
            provider("cursor",
                     {{"state", "missing"},
                      {"login_command", "agent login"},
                      {"message", "`agent` on this machine is Grok Build, not the Cursor CLI."}},
                     "missing"));
        QVERIFY2(guide.value("still").toString().contains("cursor-agent"),
                 qPrintable(guide.value("still").toString()));
    }

    // Antigravity has its own command, account and install folders, never Codex's.
    void antigravityGuidesNameItsOwnCli() {
        for (const auto* state : {"missing", "signed_out"}) {
            const QVariantMap guide = provider_setup::guide(
                provider("antigravity", {{"state", state}}, QString::fromLatin1(state)));
            QString shown = guide.value("still").toString() + guide.value("reason").toString();
            for (const QVariant& step : guide.value("steps").toList())
                shown += step.toMap().value("text").toString();
            for (const QVariant& row : guide.value("rows").toList())
                shown += row.toList().value(1).toString();
            QVERIFY2(!shown.contains("codex", Qt::CaseInsensitive), qPrintable(shown));
            QVERIFY2(!shown.contains("ChatGPT"), qPrintable(shown));
            QVERIFY2(shown.contains("Google"), qPrintable(shown));
        }
    }

    // Google's installer and `agy update` take no version, and the guide says so.
    void antigravityCommandsSayTheyGetTheLatestRelease_data() {
        QTest::addColumn<QString>("state");
        QTest::newRow("missing") << "missing";
        QTest::newRow("outdated") << "outdated";
    }

    void antigravityCommandsSayTheyGetTheLatestRelease() {
        QFETCH(QString, state);
        const QVariantMap guide =
            provider_setup::guide(provider("antigravity", {{"state", state}}, state));
        const QString first =
            guide.value("steps").toList().value(0).toMap().value("text").toString();
        QVERIFY2(first.contains("latest release"), qPrintable(first));
    }

    void aCommandTheDaemonDidNotReportLeavesTheStepAsText() {
        const QVariantMap guide =
            provider_setup::guide(provider("cursor", {{"state", "signed_out"}}));
        QCOMPARE(guide.value("id").toString(), QStringLiteral("signed-out"));
        QVERIFY(commands(guide).isEmpty());
        QVERIFY(!guide.value("steps").toList().isEmpty());
    }

    // Only Claude's key lives in FaifoCode; another provider's rejected key names that provider.
    void aRejectedKeyNamesItsProvider() {
        const QVariantMap claude =
            provider_setup::guide(provider("claude", {{"state", "key_rejected"}}, "bundled"));
        QCOMPARE(claude.value("title").toString(),
                 QStringLiteral("Anthropic rejected your API key"));
        const QVariantMap codex = provider_setup::guide(
            provider("codex", {{"state", "key_rejected"}, {"login_command", "codex login"}}));
        QCOMPARE(codex.value("title").toString(), QStringLiteral("OpenAI rejected your API key"));
        const QVariantMap cursor =
            provider_setup::guide(provider("cursor", {{"state", "key_rejected"}}));
        QCOMPARE(cursor.value("title").toString(), QStringLiteral("Cursor rejected your API key"));
        for (const QVariantMap& guide : {codex, cursor}) {
            QVERIFY(!guide.value("reason").toString().contains("Anthropic"));
            for (const QVariant& step : guide.value("steps").toList())
                QVERIFY(!step.toMap().value("text").toString().contains("Anthropic"));
        }
    }

    // An engine that cannot store a key says so; no Claude guide may then lead to the key settings.
    void aHostThatCannotStoreKeysIsNeverOfferedOne() {
        // The key form is reached by a button or by a step that names Settings.
        const auto sendsToSettings = [](const QVariantMap& guide) {
            if (guide.value("primaryAction").toString() == "settings/providers" ||
                guide.value("secondaryAction").toString() == "settings/providers")
                return true;
            for (const QVariant& step : guide.value("steps").toList())
                if (step.toMap().value("text").toString().contains("Settings"))
                    return true;
            return false;
        };
        for (const auto* state : {"signed_out", "expired", "key_rejected"}) {
            const QJsonObject readiness{{"state", state}, {"login_command", "claude"}};
            QJsonObject cannotStore = readiness;
            cannotStore.insert("api_key_storage", false);
            QVERIFY2(
                !sendsToSettings(provider_setup::guide(provider("claude", cannotStore, "bundled"))),
                state);
            // An engine that says nothing stores keys, as every macOS engine does.
            QVERIFY2(
                sendsToSettings(provider_setup::guide(provider("claude", readiness, "bundled"))),
                state);
        }
        // The subscription sign-in stays.
        const QVariantMap signedOut = provider_setup::guide(
            provider("claude",
                     {{"state", "signed_out"},
                      {"install_command", "irm https://claude.ai/install.ps1 | iex"},
                      {"login_command", "claude"},
                      {"api_key_storage", false}},
                     "bundled"));
        QCOMPARE(commands(signedOut),
                 (QStringList{"irm https://claude.ai/install.ps1 | iex", "claude"}));
        QVERIFY(!signedOut.value("reason").toString().contains("API key"));
    }

    // `since` is when FaifoCode first saw the failure, so the row says so, with the date.
    void anExpiredSignInSaysWhenItWasReported() {
        const qint64 since = QDateTime(QDate(2026, 11, 7), QTime(9, 12)).toSecsSinceEpoch();
        const QVariantMap guide = provider_setup::guide(
            provider("claude", {{"state", "expired"}, {"since", since}}, "bundled"));
        bool found = false;
        for (const QVariant& row : guide.value("rows").toList())
            if (row.toList().value(0).toString() == QStringLiteral("Signed in")) {
                QCOMPARE(row.toList().value(1).toString(),
                         QStringLiteral("Expired · reported Nov 7 at 09:12"));
                found = true;
            }
        QVERIFY(found);
    }

    // ADR 0110: Claude learns of a sign-in only from a query, so its guide never holds a send.
    void claudesSignOutDoesNotHoldTheComposer() {
        const QVariantMap guide = provider_setup::guide(
            provider("claude", {{"state", "signed_out"}, {"login_command", "claude"}}, "bundled"));
        QCOMPARE(guide.value("id").toString(), QStringLiteral("claude-signed-out"));
        QVERIFY(!guide.value("blocking").toBool());
        QVERIFY(provider_setup::guide(provider("codex", {{"state", "signed_out"}}))
                    .value("blocking")
                    .toBool());
        // Cursor's sign-in is read from its config file and may be wrong: it guides, never holds.
        QVERIFY(!provider_setup::guide(provider("cursor", {{"state", "signed_out"}}))
                     .value("blocking")
                     .toBool());
    }

    // Packages leave Claude out, so the guides never say it ships with FaifoCode, in a build
    // that bundles it or one that runs the user's install.
    void claudesGuidesDoNotSayItShipsWithFaifoCode_data() {
        QTest::addColumn<QString>("source");
        QTest::addColumn<QString>("status");
        QTest::newRow("bundled build") << "package" << "bundled";
        QTest::newRow("user install") << "user" << "supported";
    }

    void claudesGuidesDoNotSayItShipsWithFaifoCode() {
        QFETCH(QString, source);
        QFETCH(QString, status);
        for (const bool storesApiKey : {true, false}) {
            QJsonObject claude = provider("claude",
                                          {{"state", "signed_out"},
                                           {"login_command", "claude"},
                                           {"api_key_storage", storesApiKey}},
                                          status);
            claude.insert("pair", QJsonObject{{"source", source}, {"state", "ready"}});
            const QVariantMap guide = provider_setup::guide(claude);
            QCOMPARE(guide.value("id").toString(), QStringLiteral("claude-signed-out"));
            QCOMPARE(guide.value("reason").toString(),
                     storesApiKey
                         ? QStringLiteral("Claude can use your Claude subscription, signed in "
                                          "through Claude Code, or your own Anthropic API key.")
                         : QStringLiteral("Claude can use your Claude subscription, signed in "
                                          "through Claude Code."));
        }
        const QString reason =
            provider_setup::guide(provider("claude", {{"state", "runtime_missing"}}, "missing"))
                .value("reason")
                .toString();
        QCOMPARE(reason, QStringLiteral("The part of FaifoCode that runs Claude is missing, often "
                                        "after an interrupted update. Your conversations are "
                                        "safe."));
    }

    void keepsTheProvidersOwnWords() {
        const QVariantMap guide = provider_setup::guide(provider(
            "claude", {{"state", "expired"}, {"message", "OAuth token has expired"}}, "bundled"));
        QCOMPARE(guide.value("id").toString(), QStringLiteral("expired"));
        QCOMPARE(guide.value("error").toString(), QStringLiteral("OAuth token has expired"));
        // A failure a turn reported closes the turn, not the composer.
        QVERIFY(!guide.value("composer").toBool());
    }

    void aLimitSaysWhenItResets() {
        const QDateTime reset(QDate(2026, 11, 13), QTime(7, 0));
        QCOMPARE(provider_setup::resetText(reset.toSecsSinceEpoch()),
                 QStringLiteral("Nov 13 at 07:00"));
        const QVariantMap guide = provider_setup::guide(provider(
            "codex", {{"state", "limit_reached"}, {"resets_at", reset.toSecsSinceEpoch()}}));
        QCOMPARE(guide.value("id").toString(), QStringLiteral("limit"));
        QCOMPARE(guide.value("tone").toString(), QStringLiteral("warning"));
        QVERIFY(!guide.value("blocking").toBool());
        QVERIFY2(guide.value("reason").toString().contains("Nov 13 at 07:00"),
                 qPrintable(guide.value("reason").toString()));
    }

    // A turn's coded error decides the guide over the provider's readiness.
    void aTurnErrorDecidesTheGuide() {
        const QVariantMap guide = provider_setup::guide(
            provider("codex", {{"state", "ready"}}),
            {{"code", "model_capacity"}, {"message", "Selected model is at capacity."}}, "gpt-5.5");
        QCOMPARE(guide.value("id").toString(), QStringLiteral("capacity"));
        QVERIFY(guide.value("transient").toBool());
        QVERIFY(guide.value("title").toString().contains("gpt-5.5"));
        QCOMPARE(guide.value("error").toString(), QStringLiteral("Selected model is at capacity."));
        bool retry = false;
        for (const QVariant& step : guide.value("steps").toList())
            retry |= step.toMap().value("turn").toBool();
        QVERIFY(retry || guide.value("primaryAction").toString() == QStringLiteral("retry") ||
                guide.value("secondaryAction").toString() == QStringLiteral("retry"));
    }
};

QTEST_GUILESS_MAIN(ProviderSetupGuideTest)
#include "ProviderSetupGuideTest.moc"
