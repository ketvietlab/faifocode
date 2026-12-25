#include "agent/AgentInstallGuide.h"

#include <QCoreApplication>
#include <QList>
#include <QVariantList>

namespace faifocode::install_guide {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("AgentInstallGuide", text); }

struct Term {
    const char* label;
    const char* url;
};

struct Agent {
    const char* provider;
    const char* name;
    const char* vendor;
    const char* account;
    const char* node; // the Node.js the vendor's npm package needs; empty for none
    bool latestOnly;  // the vendor's installer takes no version
    QList<Term> terms;
};

const QList<Agent>& table() {
    static const QList<Agent> agents{
        {"claude",
         "Claude Code",
         "Anthropic",
         QT_TRANSLATE_NOOP("AgentInstallGuide", "Claude subscription or Anthropic API key"),
         QT_TRANSLATE_NOOP("AgentInstallGuide", "Node.js 18.14 or later"),
         false,
         {{QT_TRANSLATE_NOOP("AgentInstallGuide", "Legal and compliance"),
           "https://code.claude.com/docs/en/legal-and-compliance"}}},
        {"codex",
         "Codex",
         "OpenAI",
         QT_TRANSLATE_NOOP("AgentInstallGuide", "ChatGPT account or OpenAI API key"),
         QT_TRANSLATE_NOOP("AgentInstallGuide", "Node.js 16 or later"),
         false,
         {{QT_TRANSLATE_NOOP("AgentInstallGuide", "License"),
           "https://github.com/openai/codex/blob/main/LICENSE"},
          {QT_TRANSLATE_NOOP("AgentInstallGuide", "Terms of use"),
           "https://openai.com/policies/terms-of-use/"}}},
        {"copilot",
         "GitHub Copilot",
         "GitHub",
         QT_TRANSLATE_NOOP("AgentInstallGuide", "GitHub account with Copilot"),
         QT_TRANSLATE_NOOP("AgentInstallGuide", "Node.js 22 or later"),
         false,
         {{QT_TRANSLATE_NOOP("AgentInstallGuide", "License"),
           "https://github.com/github/copilot-cli/blob/main/LICENSE.md"},
          {QT_TRANSLATE_NOOP("AgentInstallGuide", "Additional product terms"),
           "https://docs.github.com/en/site-policy/github-terms/"
           "github-terms-for-additional-products-and-features"}}},
        {"antigravity",
         "Antigravity",
         "Google",
         QT_TRANSLATE_NOOP("AgentInstallGuide", "Google account"),
         "",
         true,
         {{QT_TRANSLATE_NOOP("AgentInstallGuide", "Terms"), "https://antigravity.google/terms"}}},
        {"grok",
         "Grok Build",
         "SpaceXSI",
         QT_TRANSLATE_NOOP("AgentInstallGuide", "SpaceXSI account"),
         QT_TRANSLATE_NOOP("AgentInstallGuide", "Node.js 20 or later"),
         false,
         {{QT_TRANSLATE_NOOP("AgentInstallGuide", "Terms of service"),
           "https://spacexsi.com/legal/terms-of-service"}}}};
    return agents;
}

const Agent* find(const QString& provider) {
    for (const Agent& agent : table())
        if (provider == QLatin1String(agent.provider))
            return &agent;
    return nullptr;
}

QString translated(const char* text) { return *text ? tr(text) : QString(); }

bool isClaude(const Agent& agent) {
    return QLatin1String(agent.provider) == QLatin1String("claude");
}

// Claude is an SDK and Claude Code installed as a pair. The version users know is Claude
// Code's; the SDK number is only in the command.
QString testedVersion(const Agent& agent, const QJsonObject& entry) {
    if (isClaude(agent))
        return entry.value(QStringLiteral("pair"))
            .toObject()
            .value(QStringLiteral("claude_code_version"))
            .toString();
    return entry.value(QStringLiteral("newest_tested")).toString();
}

