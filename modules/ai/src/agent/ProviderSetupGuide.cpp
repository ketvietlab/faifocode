#include "agent/ProviderSetupGuide.h"
#include "agent/CopilotSetupGuide.h"
#include "agent/GrokSetupGuide.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QLocale>
#include <QVariantList>

namespace faifocode::provider_setup {
namespace {
// The guide names the computer the way its system does; a Linux machine's window (ADR 0144)
// names that machine, where the provider runs.
QString thisComputer(const QString& remoteHost) {
    if (!remoteHost.isEmpty())
        return remoteHost;
#if defined(Q_OS_MACOS)
    return QCoreApplication::translate("ProviderSetupGuide", "this Mac");
#else
    return QCoreApplication::translate("ProviderSetupGuide", "this computer");
#endif
}

// The word a terminal on this machine runs for the CLI `name`, taken from the sign-in command
// FaifoEngine reported: on Windows it may be `codex.cmd`, as PowerShell refuses the npm script.
QString cliWord(const QString& login, const QString& name, const bool remote) {
    const QString reported = login.section(QLatin1Char(' '), 0, 0);
    if (!reported.isEmpty())
        return reported;
#if defined(Q_OS_WIN)
    if (!remote)
        return name + QStringLiteral(".cmd");
#else
    Q_UNUSED(remote);
#endif
    return name;
}

// `codex login --with-api-key` reads the key on standard input (OpenAI's Codex auth docs).
QString codexApiKeyLogin(const QString& login, const bool remote) {
    const QString command =
        cliWord(login, QStringLiteral("codex"), remote) + QStringLiteral(" login --with-api-key");
#if defined(Q_OS_WIN)
    if (!remote)
        return QStringLiteral("$env:OPENAI_API_KEY | ") + command;
#endif
    return QStringLiteral("printenv OPENAI_API_KEY | ") + command;
}

QString tr(const char* text) { return QCoreApplication::translate("ProviderSetupGuide", text); }

QString shortName(const QString& provider) {
    if (provider == QStringLiteral("claude"))
        return QStringLiteral("Claude");
    if (provider == QStringLiteral("cursor"))
        return QStringLiteral("Cursor");
    if (provider == QStringLiteral("copilot"))
        return QStringLiteral("GitHub Copilot");
    if (provider == QStringLiteral("antigravity"))
        return QStringLiteral("Google Antigravity");
    if (provider == QStringLiteral("grok"))
        return QStringLiteral("Grok Build");
    return QStringLiteral("Codex");
}

// Who to offer instead when this provider cannot start a turn.
QString alternative(const QString& provider) {
    return provider == QStringLiteral("codex") ? QStringLiteral("claude") : QStringLiteral("codex");
}

QVariantMap step(const QString& text, const QString& command = {}, const bool turn = false) {
    QVariantMap value{{QStringLiteral("text"), text}};
    if (!command.isEmpty())
        value.insert(QStringLiteral("command"), command);
    if (turn)
        value.insert(QStringLiteral("turn"), true);
    return value;
}

QVariantList row(const QString& label, const QString& value) { return {label, value}; }

QString firstLine(const QString& text) { return text.section(QLatin1Char('\n'), 0, 0).trimmed(); }

QString versionText(const QJsonObject& provider) {
    const QString version = provider.value(QStringLiteral("version")).toString();
    const QString claudeCode = provider.value(QStringLiteral("components"))
                                   .toObject()
                                   .value(QStringLiteral("claude_code"))
                                   .toString();
    if (!claudeCode.isEmpty())
        return tr("Agent SDK %1 · Claude Code %2")
            .arg(version.isEmpty() ? QStringLiteral("?") : version, claudeCode);
    return version;
}

QString supportedText(const QJsonObject& provider) {
    const QString minimum = provider.value(QStringLiteral("minimum")).toString();
    const QString newest = provider.value(QStringLiteral("newest_tested")).toString();
    return minimum.isEmpty() ? QString() : tr("%1 or newer · tested up to %2").arg(minimum, newest);
}

// Version, then the rows a state adds, skipping what the daemon did not report.
QVariantList rows(const QJsonObject& provider, const QList<QVariantList>& extra,
                  const bool withLocation = true) {
    QVariantList result;
    const auto add = [&result](const QString& label, const QString& value) {
        if (!value.isEmpty())
            result.append(QVariant(row(label, value)));
    };
    add(tr("Version"), versionText(provider));
    for (const QVariantList& entry : extra)
        add(entry.value(0).toString(), entry.value(1).toString());
    if (withLocation)
        add(tr("Location"), provider.value(QStringLiteral("executable")).toString());
    return result;
}

} // namespace

QString guideId(const QString& provider, const QString& stateOrCode) {
    const QString value = stateOrCode;
    if (value == QStringLiteral("missing"))
        return QStringLiteral("cli-missing");
    if (value == QStringLiteral("outdated"))
        return QStringLiteral("cli-outdated");
    if (value == QStringLiteral("runtime_missing") ||
        (value == QStringLiteral("provider_unavailable") && provider == QStringLiteral("claude")))
        return QStringLiteral("sidecar-missing");
    if (value == QStringLiteral("provider_unavailable"))
        return QStringLiteral("cli-missing");
    if (value == QStringLiteral("signed_out") || value == QStringLiteral("auth_required"))
        return provider == QStringLiteral("claude") ? QStringLiteral("claude-signed-out")
                                                    : QStringLiteral("signed-out");
    if (value == QStringLiteral("expired") || value == QStringLiteral("auth_expired"))
        return QStringLiteral("expired");
    if (value == QStringLiteral("key_rejected"))
        return QStringLiteral("key-rejected");
    if (value == QStringLiteral("limit_reached"))
        return QStringLiteral("limit");
    if (value == QStringLiteral("model_capacity"))
        return QStringLiteral("capacity");
    if (value == QStringLiteral("plan_blocked"))
        return QStringLiteral("plan-blocked");
    return {};
}

QString resetText(const qint64 secondsSinceEpoch) {
    return QLocale(QLocale::English)
        .toString(QDateTime::fromSecsSinceEpoch(secondsSinceEpoch),
                  QStringLiteral("MMM d 'at' HH:mm"));
}

QVariantMap guide(const QJsonObject& provider, const QJsonObject& turnError, const QString& model,
                  const QString& remoteHost) {
    const QString id = provider.value(QStringLiteral("provider")).toString();
    if (id == QStringLiteral("copilot")) {
#if defined(Q_OS_WIN)
        QString platform = QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
        QString platform = QStringLiteral("macos");
#else
        QString platform = QStringLiteral("linux");
#endif
        if (!remoteHost.isEmpty())
            platform = QStringLiteral("linux");
        if (const auto result = copilotGuide(provider, turnError, platform); !result.isEmpty())
            return result;
    }
    if (id == QStringLiteral("grok")) {
        if (const auto result = grokGuide(provider, turnError, !remoteHost.isEmpty());
            !result.isEmpty())
            return result;
    }
    const QJsonObject readiness = provider.value(QStringLiteral("readiness")).toObject();
    const bool fromTurn = !turnError.value(QStringLiteral("code")).toString().isEmpty();
    const QString setupId =
        guideId(id, fromTurn ? turnError.value(QStringLiteral("code")).toString()
                             : readiness.value(QStringLiteral("state")).toString());
    if (setupId.isEmpty())
        return {};
    const QString name = shortName(id);
    const QString cli =
        provider.value(QStringLiteral("name")).toString(name + QStringLiteral(" CLI"));
    const QString other = alternative(id);
    const QString message = fromTurn ? turnError.value(QStringLiteral("message")).toString()
                                     : readiness.value(QStringLiteral("message")).toString();
    const QString install = readiness.value(QStringLiteral("install_command")).toString();
    const QString login = readiness.value(QStringLiteral("login_command"))
                              .toString(id == "copilot"       ? "copilot login"
                                        : id == "antigravity" ? "agy login"
                                                              : QString{});
    const QString update =
        readiness.value(QStringLiteral("update_command"))
            .toString(provider.value(QStringLiteral("update_command")).toString());
    const QString shownModel = model.isEmpty() ? tr("this model") : model;
    // Absent from an engine that stores Claude API keys, and from an older one.
    const bool storesApiKey = readiness.value(QStringLiteral("api_key_storage")).toBool(true);

    QVariantMap value{{QStringLiteral("id"), setupId},
                      {QStringLiteral("provider"), id},
                      {QStringLiteral("name"), name},
                      {QStringLiteral("tone"), QStringLiteral("danger")},
                      {QStringLiteral("blocking"), true},
                      {QStringLiteral("primary"), tr("Check again")},
                      {QStringLiteral("primaryAction"), QString()}};
    const auto switchTo = [&value, other] {
        value.insert(QStringLiteral("secondary"), tr("Use %1 instead").arg(shortName(other)));
        value.insert(QStringLiteral("secondaryAction"), QStringLiteral("switch:") + other);
    };
    QVariantList steps;

    if (setupId == QStringLiteral("cli-missing")) {
        value.insert(QStringLiteral("title"), tr("%1 isn't installed").arg(cli));
        value.insert(QStringLiteral("badge"), tr("Not installed"));
        value.insert(QStringLiteral("reason"),
                     id == QStringLiteral("cursor")
                         ? tr("FaifoCode runs Cursor through the Cursor CLI on %1 and couldn't "
                              "find it. The Cursor app alone is not enough.")
                               .arg(thisComputer(remoteHost))
                     : id == QStringLiteral("antigravity")
                         ? tr("FaifoCode runs Antigravity through the Antigravity CLI on %1 and "
                              "couldn't find it.")
                               .arg(thisComputer(remoteHost))
                         : tr("FaifoCode runs Codex through the Codex CLI on %1 and couldn't "
                              "find it.")
                               .arg(thisComputer(remoteHost)));
        value.insert(QStringLiteral("error"), firstLine(message));
        value.insert(QStringLiteral("source"), QStringLiteral("FaifoCode"));
        steps << step(id == QStringLiteral("antigravity")
                          ? tr("Install the Antigravity CLI in a terminal. Google's installer "
                               "takes no version: you get the latest release.")
                          : tr("Install the %1 in a terminal.").arg(cli),
                      install)
              << step(id == QStringLiteral("cursor")
                          ? tr("Sign in with the account that has your Cursor plan. A browser "
                               "window opens.")
                      : id == QStringLiteral("antigravity")
                          ? tr("Sign in with your Google account. A browser window opens.")
                          : tr("Sign in with your ChatGPT account. A browser window opens."),
                      login)
              << step(tr("Check again. Your message stays in the composer."));
        // Grok Build answers to `agent` too, so only `cursor-agent` proves Cursor is there. A
        // quoted path is not a word cliWord can take from the sign-in command.
        const bool cursorAgent =
            id == QStringLiteral("cursor") &&
            (message.contains(QStringLiteral("Grok Build")) || login.startsWith(QLatin1Char('"')) ||
             login.startsWith(QLatin1Char('&')));
        const QString probe =
            id == QStringLiteral("antigravity")
                ? QStringLiteral("agy --version")
                : cliWord(cursorAgent ? QString() : login,
                          cursorAgent                      ? QStringLiteral("cursor-agent")
                          : id == QStringLiteral("cursor") ? QStringLiteral("agent")
                                                           : QStringLiteral("codex"),
                          !remoteHost.isEmpty()) +
                      QStringLiteral(" --version");
        const QString searched =
            id == QStringLiteral("cursor")        ? tr("agent and cursor-agent on PATH")
            : id == QStringLiteral("antigravity") ? tr("agy on PATH and in its install folders")
                                                  : tr("codex on PATH");
        value.insert(
            QStringLiteral("still"),
            tr("Still not found. Run %1 in a terminal: if it fails there too, the install "
               "didn't finish. If it works there, quit and reopen FaifoCode so it sees the "
               "new location.")
                .arg(probe));
        value.insert(QStringLiteral("ready"), tr("%1 is ready").arg(cli));
        value.insert(QStringLiteral("rows"),
                     QVariantList{QVariant(row(tr("Supported"), supportedText(provider))),
                                  QVariant(row(tr("Looked for"), searched))});
        switchTo();
    } else if (setupId == QStringLiteral("cli-outdated")) {
        const QString version = provider.value(QStringLiteral("version")).toString();
        value.insert(QStringLiteral("title"), tr("%1 %2 is too old").arg(cli, version));
        value.insert(QStringLiteral("badge"), tr("Update needed"));
        value.insert(QStringLiteral("reason"),
                     tr("FaifoCode needs %1 %2 or newer to talk to it. Updating keeps your %3 "
                        "sign-in and settings.")
                         .arg(cli, provider.value(QStringLiteral("minimum")).toString(), name));
        steps << step(id == QStringLiteral("antigravity")
                          ? tr("Update the Antigravity CLI in a terminal. `agy update` takes no "
                               "version: you get the latest release.")
                          : tr("Update the %1 in a terminal.").arg(cli),
                      update);
        if (id == QStringLiteral("codex") && !update.startsWith(QStringLiteral("brew ")))
            steps << step(tr("Installed it with Homebrew? Use this instead."),
                          QStringLiteral("brew upgrade codex"));
        steps << step(tr("Check again."));
        value.insert(QStringLiteral("ready"), tr("%1 is ready").arg(cli));
        value.insert(QStringLiteral("rows"),
                     rows(provider, {row(tr("Supported"), supportedText(provider))}));
        switchTo();
    } else if (setupId == QStringLiteral("signed-out")) {
        value.insert(QStringLiteral("title"), tr("%1 isn't signed in").arg(cli));
        value.insert(QStringLiteral("badge"), tr("Not signed in"));
        if (id == QStringLiteral("cursor")) {
            value.insert(QStringLiteral("reason"),
                         tr("Cursor is installed but the Cursor CLI has no account on %1. "
                            "The Cursor app signs in separately, and FaifoCode does not store "
                            "Cursor credentials.")
                             .arg(thisComputer(remoteHost)));
            steps << step(tr("Sign in in a terminal with the account that has your Cursor plan. "
                             "A browser window opens."),
                          login);
        } else if (id == QStringLiteral("antigravity")) {
            value.insert(QStringLiteral("reason"),
                         tr("Antigravity is installed but has no account on %1. FaifoCode uses "
                            "the CLI's own sign-in and does not store Google credentials.")
                             .arg(thisComputer(remoteHost)));
            steps << step(tr("Sign in in a terminal. A browser window opens for your Google "
                             "account."),
                          login);
        } else {
            value.insert(QStringLiteral("reason"),
                         tr("Codex is installed but has no account on %1. FaifoCode uses the "
                            "CLI's own sign-in and does not store Codex credentials.")
                             .arg(thisComputer(remoteHost)));
            steps << step(tr("Sign in in a terminal. A browser window opens for your ChatGPT "
                             "account."),
                          login)
                  << step(tr("Using an OpenAI API key instead? Pass it on standard input."),
                          codexApiKeyLogin(login, !remoteHost.isEmpty()));
        }
        steps << step(tr("Check again."));
        value.insert(QStringLiteral("ready"), tr("%1 is signed in").arg(name));
        value.insert(QStringLiteral("rows"), rows(provider, {row(tr("Signed in"), tr("No"))}));
        if (!message.isEmpty()) {
            value.insert(QStringLiteral("error"), message);
            value.insert(QStringLiteral("blocking"), !fromTurn);
        }
        // Cursor's sign-in is read from the CLI's config file, and an API key may live only in
        // the user's shell; a wrong guess must not keep the user from sending.
        if (id == QStringLiteral("cursor"))
            value.insert(QStringLiteral("blocking"), false);
        switchTo();
    } else if (setupId == QStringLiteral("claude-signed-out")) {
        value.insert(QStringLiteral("title"), tr("Claude needs a sign-in"));
        // Only a Claude query tells the daemon about a new sign-in (ADR 0110), so the composer
        // keeps sending: holding the message would leave nothing to find the sign-in.
        value.insert(QStringLiteral("blocking"), false);
        value.insert(QStringLiteral("badge"), tr("Not signed in"));
        value.insert(
            QStringLiteral("reason"),
            storesApiKey
                ? tr("Claude runs from the Agent SDK bundled with FaifoCode. It can use your "
                     "Claude subscription, signed in through Claude Code, or your own "
                     "Anthropic API key.")
                : tr("Claude runs from the Agent SDK bundled with FaifoCode. It can use your "
                     "Claude subscription, signed in through Claude Code."));
        steps << step(storesApiKey ? tr("Subscription: install Claude Code if you don't have it.")
                                   : tr("Install Claude Code if you don't have it."),
                      install)
              << step(tr("Start it, type /login and finish in the browser."), login);
        if (storesApiKey) {
            steps << step(tr("API key instead: add it in Settings › Providers › Claude API "
                             "access."));
            value.insert(QStringLiteral("secondary"), tr("Add an API key"));
            value.insert(QStringLiteral("secondaryAction"), QStringLiteral("settings/providers"));
        }
        value.insert(QStringLiteral("ready"), tr("Claude is signed in"));
        value.insert(QStringLiteral("rows"),
                     rows(provider, {row(tr("Signed in"), tr("No credential found"))}, false));
        if (!message.isEmpty())
            value.insert(QStringLiteral("error"), message);
    } else if (setupId == QStringLiteral("sidecar-missing")) {
        value.insert(QStringLiteral("title"), tr("FaifoCode can't find its Claude runtime"));
        value.insert(QStringLiteral("badge"), tr("Damaged install"));
        value.insert(
            QStringLiteral("reason"),
            tr("The Claude Agent SDK that ships inside FaifoCode is missing, often after an "
               "interrupted update. Your conversations are safe."));
        value.insert(QStringLiteral("error"), firstLine(message));
        value.insert(QStringLiteral("source"), QStringLiteral("FaifoCode"));
        steps << step(tr("Install the latest FaifoCode over this copy from Settings › Updates, or "
                         "download it again."))
              << step(tr("Reopen FaifoCode. Nothing else needs to change."));
        value.insert(QStringLiteral("primary"), tr("Check for updates"));
        value.insert(QStringLiteral("primaryAction"), QStringLiteral("settings/updates"));
        value.insert(QStringLiteral("ready"), tr("Claude is ready"));
        value.insert(QStringLiteral("rows"),
                     QVariantList{QVariant(row(tr("Version"), tr("Not found")))});
        switchTo();
    } else if (setupId == QStringLiteral("expired")) {
        value.insert(QStringLiteral("blocking"), false);
        value.insert(QStringLiteral("title"), tr("Your %1 sign-in expired").arg(name));
        value.insert(QStringLiteral("badge"), tr("Sign-in expired"));
        value.insert(QStringLiteral("reason"),
                     tr("%1 stopped this turn because its sign-in could not be renewed. Your "
                        "message and the work so far are kept.")
                         .arg(name));
        value.insert(QStringLiteral("summary"),
                     tr("%1's sign-in expired and could not be renewed. New turns fail until you "
                        "sign in again.")
                         .arg(name));
        value.insert(QStringLiteral("error"), message);
        steps << step(id == QStringLiteral("claude")
                          ? tr("Sign in again: start Claude Code in a terminal, type /login and "
                               "finish in the browser.")
                          : tr("Sign in again in a terminal. A browser window opens."),
                      login)
              << step(tr("Retry. FaifoCode sends your last message again."), {}, true);
        value.insert(QStringLiteral("primary"), tr("Retry"));
        value.insert(QStringLiteral("primaryAction"), QStringLiteral("retry"));
        if (id == QStringLiteral("claude") && storesApiKey) {
            value.insert(QStringLiteral("secondary"), tr("Use an API key"));
            value.insert(QStringLiteral("secondaryAction"), QStringLiteral("settings/providers"));
        }
        const qint64 since = readiness.value(QStringLiteral("since")).toInteger();
        value.insert(QStringLiteral("rows"),
                     rows(provider,
                          {row(tr("Signed in"),
                               // `since` is when FaifoCode first saw it, not when it expired.
                               since > 0 ? tr("Expired · reported %1").arg(resetText(since))
                                         : tr("Expired"))},
                          false));
    } else if (setupId == QStringLiteral("key-rejected") && id != QStringLiteral("claude")) {
        // Codex and Cursor take a key from their own sign-in or environment, not from FaifoCode.
        const bool codex = id == QStringLiteral("codex");
        value.insert(QStringLiteral("blocking"), false);
        value.insert(QStringLiteral("title"),
                     tr("%1 rejected your API key").arg(codex ? QStringLiteral("OpenAI") : name));
        value.insert(QStringLiteral("badge"), tr("Key rejected"));
        value.insert(QStringLiteral("reason"),
                     codex ? tr("Codex is signed in with an OpenAI API key, and OpenAI refused "
                                "it. The key may have been revoked or run out of credit.")
                           : tr("The Cursor CLI uses the key in CURSOR_API_KEY, and Cursor "
                                "refused it. The key may have been revoked."));
        value.insert(QStringLiteral("summary"),
                     tr("%1 refuses its API key, so %1 turns fail.").arg(name));
        value.insert(QStringLiteral("error"), message);
        steps << step(codex ? tr("Sign in with your ChatGPT account instead. A browser window "
                                 "opens.")
                            : tr("Sign in with your Cursor account instead. A browser window "
                                 "opens."),
                      login);
        if (codex)
            steps << step(tr("Or pass a working OpenAI API key on standard input."),
                          codexApiKeyLogin(login, !remoteHost.isEmpty()));
        else
            steps << step(tr("Or set CURSOR_API_KEY to a working key, then quit and reopen "
                             "FaifoCode."));
        steps << step(tr("Retry. FaifoCode sends your last message again."), {}, true);
        value.insert(QStringLiteral("primary"), tr("Retry"));
        value.insert(QStringLiteral("primaryAction"), QStringLiteral("retry"));
        value.insert(QStringLiteral("rows"),
                     rows(provider, {row(tr("Signed in"), tr("API key · rejected"))}, false));
    } else if (setupId == QStringLiteral("key-rejected")) {
        value.insert(QStringLiteral("blocking"), false);
        value.insert(QStringLiteral("title"), tr("Anthropic rejected your API key"));
        value.insert(QStringLiteral("badge"), tr("Key rejected"));
        value.insert(QStringLiteral("error"), message);
        value.insert(QStringLiteral("source"), QStringLiteral("FaifoCode"));
        const QString newKey = tr("Create a new key in Anthropic Console › API keys.");
        if (storesApiKey) {
            value.insert(
                QStringLiteral("reason"),
                tr("FaifoCode is set to use your Anthropic API key, and Anthropic refused it. "
                   "The key may have been revoked, or its organization disabled."));
            value.insert(
                QStringLiteral("summary"),
                tr("Anthropic refuses the saved API key, so Claude turns fail. The key may "
                   "have been revoked, or its organization disabled."));
            steps << step(newKey)
                  << step(tr("Paste it in Settings › Providers › Claude API access and save."))
                  << step(tr("Retry, or set Authentication back to your Claude subscription."), {},
                          true);
            value.insert(QStringLiteral("primary"), tr("Open Settings"));
            value.insert(QStringLiteral("primaryAction"), QStringLiteral("settings/providers"));
            value.insert(QStringLiteral("secondary"), tr("Retry"));
            value.insert(QStringLiteral("secondaryAction"), QStringLiteral("retry"));
        } else {
            // The key comes from the engine host's own Claude configuration.
            value.insert(QStringLiteral("reason"),
                         tr("Claude on %1 uses an Anthropic API key, and Anthropic refused it. "
                            "The key may have been revoked, or its organization disabled.")
                             .arg(thisComputer(remoteHost)));
            value.insert(QStringLiteral("summary"),
                         tr("Anthropic refuses the API key, so Claude turns fail."));
            steps << step(newKey)
                  << step(tr("Replace the key where Claude on %1 reads it, such as the "
                             "ANTHROPIC_API_KEY environment variable, then restart FaifoEngine.")
                              .arg(thisComputer(remoteHost)))
                  << step(tr("Retry. FaifoCode sends your last message again."), {}, true);
            value.insert(QStringLiteral("primary"), tr("Retry"));
            value.insert(QStringLiteral("primaryAction"), QStringLiteral("retry"));
        }
        value.insert(QStringLiteral("rows"),
                     rows(provider, {row(tr("Signed in"), tr("API key · rejected"))}, false));
    } else if (setupId == QStringLiteral("limit")) {
        value.insert(QStringLiteral("blocking"), false);
        value.insert(QStringLiteral("tone"), QStringLiteral("warning"));
        const qint64 resets = readiness.value(QStringLiteral("resets_at")).toInteger();
        value.insert(QStringLiteral("title"), tr("You've used your %1 limit").arg(name));
        value.insert(QStringLiteral("badge"), tr("Limit reached"));
        value.insert(QStringLiteral("reason"),
                     resets > 0
                         ? tr("%1 stopped here until your limit resets on %2. Nothing is lost; "
                              "continue this conversation after the reset.")
                               .arg(name, resetText(resets))
                         : tr("%1 stopped here until your limit resets. Nothing is lost; continue "
                              "this conversation after the reset.")
                               .arg(name));
        value.insert(
            QStringLiteral("summary"),
            resets > 0 ? tr("Your %1 limit is used up. %1 turns fail until it resets on "
                            "%2.")
                             .arg(name, resetText(resets))
                       : tr("Your %1 limit is used up. %1 turns fail until it resets.").arg(name));
        value.insert(QStringLiteral("error"), message);
        steps << step(tr("Wait for the reset. Limits in the composer shows the time left."))
              << step(tr("Or carry on in a new conversation with %1 or %2.")
                          .arg(shortName(other),
                               id == QStringLiteral("claude") || other == QStringLiteral("claude")
                                   ? QStringLiteral("Grok Build")
                                   : QStringLiteral("Claude")),
                      {}, true);
        value.insert(QStringLiteral("primary"), tr("View limits"));
        value.insert(QStringLiteral("primaryAction"), QStringLiteral("limits"));
        value.insert(QStringLiteral("secondary"),
                     tr("New conversation with %1").arg(shortName(other)));
        value.insert(QStringLiteral("secondaryAction"), QStringLiteral("new:") + other);
        value.insert(
            QStringLiteral("rows"),
            rows(provider,
                 {row(tr("Limit"), resets > 0 ? tr("Used up · resets %1").arg(resetText(resets))
                                              : tr("Used up"))},
                 false));
    } else if (setupId == QStringLiteral("capacity")) {
        value.insert(QStringLiteral("blocking"), false);
        value.insert(QStringLiteral("transient"), true);
        value.insert(QStringLiteral("tone"), QStringLiteral("warning"));
        value.insert(QStringLiteral("title"), tr("%1 is at capacity").arg(shownModel));
        value.insert(QStringLiteral("badge"), tr("Model busy"));
        value.insert(QStringLiteral("reason"),
                     tr("%1 couldn't run this model right now. Your account and limits are fine.")
                         .arg(id == QStringLiteral("codex") ? QStringLiteral("OpenAI") : name));
        value.insert(QStringLiteral("error"), message);
        steps << step(tr("Choose another model for this conversation, then retry."))
              << step(tr("Or retry later with the same model."));
        value.insert(QStringLiteral("primary"), tr("Choose model"));
        value.insert(QStringLiteral("primaryAction"), QStringLiteral("model"));
        value.insert(QStringLiteral("secondary"), tr("Retry"));
        value.insert(QStringLiteral("secondaryAction"), QStringLiteral("retry"));
        value.insert(QStringLiteral("rows"), rows(provider, {}, false));
    } else if (setupId == QStringLiteral("plan-blocked")) {
        value.insert(QStringLiteral("blocking"), false);
        value.insert(QStringLiteral("transient"), true);
        value.insert(QStringLiteral("tone"), QStringLiteral("warning"));
        value.insert(QStringLiteral("title"),
                     tr("The %1 account can't use %2").arg(cli, shownModel));
        value.insert(QStringLiteral("badge"), tr("Not on plan"));
        value.insert(QStringLiteral("reason"),
                     tr("The %1 app and the %2 sign in separately. The CLI is signed in to an "
                        "account whose plan doesn't include this model.")
                         .arg(name, cli));
        value.insert(QStringLiteral("error"), firstLine(message));
        steps << step(tr("Sign the CLI in to the account that has this model."), login)
              << step(tr("Or choose Auto, or another model on the CLI's plan, and retry."), {},
                      true);
        value.insert(QStringLiteral("primary"), tr("Choose model"));
        value.insert(QStringLiteral("primaryAction"), QStringLiteral("model"));
        value.insert(QStringLiteral("secondary"), tr("Retry"));
        value.insert(QStringLiteral("secondaryAction"), QStringLiteral("retry"));
        const QString account = readiness.value(QStringLiteral("account")).toString();
        value.insert(QStringLiteral("rows"),
                     rows(provider, {row(tr("Signed in"), account)}, false));
    }
    // A command the daemon did not report leaves its step as text only.
    value.insert(QStringLiteral("steps"), steps);
    // The provider cannot start a turn at all: the guide sits above the composer. A failure a
    // turn reported closes that turn instead.
    static const QStringList beforeTurn{
        QStringLiteral("cli-missing"), QStringLiteral("cli-outdated"), QStringLiteral("signed-out"),
        QStringLiteral("claude-signed-out"), QStringLiteral("sidecar-missing")};
    value.insert(QStringLiteral("composer"), !fromTurn && beforeTurn.contains(setupId));
    // A row the daemon gave no value for (an older daemon's Supported) is left out.
    QVariantList shown;
    for (const QVariant& entry : value.value(QStringLiteral("rows")).toList())
        if (!entry.toList().value(1).toString().isEmpty())
            shown.append(entry);
    value.insert(QStringLiteral("rows"), shown);
    return value;
}

} // namespace faifocode::provider_setup
