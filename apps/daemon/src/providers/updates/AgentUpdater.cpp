#include "providers/updates/AgentUpdater.h"

#include "core/PathLinks.h"
#include "providers/updates/AgentUpdatePlan.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QSaveFile>
#include <QThreadPool>
#include <QTimer>

namespace faifocode::daemon::agent_updates {
namespace {

QString lastLine(const QString& output) {
    const QStringList lines = output.trimmed().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    return lines.isEmpty() ? QString() : lines.constLast().trimmed().left(300);
}

// The command's own directory first, so `#!/usr/bin/env node` finds the Node it belongs to.
QProcessEnvironment environmentFor(const QString& program) {
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    const QString directory = QFileInfo(program).absolutePath();
    const QString path = environment.value(QStringLiteral("PATH"));
    environment.insert(QStringLiteral("PATH"),
                       path.isEmpty() ? directory : directory + QDir::listSeparator() + path);
    environment.insert(QStringLiteral("npm_config_audit"), QStringLiteral("false"));
    environment.insert(QStringLiteral("npm_config_fund"), QStringLiteral("false"));
    environment.insert(QStringLiteral("npm_config_update_notifier"), QStringLiteral("false"));
    return environment;
}

bool writeRuntime(const QString& directory, const QJsonObject& runtime) {
    QSaveFile file(QDir(directory).filePath(QStringLiteral("runtime.json")));
    return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(runtime).toJson()) >= 0 &&
           file.commit();
}

bool copyFile(const QString& from, const QString& to) {
    QFile::remove(to);
    return QFile::copy(from, to);
}

} // namespace

AgentUpdater::AgentUpdater(Options options, QObject* parent)
    : QObject(parent), options_(std::move(options)), timer_(new QTimer(this)) {
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, &AgentUpdater::runPass);
}

AgentUpdater::~AgentUpdater() { *stopPruning_ = true; }

void AgentUpdater::start() { timer_->start(options_.firstDelayMs); }

void AgentUpdater::runPass() {
    if (running_)
        return;
    running_ = true;
    deferred_ = false;
    timer_->stop();
    steps_.clear();
    for (const Cli& cli : options_.clis)
        steps_.append([this, cli](const Next& next) { updateCli(cli, next); });
    steps_.append([this](const Next& next) { updateSidecar(next); });
    // Every pass, not only after an install: a copy the sidecar still ran from then may be free
    // now.
    steps_.append([this](const Next& next) { pruneSidecars(next); });
    runNextStep();
}

void AgentUpdater::runNextStep() {
    if (steps_.isEmpty()) {
        finishPass();
        return;
    }
    const Step step = steps_.takeFirst();
    const QPointer<AgentUpdater> self(this);
    step([self] {
        if (self)
            QTimer::singleShot(0, self, &AgentUpdater::runNextStep);
    });
}

void AgentUpdater::finishPass() {
    running_ = false;
    timer_->start(deferred_ ? options_.busyRetryMs : options_.intervalMs);
    emit passFinished();
}

bool AgentUpdater::mayInstall(const QString& what) {
    if (options_.busy && options_.busy()) {
        deferred_ = true;
        qInfo("agent updates: %s waits until no turn runs", qUtf8Printable(what));
        return false;
    }
    return true;
}

QString AgentUpdater::tool(const QString& name) const {
    return options_.findTool ? options_.findTool(name) : QString();
}

void AgentUpdater::run(const Command& command, Done done) {
    if (options_.runner) {
        options_.runner(command, std::move(done));
        return;
    }
    runProcess(command, done);
}

void AgentUpdater::runProcess(const Command& command, const Done& done) {
    auto* process = new QProcess;
    auto* timeout = new QTimer(process);
    timeout->setSingleShot(true);
    process->setProgram(command.program);
    process->setArguments(command.arguments);
    if (!command.workingDirectory.isEmpty())
        process->setWorkingDirectory(command.workingDirectory);
    process->setProcessEnvironment(command.environment.isEmpty()
                                       ? QProcessEnvironment::systemEnvironment()
                                       : command.environment);
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->setStandardInputFile(QProcess::nullDevice());
    auto finished = std::make_shared<bool>(false);
    const auto finish = [process, finished, done](const bool started) {
        if (*finished)
            return;
        *finished = true;
        Result result;
        result.started = started;
        result.exitCode =
            started && process->exitStatus() == QProcess::NormalExit ? process->exitCode() : -1;
        result.output = QString::fromUtf8(process->readAll());
        process->deleteLater();
        done(result);
    };
    QObject::connect(process, &QProcess::finished, process, [finish] { finish(true); });
    QObject::connect(process, &QProcess::errorOccurred, process,
                     [process, finish](const QProcess::ProcessError error) {
                         if (error == QProcess::FailedToStart)
                             finish(false);
                         else if (process->state() == QProcess::NotRunning)
                             finish(true);
                     });
    QObject::connect(timeout, &QTimer::timeout, process, [process] { process->kill(); });
    timeout->start(commandTimeoutMs);
    process->start();
}

