#include "service/DaemonService.h"
#include "DaemonCredentialFile.h"
#include "DaemonPaths.h"
#include "OwnerOnlyAccess.h"
#include "providers/ClaudeAccountUsage.h"
#include "providers/ClaudeCredentials.h"

#include "cloud/CloudControlClient.h"
#include "ipc/LocalIpcServer.h"
#include "providers/AntigravityAdapter.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/CopilotAdapter.h"
#include "providers/CursorAdapter.h"
#include "providers/downloads/ToolManager.h"
#include "providers/updates/AgentUpdatePlan.h"
#include "providers/updates/AgentUpdater.h"
#include "runner/entry/RemoteJobEntry.h"
#include "runner/remote/RemoteJobsService.h"
#include "runtime/SessionHost.h"
#include "service/StoreUpdateIdle.h"
#include "storage/JournalSpace.h"
#include "storage/LocalJournal.h"
#include "storage/McpMediaStore.h"
#include "terminal/TerminalHost.h"

#include "ToolLocations.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>

#include <utility>

#if defined(Q_OS_UNIX)
#include <unistd.h>
#endif
#if defined(Q_OS_MACOS)
#include <cerrno>
#include <sys/acl.h>
#endif

namespace faifocode::daemon {
namespace {

constexpr QFileDevice::Permissions ownerFile = QFileDevice::ReadOwner | QFileDevice::WriteOwner;

#if defined(Q_OS_UNIX)
bool restrictDirectory(const QString& path) {
    return QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                           QFileDevice::ExeOwner);
}
#endif

#if defined(Q_OS_MACOS)
// An access-control entry such as "everyone allow read", inherited from a parent directory,
// grants what the owner-only mode bits deny. Daemon state must carry none.
// An ACL that cannot be read (for example behind "deny readsecurity") counts as present: the
// owner can still replace it, and a credential under it is not known to be private.
bool hasExtendedAcl(const QString& path) {
    const QByteArray native = QFile::encodeName(path);
    errno = 0;
    acl_t acl = acl_get_link_np(native.constData(), ACL_TYPE_EXTENDED);
    if (acl == nullptr) {
        const int error = errno;
        return error != ENOENT && error != EOPNOTSUPP;
    }
    acl_entry_t entry = nullptr;
    const bool any = acl_get_entry(acl, ACL_FIRST_ENTRY, &entry) == 0;
    acl_free(acl);
    return any;
}

bool removeExtendedAcl(const QString& path) {
    if (!hasExtendedAcl(path))
        return true;
    acl_t empty = acl_init(0);
    if (empty == nullptr)
        return false;
    const bool removed =
        acl_set_link_np(QFile::encodeName(path).constData(), ACL_TYPE_EXTENDED, empty) == 0;
    acl_free(empty);
    return removed && !hasExtendedAcl(path);
}

// Media and its references were written before the state directory lost its inheritable
// entries, so each one may still carry them. Links are neither followed nor descended.
bool removeExtendedAclsBelow(const QString& directory) {
    const QFileInfo root(directory);
    if (root.isSymLink() || !root.isDir())
        return true;
    if (!removeExtendedAcl(directory))
        return false;
    QDirIterator entries(directory,
                         QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                         QDirIterator::Subdirectories);
    while (entries.hasNext()) {
        if (!removeExtendedAcl(entries.next()))
            return false;
    }
    return true;
}
#endif

} // namespace

DaemonService::DaemonService(DaemonConfiguration configuration, QObject* parent)
    : QObject(parent), configuration_(std::move(configuration)) {}

DaemonService::~DaemonService() {
    // Provider callbacks capture SessionHost and, for queries, LocalIpcServer.
    // Drain them while both owners are still alive instead of relying on the
    // reverse member-destruction order.
    if (adapter_) {
        adapter_->stop();
    }
    if (claude_) {
        claude_->stop();
    }
    if (cursor_) {
        cursor_->stop();
    }
    if (copilot_) {
        copilot_->stop();
    }
    if (antigravity_) {
        antigravity_->stop();
    }
    storeUpdate_.reset();
    ipc_.reset();
    tools_.reset();
    terminals_.reset();
    if (host_)
        host_->setRemoteJobs(nullptr);
    remoteJobs_.reset();
    cloud_.reset();
    host_.reset();
    antigravity_.reset();
    copilot_.reset();
    cursor_.reset();
    claude_.reset();
    adapter_.reset();
    journal_.reset();
}

