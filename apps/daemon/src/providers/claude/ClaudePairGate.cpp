#include "providers/claude/ClaudePairGate.h"

#include "providers/CliDiscovery.h"

#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QProcess>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

namespace faifocode::daemon::claude {
namespace {

constexpr int nodeProbeTimeoutMs = 10'000;

bool hasNpm() {
#if defined(Q_OS_WIN)
    const QStringList wellKnown;
#else
    const QStringList wellKnown{QStringLiteral("/opt/homebrew/bin/npm"),
                                QStringLiteral("/usr/local/bin/npm")};
#endif
    // The bare name on Windows too: the lookup adds the extensions, so `npm.cmd` finds nothing.
    return !cli_discovery::findOnPath(cli_discovery::systemDiscoveryContext(),
                                      QStringLiteral("npm"), wellKnown)
                .isEmpty();
}

bool tooOld(const QString& version) {
    const compat::Version parsed = compat::parseVersion(version);
    return parsed.isValid() &&
           compat::compare(parsed, compat::parseVersion(QStringLiteral("%1.0.0").arg(
                                       PairGate::sidecarNodeMajor))) < 0;
}

} // namespace

QString Snapshot::problem() const {
    // Installing Node does not help a system with no tested pair.
    if (nodeMissing && folders.state != State::Unsupported)
        return nodeFound.isEmpty()
                   ? QStringLiteral("Claude needs Node.js %1 or later, and none was found.")
                         .arg(PairGate::sidecarNodeMajor)
                   : QStringLiteral("Claude needs Node.js %1 or later; found %2.")
                         .arg(PairGate::sidecarNodeMajor)
                         .arg(nodeFound);
    switch (folders.state) {
    case State::Ready:
    case State::ReadyOlder:
        return {};
    case State::Missing:
        return QStringLiteral("Claude is not installed.");
    case State::Incomplete:
        return QStringLiteral("The Claude install is incomplete: %1.").arg(folders.detail);
    case State::Mismatch:
        return QStringLiteral("The Claude install differs from the tested files: %1.")
            .arg(folders.detail);
    case State::Outdated:
        return QStringLiteral("The installed Claude is older than FaifoCode supports.");
    case State::Unsupported:
        break;
    }
    return QStringLiteral("Claude is not installed: FaifoCode has not been tested with it on "
                          "this system.");
}

PairGate::PairGate(QObject* parent) : QObject(parent), home_(QDir::homePath()) {}

void PairGate::configure(PairList list, const QString& home, const QString& platform) {
    list_ = std::move(list);
    home_ = home;
    if (!platform.isEmpty())
        platform_ = platform;
}

void PairGate::check(const QString& node, std::function<void(const Snapshot&)> done) {
    Snapshot snapshot;
    const QFileInfo info(node);
    if (!info.isFile()) {
        snapshot.nodeMissing = true;
        inspectFolders(snapshot, std::move(done));
        return;
    }
    const QDateTime modified = info.lastModified();
    const auto finish = [this, done = std::move(done)](Snapshot result, const QString& version) {
        result.nodeMissing = tooOld(version);
        if (result.nodeMissing)
            result.nodeFound = version;
        inspectFolders(result, done);
    };
    if (const NodeVersion known = nodes_.value(node); known.modified == modified) {
        finish(snapshot, known.version);
        return;
    }
    auto* probe = new QProcess(this);
    const auto answered = [this, probe, node, modified, snapshot, finish] {
        probe->disconnect(this);
        QString version = QString::fromUtf8(probe->readAllStandardOutput()).trimmed();
        version.remove(0, version.startsWith(QLatin1Char('v')) ? 1 : 0);
        // A probe that could not tell does not stop Claude: the sidecar's own start would.
        if (!version.isEmpty())
            nodes_.insert(node, {modified, version});
        probe->deleteLater();
        finish(snapshot, version);
    };
    connect(probe, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, answered);
    connect(probe, &QProcess::errorOccurred, this, [answered](const QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            answered();
    });
    QTimer::singleShot(nodeProbeTimeoutMs, probe, [probe] { probe->kill(); });
    probe->start(node, {QStringLiteral("--version")});
}

void PairGate::inspectFolders(Snapshot snapshot, std::function<void(const Snapshot&)> done) {
    auto* watcher = new QFutureWatcher<Inspection>(this);
    connect(watcher, &QFutureWatcherBase::finished, this,
            [this, watcher, snapshot, done = std::move(done)]() mutable {
                snapshot.folders = watcher->result();
                watcher->deleteLater();
                if (!snapshot.canRun() || snapshot.folders.state != State::Ready)
                    snapshot.npmFound = npmLookup_ ? npmLookup_() : hasNpm();
                done(snapshot);
            });
    watcher->setFuture(
        QtConcurrent::run([list = list_, home = home_, platform = platform_, digests = digests_] {
            return inspect(list, home, platform, *digests);
        }));
}

compat::Runtime runtimeFor(compat::Runtime runtime, const Snapshot& snapshot) {
    const Inspection& folders = snapshot.folders;
    const Install selected = folders.selected();
#if defined(Q_OS_WIN)
    constexpr bool windows = true;
#else
    constexpr bool windows = false;
#endif
    // Neither Node nor npm is asked for where there is nothing to install.
    const bool supported = folders.state != State::Unsupported;
    const bool nodeMissing = snapshot.nodeMissing && supported;
    const QString state = nodeMissing ? QStringLiteral("node_missing") : stateName(folders.state);
    runtime.message = snapshot.problem();
    runtime.components = {};
    runtime.version.clear();
    runtime.executable.clear();
    runtime.newestTested = folders.sdk;
    if (selected.isValid()) {
        runtime.executable = selected.program;
        runtime.version = selected.sdk;
        runtime.components.insert(QStringLiteral("sdk"), selected.sdk);
        runtime.components.insert(QStringLiteral("claude_code"), selected.claudeCode);
        runtime.againstTested =
            selected.sdk == folders.sdk ? QStringLiteral("same") : QStringLiteral("older");
    }
    if (snapshot.canRun())
        runtime.status = compat::SupportStatus::Supported;
    else if (nodeMissing)
        runtime.status = compat::SupportStatus::Unknown;
    else if (folders.state == State::Missing || folders.state == State::Unsupported)
        runtime.status = compat::SupportStatus::Missing;
    else if (folders.state == State::Outdated)
        runtime.status = compat::SupportStatus::Outdated;
    else
        runtime.status = compat::SupportStatus::Unknown;

    runtime.pair = {{QStringLiteral("source"), QStringLiteral("user")},
                    {QStringLiteral("state"), state},
                    {QStringLiteral("folder"), QDir::toNativeSeparators(folders.folder)},
                    {QStringLiteral("sdk_version"), folders.sdk},
                    {QStringLiteral("claude_code_version"), folders.claudeCode}};
    if (!folders.unusedFolders.isEmpty()) {
        QJsonArray unused;
        for (const QString& folder : folders.unusedFolders)
            unused.append(QDir::toNativeSeparators(folder));
        runtime.pair.insert(QStringLiteral("unused_folders"), unused);
    }
    if (nodeMissing) {
        runtime.pair.insert(QStringLiteral("node_minimum"),
                            QString::number(PairGate::sidecarNodeMajor));
        if (!snapshot.nodeFound.isEmpty())
            runtime.pair.insert(QStringLiteral("node_found"), snapshot.nodeFound);
    }
    if (state != QStringLiteral("ready") && supported)
        runtime.pair.insert(QStringLiteral("npm_found"), snapshot.npmFound);

    runtime.commands = {};
    if (!supported)
        return runtime;
    const QString install = installCommand(folders.folder, folders.sdk, windows);
    runtime.commands.insert(QStringLiteral("install_command"), install);
    // `npm install` does not restore a changed or missing file: the package is removed first.
    const QString repair =
        folders.broken ? repairCommand(folders.folder, folders.sdk, windows) : QString();
    if (folders.broken)
        runtime.commands.insert(QStringLiteral("repair_command"), repair);
    if (folders.state == State::ReadyOlder || folders.state == State::Outdated) {
        runtime.updateCommand = folders.broken ? repair : install;
        runtime.commands.insert(QStringLiteral("update_command"), runtime.updateCommand);
    }
    if (selected.isValid())
        runtime.commands.insert(QStringLiteral("login_command"),
                                loginCommand(selected.program, windows));
    return runtime;
}

} // namespace faifocode::daemon::claude