void AgentUpdater::updateCli(const Cli& cli, const Next& next) {
    if (!cli.resolve) {
        updateExecutable(cli, cli.executable ? cli.executable() : QString(), next);
        return;
    }
    cli.resolve([updater = QPointer<AgentUpdater>(this), cli, next](const QString& executable) {
        if (updater)
            updater->updateExecutable(cli, executable, next);
    });
}

void AgentUpdater::updateExecutable(const Cli& cli, const QString& executable, const Next& next) {
    if (executable.isEmpty()) {
        next();
        return;
    }
    if (!cli.selfUpdateArguments.isEmpty()) {
        if (!mayInstall(cli.provider)) {
            next();
            return;
        }
        run({executable, cli.selfUpdateArguments, {}, environmentFor(executable)},
            [provider = cli.provider, next](const Result& result) {
                if (result.exitCode == 0)
                    qInfo("agent updates: %s: %s", qUtf8Printable(provider),
                          qUtf8Printable(lastLine(result.output)));
                else
                    qWarning("agent updates: %s did not update itself (exit %d): %s",
                             qUtf8Printable(provider), result.exitCode,
                             qUtf8Printable(lastLine(result.output)));
                next();
            });
        return;
    }
    const InstallMethod method =
        installMethod(QFileInfo(executable).canonicalFilePath(), cli.package);
    switch (method.kind) {
    case InstallMethod::Kind::NpmGlobal:
        updateNpmCli(cli, method.prefix, next);
        return;
    case InstallMethod::Kind::HomebrewFormula:
    case InstallMethod::Kind::HomebrewCask: {
        QString brew = QDir(method.prefix).filePath(QStringLiteral("bin/brew"));
        if (!QFileInfo(brew).isExecutable())
            brew = tool(QStringLiteral("brew"));
        if (brew.isEmpty() || !mayInstall(cli.provider)) {
            next();
            return;
        }
        QStringList arguments{QStringLiteral("upgrade")};
        if (method.kind == InstallMethod::Kind::HomebrewCask)
            arguments << QStringLiteral("--cask");
        arguments << method.name;
        run({brew, arguments, {}, environmentFor(brew)},
            [provider = cli.provider, next](const Result& result) {
                if (result.exitCode != 0)
                    qWarning("agent updates: Homebrew did not upgrade %s (exit %d): %s",
                             qUtf8Printable(provider), result.exitCode,
                             qUtf8Printable(lastLine(result.output)));
                next();
            });
        return;
    }
    case InstallMethod::Kind::Unknown:
        qInfo("agent updates: %s is installed neither by npm nor by Homebrew; not updated",
              qUtf8Printable(cli.provider));
        next();
        return;
    }
}

void AgentUpdater::updateNpmCli(const Cli& cli, const QString& prefix, const Next& next) {
    QString npm = QDir(prefix).filePath(QStringLiteral("bin/npm"));
    if (!QFileInfo(npm).isExecutable())
        npm = tool(QStringLiteral("npm"));
    if (npm.isEmpty()) {
        qInfo("agent updates: %s: npm was not found", qUtf8Printable(cli.provider));
        next();
        return;
    }
    const QProcessEnvironment environment = environmentFor(npm);
    const QPointer<AgentUpdater> self(this);
    run({npm, {QStringLiteral("view"), cli.package, QStringLiteral("version")}, {}, environment},
        [self, cli, prefix, npm, environment, next](const Result& view) {
            if (!self)
                return;
            const QString latest = parsedVersion(view.output);
            const QString installed = npmGlobalVersion(prefix, cli.package);
            if (view.exitCode != 0 || latest.isEmpty()) {
                qWarning("agent updates: npm could not name the newest %s (exit %d): %s",
                         qUtf8Printable(cli.package), view.exitCode,
                         qUtf8Printable(lastLine(view.output)));
                next();
                return;
            }
            if (!installed.isEmpty() && compareVersions(latest, installed) <= 0) {
                next();
                return;
            }
            if (!self->mayInstall(cli.provider)) {
                next();
                return;
            }
            self->run(
                {npm,
                 {QStringLiteral("install"), QStringLiteral("--global"), QStringLiteral("--prefix"),
                  prefix, QStringLiteral("%1@%2").arg(cli.package, latest)},
                 {},
                 environment},
                [cli, installed, latest, next](const Result& install) {
                    if (install.exitCode == 0)
                        qInfo("agent updates: %s %s -> %s", qUtf8Printable(cli.provider),
                              qUtf8Printable(installed.isEmpty() ? QStringLiteral("?") : installed),
                              qUtf8Printable(latest));
                    else
                        qWarning("agent updates: npm did not install %s %s (exit %d): %s",
                                 qUtf8Printable(cli.package), qUtf8Printable(latest),
                                 install.exitCode, qUtf8Printable(lastLine(install.output)));
                    next();
                });
        });
}

