#include "agents/AgentMcpServer.h"
#include "cloud/CloudControlClient.h"
#include "cloud/OpenSslProvider.h"
#include "platform/ProcessTree.h"
#include "providers/ProgramLaunch.h"
#include "providers/updates/AgentUpdatePlan.h"
#include "service/DaemonApplication.h"
#include "service/DaemonService.h"
#include "service/EngineLog.h"
#include "service/SecureTransport.h"
#include "service/UnixSignals.h"
#include "service/WindowsShutdown.h"

#include "FaifoCodeBuildIdentity.h"
#include "FaifoCodeProductVersion.h"
#include "ToolLocations.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSslSocket>
#include <QTextStream>

#include <utility>

#if defined(Q_OS_UNIX)
#include <sys/stat.h>
#endif

using namespace faifocode::daemon;

int main(int argc, char* argv[]) {
    // Before anything starts a process: a broken CLI file must fail, not wait on a dialog.
    faifocode::daemon::returnLaunchFailuresToCaller();
#if defined(Q_OS_UNIX)
    // Everything the daemon creates (journal, SQLite WAL/SHM, token, credentials, attachment
    // staging) holds transcripts or secrets. Owner-only from creation, not chmod afterwards.
    ::umask(077);
#endif
    // Started from the Finder or a desktop launcher, PATH lacks where a terminal finds the
    // provider CLIs (Homebrew, nvm and other Node version managers).
    faifocode::tool_locations::addToolDirectoriesToPath();
    faifocode::control_crypto::keepDefaultProviderLoaded();
    DaemonApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("faifoengine"));
    QCoreApplication::setApplicationVersion(QStringLiteral(FAIFOCODE_PRODUCT_VERSION));
    QCoreApplication::setOrganizationDomain(QStringLiteral("ketsuite.com"));
    QCoreApplication::setOrganizationName(QStringLiteral("Ketsuite"));
    DaemonApplication::addBundledPluginPath();

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("FaifoEngine, the FaifoCode agent service"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOptions(
        {{{QStringLiteral("s"), QStringLiteral("socket")},
          QStringLiteral("Local socket name or path."),
          QStringLiteral("name")},
         {QStringLiteral("state"), QStringLiteral("SQLite journal path."), QStringLiteral("path")},
         {QStringLiteral("token-file"), QStringLiteral("Local credential path."),
          QStringLiteral("path")},
         {QStringLiteral("codex"), QStringLiteral("Codex executable path."),
          QStringLiteral("path")},
         {QStringLiteral("claude"), QStringLiteral("Claude Agent SDK sidecar path."),
          QStringLiteral("path")},
         {QStringLiteral("cursor"), QStringLiteral("Cursor CLI (`agent`) executable path."),
          QStringLiteral("path")},
         {QStringLiteral("grok"), QStringLiteral("Grok Build CLI executable path."),
          QStringLiteral("path")},
         {QStringLiteral("copilot"), QStringLiteral("GitHub Copilot CLI executable path."),
          QStringLiteral("path")},
         {QStringLiteral("antigravity"),
          QStringLiteral("Google Antigravity CLI (`agy`) executable path."),
          QStringLiteral("path")},
         {QStringLiteral("check-runtime"),
          QStringLiteral("Verify that required bundled Qt plugins can be loaded.")},
         {QStringLiteral("build-info"),
          QStringLiteral("Print the version, source revision and relay this build uses.")},
         {QStringLiteral("mcp-agents"),
          QStringLiteral("Serve one conversation's faifocode_agents MCP tools on stdio.")}});
    parser.process(application);

    // ADR 0027: a provider launches this mode as the conversation's agent messaging server.
    if (parser.isSet(QStringLiteral("mcp-agents")))
        return agent_mcp::run();

    if (parser.isSet(QStringLiteral("build-info"))) {
        const QJsonObject info{
            {QStringLiteral("product_version"), QStringLiteral(FAIFOCODE_PRODUCT_VERSION)},
            {QStringLiteral("build_revision"), QStringLiteral(FAIFOCODE_BUILD_REVISION)},
            {QStringLiteral("control_url"), CloudControlClient::configuredControlUrl().toString()},
#if defined(FAIFOCODE_REMOTE_DEMO_AVAILABLE)
            {QStringLiteral("control_url_overridable"), true},
#else
            {QStringLiteral("control_url_overridable"), false},
#endif
            // Dev builds only: whether the daemon updates provider CLIs and the Claude sidecar.
            {QStringLiteral("agent_updates"), agent_updates::compiledIn()},
        };
        QTextStream(stdout) << QJsonDocument(info).toJson(QJsonDocument::Compact) << '\n';
        return 0;
    }

    if (parser.isSet(QStringLiteral("check-runtime"))) {
        if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"))) {
            QTextStream(stderr) << "FaifoEngine runtime check failed: QSQLITE is unavailable.\n";
            return 1;
        }
        QTextStream(stdout) << "faifoengine runtime ok\n";
        // Reported, not required: a daemon used only over SSH works without TLS. Callers compare
        // standard output, so this goes to standard error.
        QTextStream(stderr) << "TLS "
                            << (QSslSocket::supportsSsl()
                                    ? QSslSocket::activeBackend() + QStringLiteral(": ") +
                                          QSslSocket::sslLibraryVersionString()
                                    : QStringLiteral("unavailable"))
                            << '\n';
        return 0;
    }

    engine_log::install();
    // Before anything starts, while no work depends on this process (SecureTransport.h).
    if (!secure_transport::load())
        secure_transport::recover(argv);

    DaemonConfiguration configuration = DaemonService::defaultConfiguration();
    if (parser.isSet(QStringLiteral("socket"))) {
        configuration.socketName = parser.value(QStringLiteral("socket"));
    }
    if (parser.isSet(QStringLiteral("state"))) {
        configuration.statePath = parser.value(QStringLiteral("state"));
    }
    if (parser.isSet(QStringLiteral("token-file"))) {
        configuration.tokenPath = parser.value(QStringLiteral("token-file"));
    }
    if (parser.isSet(QStringLiteral("codex"))) {
        configuration.codexExecutable = parser.value(QStringLiteral("codex"));
    }
    if (parser.isSet(QStringLiteral("claude"))) {
        configuration.claudeExecutable = parser.value(QStringLiteral("claude"));
    }
    if (parser.isSet(QStringLiteral("cursor"))) {
        configuration.cursorExecutable = parser.value(QStringLiteral("cursor"));
    }
    if (parser.isSet(QStringLiteral("grok"))) {
        configuration.grokExecutable = parser.value(QStringLiteral("grok"));
    }
    if (parser.isSet(QStringLiteral("copilot"))) {
        configuration.copilotExecutable = parser.value(QStringLiteral("copilot"));
    }
    if (parser.isSet(QStringLiteral("antigravity"))) {
        configuration.antigravityExecutable = parser.value(QStringLiteral("antigravity"));
    }

    // One line a support log can be matched to a build and a relay by.
    qInfo("faifoengine %s (%s) relay %s", FAIFOCODE_PRODUCT_VERSION, FAIFOCODE_BUILD_REVISION,
          qUtf8Printable(CloudControlClient::configuredControlUrl().toString()));
#if defined(Q_OS_UNIX)
    UnixSignals shutdownSignals;
    if (!shutdownSignals.isReady()) {
        qCritical("Unable to install FaifoEngine shutdown handlers.");
        return 1;
    }
#endif
#if defined(Q_OS_WIN)
    WindowsShutdown shutdownSignals;
    if (!shutdownSignals.isReady()) {
        qCritical("Unable to install FaifoEngine shutdown handlers.");
        return 1;
    }
    // Provider processes and their helpers must not outlive the daemon, even when it is killed.
    QString confinementError;
    if (!confineDaemonProcessTree(&confinementError))
        qWarning("%s", qUtf8Printable(confinementError));
#endif
    DaemonService service(std::move(configuration));
    if (!service.start()) {
        qCritical("FaifoEngine failed to start: %s", qUtf8Printable(service.errorString()));
        return 1;
    }
    return application.exec();
}
