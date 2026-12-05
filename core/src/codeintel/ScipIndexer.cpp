#include "codeintel/ScipIndexer.h"

#include "codeintel/ScipIndex.h"
#include "codeintel/ScipLookup.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace ketplus::codeintel {
namespace {

constexpr auto typeScriptPackage = "@sourcegraph/scip-typescript";

QStringList globalBinDirectories() {
    const QString home = QDir::homePath();
    QStringList directories;
#ifdef Q_OS_WIN
    const QString appData = qEnvironmentVariable("APPDATA");
    if (!appData.isEmpty())
        directories << QDir(appData).filePath(QStringLiteral("npm"));
    directories << QDir(home).filePath(QStringLiteral(".volta/bin"));
#else
    directories << QStringLiteral("/opt/homebrew/bin") << QStringLiteral("/usr/local/bin")
                << QDir(home).filePath(QStringLiteral(".volta/bin"))
                << QDir(home).filePath(QStringLiteral(".npm-global/bin"))
                << QDir(home).filePath(QStringLiteral(".local/bin"));
    // nvm: the newest installed version's bin.
    QDir nvm(QDir(home).filePath(QStringLiteral(".nvm/versions/node")));
    QStringList versions = nvm.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    std::reverse(versions.begin(), versions.end());
    for (const QString& version : versions)
        directories << nvm.filePath(version + QStringLiteral("/bin"));
#endif
    return directories;
}

QString findTool(const QString& name, const QStringList& preferred = {}) {
    for (const QString& directory : preferred) {
        const QString found = QStandardPaths::findExecutable(name, {directory});
        if (!found.isEmpty())
            return found;
    }
    QString found = QStandardPaths::findExecutable(name);
    if (found.isEmpty())
        found = QStandardPaths::findExecutable(name, globalBinDirectories());
    return found;
}

std::optional<QJsonObject> readPackageJson(const QString& directory) {
    QFile file(QDir(directory).filePath(QStringLiteral("package.json")));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
        return std::nullopt;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject())
        return std::nullopt;
    return document.object();
}

QString binOf(const QJsonObject& package) {
    const QJsonValue bin = package.value(QStringLiteral("bin"));
    if (bin.isString())
        return bin.toString();
    const QJsonObject bins = bin.toObject();
    return bins.isEmpty() ? QString() : bins.begin().value().toString();
}

// Lowers the child's CPU priority: Unix nice 10, Windows below normal.
void lowerPriority(QProcess& process) {
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
        arguments->flags |= BELOW_NORMAL_PRIORITY_CLASS;
    });
#else
    process.setChildProcessModifier([] { (void)setpriority(PRIO_PROCESS, 0, 10); });
#endif
}

struct ChildUsage final {
    qint64 cpuMs{0};
    qint64 maxRssKiB{0};
};

ChildUsage childUsage() {
#ifdef Q_OS_WIN
    return {};
#else
    rusage usage{};
    if (getrusage(RUSAGE_CHILDREN, &usage) != 0)
        return {};
    const qint64 cpu = (qint64(usage.ru_utime.tv_sec) + usage.ru_stime.tv_sec) * 1000 +
                       (usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1000;
#ifdef Q_OS_MACOS
    return {cpu, qint64(usage.ru_maxrss) / 1024}; // bytes on macOS
#else
    return {cpu, qint64(usage.ru_maxrss)}; // KiB on Linux
#endif
#endif
}

std::optional<QByteArray> gitOutput(const QString& directory, const QStringList& arguments) {
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty())
        return std::nullopt;
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(git, arguments, QIODevice::ReadOnly);
    if (!process.waitForFinished(60000) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0) {
        process.kill();
        return std::nullopt;
    }
    return process.readAllStandardOutput();
}

// Path relative to `directory` -> blob id, for the files committed at HEAD under it.
QHash<QString, QByteArray> committedBlobs(const QString& directory) {
    QHash<QString, QByteArray> blobs;
    const auto output =
        gitOutput(directory, {QStringLiteral("ls-tree"), QStringLiteral("-r"), QStringLiteral("-z"),
                              QStringLiteral("HEAD"), QStringLiteral("--"), QStringLiteral(".")});
    if (!output)
        return blobs;
    for (const QByteArray& entry : output->split('\0')) {
        const int tab = entry.indexOf('\t');
        const QList<QByteArray> fields = entry.left(tab).split(' ');
        if (tab < 0 || fields.size() != 3 || fields.at(1) != "blob")
            continue;
        blobs.insert(QString::fromUtf8(entry.mid(tab + 1)), fields.at(2));
    }
    return blobs;
}

} // namespace