// Empty for a Claude pair that was not found, or is too old to name itself.
QString installedVersion(const Agent& agent, const QJsonObject& entry) {
    if (isClaude(agent))
        return entry.value(QStringLiteral("components"))
            .toObject()
            .value(QStringLiteral("claude_code"))
            .toString();
    return entry.value(QStringLiteral("version")).toString();
}

// The command that signs in, on this machine or on the Linux machine that reported.
QString signInCommand(const Agent& agent, const QJsonObject& readiness, const bool remote) {
    QString login;
    if (remote)
        login = readiness.value(QStringLiteral("remote_login_command")).toString();
    if (login.isEmpty())
        login = readiness.value(QStringLiteral("login_command")).toString();
    // FaifoEngine names Copilot's command only where it is not this one.
    if (login.isEmpty() && QLatin1String(agent.provider) == QLatin1String("copilot"))
        login = QStringLiteral("copilot login");
    return login;
}

// What Check again found when nothing was typed since the card appeared.
QString stillNote(const QString& phase) {
    if (phase == QStringLiteral("node"))
        return tr("Node.js is still not found.");
    if (phase == QStringLiteral("outdated"))
        return tr("Still too old.");
    if (phase == QStringLiteral("damaged"))
        return tr("Still needs repair.");
    if (phase == QStringLiteral("detected"))
        return tr("Still not signed in.");
    if (phase == QStringLiteral("install"))
        return tr("Still not found.");
    if (phase == QStringLiteral("unstartable"))
        return tr("It still can't be started.");
    return {};
}

