#include "providers/downloads/ToolManager.h"

#include "providers/downloads/ToolManagerState.h"

#include "providers/downloads/ToolFetch.h"
#include "providers/downloads/ToolInstall.h"

#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLockFile>
#include <QStorageInfo>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QtConcurrentRun>

namespace faifocode::daemon::downloads {
namespace {

// The list's files were refused: fetching them again by itself would give the same answer.
bool refused(const Failure failure) {
    return failure == Failure::Mismatch || failure == Failure::Archive ||
           failure == Failure::Version || failure == Failure::Blocked || failure == Failure::NoExec;
}

} // namespace

QJsonObject ToolStatus::toJson() const {
    QJsonObject object{{QStringLiteral("agent"), agent},
                       {QStringLiteral("state"), state},
                       {QStringLiteral("enabled"), enabled},
                       {QStringLiteral("consented"), consented},
                       {QStringLiteral("version"), version},
                       {QStringLiteral("listed_version"), listedVersion},
                       {QStringLiteral("previous_version"), previousVersion},
                       {QStringLiteral("updating"), updating},
                       {QStringLiteral("received_bytes"), receivedBytes},
                       {QStringLiteral("total_bytes"), totalBytes},
                       {QStringLiteral("host"), host},
                       {QStringLiteral("vendor"), vendor},
                       {QStringLiteral("terms_url"), termsUrl}};
    if (totalBytes > 0)
        object.insert(QStringLiteral("percent"),
                      static_cast<int>(receivedBytes * 100 / totalBytes));
    if (!failure.isEmpty()) {
        object.insert(QStringLiteral("error_code"), failure);
        object.insert(QStringLiteral("error_message"), message);
    }
    return object;
}

ToolManager::ToolManager(Options options, QObject* parent)
    : QObject(parent), options_(std::move(options)), store_(options_.root),
      closing_(std::make_shared<std::atomic_bool>(false)) {
    if (!options_.freeSpace)
        options_.freeSpace = [](const QString& path) {
            return QStorageInfo(path).bytesAvailable();
        };
    holdTimer_ = new QTimer(this);
    holdTimer_->setInterval(options_.pollMs);
    connect(holdTimer_, &QTimer::timeout, this, &ToolManager::checkHold);
}

ToolManager::~ToolManager() {
    closing_->store(true);
    for (const auto& job : std::as_const(jobs_))
        job->cancelled->store(true);
    // Workers read only what they were given and stop at their next entry.
    for (auto* watcher : findChildren<QFutureWatcherBase*>())
        watcher->waitForFinished();
}

QStringList ToolManager::agents() const { return options_.list.agents.keys(); }

bool ToolManager::enabled(const QString& agent) const {
    return downloadEnabled(options_.list, agent, options_.host, options_.enableOverride,
                           options_.developmentBuild);
}

Layout ToolManager::target(const QString& agent) const {
    return layoutOf(agent, options_.list.agents.value(agent).current, options_.host);
}

Layout ToolManager::layoutFor(const QString& agent, const Copy& copy) const {
    const AgentEntry entry = options_.list.agents.value(agent);
    for (const Release& release : QList<Release>{entry.current} + entry.alsoSupported) {
        const Layout layout = layoutOf(agent, release, options_.host);
        if (layout.isValid() && layout.packageVersion == copy.packageVersion)
            return layout;
    }
    return {};
}

ToolManager::Selected ToolManager::select(const QString& agent, const AgentState& state) const {
    for (const Copy& copy : {state.current, state.previous}) {
        if (!copy.isValid() || !QFileInfo(store_.absolute(copy)).isDir())
            continue;
        const Layout layout = layoutFor(agent, copy);
        if (layout.isValid())
            return {copy, layout};
    }
    return {};
}

bool ToolManager::wanted(const QString& agent, const AgentState& state) const {
    const Layout listed = target(agent);
    if (!listed.isValid() || !state.consented || state.rolledBackFrom == listed.version)
        return false;
    return state.current.packageVersion != listed.packageVersion ||
           !QFileInfo(store_.absolute(state.current)).isDir();
}

ToolStatus ToolManager::status(const QString& agent) const {
    ToolStatus status;
    status.agent = agent;
    status.enabled = enabled(agent);
    const Layout listed = target(agent);
    status.listedVersion = listed.version;
    status.vendor = options_.list.agents.value(agent).vendor;
    status.termsUrl = options_.list.agents.value(agent).termsUrl;
    for (const Part& part : listed.parts) {
        status.host = QUrl(part.package.url).host();
        status.totalBytes += part.package.size;
    }
    if (!status.enabled) {
        status.state = QStringLiteral("not_enabled");
        status.totalBytes = 0;
        return status;
    }
    const AgentState state = store_.state(agent);
    status.consented = state.consented;
    const Selected selected = select(agent, state);
    status.version = selected.copy.version;
    status.directory = selected.copy.directory;
    for (const Copy& copy : {state.previous, state.current}) {
        if (copy.isValid() && copy.directory != selected.copy.directory &&
            layoutFor(agent, copy).isValid())
            status.previousVersion = copy.version;
    }
    const auto job = jobs_.value(agent);
    if (job) {
        status.receivedBytes = job->done + job->received;
        status.updating = selected.copy.isValid();
        status.state = status.updating ? QStringLiteral("ready") : job->phase;
        return status;
    }
    Outcome failure = failures_.value(agent);
    if (failure.ok() && !state.failure.isEmpty() && state.failedVersion == listed.version)
        failure = {failureFromCode(state.failure), state.failureMessage};
    status.failure = failureCode(failure.failure);
    status.message = failure.message;
    if (selected.copy.isValid())
        status.state = QStringLiteral("ready");
    else if (retries_.contains(agent))
        status.state = QStringLiteral("waiting_for_network");
    else if (!failure.ok())
        status.state = QStringLiteral("failed");
    else
        status.state = QStringLiteral("not_installed");
    if (status.state == QStringLiteral("not_installed") && options_.missingRequirement) {
        const QString missing = options_.missingRequirement(agent);
        if (!missing.isEmpty()) {
            status.failure = failureCode(Failure::Node);
            status.message = missing;
        }
    }
    return status;
}

void ToolManager::start() {
    QString error;
    if (!store_.prepare(&error)) {
        qWarning("agent tools: %s", qPrintable(error));
        return;
    }
    for (const QString& agent : agents()) {
        if (!enabled(agent))
            continue;
        const AgentState state = store_.state(agent);
        if (!state.consented) {
            qInfo("agent tools: %s is not installed on this machine; run "
                  "`faifoctl tools install %s`",
                  qPrintable(agent), qPrintable(agent));
            continue;
        }
        if (auto lock = store_.tryLock(agent))
            store_.removeOldCopies(agent);
        if (wanted(agent, state) && state.failedVersion != target(agent).version)
            begin(agent);
    }
}

Outcome ToolManager::install(const QString& agent) {
    if (!enabled(agent))
        return {Failure::NotEnabled,
                QStringLiteral("FaifoCode does not download %1 on this computer").arg(agent)};
    if (options_.missingRequirement) {
        const QString missing = options_.missingRequirement(agent);
        if (!missing.isEmpty())
            return {Failure::Node, missing};
    }
    QString error;
    if (!store_.prepare(&error))
        return {Failure::Io, error};
    AgentState state = store_.state(agent);
    state.consented = true;
    state.rolledBackFrom.clear();
    state.failedVersion.clear();
    state.failure.clear();
    state.failureMessage.clear();
    if (!store_.save(agent, state, &error))
        return {Failure::Io, error};
    begin(agent);
    return {};
}

Outcome ToolManager::rollback(const QString& agent) {
    if (!enabled(agent))
        return {Failure::NotEnabled, QStringLiteral("downloads are off for %1").arg(agent)};
    const auto lock = store_.tryLock(agent);
    if (!lock || jobs_.contains(agent))
        return {Failure::Unsupported, QStringLiteral("a download of %1 is running").arg(agent)};
    AgentState state = store_.state(agent);
    const Copy older = state.previous;
    const Layout layout = layoutFor(agent, older);
    QString error;
    if (!older.isValid() || !layout.isValid() ||
        !store_.verify(store_.absolute(older), layout, &error))
        return {Failure::Unsupported, QStringLiteral("there is no previous version to use")};
    state.previous = state.current;
    state.current = older;
    const Layout listed = target(agent);
    state.rolledBackFrom =
        older.packageVersion == listed.packageVersion ? QString() : listed.version;
    if (!store_.save(agent, state, &error))
        return {Failure::Io, error};
    emit changed(agent);
    return {};
}

Outcome ToolManager::remove(const QString& agent, const bool previousOnly) {
    if (!options_.list.agents.contains(agent))
        return {Failure::NotEnabled, QStringLiteral("unknown agent")};
    const auto job = jobs_.value(agent);
    if (!previousOnly && job)
        end(agent, {Failure::NoConsent, QStringLiteral("%1 was removed").arg(agent)});
    // A worker still unpacking keeps the job's lock until it is done; that lock covers this.
    const bool locked = !previousOnly && job && job->working && job->lock;
    const auto lock = locked ? nullptr : store_.tryLock(agent);
    if (!locked && !lock)
        return {Failure::Io, QStringLiteral("a download of %1 is running").arg(agent)};
    QString error;
    if (!store_.remove(agent, previousOnly, &error))
        return {Failure::Io, error};
    if (!previousOnly) {
        failures_.remove(agent);
        if (QTimer* retry = retries_.take(agent))
            retry->deleteLater();
    }
    emit changed(agent);
    return {};
}

void ToolManager::begin(const QString& agent) {
    if (jobs_.contains(agent))
        return;
    failures_.remove(agent);
    if (QTimer* retry = retries_.take(agent))
        retry->deleteLater();
    auto job = std::make_shared<Job>();
    job->layout = target(agent);
    for (const Part& part : job->layout.parts)
        job->total += part.package.size;
    jobs_.insert(agent, job);
    holdTimer_->start();
    emit changed(agent);
    // Queued, so a caller of install() or acquire() is not re-entered.
    QTimer::singleShot(0, this, [this, agent] { advance(agent); });
}

void ToolManager::advance(const QString& agent) {
    const auto job = jobs_.value(agent);
    if (!job || job->fetch || job->working || job->unpacked)
        return;
    if (options_.held && options_.held()) {
        job->phase = QStringLiteral("waiting_for_update");
        return; // checkHold() resumes.
    }
    const auto again = [this, agent] {
        QTimer::singleShot(options_.pollMs, this, [this, agent] { advance(agent); });
    };
    if (!job->lock) {
        job->lock = store_.tryLock(agent);
        if (!job->lock) {
            // Another process installs: wait for it, then use what it installed.
            job->phase = QStringLiteral("downloading");
            again();
            return;
        }
    }
    const AgentState state = store_.state(agent);
    if (!state.consented) {
        end(agent, {Failure::NoConsent, QStringLiteral("%1 was removed").arg(agent)});
        return;
    }
    const auto installed = [this, &job](const Copy& copy) {
        return copy.isValid() && copy.packageVersion == job->layout.packageVersion &&
               QFileInfo(store_.absolute(copy)).isDir();
    };
    for (const Copy& copy : {state.current, state.previous}) {
        if (!installed(copy))
            continue;
        QString error;
        if (!store_.verify(store_.absolute(copy), job->layout, &error))
            continue;
        if (copy.directory != state.current.directory) {
            AgentState next = state;
            next.previous = next.current;
            next.current = copy;
            if (!store_.save(agent, next, &error)) {
                end(agent, {Failure::Io, error});
                return;
            }
        }
        end(agent, {});
        return;
    }
    qint64 needed = options_.spaceMargin;
    for (const Part& part : job->layout.parts)
        needed += part.package.size + part.package.unpackedSize;
    if (options_.freeSpace(store_.root()) < needed) {
        end(agent, {Failure::DiskSpace, QStringLiteral("%1 MB of free space is needed in %2")
                                            .arg(needed / 1000000)
                                            .arg(store_.root())});
        return;
    }
    job->archives.clear();
    job->done = 0;
    fetchPart(agent);
}

void ToolManager::fetchPart(const QString& agent) {
    const auto job = jobs_.value(agent);
    if (!job)
        return;
    if (job->archives.size() == job->layout.parts.size()) {
        installFetched(agent);
        return;
    }
    const Package package = job->layout.parts.at(job->archives.size()).package;
    // Named by the listed digest: a partial file only resumes into the same file.
    const QString path =
        QDir(store_.stagingPath())
            .filePath(QString::fromLatin1(package.sha512.left(32)) + QStringLiteral(".part"));
    job->phase = QStringLiteral("downloading");
    job->received = 0;
    job->fetch = std::make_unique<ToolFetch>();
    job->fetch->setTransferTimeout(options_.transferTimeoutMs);
    connect(job->fetch.get(), &ToolFetch::progressed, this, [this, agent](const qint64 received) {
        const auto running = jobs_.value(agent);
        if (!running)
            return;
        running->received = received;
        const int percent = static_cast<int>((running->done + received) * 100 / running->total);
        if (percent != running->reportedPercent) {
            running->reportedPercent = percent;
            emit changed(agent);
        }
    });
    connect(
        job->fetch.get(), &ToolFetch::finished, this,
        [this, agent, path, size = package.size, fetch = job->fetch.get()](const Outcome& outcome) {
            const auto running = jobs_.value(agent);
            // Queued: the hold or a removal may have released this fetch since.
            if (!running || running->fetch.get() != fetch)
                return;
            running->fetch.release()->deleteLater();
            if (!outcome.ok()) {
                end(agent, outcome);
                return;
            }
            running->archives.append(path);
            running->done += size;
            running->received = 0;
            fetchPart(agent);
        },
        Qt::QueuedConnection);
    job->fetch->start(QUrl(package.url), path, package.size);
}

void ToolManager::installFetched(const QString& agent) {
    const auto job = jobs_.value(agent);
    if (options_.held && options_.held()) {
        job->phase = QStringLiteral("waiting_for_update");
        return; // The files stay; advance() picks them up.
    }
    job->phase = QStringLiteral("installing");
    emit changed(agent);
    job->destination =
        store_.freeDirectory(agent, job->layout.packageVersion, options_.host.platform());
    InstallRequest request;
    request.layout = job->layout;
    request.archives = job->archives;
    request.workDirectory =
        QDir(store_.stagingPath()).filePath(QUuid::createUuid().toString(QUuid::Id128));
    request.destination = QDir(store_.root()).filePath(job->destination);
    request.environment = QProcessEnvironment::systemEnvironment();
    // The copy never updates itself and leaves the user's settings alone.
    request.environment.insert(QStringLiteral("DISABLE_AUTOUPDATER"), QStringLiteral("1"));
    request.environment.insert(QStringLiteral("DISABLE_UPDATES"), QStringLiteral("1"));
    request.environment.insert(QStringLiteral("CLAUDE_CONFIG_DIR"),
                               QDir(store_.stagingPath()).filePath(QStringLiteral("config")));
    request.noExec = options_.noExec;
    job->working = true;
    auto* watcher = new QFutureWatcher<Outcome>(this);
    connect(watcher, &QFutureWatcher<Outcome>::finished, this, [this, watcher, agent, job] {
        const Outcome outcome = watcher->result();
        watcher->deleteLater();
        job->working = false;
        if (jobs_.value(agent) != job) {
            // Removed while the worker ran: what it installed goes too, then the lock.
            if (outcome.ok())
                QDir(QDir(store_.root()).filePath(job->destination)).removeRecursively();
            job->lock.reset();
            return;
        }
        if (!outcome.ok()) {
            end(agent, outcome);
            return;
        }
        job->unpacked = true;
        commit(agent);
    });
    watcher->setFuture(QtConcurrent::run(
        [request, cancelled = job->cancelled] { return installCopy(request, cancelled.get()); }));
}

// The switch: state.json is replaced whole, so it names the old copy or the new one.
void ToolManager::commit(const QString& agent) {
    const auto job = jobs_.value(agent);
    if (options_.held && options_.held()) {
        job->phase = QStringLiteral("waiting_for_update");
        emit changed(agent);
        return; // checkHold() resumes.
    }
    AgentState state = store_.state(agent);
    // A damaged copy installed again is not the previous version.
    if (state.current.isValid() && state.current.packageVersion != job->layout.packageVersion)
        state.previous = state.current;
    state.current = {job->destination, job->layout.version, job->layout.packageVersion};
    state.rolledBackFrom.clear();
    state.failedVersion.clear();
    state.failure.clear();
    state.failureMessage.clear();
    QString error;
    if (!store_.save(agent, state, &error)) {
        end(agent, {Failure::Io, error});
        return;
    }
    for (const QString& archive : std::as_const(job->archives))
        QFile::remove(archive);
    store_.removeOldCopies(agent);
    end(agent, {});
}

void ToolManager::end(const QString& agent, const Outcome& outcome) {
    const auto job = jobs_.take(agent);
    if (!job)
        return;
    job->cancelled->store(true);
    if (job->fetch) {
        job->fetch->stop();
        job->fetch.release()->deleteLater();
    }
    if (jobs_.isEmpty())
        holdTimer_->stop();
    if (!outcome.ok() && outcome.failure != Failure::NoConsent) {
        qWarning("agent tools: %s: %s", qPrintable(agent), qPrintable(outcome.message));
        failures_.insert(agent, outcome);
        if (refused(outcome.failure) && job->lock) {
            AgentState state = store_.state(agent);
            state.failedVersion = job->layout.version;
            state.failure = failureCode(outcome.failure);
            state.failureMessage = outcome.message;
            QString error;
            if (!store_.save(agent, state, &error))
                qWarning("agent tools: %s", qPrintable(error));
        }
        if (outcome.failure == Failure::Network) {
            auto* retry = new QTimer(this);
            retry->setSingleShot(true);
            connect(retry, &QTimer::timeout, this, [this, agent] { begin(agent); });
            retry->start(options_.networkRetryMs);
            retries_.insert(agent, retry);
        }
    }
    if (!job->working)
        job->lock.reset();
    emit changed(agent);
    resolveWaiters(agent, outcome);
}

void ToolManager::checkHold() {
    const bool held = options_.held && options_.held();
    for (const QString& agent : jobs_.keys()) {
        const auto job = jobs_.value(agent);
        if (held && job->fetch) {
            // Keeps the partial file; an update is not blocked by a download.
            job->fetch->stop();
            job->fetch.release()->deleteLater();
            job->phase = QStringLiteral("waiting_for_update");
            emit changed(agent);
        } else if (!held && !job->fetch && !job->working &&
                   job->phase == QStringLiteral("waiting_for_update")) {
            if (job->unpacked) {
                commit(agent);
            } else {
                job->phase = QStringLiteral("downloading");
                advance(agent);
            }
        }
    }
}

void ToolManager::takeOutOfUse(const QString& agent, const Copy& copy) {
    AgentState state = store_.state(agent);
    if (state.current.directory == copy.directory)
        state.current = {};
    if (state.previous.directory == copy.directory)
        state.previous = {};
    QString error;
    if (!store_.save(agent, state, &error))
        qWarning("agent tools: %s", qPrintable(error));
}

void ToolManager::verifyAsync(const QString& directory, const Layout& layout,
                              std::function<void(const Outcome&)> done) {
    auto* watcher = new QFutureWatcher<Outcome>(this);
    connect(watcher, &QFutureWatcher<Outcome>::finished, this, [watcher, done = std::move(done)] {
        const Outcome outcome = watcher->result();
        watcher->deleteLater();
        done(outcome);
    });
    watcher->setFuture(QtConcurrent::run([this, directory, layout] {
        QString error;
        if (store_.verify(directory, layout, &error))
            return Outcome{};
        const bool gone = !QFileInfo::exists(QDir(directory).filePath(layout.executable()));
        return Outcome{gone ? Failure::Disappeared : Failure::Mismatch,
                       gone ? QStringLiteral("files of the copy disappeared; security software "
                                             "may have removed them")
                            : error};
    }));
}

} // namespace faifocode::daemon::downloads