std::optional<QString> resolvePackageScript(const QString& bin, const QString& package) {
    const QFileInfo info(bin);
    if (!info.exists())
        return std::nullopt;
    QStringList candidates;
    // A bin link (`bin/scip-typescript -> ../lib/node_modules/<package>/dist/src/main.js`).
    const QString target = info.canonicalFilePath();
    if (!target.isEmpty() && !target.endsWith(QStringLiteral(".cmd"), Qt::CaseInsensitive) &&
        !target.endsWith(QStringLiteral(".ps1"), Qt::CaseInsensitive))
        candidates << QFileInfo(target).absolutePath();
    // A Windows npm shim beside `node_modules/<package>`, or a package directory itself.
    candidates
        << QDir(info.absolutePath()).filePath(QStringLiteral("node_modules/") + package)
        << QDir(info.absolutePath()).filePath(QStringLiteral("../lib/node_modules/") + package);
    if (info.isDir())
        candidates.prepend(info.absoluteFilePath());
    for (QString directory : candidates) {
        // Walk up from the script to the package root.
        for (int depth = 0; depth < 6 && !directory.isEmpty(); ++depth) {
            const auto json = readPackageJson(directory);
            if (json && json->value(QStringLiteral("name")).toString() == package) {
                const QString script = QDir::cleanPath(QDir(directory).filePath(binOf(*json)));
                if (!binOf(*json).isEmpty() && QFileInfo(script).isFile())
                    return script;
                break;
            }
            const QString parent = QFileInfo(directory).absolutePath();
            if (parent == directory)
                break;
            directory = parent;
        }
    }
    return std::nullopt;
}

std::optional<IndexerCommand> locateScipTypeScript() {
    const QString package = QString::fromLatin1(typeScriptPackage);
    QString bin = qEnvironmentVariable("KETPLUS_SCIP_TYPESCRIPT");
    if (bin.isEmpty())
        bin = findTool(QStringLiteral("scip-typescript"));
    if (bin.isEmpty())
        return std::nullopt;
    const auto script = resolvePackageScript(bin, package);
    if (!script)
        return std::nullopt;
    // Node beside the bin first: the installation that put the indexer there.
    const QString node = findTool(QStringLiteral("node"), {QFileInfo(bin).absolutePath()});
    if (node.isEmpty())
        return std::nullopt;
    IndexerCommand command{node, *script, {}};
    QString directory = QFileInfo(*script).absolutePath();
    for (int depth = 0; depth < 6; ++depth) {
        if (const auto json = readPackageJson(directory);
            json && json->value(QStringLiteral("name")).toString() == package) {
            command.version = json->value(QStringLiteral("version")).toString();
            break;
        }
        directory = QFileInfo(directory).absolutePath();
    }
    return command;
}

ScipIndexer::ScipIndexer(QObject* parent) : ScipIndexer(Options{}, parent) {}

ScipIndexer::ScipIndexer(Options options, QObject* parent)
    : QObject(parent), options_(std::move(options)), timeout_(new QTimer(this)) {
    timeout_->setSingleShot(true);
    connect(timeout_, &QTimer::timeout, this, [this] {
        if (process_)
            process_->kill();
        complete(false, QStringLiteral("The indexer ran longer than %1 minutes and was stopped")
                            .arg(options_.timeoutMs / 60000));
    });
}

ScipIndexer::~ScipIndexer() {
    if (process_) {
        process_->disconnect(this);
        process_->kill();
        process_->waitForFinished(2000);
    }
    if (!temporary_.isEmpty())
        QDir(temporary_).removeRecursively();
}

ScipIndexer& ScipIndexer::shared() {
    static auto* indexer = new ScipIndexer(QCoreApplication::instance());
    return *indexer;
}

bool ScipIndexer::available(const QString& filePath) {
    if (ScipLookup::languageFor(filePath).isEmpty())
        return false;
    if (!options_.command)
        options_.command = locateScipTypeScript();
    return options_.command.has_value();
}