void AgentUpdater::updateSidecar(const Next& next) {
    const QString bundled = options_.bundledSidecar ? options_.bundledSidecar() : QString();
    // A package without the SDK gets none: the user installs Claude.
    if (bundled.isEmpty() || options_.sidecarRoot.isEmpty() ||
        sidecarSdkVersion(QFileInfo(bundled).absolutePath()).isEmpty()) {
        next();
        return;
    }
    const QString npm = tool(QStringLiteral("npm"));
    if (npm.isEmpty()) {
        qInfo("agent updates: claude: npm was not found");
        next();
        return;
    }
    // A restart an earlier pass held back while a turn ran.
    moveSidecarToCurrent(bundled);
    const QString bundledDirectory = QFileInfo(bundled).absolutePath();
    const QString source = sidecarSource(bundledDirectory);
    if (source.isEmpty()) {
        next();
        return;
    }
    QString current = sidecarSdkVersion(bundledDirectory);
    if (const QString updated = updatedSidecarEntry(bundled); !updated.isEmpty())
        current = sidecarSdkVersion(QFileInfo(updated).absolutePath());
    const QProcessEnvironment environment = environmentFor(npm);
    const QPointer<AgentUpdater> self(this);
    run({npm,
         {QStringLiteral("view"), QString::fromLatin1(sidecarPackage), QStringLiteral("version")},
         {},
         environment},
        [self, npm, environment, bundledDirectory, source, current, next](const Result& view) {
            if (!self)
                return;
            const QString latest = parsedVersion(view.output);
            if (view.exitCode != 0 || latest.isEmpty()) {
                qWarning("agent updates: npm could not name the newest Claude Agent SDK "
                         "(exit %d): %s",
                         view.exitCode, qUtf8Printable(lastLine(view.output)));
                next();
                return;
            }
            if (!current.isEmpty() && compareVersions(latest, current) <= 0) {
                next();
                return;
            }
            self->installSidecar(npm, environment, bundledDirectory, source, latest, next);
        });
}