// The words and step of the phase in `value`.
QVariantMap dressed(QVariantMap value) {
    const Agent* agent = find(value.value(QStringLiteral("provider")).toString());
    if (agent == nullptr)
        return {};
    const QString phase = value.value(QStringLiteral("phase")).toString();
    const QString name = value.value(QStringLiteral("name")).toString();
    const QString tested = value.value(QStringLiteral("tested")).toString();
    const QString version = value.value(QStringLiteral("version")).toString();
    QString title;
    QString body;
    QString badge;
    QString tone = QStringLiteral("warning");
    int stage = -1;
    if (phase == QStringLiteral("install")) {
        title = tr("Install %1").arg(name);
        badge = tr("Not installed");
        stage = 0;
        if (agent->latestOnly)
            body = tr("The vendor's installer gets the latest version, which may be newer than "
                      "the one tested (%1).")
                       .arg(tested);
        else if (!tested.isEmpty())
            body = tr("This installs version %1, the one FaifoCode is tested with.").arg(tested);
        if (QLatin1String(agent->provider) == QLatin1String("claude"))
            body += QLatin1Char(' ') + tr("Downloads about 170 MB and takes about 345 MB on disk.");
    } else if (phase == QStringLiteral("waiting")) {
        title = tr("Now press Return in the Terminal");
        body = tr("The command is typed in the Terminal. Nothing runs until you press Return.");
        badge = tr("Waiting for you");
        tone = QStringLiteral("accent");
        stage = 1;
    } else if (phase == QStringLiteral("detected")) {
        title = tr("%1 is installed. Sign in next").arg(name);
        const QString found = version.isEmpty() ? name : name + QLatin1Char(' ') + version;
        // Claude's sign-in shows only once a turn uses it.
        body = (value.value(QStringLiteral("unconfirmed")).toBool()
                    ? tr("Found %1. If you haven't signed in yet, sign in with your own %2.")
                    : tr("Found %1, not signed in yet. Signing in uses your own %2."))
                   .arg(found, translated(agent->account));
        badge = tr("Sign in");
        tone = QStringLiteral("accent");
        stage = 2;
    } else if (phase == QStringLiteral("notfound")) {
        title = tr("Can't find %1 yet").arg(name);
        body = QLatin1String(agent->provider) == QLatin1String("claude")
                   ? tr("Did the command finish without errors? If not, fix what it reports and "
                        "run it again.")
                   : tr("Did the command finish without errors? If it did, open a new Terminal "
                        "or restart FaifoCode so it sees the new program.");
        badge = tr("Not found yet");
        stage = 0;
    } else if (phase == QStringLiteral("outdated")) {
        const QString minimum = value.value(QStringLiteral("minimum")).toString();
        title = version.isEmpty() ? tr("%1 is too old").arg(name)
                                  : tr("%1 %2 is too old").arg(name, version);
        body = minimum.isEmpty()
                   ? tr("FaifoCode needs a newer version. Updating keeps your sign-in and "
                        "settings.")
                   : tr("FaifoCode needs %1 or newer. Updating keeps your sign-in and settings.")
                         .arg(minimum);
        badge = tr("Update needed");
        tone = QStringLiteral("danger");
    } else if (phase == QStringLiteral("newer")) {
        title = tr("%1 %2 is newer than tested").arg(name, version);
        body =
            tr("FaifoCode is tested up to %1. It should work; some features may not.").arg(tested);
        badge = tr("Newer than tested");
    } else if (phase == QStringLiteral("damaged")) {
        title = tr("%1 needs repair").arg(name);
        body = tr("The install is unfinished, or its files were changed. FaifoCode won't run it "
                  "until it is repaired.");
        badge = tr("Repair needed");
        tone = QStringLiteral("danger");
    } else if (phase == QStringLiteral("unstartable")) {
        // FaifoEngine's own words: what is wrong with the file it found.
        title = tr("%1 can't be started").arg(name);
        body = value.value(QStringLiteral("reason")).toString();
        badge = tr("Can't start");
        tone = QStringLiteral("danger");
        if (value.value(QStringLiteral("reinstall")).toBool())
            stage = 0;
    } else if (phase == QStringLiteral("node")) {
        title = tr("Install Node.js first");
        const QString minimum = value.value(QStringLiteral("nodeMinimum")).toString();
        const QString old = value.value(QStringLiteral("nodeFound")).toString();
        body = tr("%1 is installed with npm, which comes with %2. Install it, then check again.")
                   .arg(name, minimum.isEmpty() ? translated(agent->node)
                                                : tr("Node.js %1 or later").arg(minimum));
        if (!old.isEmpty())
            body = tr("Found Node.js %1.").arg(old) + QLatin1Char(' ') + body;
        badge = tr("Node.js needed");
        stage = 0;
    } else if (phase == QStringLiteral("ready")) {
        title = tr("%1 is ready").arg(name);
        const QString location = value.value(QStringLiteral("location")).toString();
        body = version.isEmpty() ? location : tr("Version %1").arg(version);
        if (!version.isEmpty() && !location.isEmpty())
            body += QStringLiteral(" · ") + location;
        badge = tr("Ready");
        tone = QStringLiteral("success");
        stage = 3;
    } else {
        return {};
    }
    value.insert(QStringLiteral("title"), title);
    value.insert(QStringLiteral("body"), body.trimmed());
    value.insert(QStringLiteral("badge"), badge);
    value.insert(QStringLiteral("tone"), tone);
    value.insert(QStringLiteral("stage"), stage);
    return value;
}

QVariantMap facts(const Agent& agent, const QJsonObject& entry, const bool remote) {
    QVariantList terms;
    for (const Term& term : agent.terms)
        terms.append(QVariantMap{{QStringLiteral("label"), tr(term.label)},
                                 {QStringLiteral("url"), QString::fromLatin1(term.url)}});
    return {{QStringLiteral("provider"), QString::fromLatin1(agent.provider)},
            {QStringLiteral("name"), QString::fromLatin1(agent.name)},
            {QStringLiteral("vendor"), QString::fromLatin1(agent.vendor)},
            {QStringLiteral("terms"), terms},
            {QStringLiteral("latestOnly"), agent.latestOnly},
            {QStringLiteral("remote"), remote},
            {QStringLiteral("tested"), testedVersion(agent, entry)},
            {QStringLiteral("version"), installedVersion(agent, entry)},
            {QStringLiteral("nodeMinimum"), entry.value(QStringLiteral("pair"))
                                                .toObject()
                                                .value(QStringLiteral("node_minimum"))
                                                .toString()},
            {QStringLiteral("nodeFound"), entry.value(QStringLiteral("pair"))
                                              .toObject()
                                              .value(QStringLiteral("node_found"))
                                              .toString()},
            {QStringLiteral("minimum"), entry.value(QStringLiteral("minimum")).toString()},
            {QStringLiteral("location"), entry.value(QStringLiteral("executable")).toString()}};
}

} // namespace