bool ScipIndexer::busy() const noexcept { return running_.has_value(); }

bool ScipIndexer::isQueued(const QString& path) const {
    const QString canonical = QFileInfo(path).canonicalFilePath();
    const QString filePath = canonical.isEmpty() ? QFileInfo(path).absoluteFilePath() : canonical;
    const auto matches = [&](const Job& job) {
        return filePath.startsWith(job.projectRoot + QLatin1Char('/'));
    };
    if (running_ && matches(*running_))
        return true;
    return std::any_of(queue_.cbegin(), queue_.cend(), matches);
}

bool ScipIndexer::request(const QString& path, QString* error) {
    const QString canonical = QFileInfo(path).canonicalFilePath();
    const QString filePath = canonical.isEmpty() ? QFileInfo(path).absoluteFilePath() : canonical;
    const auto fail = [&](const QString& message) {
        if (error)
            *error = message;
        return false;
    };
    if (!available(filePath))
        return fail(QStringLiteral("scip-typescript or Node was not found"));
    if (isQueued(filePath))
        return true;
    const auto repository = readRepositoryState(filePath);
    if (!repository)
        return fail(QStringLiteral("The file is not in a Git checkout"));
    Job job;
    job.repository = *repository;
    job.projectRoot = projectRootFor(filePath, repository->worktreeRoot);
    job.project = QDir(repository->worktreeRoot).relativeFilePath(job.projectRoot);
    if (job.project == QStringLiteral("."))
        job.project.clear();
    job.language = ScipLookup::languageFor(filePath);
    queue_.enqueue(std::move(job));
    if (!running_)
        startNext();
    return true;
}

void ScipIndexer::startNext() {
    if (running_ || queue_.isEmpty())
        return;
    running_ = queue_.dequeue();
    const QString finalDirectory =
        CodeIndexStore(options_.storeRoot)
            .directoryFor(running_->repository, running_->repository.head, running_->project);
    temporary_ =
        finalDirectory + QStringLiteral(".tmp-%1").arg(QRandomGenerator::global()->generate(), 8,
                                                       16, QLatin1Char('0'));
    if (!QDir().mkpath(temporary_)) {
        complete(false, QStringLiteral("Could not create %1").arg(temporary_));
        return;
    }
    QStringList arguments{
        QStringLiteral("--max-old-space-size=%1").arg(options_.nodeHeapMiB),
        options_.command->script,
        QStringLiteral("index"),
        QStringLiteral("--output"),
        QDir(temporary_).filePath(running_->language + QStringLiteral(".scip")),
    };
    if (!QFileInfo::exists(QDir(running_->projectRoot).filePath(QStringLiteral("tsconfig.json"))))
        arguments << QStringLiteral("--infer-tsconfig");

    auto* process = new QProcess(this);
    process_ = process;
    process->setWorkingDirectory(running_->projectRoot);
    process->setProcessChannelMode(QProcess::MergedChannels);
    lowerPriority(*process);
    connect(process, &QProcess::readyRead, process, [process] {
        // Keep only the tail, for an error message.
        const QByteArray output = process->property("tail").toByteArray() + process->readAll();
        process->setProperty("tail", output.right(4096));
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart && process == process_)
            complete(false, QStringLiteral("Could not start Node: %1").arg(process->errorString()));
    });
    connect(
        process, &QProcess::finished, this,
        [this, process](int exitCode, QProcess::ExitStatus status) {
            if (process != process_)
                return;
            if (status != QProcess::NormalExit || exitCode != 0) {
                const QString tail = QString::fromUtf8(process->property("tail").toByteArray())
                                         .trimmed()
                                         .section(QLatin1Char('\n'), -3);
                complete(
                    false,
                    QStringLiteral("scip-typescript failed (exit %1): %2").arg(exitCode).arg(tail));
                return;
            }
            complete(true, {});
        });
    startedAt_ = QDateTime::currentDateTimeUtc();
    wall_.start();
    setProperty("usageBefore", QVariant::fromValue(childUsage().cpuMs));
    timeout_->start(options_.timeoutMs);
    emit started(running_->projectRoot);
    process->start(options_.command->node, arguments, QIODevice::ReadOnly);
}