void AgentUpdater::installSidecar(const QString& npm, const QProcessEnvironment& environment,
                                  const QString& bundledDirectory, const QString& source,
                                  const QString& version, const Next& next) {
    const QDir root(options_.sidecarRoot);
    const QString staging = root.filePath(version + sidecarStagingSuffix);
    // A staging folder left behind may be a link, and filling it would replace files where the
    // link leads: nothing is written unless the old one is gone.
    if (!path_links::removeRecursively(staging) || !QDir().mkpath(staging) ||
        !writeRuntime(staging, stagingSidecarRuntime(version))) {
        qWarning("agent updates: cannot create the Claude sidecar's update folder");
        next();
        return;
    }
    for (const QString& name : sidecarSourceFiles(bundledDirectory)) {
        if (!copyFile(QDir(bundledDirectory).filePath(name), QDir(staging).filePath(name))) {
            qWarning("agent updates: cannot copy the Claude sidecar's %s", qUtf8Printable(name));
            path_links::removeRecursively(staging);
            next();
            return;
        }
    }
    const QPointer<AgentUpdater> self(this);
    run({npm,
         {QStringLiteral("install"), QStringLiteral("--omit=dev"), QStringLiteral("--save-exact"),
          QStringLiteral("%1@%2").arg(QString::fromLatin1(sidecarPackage), version)},
         staging,
         environment},
        [self, staging, source, version, next](const Result& install) {
            if (!self)
                return;
            const QDir root(self->options_.sidecarRoot);
            const auto fail = [&](const QString& why) {
                qWarning("agent updates: Claude Agent SDK %s not installed: %s",
                         qUtf8Printable(version), qUtf8Printable(why));
                path_links::removeRecursively(staging);
                next();
            };
            if (install.exitCode != 0) {
                fail(QStringLiteral("npm exit %1: %2")
                         .arg(install.exitCode)
                         .arg(lastLine(install.output)));
                return;
            }
            const QJsonObject runtime = updatedSidecarRuntime(staging, source);
            if (runtime.value(QStringLiteral("sdkVersion")).toString() != version) {
                fail(QStringLiteral("npm installed another version"));
                return;
            }
            if (!writeRuntime(staging, runtime)) {
                fail(QStringLiteral("runtime.json could not be written"));
                return;
            }
            const QString target = root.filePath(version);
            // A copy of this version made from an older app's sidecar files is replaced.
            path_links::removeRecursively(target);
            if (!QDir().rename(staging, target)) {
                fail(QStringLiteral("the folder could not be moved into place"));
                return;
            }
            QSaveFile current(root.filePath(QStringLiteral("current")));
            if (!current.open(QIODevice::WriteOnly) || current.write(version.toUtf8() + '\n') < 0 ||
                !current.commit()) {
                fail(QStringLiteral("the current version could not be recorded"));
                return;
            }
            qInfo("agent updates: claude: Claude Agent SDK %s", qUtf8Printable(version));
            if (self->options_.sidecarUpdated)
                self->options_.sidecarUpdated();
            self->moveSidecarToCurrent(self->options_.bundledSidecar());
            next();
        });
}

void AgentUpdater::pruneSidecars(const Next& next) {
    const QString bundled = options_.bundledSidecar ? options_.bundledSidecar() : QString();
    if (bundled.isEmpty() || options_.sidecarRoot.isEmpty()) {
        next();
        return;
    }
    // A turn may run: what it uses is the running sidecar's copy, which stays, and a sidecar that
    // starts meanwhile starts from the current copy or the bundle.
    const QStringList copies = unneededSidecarCopies(
        options_.sidecarRoot, options_.runningSidecar ? options_.runningSidecar() : QString());
    if (copies.isEmpty()) {
        next();
        return;
    }
    // A copy is thousands of files, so they go on another thread. The pass waits for it: nothing
    // is installed into the root meanwhile.
    QThreadPool::globalInstance()->start([self = QPointer<AgentUpdater>(this), stop = stopPruning_,
                                          root = options_.sidecarRoot, copies, next] {
        for (const QString& name : copies) {
            if (*stop)
                return;
            if (removeSidecarCopy(QDir(root).filePath(name)))
                qInfo("agent updates: claude: removed the old copy %s", qUtf8Printable(name));
            else
                qWarning("agent updates: claude: the old copy %s could not be removed; the next "
                         "pass tries again",
                         qUtf8Printable(name));
        }
        // The application outlives the updater, which may go while this runs.
        if (QCoreApplication* application = QCoreApplication::instance())
            QMetaObject::invokeMethod(
                application,
                [self, next] {
                    if (self)
                        next();
                },
                Qt::QueuedConnection);
    });
}

void AgentUpdater::moveSidecarToCurrent(const QString& bundled) {
    if (!options_.runningSidecar || !options_.restartSidecar || bundled.isEmpty())
        return;
    const QString running = options_.runningSidecar();
    if (running.isEmpty())
        return;
    QString current = updatedSidecarEntry(bundled);
    if (current.isEmpty())
        current = bundled;
    const QFileInfo runningInfo(running);
    const QFileInfo currentInfo(current);
    if (runningInfo.absoluteFilePath() == currentInfo.absoluteFilePath() ||
        (runningInfo.exists() &&
         runningInfo.canonicalFilePath() == currentInfo.canonicalFilePath()))
        return;
    if (!mayInstall(QStringLiteral("the Claude sidecar's restart")))
        return;
    if (options_.restartSidecar()) {
        qInfo("agent updates: claude: the sidecar restarts on %s",
              qUtf8Printable(currentInfo.absoluteFilePath()));
        return;
    }
    // A background task or a call still runs in it: the next pass, which comes sooner, tries
    // again.
    deferred_ = true;
    qInfo("agent updates: the Claude sidecar's restart waits until nothing runs in it");
}

} // namespace faifocode::daemon::agent_updates