QVariantMap card(const QJsonObject& entry, const QString& remoteHost) {
    const Agent* agent = find(entry.value(QStringLiteral("provider")).toString());
    if (agent == nullptr)
        return {};
    const QJsonObject readiness = entry.value(QStringLiteral("readiness")).toObject();
    // Claude that ships inside FaifoCode is not something the user installs: only a pair the
    // user installs is (ADR 2026-12-25-claude-user-installed-pair).
    const QJsonObject pair = entry.value(QStringLiteral("pair")).toObject();
    if (isClaude(*agent) &&
        pair.value(QStringLiteral("source")).toString() != QStringLiteral("user"))
        return {};
    const bool remote = !remoteHost.isEmpty();
    const QString state = readiness.value(QStringLiteral("state")).toString();
    const auto command = [&readiness](const char* key) {
        return readiness.value(QLatin1String(key)).toString();
    };
    const QString install = command("install_command");
    QString phase;
    QString shown = install;
    // The CLI file is there and cannot be started (ADR 0110). Claude's pair says that with its
    // own states. A FaifoEngine that does not say which failure it is gets Check again first.
    const bool unstartable = !isClaude(*agent) && state == QStringLiteral("missing") &&
                             !entry.value(QStringLiteral("executable")).toString().isEmpty() &&
                             !entry.value(QStringLiteral("message")).toString().isEmpty();
    // A pair state that needs npm to be put right.
    const bool broken = state == QStringLiteral("missing") ||
                        state == QStringLiteral("incomplete") ||
                        state == QStringLiteral("mismatch") || state == QStringLiteral("outdated");
    if (unstartable) {
        // What is wrong with the file comes before a missing npm, which only leaves nothing
        // to type.
        phase = QStringLiteral("unstartable");
        if (readiness.value(QStringLiteral("node_missing")).toBool())
            shown.clear();
    } else if (state == QStringLiteral("node_missing") ||
               (state == QStringLiteral("missing") &&
                readiness.value(QStringLiteral("node_missing")).toBool()) ||
               (broken && isClaude(*agent) &&
                !pair.value(QStringLiteral("npm_found")).toBool(true))) {
        phase = QStringLiteral("node");
    } else if (state == QStringLiteral("missing")) {
        phase = QStringLiteral("install");
    } else if (state == QStringLiteral("incomplete") || state == QStringLiteral("mismatch")) {
        phase = QStringLiteral("damaged");
        shown = command("repair_command");
    } else if (state == QStringLiteral("outdated")) {
        phase = QStringLiteral("outdated");
        shown = command("update_command");
        if (shown.isEmpty())
            shown = entry.value(QStringLiteral("update_command")).toString();
        if (shown.isEmpty())
            shown = install;
    } else if (state == QStringLiteral("signed_out") || state == QStringLiteral("auth_required")) {
        phase = QStringLiteral("detected");
        shown = signInCommand(*agent, readiness, remote);
    } else if ((state == QStringLiteral("ready") || state == QStringLiteral("unknown")) &&
               entry.value(QStringLiteral("status")).toString() == QStringLiteral("newer")) {
        phase = QStringLiteral("newer");
    } else {
        return {};
    }
    // Without a command there is nothing to type: the setup guide explains instead.
    if (shown.isEmpty() && phase != QStringLiteral("node") && phase != QStringLiteral("newer") &&
        phase != QStringLiteral("unstartable"))
        return {};
    QVariantMap value = facts(*agent, entry, remote);
    value.insert(QStringLiteral("phase"), phase);
    value.insert(QStringLiteral("command"), shown);
    value.insert(QStringLiteral("installCommand"), install);
    if (unstartable) {
        value.insert(QStringLiteral("reason"), entry.value(QStringLiteral("message")).toString());
        value.insert(QStringLiteral("reinstall"),
                     entry.value(QStringLiteral("start_failure")).toString() ==
                         QStringLiteral("broken_file"));
    }
    return dressed(value);
}

