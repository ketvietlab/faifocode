#include "providers/downloads/ToolStore.h"

#include "OwnerOnlyAccess.h"
#include "providers/downloads/ToolVerify.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>

#include <algorithm>

namespace faifocode::daemon::downloads {
namespace {

constexpr auto recordName = ".record.json";

QJsonObject toJson(const Copy& copy) {
    return {{QStringLiteral("directory"), copy.directory},
            {QStringLiteral("version"), copy.version},
            {QStringLiteral("package_version"), copy.packageVersion}};
}

Copy copyFrom(const QJsonObject& object, const QString& agent) {
    Copy copy{object.value(QStringLiteral("directory")).toString(),
              object.value(QStringLiteral("version")).toString(),
              object.value(QStringLiteral("package_version")).toString()};
    // state.json is only ever written here; a name that is not ours names nothing.
    if (!copy.directory.startsWith(agent + u'/') ||
        QDir::cleanPath(copy.directory) != copy.directory || copy.directory.count(u'/') != 1 ||
        copy.directory.contains(QStringLiteral("..")))
        return {};
    return copy;
}

QJsonObject readState(const QString& root) {
    QFile file(QDir(root).filePath(QStringLiteral("state.json")));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

// Path, size and both times of every file: what has to stay the same for a result to be reused.
QByteArray fingerprint(const QString& directory) {
    QList<QByteArray> lines;
    QDirIterator it(directory,
                    QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        QByteArray line = info.filePath().toUtf8();
        line += ' ' + QByteArray::number(info.size());
        line += ' ' + QByteArray::number(info.lastModified().toMSecsSinceEpoch());
        line += ' ' + QByteArray::number(info.metadataChangeTime().toMSecsSinceEpoch());
        line += info.isSymLink() ? " l" : " f";
        lines.append(line);
    }
    std::sort(lines.begin(), lines.end());
    return QCryptographicHash::hash(lines.join('\n'), QCryptographicHash::Sha256);
}

bool recordMatches(const QString& copyDirectory, QString* error) {
    QFile file(QDir(copyDirectory).filePath(QString::fromLatin1(recordName)));
    const QJsonArray files = file.open(QIODevice::ReadOnly)
                                 ? QJsonDocument::fromJson(file.readAll())
                                       .object()
                                       .value(QStringLiteral("files"))
                                       .toArray()
                                 : QJsonArray{};
    if (files.isEmpty()) {
        *error = QStringLiteral("the copy has no file record");
        return false;
    }
    const QDir directory(copyDirectory);
    for (const auto& value : files) {
        const QJsonObject entry = value.toObject();
        const QString path = entry.value(QStringLiteral("path")).toString();
        const QFileInfo info(directory.filePath(path));
        // Size and time, and the digest when either differs; an executable always by digest.
        const bool unchanged = info.size() == entry.value(QStringLiteral("size")).toInteger() &&
                               info.lastModified().toMSecsSinceEpoch() ==
                                   entry.value(QStringLiteral("mtime")).toInteger() &&
                               !info.isExecutable();
        if (!info.isFile() ||
            (!unchanged && fileDigest(info.filePath(), QCryptographicHash::Sha256) !=
                               entry.value(QStringLiteral("sha256")).toString().toLatin1())) {
            *error = QStringLiteral("%1 changed after installation").arg(path);
            return false;
        }
    }
    return true;
}

} // namespace

QString Layout::executable() const {
    for (const Part& part : parts) {
        if (!part.package.executable.isEmpty())
            return part.directory.isEmpty() ? part.package.executable
                                            : part.directory + u'/' + part.package.executable;
    }
    return {};
}

Layout layoutOf(const QString& agent, const Release& release, const Host& host) {
    Layout layout{agent, release.version, release.version, {}};
    const auto platform = release.platforms.constFind(host.platform());
    if (platform == release.platforms.cend())
        return layout;
    if (!release.sdk) {
        layout.parts.append({{}, *platform});
        return layout;
    }
    // The pair sits as npm would place it, so the SDK finds its executable beside itself.
    const QString system = host.system == QStringLiteral("macos")     ? QStringLiteral("darwin")
                           : host.system == QStringLiteral("windows") ? QStringLiteral("win32")
                                                                      : host.system;
    layout.packageVersion = release.sdk->version;
    const QString scope = QStringLiteral("node_modules/@anthropic-ai/claude-agent-sdk");
    layout.parts.append({scope, *release.sdk});
    layout.parts.append({scope + u'-' + system + u'-' + host.arch, *platform});
    return layout;
}

ToolStore::ToolStore(const QString& root) : root_(QDir::cleanPath(root)) {}

ToolStore::~ToolStore() = default;

QString ToolStore::stagingPath() const { return QDir(root_).filePath(QStringLiteral("staging")); }

QString ToolStore::absolute(const Copy& copy) const {
    return copy.isValid() ? QDir(root_).filePath(copy.directory) : QString();
}

bool ToolStore::prepare(QString* error) const {
    if (!QDir().mkpath(root_) || !QDir().mkpath(stagingPath())) {
        *error = QStringLiteral("cannot create %1").arg(root_);
        return false;
    }
    if (!QFile::setPermissions(root_, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner) ||
        !remote::restrictToCurrentUser(root_, true, error)) {
        if (error->isEmpty())
            *error = QStringLiteral("cannot keep %1 private").arg(root_);
        return false;
    }
    return true;
}

AgentState ToolStore::state(const QString& agent) const {
    const QJsonObject object =
        readState(root_).value(QStringLiteral("agents")).toObject().value(agent).toObject();
    AgentState state;
    state.consented = object.value(QStringLiteral("consented")).toBool();
    state.current = copyFrom(object.value(QStringLiteral("current")).toObject(), agent);
    state.previous = copyFrom(object.value(QStringLiteral("previous")).toObject(), agent);
    state.rolledBackFrom = object.value(QStringLiteral("rolled_back_from")).toString();
    state.failedVersion = object.value(QStringLiteral("failed_version")).toString();
    state.failure = object.value(QStringLiteral("failure")).toString();
    state.failureMessage = object.value(QStringLiteral("failure_message")).toString();
    return state;
}

bool ToolStore::save(const QString& agent, const AgentState& state, QString* error) {
    // Agents hold separate locks and share this file.
    QLockFile lock(QDir(root_).filePath(QStringLiteral("state.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(10000)) {
        *error = QStringLiteral("the agent tool state is locked");
        return false;
    }
    QJsonObject document = readState(root_);
    QJsonObject agents = document.value(QStringLiteral("agents")).toObject();
    QJsonObject object{{QStringLiteral("consented"), state.consented}};
    if (state.current.isValid())
        object.insert(QStringLiteral("current"), toJson(state.current));
    if (state.previous.isValid())
        object.insert(QStringLiteral("previous"), toJson(state.previous));
    if (!state.rolledBackFrom.isEmpty())
        object.insert(QStringLiteral("rolled_back_from"), state.rolledBackFrom);
    if (!state.failedVersion.isEmpty()) {
        object.insert(QStringLiteral("failed_version"), state.failedVersion);
        object.insert(QStringLiteral("failure"), state.failure);
        object.insert(QStringLiteral("failure_message"), state.failureMessage);
    }
    agents.insert(agent, object);
    document.insert(QStringLiteral("version"), 1);
    document.insert(QStringLiteral("agents"), agents);
    QSaveFile file(QDir(root_).filePath(QStringLiteral("state.json")));
    const QByteArray data = QJsonDocument(document).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        *error = QStringLiteral("cannot write the agent tool state: %1").arg(file.errorString());
        return false;
    }
    return true;
}

std::unique_ptr<QLockFile> ToolStore::tryLock(const QString& agent) const {
    auto lock = std::make_unique<QLockFile>(QDir(root_).filePath(agent + QStringLiteral(".lock")));
    // Stale only when its process is gone: a download may hold it for a long time.
    lock->setStaleLockTime(0);
    if (!lock->tryLock(0))
        return nullptr;
    return lock;
}

std::shared_ptr<void> ToolStore::lease(const Copy& copy) {
    if (!copy.isValid())
        return nullptr;
    if (auto held = leases_.value(copy.directory).lock())
        return held;
    auto lock = std::make_shared<QLockFile>(
        QDir(root_).filePath(copy.directory + QStringLiteral(".use-") +
                             QString::number(QCoreApplication::applicationPid())));
    lock->setStaleLockTime(0);
    if (!lock->tryLock(0))
        return nullptr;
    leases_.insert(copy.directory, lock);
    return lock;
}

bool ToolStore::inUse(const QString& directory) const {
    if (leases_.value(directory).lock())
        return true;
    const QFileInfo info(QDir(root_).filePath(directory));
    const QStringList markers =
        QDir(info.absolutePath())
            .entryList({info.fileName() + QStringLiteral(".use-*")}, QDir::Files | QDir::Hidden);
    for (const QString& marker : markers) {
        QLockFile lock(QDir(info.absolutePath()).filePath(marker));
        lock.setStaleLockTime(0);
        // Taking it means the process that left it is gone; unlocking removes it.
        if (!lock.tryLock(0))
            return true;
        lock.unlock();
    }
    return false;
}

QString ToolStore::freeDirectory(const QString& agent, const QString& packageVersion,
                                 const QString& platform) const {
    const QString base = agent + u'/' + packageVersion + u'-' + platform;
    QString candidate = base;
    for (int n = 2; QFileInfo::exists(QDir(root_).filePath(candidate)); ++n)
        candidate = base + u'-' + QString::number(n);
    return candidate;
}

bool ToolStore::writeRecord(const QString& copyDirectory, QString* error) {
    const QDir directory(copyDirectory);
    QJsonArray files;
    QDirIterator it(copyDirectory, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        const QByteArray digest = fileDigest(info.filePath(), QCryptographicHash::Sha256);
        if (digest.isEmpty()) {
            *error = QStringLiteral("cannot read %1").arg(info.fileName());
            return false;
        }
        files.append(
            QJsonObject{{QStringLiteral("path"), directory.relativeFilePath(info.filePath())},
                        {QStringLiteral("size"), info.size()},
                        {QStringLiteral("mtime"), info.lastModified().toMSecsSinceEpoch()},
                        {QStringLiteral("sha256"), QString::fromLatin1(digest)}});
    }
    QSaveFile file(directory.filePath(QString::fromLatin1(recordName)));
    const QByteArray data =
        QJsonDocument(QJsonObject{{QStringLiteral("files"), files}}).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        *error = QStringLiteral("cannot write the file record: %1").arg(file.errorString());
        return false;
    }
    return true;
}

bool ToolStore::verify(const QString& copyDirectory, const Layout& layout, QString* error) const {
    if (!QFileInfo(copyDirectory).isDir()) {
        *error = QStringLiteral("the copy is gone");
        return false;
    }
    QByteArray key = fingerprint(copyDirectory);
    for (const Part& part : layout.parts)
        key += part.package.sha512;
    {
        const QMutexLocker locker(&mutex_);
        if (verified_.value(copyDirectory) == key)
            return true;
    }
    if (!layout.isValid()) {
        if (!recordMatches(copyDirectory, error))
            return false;
    } else {
        for (const Part& part : layout.parts) {
            const QString directory = part.directory.isEmpty()
                                          ? copyDirectory
                                          : QDir(copyDirectory).filePath(part.directory);
            Package package = part.package;
            // A tree the copy's own directory is the root of holds the record beside the files.
            if (part.directory.isEmpty())
                package.treeSha256.clear();
            if (!digestsAccepted(directory, package, error))
                return false;
            if (part.directory.isEmpty() && !recordMatches(copyDirectory, error))
                return false;
        }
    }
    const QMutexLocker locker(&mutex_);
    verified_.insert(copyDirectory, key);
    return true;
}

bool ToolStore::removeDirectory(const QString& relative) {
    const QString path = QDir(root_).filePath(relative);
    {
        const QMutexLocker locker(&mutex_);
        verified_.remove(path);
    }
    return !QFileInfo::exists(path) || QDir(path).removeRecursively();
}

void ToolStore::removeOldCopies(const QString& agent) {
    const AgentState current = state(agent);
    const QDir directory(QDir(root_).filePath(agent));
    for (const QString& name : directory.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString relative = agent + u'/' + name;
        if (relative != current.current.directory && relative != current.previous.directory &&
            !inUse(relative) && !removeDirectory(relative))
            qWarning("agent tools: could not remove %s", qPrintable(relative));
    }
    const QDateTime old = QDateTime::currentDateTimeUtc().addDays(-1);
    const QFileInfoList staged =
        QDir(stagingPath()).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    for (const QFileInfo& info : staged) {
        if (info.lastModified() >= old)
            continue;
        if (info.isDir() && !info.isSymLink())
            QDir(info.filePath()).removeRecursively();
        else
            QFile::remove(info.filePath());
    }
}

bool ToolStore::remove(const QString& agent, const bool previousOnly, QString* error) {
    AgentState next = state(agent);
    QStringList directories;
    if (previousOnly) {
        directories.append(next.previous.directory);
        next.previous = {};
        next.rolledBackFrom.clear();
    } else {
        const QDir directory(QDir(root_).filePath(agent));
        for (const QString& name : directory.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
            directories.append(agent + u'/' + name);
        next = {};
    }
    for (const QString& relative : std::as_const(directories)) {
        if (!relative.isEmpty() && inUse(relative)) {
            *error = QStringLiteral("a running agent uses this copy");
            return false;
        }
    }
    if (!save(agent, next, error))
        return false;
    for (const QString& relative : std::as_const(directories)) {
        if (!relative.isEmpty() && !removeDirectory(relative)) {
            *error = QStringLiteral("could not remove %1").arg(relative);
            return false;
        }
    }
    return true;
}

qint64 ToolStore::bytesUsed() const {
    qint64 total = 0;
    QDirIterator it(root_, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        total += it.fileInfo().size();
    }
    return total;
}

} // namespace faifocode::daemon::downloads
