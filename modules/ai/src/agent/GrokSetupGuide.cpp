#include "agent/GrokSetupGuide.h"
#include "agent/ProviderSetupGuide.h"

#include <QCoreApplication>
#include <QVariantList>

namespace faifocode::provider_setup {
namespace {
QString tr(const char* text) { return QCoreApplication::translate("ProviderSetupGuide", text); }
QVariantMap step(const QString& text, const QString& command = {}) {
    QVariantMap value{{"text", text}};
    if (!command.isEmpty())
        value.insert("command", command);
    return value;
}
} // namespace

QVariantMap grokGuide(const QJsonObject& provider, const QJsonObject& turnError,
                      const bool remote) {
    const auto readiness = provider.value("readiness").toObject();
    const bool fromTurn = !turnError.value("code").toString().isEmpty();
    const QString id = guideId("grok", fromTurn ? turnError.value("code").toString()
                                                : readiness.value("state").toString());
    const bool missing = id == "cli-missing";
    if (!missing && id != "signed-out" && id != "expired")
        return {};
    const QString name = QStringLiteral("Grok Build");
    const QString login =
        remote ? readiness.value("remote_login_command").toString("grok login --device-auth")
               : readiness.value("login_command").toString("grok login");
    const QString message =
        fromTurn ? turnError.value("message").toString() : readiness.value("message").toString();
    QVariantList steps;
    if (missing) {
        // Only FaifoEngine knows the tested version, so the command is its own.
        const QString install = readiness.value("install_command").toString();
        steps << step(tr("Install Grok Build on the machine running FaifoEngine. It needs "
                         "Node.js 20 or newer."),
                      install)
              << step(tr("For another install location, set FaifoEngine's --grok absolute path or "
                         "FAIFOCODE_GROK environment variable."));
    }
    steps << step(tr("Sign in on the machine running FaifoEngine with your SpaceXSI account."),
                  login)
          << step(tr(
                 "Using a SpaceXSI API key instead? Set XAI_API_KEY in FaifoEngine's environment. "
                 "FaifoCode does not store it."))
          << step(tr("Grok Build is subject to SpaceXSI's terms of service: "
                     "https://spacexsi.com/legal/terms-of-service"))
          << step(tr("Check again, then retry. Your message stays in the composer."));
    QVariantList details;
    if (missing)
        details.append(QVariant(QVariantList{
            tr("Looked for"), tr("--grok, FAIFOCODE_GROK, PATH and Grok's install folders")}));
    else
        details.append(QVariant(QVariantList{tr("Signed in"), tr("No")}));
    return {{"id", id},
            {"provider", "grok"},
            {"name", name},
            {"tone", "danger"},
            {"blocking", missing},
            {"composer", !fromTurn},
            {"title", missing ? tr("Grok Build isn't installed") : tr("Grok Build needs sign-in")},
            {"badge", missing ? tr("Not installed") : tr("Not signed in")},
            {"reason",
             missing ? tr("FaifoCode couldn't find Grok Build on the machine running FaifoEngine.")
                     : tr("Run %1 in a terminal on the machine running FaifoEngine, then retry. "
                          "Authentication belongs to Grok Build.")
                           .arg(login)},
            {"error", message.section('\n', 0, 0)},
            {"source", "FaifoCode"},
            {"primary", tr("Check again")},
            {"primaryAction", ""},
            {"secondary", tr("Use Codex instead")},
            {"secondaryAction", "switch:codex"},
            {"steps", steps},
            {"rows", details},
            {"still", tr("Run grok --version on FaifoEngine's machine. If it works there, check "
                         "--grok or restart FaifoEngine to refresh its environment.")},
            {"ready", tr("Grok Build is ready")}};
}
} // namespace faifocode::provider_setup