bool DaemonService::start() {
    const QFileInfo stateInfo(configuration_.statePath);
    const QFileInfo tokenInfo(configuration_.tokenPath);
    if (!QDir().mkpath(stateInfo.absolutePath()) || !QDir().mkpath(tokenInfo.absolutePath())) {
        error_ = QStringLiteral("Unable to create FaifoEngine state directory.");
        return false;
    }
#if defined(Q_OS_UNIX)
    // The journal and the credential live here; a directory others can enter or write is not
    // a place to keep or replace them.
    if (!restrictDirectory(stateInfo.absolutePath()) ||
        !restrictDirectory(tokenInfo.absolutePath())) {
        error_ = QStringLiteral("Unable to restrict FaifoEngine state directory to its owner.");
        return false;
    }
#endif
#if defined(Q_OS_WIN)
    // Mode bits do not exist here: replace the directory's access list with the current user
    // alone and make everything created below inherit it (journal, WAL/SHM, token, media).
    if (!remote::restrictToCurrentUser(stateInfo.absolutePath(), true, &error_) ||
        !remote::restrictToCurrentUser(tokenInfo.absolutePath(), true, &error_)) {
        error_ = QStringLiteral("Unable to restrict FaifoEngine state directory to its owner.");
        return false;
    }
#endif
#if defined(Q_OS_MACOS)
    // Before anything is created here, so new files inherit no entries. A linked directory is
    // handled at its target, which is where new files take their entries from.
    if (!removeExtendedAcl(QFileInfo(stateInfo.absolutePath()).canonicalFilePath()) ||
        !removeExtendedAcl(QFileInfo(tokenInfo.absolutePath()).canonicalFilePath())) {
        error_ = QStringLiteral("Unable to remove access-control entries from FaifoEngine state.");
        return false;
    }
#endif
    // One daemon per journal: the startup compaction below replaces the file, which must not
    // happen under another daemon's open connection. A daemon being replaced may still be
    // closing.
    journalLock_ = std::make_unique<QLockFile>(configuration_.statePath + QStringLiteral(".lock"));
    if (!journalLock_->tryLock(5'000)) {
        error_ = QStringLiteral("Another FaifoEngine uses this journal.");
        journalLock_.reset();
        return false;
    }
    // Only the daemon that owns the journal may replace the credential a running one serves.
    const QByteArray token = loadOrCreateToken();
    if (token.isEmpty()) {
        return false;
    }
    compactJournal();
    journal_ = std::make_unique<LocalJournal>(configuration_.statePath);
    if (!journal_->isOpen()) {
        error_ = journal_->errorString();
        return false;
    }
#if defined(Q_OS_UNIX)
    if (!QFile::setPermissions(configuration_.statePath, ownerFile)) {
        error_ = QStringLiteral("Unable to protect the FaifoEngine journal.");
        return false;
    }
    // WAL mode keeps recent transcript pages in sidecar files created with the process umask.
    for (const QString& suffix : {QStringLiteral("-wal"), QStringLiteral("-shm")}) {
        const QString sidecar = configuration_.statePath + suffix;
        if (QFileInfo::exists(sidecar) && !QFile::setPermissions(sidecar, ownerFile)) {
            error_ = QStringLiteral("Unable to protect the FaifoEngine journal.");
            return false;
        }
    }
#endif
#if defined(Q_OS_MACOS)
    bool journalAclRemoved = removeExtendedAcl(configuration_.statePath);
    for (const QString& suffix : {QStringLiteral("-wal"), QStringLiteral("-shm")})
        journalAclRemoved =
            journalAclRemoved && removeExtendedAcl(configuration_.statePath + suffix);
    if (!journalAclRemoved ||
        !removeExtendedAclsBelow(McpMediaStore::directoryForJournal(configuration_.statePath))) {
        error_ = QStringLiteral("Unable to remove access-control entries from FaifoEngine state.");
        return false;
    }
#endif
    adapter_ = std::make_unique<CodexAdapter>(configuration_.codexExecutable);
    claudeCredentials_ = std::make_unique<ClaudeCredentials>(
        ClaudeCredentials::keychainStorage(QFileInfo(configuration_.statePath).absoluteFilePath()));
    auto* accountUsage = new ClaudeAccountUsage(
        ClaudeCredentials::keychainStorage(QFileInfo(configuration_.statePath).absoluteFilePath() +
                                           "#admin-analytics"),
        claudeCredentials_.get());
    claudeCredentials_->setAccountUsage(accountUsage);
    // Before the Claude adapter looks for its sidecar: a dev build may have updated it.
    const bool agentUpdates = agent_updates::enabled(QProcessEnvironment::systemEnvironment());
    const QString sidecarRoot =
        QDir(stateInfo.absolutePath()).filePath(QStringLiteral("agent-updates/claude-sidecar"));
    downloads::ToolManager::Options toolOptions;
    toolOptions.root = QDir(stateInfo.absolutePath()).filePath(QStringLiteral("agent-tools"));
    toolOptions.list = downloads::builtInToolList();
    toolOptions.developmentBuild = agent_updates::compiledIn();
    toolOptions.enableOverride = qEnvironmentVariable("FAIFOCODE_AGENT_DOWNLOADS");
    toolOptions.missingRequirement = [](const QString& agent) {
        return agent == QStringLiteral("claude") ? ClaudeAdapter::downloadRequirement() : QString();
    };
    toolOptions.held = [this] { return host_ && host_->heldForUpdate(); };
    tools_ = std::make_unique<downloads::ToolManager>(std::move(toolOptions));
    // A sidecar or executable named by hand is the user's own choice and is left as it is.
    const bool packagedClaude = configuration_.claudeExecutable.isEmpty() &&
                                qEnvironmentVariableIsEmpty("FAIFOCODE_CLAUDE_SIDECAR");
    const bool claudeDownloads = packagedClaude && tools_->enabled(QStringLiteral("claude"));
    // An updated sidecar copy would bring its own Claude; downloads replace that.
    if (agentUpdates && !claudeDownloads)
        agent_updates::setUpdatedSidecarRoot(sidecarRoot);
    claude_ = std::make_unique<ClaudeAdapter>(configuration_.claudeExecutable);
    claude_->setCredentials(claudeCredentials_.get());
    if (claudeDownloads)
        claude_->setDownloads(tools_.get());
    cursor_ = std::make_unique<CursorAdapter>(configuration_.cursorExecutable);
    copilot_ = std::make_unique<CopilotAdapter>(configuration_.copilotExecutable);
    antigravity_ = std::make_unique<AntigravityAdapter>(configuration_.antigravityExecutable);
    host_ = std::make_unique<SessionHost>(
        journal_.get(), adapter_.get(),
        QList<ProviderAdapter*>{claude_.get(), cursor_.get(), copilot_.get(), antigravity_.get()});
    host_->setClaudeAccountUsage(accountUsage);
    connect(claudeCredentials_.get(), &ClaudeCredentials::changed, host_.get(),
            [host = host_.get()] { host->forgetProviderFailure(QStringLiteral("claude")); });
    cloud_ = std::make_unique<CloudControlClient>(journal_.get(), host_.get());
    ipc_ = std::make_unique<LocalIpcServer>(host_.get(), configuration_.socketName, token,
                                            cloud_.get());
    ipc_->setClaudeCredentials(claudeCredentials_.get());
    ipc_->setAgentTools(tools_.get());
#if defined(Q_OS_LINUX)
    terminals_ = std::make_unique<terminal::TerminalHost>(
        [journal = journal_.get()] { return journal->worktreePaths(); });
    ipc_->setTerminals(terminals_.get());
#endif
    ipc_->setHostKeyFingerprint([cloud = cloud_.get()] {
        QString error;
        const QString fingerprint = cloud->hostKeyFingerprint(&error);
        // Without it an SSH client cannot name this machine and refuses the hello: say why.
        if (fingerprint.isEmpty())
            qWarning("host identity: key set unavailable, daemon.hello names no fingerprint: %s",
                     qPrintable(error.isEmpty() ? QStringLiteral("unknown error") : error));
        return fingerprint;
    });
    connect(ipc_.get(), &LocalIpcServer::shutdownRequested, QCoreApplication::instance(),
            &QCoreApplication::quit, Qt::QueuedConnection);
    if (!ipc_->listen()) {
        error_ = QStringLiteral("Unable to listen on the FaifoEngine endpoint: %1")
                     .arg(ipc_->errorString());
        return false;
    }
    storeUpdate_ = createStoreUpdateIdle(ipc_.get(), host_.get());
    // ADR 0027: agents reach this endpoint through `faifoengine --mcp-agents`.
    host_->setAgentEndpoint(ipc_->fullServerName(), QCoreApplication::applicationFilePath());
    // Remote jobs resume and take runner messages before the Relay socket first opens.
    remoteJobs_ = std::make_unique<runner::remote::RemoteJobsService>(
        journal_->backgroundTasks(), *cloud_, stateInfo.absolutePath());
    remoteJobs_->start();
    if (agentUpdates) {
        agent_updates::AgentUpdater::Options options;
        // An explicit path is the user's own choice of CLI: it is left as it is.
        if (configuration_.codexExecutable.isEmpty())
            options.clis.append({QStringLiteral("codex"), QStringLiteral("@openai/codex"),
                                 [codex = adapter_.get()] { return codex->executable(); }});
        if (configuration_.cursorExecutable.isEmpty())
            options.clis.append({QStringLiteral("cursor"),
                                 {},
                                 {},
                                 {QStringLiteral("update")},
                                 // `agent` may be Grok Build.
                                 [cursor = cursor_.get()](auto done) {
                                     cursor->resolveUpdatable(std::move(done));
                                 }});
        if (configuration_.copilotExecutable.isEmpty())
            options.clis.append({QStringLiteral("copilot"), QStringLiteral("@github/copilot"),
                                 [copilot = copilot_.get()] { return copilot->executable(); }});
        if (configuration_.antigravityExecutable.isEmpty())
            options.clis.append(
                {QStringLiteral("antigravity"),
                 {},
                 [antigravity = antigravity_.get()] { return antigravity->executable(); },
                 {QStringLiteral("update")}});
        if (packagedClaude && !claudeDownloads) {
            options.bundledSidecar = &ClaudeAdapter::findBundledExecutable;
            options.sidecarRoot = sidecarRoot;
            options.sidecarUpdated = [claude = claude_.get()] { claude->rediscoverExecutable(); };
            options.runningSidecar = [claude = claude_.get()] { return claude->runningSidecar(); };
            options.restartSidecar = [claude = claude_.get(), host = host_.get()] {
                claude->rediscoverExecutable();
                return host->mayReloadProvider(QStringLiteral("claude")) &&
                       claude->restartForUpdatedSidecar();
            };
        }
        options.busy = [host = host_.get()] {
            // Nothing is installed while Windows replaces the package.
            return host->heldForUpdate() || host->hasActiveSessions();
        };
        options.findTool = [](const QString& name) { return tool_locations::findTool(name); };
        agentUpdates_ = std::make_unique<agent_updates::AgentUpdater>(std::move(options));
        agentUpdates_->start();
        qInfo("agent updates: on (dev build)");
    }
    host_->setRemoteJobs(&remoteJobs_->entry());
    if (claudeDownloads)
        followDownloadedClaude();
    tools_->start();
    cloud_->start();
    spaceTimer_ = new QTimer(this);
    spaceTimer_->setInterval(reclaimIntervalMs);
    connect(spaceTimer_, &QTimer::timeout, this, &DaemonService::reclaimJournalSpace);
    spaceTimer_->start();
    return true;
}

void DaemonService::compactJournal() {
    const auto megabytes = [](const qint64 bytes) { return double(bytes) / (1024.0 * 1024.0); };
    const auto result = journal_space::migrateToIncrementalVacuum(configuration_.statePath);
    switch (result.outcome) {
    case journal_space::Migration::NotNeeded:
        return;
    case journal_space::Migration::Migrated:
        qInfo("journal: compacted %.0f MB to %.0f MB; free pages are now reclaimed while idle",
              megabytes(result.before.pageCount * result.before.pageSize),
              megabytes(result.after.pageCount * result.after.pageSize));
        return;
    case journal_space::Migration::Deferred:
    case journal_space::Migration::Failed:
        // The journal keeps working as it was; the next start tries again.
        qWarning("journal: compaction %s: %s",
                 result.outcome == journal_space::Migration::Deferred ? "deferred" : "failed",
                 qPrintable(result.error));
        return;
    }
}

void DaemonService::followDownloadedClaude() {
    // A sidecar keeps the copy it started from until it is idle.
    const auto restartWhenIdle = [this] {
        if (host_->mayReloadProvider(QStringLiteral("claude")))
            claude_->restartForUpdatedSidecar();
    };
    connect(tools_.get(), &downloads::ToolManager::changed, this,
            [this, restartWhenIdle, last = QString()](const QString& agent) mutable {
                if (agent != QStringLiteral("claude"))
                    return;
                const QString state = tools_->status(agent).state;
                if (state == last)
                    return; // Progress only.
                last = state;
                host_->forgetProviderFailure(agent);
                restartWhenIdle();
            });
    auto* timer = new QTimer(this);
    timer->setInterval(10'000);
    connect(timer, &QTimer::timeout, this, restartWhenIdle);
    timer->start();
}

void DaemonService::reclaimJournalSpace() {
    if (!journal_ || (host_ && host_->hasActiveSessions()))
        return;
    if (!journal_->pruneAcknowledgedEvents())
        qWarning("journal: acknowledged delivery GC failed: %s",
                 qPrintable(journal_->errorString()));
    if (!journal_->purgeExpiredAttachments())
        qWarning("journal: staged attachment GC failed: %s", qPrintable(journal_->errorString()));
    if (!journal_->pruneRetention())
        qWarning("journal: retention maintenance failed: %s", qPrintable(journal_->errorString()));
    journal_->reclaimFreePages(reclaimBatchPages);
    const auto changed = journal_->pruneConfiguredReplayDetails(QDateTime::currentDateTimeUtc());
    const bool expired = host_ && host_->expireArchivedSessions(QDateTime::currentDateTimeUtc());
    if ((changed && *changed > 0) || expired)
        journal_->reclaimFreePages(reclaimBatchPages);
}

QString DaemonService::errorString() const { return error_; }

DaemonConfiguration DaemonService::defaultConfiguration() {
    return {remote::DaemonPaths::state(),
            remote::DaemonPaths::token(),
            remote::DaemonPaths::socket(),
            {},
            {},
            {},
            {}};
}

QByteArray DaemonService::loadOrCreateToken() {
#if defined(Q_OS_MACOS)
    // A credential that carried an entry granting others access may already be known to them:
    // replace it rather than trust it. Desktop reads the file again on every connection.
    // Not even its type is checked: a denied "readsecurity" makes stat fail too.
    if (hasExtendedAcl(configuration_.tokenPath) && !QFile::remove(configuration_.tokenPath)) {
        error_ = QStringLiteral("Unable to replace the exposed FaifoEngine credential.");
        return {};
    }
#endif
    const QFileInfo existing(configuration_.tokenPath);
    if (existing.exists() || existing.isSymLink())
        return remote::readLocalDaemonCredential(configuration_.tokenPath, &error_);

    QByteArray random(32, Qt::Uninitialized);
    for (qsizetype offset = 0; offset < random.size(); offset += 4) {
        const quint32 value = QRandomGenerator::system()->generate();
        const qsizetype count = qMin<qsizetype>(4, random.size() - offset);
        for (qsizetype byte = 0; byte < count; ++byte) {
            random[offset + byte] = static_cast<char>((value >> (byte * 8)) & 0xffU);
        }
    }
    const QByteArray token =
        random.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    QSaveFile file(configuration_.tokenPath);
    // Restrict the temporary file before the token is written, not after it is renamed in.
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(ownerFile) ||
        file.write(token) != token.size() || !file.commit() ||
        !QFile::setPermissions(configuration_.tokenPath, ownerFile)) {
        error_ = QStringLiteral("Unable to create the FaifoEngine credential.");
        return {};
    }
    return token;
}

} // namespace faifocode::daemon