QVariantMap afterTyping(const QVariantMap& base, const QVariantMap& typed) {
    const QString from = typed.value(QStringLiteral("from")).toString();
    const QString phase = base.value(QStringLiteral("phase")).toString();
    const int checks = typed.value(QStringLiteral("checks")).toInt();
    const bool installing = from == QStringLiteral("install") ||
                            from == QStringLiteral("outdated") ||
                            from == QStringLiteral("damaged") || from == QStringLiteral("newer") ||
                            from == QStringLiteral("unstartable");
    const QString command = typed.value(QStringLiteral("command")).toString();
    // Nothing was typed, or nothing can be: the card stays and says what was found.
    if (command.isEmpty() || phase == QStringLiteral("node")) {
        QVariantMap value = base;
        const QString note = stillNote(phase);
        // "Still" is about the card that was checked: after Node.js arrives, the install it
        // unblocks has not been checked yet.
        if (checks > 0 && (from.isEmpty() || from == phase) && !note.isEmpty() &&
            !base.value(QStringLiteral("unconfirmed")).toBool())
            value.insert(QStringLiteral("note"), note);
        return value;
    }
    if (!installing || phase != from)
        return base;
    QVariantMap value = base;
    const bool lost = from == QStringLiteral("install") && checks > 1;
    value.insert(QStringLiteral("phase"),
                 lost ? QStringLiteral("notfound") : QStringLiteral("waiting"));
    value.insert(QStringLiteral("command"), command);
    if (checks > 0)
        value.insert(QStringLiteral("note"),
                     lost ? tr("Still not found.")
                          : tr("Not installed yet. Press Return in the Terminal, then wait for "
                               "it to finish."));
    return dressed(value);
}

QVariantMap unconfirmed(const QJsonObject& entry, const QString& remoteHost) {
    const Agent* agent = find(entry.value(QStringLiteral("provider")).toString());
    if (agent == nullptr)
        return {};
    if (isClaude(*agent) &&
        entry.value(QStringLiteral("pair")).toObject().value(QStringLiteral("source")).toString() !=
            QStringLiteral("user"))
        return {};
    const QJsonObject readiness = entry.value(QStringLiteral("readiness")).toObject();
    const bool remote = !remoteHost.isEmpty();
    const QString login = signInCommand(*agent, readiness, remote);
    if (readiness.value(QStringLiteral("state")).toString() != QStringLiteral("unknown") ||
        login.isEmpty())
        return {};
    QVariantMap value = facts(*agent, entry, remote);
    value.insert(QStringLiteral("phase"), QStringLiteral("detected"));
    value.insert(QStringLiteral("command"), login);
    value.insert(QStringLiteral("unconfirmed"), true);
    return dressed(value);
}

QVariantMap ready(const QJsonObject& entry) {
    const Agent* agent = find(entry.value(QStringLiteral("provider")).toString());
    if (agent == nullptr)
        return {};
    QVariantMap value = facts(*agent, entry, false);
    value.insert(QStringLiteral("phase"), QStringLiteral("ready"));
    return dressed(value);
}

QVariantList agents() {
    QVariantList result;
    for (const Agent& agent : table()) {
        const QString account = tr(agent.account);
        result.append(
            QVariantMap{{QStringLiteral("provider"), QString::fromLatin1(agent.provider)},
                        {QStringLiteral("name"), QString::fromLatin1(agent.name)},
                        {QStringLiteral("vendor"), QString::fromLatin1(agent.vendor)},
                        {QStringLiteral("needs"),
                         *agent.node ? QStringLiteral("Node.js · ") + account : account}});
    }
    return result;
}

} // namespace faifocode::install_guide