bool ScipIndexer::writeManifest(const ManifestInput& input, IndexerRun& run) {
    const Job& job = input.job;
    const QString indexPath =
        QDir(input.temporary).filePath(job.language + QStringLiteral(".scip"));
    QString error;
    const auto index = ScipIndex::open(indexPath, &error);
    if (!index) {
        run.message = QStringLiteral("The indexer wrote no readable index: %1").arg(error);
        return false;
    }
    IndexManifest manifest;
    manifest.indexer = QStringLiteral("scip-typescript");
    manifest.indexerVersion = input.indexerVersion;
    manifest.language = job.language;
    manifest.commit = job.repository.head;
    manifest.project = job.project;
    manifest.started = input.started;
    manifest.finished = QDateTime::currentDateTimeUtc();
    const QHash<QString, QByteArray> committed = committedBlobs(job.projectRoot);
    const QDir project(job.projectRoot);
    const QDir sources(QDir(input.temporary).filePath(QStringLiteral("sources")));
    for (const std::string& path : index->documentPaths()) {
        const QString relative = QString::fromStdString(path);
        QFile file(project.filePath(relative));
        // A file edited while the indexer ran has positions that match neither text.
        if (QFileInfo(file).lastModified().toUTC() > input.started ||
            !file.open(QIODevice::ReadOnly))
            continue;
        const QByteArray content = file.readAll();
        const QByteArray blob = gitBlobId(content);
        manifest.files.insert(relative, blob);
        if (committed.value(relative) != blob) {
            // Not in Git: keep the text, to map positions after it changes.
            QDir().mkpath(sources.absolutePath());
            QSaveFile copy(sources.filePath(QString::fromLatin1(blob)));
            if (copy.open(QIODevice::WriteOnly)) {
                copy.write(content);
                (void)copy.commit();
            }
        }
    }
    run.documents = int(index->documentPaths().size());
    run.indexBytes = index->sizeBytes();
    QSaveFile json(QDir(input.temporary).filePath(QStringLiteral("manifest.json")));
    if (!json.open(QIODevice::WriteOnly) || json.write(manifest.toJson()) < 0 || !json.commit()) {
        run.message = QStringLiteral("Could not write the index manifest");
        return false;
    }
    return true;
}

void ScipIndexer::complete(bool ok, const QString& message) {
    if (!running_)
        return;
    timeout_->stop();
    IndexerRun run;
    run.ok = ok;
    run.message = message;
    run.wallMs = wall_.elapsed();
    const ChildUsage usage = childUsage();
    run.cpuMs = usage.cpuMs - property("usageBefore").toLongLong();
    run.peakRssKiB = usage.maxRssKiB;
    if (process_) {
        process_->disconnect(this);
        process_->deleteLater();
        process_ = nullptr;
    }
    const Job job = *running_;
    const QString finalDirectory =
        CodeIndexStore(options_.storeRoot)
            .directoryFor(job.repository, job.repository.head, job.project);
    const QString temporary = temporary_;
    temporary_.clear();
    const auto finish = [this, job, temporary, finalDirectory](IndexerRun result) {
        if (result.ok) {
            QDir(finalDirectory).removeRecursively();
            if (QDir().rename(temporary, finalDirectory)) {
                result.directory = finalDirectory;
                CodeIndexStore(options_.storeRoot)
                    .prune(options_.storeLimitBytes, {job.repository.head});
            } else {
                result.ok = false;
                result.message =
                    QStringLiteral("Could not move the index into %1").arg(finalDirectory);
            }
        }
        QDir(temporary).removeRecursively();
        running_.reset();
        ScipLookup::shared().forgetRepositories();
        emit finished(job.projectRoot, result);
        startNext();
    };
    if (!ok) {
        finish(run);
        return;
    }
    // Reading the index and hashing files can take a while: off the UI thread. `running_`
    // stays set until finish() runs, so no other run starts meanwhile.
    auto* watcher = new QFutureWatcher<IndexerRun>(this);
    connect(watcher, &QFutureWatcher<IndexerRun>::finished, this, [watcher, finish] {
        watcher->deleteLater();
        finish(watcher->result());
    });
    const ManifestInput input{job, temporary, options_.command->version, startedAt_};
    watcher->setFuture(QtConcurrent::run([input, run]() mutable {
        if (!writeManifest(input, run))
            run.ok = false;
        return run;
    }));
}

} // namespace ketplus::codeintel
