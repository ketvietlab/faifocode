#include "providers/downloads/ToolInstall.h"

#include "providers/downloads/ToolArchive.h"
#include "providers/downloads/ToolVerify.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStorageInfo>
#include <QThread>

#if defined(Q_OS_LINUX)
#include <sys/statvfs.h>
#elif defined(Q_OS_MACOS)
#include <sys/mount.h>
#endif

namespace faifocode::daemon::downloads {
namespace {

bool mountedNoExec(const QString& path) {
#if defined(Q_OS_LINUX)
    struct statvfs info{};
    return statvfs(QFile::encodeName(path).constData(), &info) == 0 && (info.f_flag & ST_NOEXEC);
#elif defined(Q_OS_MACOS)
    struct statfs info{};
    return statfs(QFile::encodeName(path).constData(), &info) == 0 && (info.f_flags & MNT_NOEXEC);
#else
    Q_UNUSED(path)
    return false;
#endif
}

// Security software may still hold a file just after it ran.
bool moveIntoPlace(const QString& from, const QString& to) {
    QElapsedTimer waited;
    waited.start();
    while (!QDir().rename(from, to)) {
        if (QFileInfo::exists(to) || waited.elapsed() > 10000)
            return false;
        QThread::msleep(200);
    }
    return true;
}

} // namespace

Outcome runVersion(const QString& program, const QString& version,
                   const QProcessEnvironment& environment,
                   const std::function<bool(const QString&)>& noExec) {
    if (!QFileInfo::exists(program))
        return {Failure::Disappeared,
                QStringLiteral("the program disappeared; security software may have removed it")};
    QProcess process;
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(QFileInfo(program).absolutePath());
    process.start(program, {QStringLiteral("--version")}, QIODevice::ReadOnly);
    const bool finished = process.waitForStarted(30000) && process.waitForFinished(60000);
    if (!finished || process.exitStatus() != QProcess::NormalExit) {
        const QString reason = process.errorString();
        process.kill();
        process.waitForFinished(5000);
        if (noExec ? noExec(program) : mountedNoExec(program))
            return {Failure::NoExec, QStringLiteral("programs cannot run from %1 (mounted noexec)")
                                         .arg(QFileInfo(program).absolutePath())};
        return {Failure::Blocked,
                QStringLiteral("the system did not let the program run: %1").arg(reason)};
    }
    const QString output = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    if (process.exitCode() != 0 || output.section(u' ', 0, 0) != version)
        return {Failure::Version,
                QStringLiteral("the program does not report version %1").arg(version)};
    return {};
}

Outcome installCopy(const InstallRequest& request, const std::atomic_bool* cancelled) {
    const QDir work(request.workDirectory);
    const auto discard = [&work](Failure failure, const QString& message) {
        QDir(work.path()).removeRecursively();
        return Outcome{failure, message};
    };
    // Every archive before any of them is unpacked.
    for (qsizetype i = 0; i < request.layout.parts.size(); ++i) {
        const Package& package = request.layout.parts.at(i).package;
        const QString archive = request.archives.value(i);
        if (QFileInfo(archive).size() != package.size ||
            fileDigest(archive, QCryptographicHash::Sha512) != package.sha512) {
            QFile::remove(archive);
            return discard(Failure::Mismatch,
                           QStringLiteral("the downloaded file does not match the list"));
        }
    }
    for (qsizetype i = 0; i < request.layout.parts.size(); ++i) {
        const Part& part = request.layout.parts.at(i);
        const QString target =
            part.directory.isEmpty() ? work.path() : work.filePath(part.directory);
        ExtractOptions options;
        // Every listed archive is an npm package, which puts its files under "package/".
        options.stripComponents = 1;
        options.maximumBytes = part.package.unpackedSize;
        options.cancelled = cancelled;
        QString error;
        if (!extractTarGz(request.archives.at(i), target, options, &error))
            return discard(Failure::Archive, error);
        if (!signaturesAccepted(target, part.package, &error) ||
            !digestsAccepted(target, part.package, &error))
            return discard(Failure::Mismatch, error);
    }
    const QString program = work.filePath(request.layout.executable());
    if (!QFile::setPermissions(program, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
        return discard(Failure::Io, QStringLiteral("the program cannot be made executable"));
    const Outcome ran =
        runVersion(program, request.layout.version, request.environment, request.noExec);
    if (!ran.ok())
        return discard(ran.failure, ran.message);
    QString error;
    if (!ToolStore::writeRecord(work.path(), &error))
        return discard(Failure::Io, error);
    if (cancelled && cancelled->load())
        return discard(Failure::Held, QStringLiteral("the installation was stopped"));
    if (!QDir().mkpath(QFileInfo(request.destination).absolutePath()) ||
        !moveIntoPlace(work.path(), request.destination))
        return discard(Failure::Io, QStringLiteral("the copy cannot be moved into place"));
    return {};
}

} // namespace faifocode::daemon::downloads
