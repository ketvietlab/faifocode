#include "machine/MachineAtlasFolder.h"

#include "machine/MachineAtlasNames.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QStandardPaths>

#include <filesystem>
#include <system_error>

namespace faifocode {
namespace {

const QString manifestName = QStringLiteral("atlas.json");
const QString lockName = QStringLiteral("in-use.lock");
const QString folderPrefix = QStringLiteral("copy-");
// A folder without a lock may be one another app is just making.
constexpr qint64 unlockedAgeSeconds = 10 * 60;

// The system empties its temporary folder while the app runs, so copies live in the app's cache.
QString copiesFolder(const QString& parent) {
    return parent.isEmpty() ? QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
                                  .filePath(QStringLiteral("machine-atlas"))
                            : parent;
}

std::unique_ptr<QLockFile> lockFor(const QString& folder) {
    auto lock = std::make_unique<QLockFile>(QDir(folder).filePath(lockName));
    // Only a lock whose app is gone may be taken over, however old it is.
    lock->setStaleLockTime(0);
    return lock;
}

} // namespace

MachineAtlasFolder::MachineAtlasFolder(const QString& parent) {
    const QString copies = copiesFolder(parent);
    if (!QDir().mkpath(copies))
        return;
    folder_ = std::make_unique<QTemporaryDir>(
        QDir(copies).filePath(folderPrefix + QStringLiteral("XXXXXX")));
    if (!folder_->isValid())
        return;
    auto lock = lockFor(folder_->path());
    if (lock->tryLock(0) && QDir(folder_->path()).mkpath(QStringLiteral("bundle.ketatlas")) &&
        QDir(folder_->path()).mkpath(QStringLiteral("arriving")))
        lock_ = std::move(lock);
}

MachineAtlasFolder::~MachineAtlasFolder() {
    if (lock_)
        lock_->unlock(); // Windows does not remove an open file.
}

QString MachineAtlasFolder::bundle() const {
    return isValid() ? QDir(folder_->path()).filePath(QStringLiteral("bundle.ketatlas"))
                     : QString{};
}

QString MachineAtlasFolder::arriving(const int number) const {
    return QDir(folder_->path()).filePath(QStringLiteral("arriving/%1").arg(number));
}

void MachineAtlasFolder::discardArriving() {
    QDir arriving(QDir(folder_->path()).filePath(QStringLiteral("arriving")));
    for (const auto& name : arriving.entryList(QDir::Files))
        if (!arriving.remove(name))
            qWarning("A file of an Atlas update could not be removed: %s",
                     qPrintable(arriving.filePath(name)));
}

bool MachineAtlasFolder::install(const MachineAtlasFiles& wanted,
                                 const QHash<QString, QString>& arrived, QString* error) {
    // What the new files need free: a file that becomes a folder or the reverse, and one whose
    // name now differs only in case or Unicode form, which this disk may take for the old one.
    QSet<QString> filesToBe;
    QSet<QString> foldersToBe;
    for (auto file = wanted.cbegin(); file != wanted.cend(); ++file) {
        const auto& name = file.key();
        filesToBe.insert(machine_atlas::foldedName(name));
        for (qsizetype end = name.indexOf(u'/'); end >= 0; end = name.indexOf(u'/', end + 1))
            foldersToBe.insert(machine_atlas::foldedName(name.left(end)));
    }
    QStringList removed;
    for (const auto& name : files_.keys())
        if (!wanted.contains(name))
            removed.append(name);
    for (const auto& name : std::as_const(removed)) {
        const auto folded = machine_atlas::foldedName(name);
        bool inTheWay = filesToBe.contains(folded) || foldersToBe.contains(folded);
        for (qsizetype end = folded.indexOf(u'/'); end >= 0 && !inTheWay;
             end = folded.indexOf(u'/', end + 1))
            inTheWay = filesToBe.contains(folded.left(end));
        if (inTheWay)
            remove(name);
    }

    for (auto file = arrived.cbegin(); file != arrived.cend(); ++file) {
        if (file.key() == manifestName)
            continue;
        if (!replace(file.key(), file.value(), error))
            return false;
        files_.insert(file.key(), wanted.value(file.key()));
    }
    if (arrived.contains(manifestName)) {
        if (!replace(manifestName, arrived.value(manifestName), error))
            return false;
        files_.insert(manifestName, wanted.value(manifestName));
    }
    for (const auto& name : std::as_const(removed))
        if (files_.contains(name))
            remove(name);
    return true;
}

bool MachineAtlasFolder::replace(const QString& name, const QString& arrived, QString* error) {
    const QString target = QDir(bundle()).filePath(name);
    std::error_code failure;
    if (!QDir().mkpath(QFileInfo(target).path())) {
        *error = QCoreApplication::translate("faifocode::MachineAtlasFolder",
                                             "The folder of %1 could not be made on this computer.")
                     .arg(name);
        return false;
    }
    // Atomic, also over an existing file; QFile::rename refuses that.
    std::filesystem::rename(QFile(arrived).filesystemFileName(), QFile(target).filesystemFileName(),
                            failure);
    if (!failure)
        return true;
    *error = QCoreApplication::translate("faifocode::MachineAtlasFolder",
                                         "%1 could not be saved on this computer: %2")
                 .arg(name, QString::fromStdString(failure.message()));
    return false;
}

void MachineAtlasFolder::remove(const QString& name) {
    const QDir root(bundle());
    QFile::remove(root.filePath(name));
    files_.remove(name);
    // The folders this leaves empty; rmdir stops at the first that is not.
    for (QString folder = QFileInfo(name).path(); folder != QStringLiteral(".");
         folder = QFileInfo(folder).path())
        if (!root.rmdir(folder))
            break;
}

void MachineAtlasFolder::removeLeftovers(const QString& parent) {
    const QDir copies(copiesFolder(parent));
    for (const auto& entry :
         copies.entryInfoList({folderPrefix + u'*'}, QDir::Dirs | QDir::NoSymLinks)) {
        const QString path = entry.absoluteFilePath();
        if (!QFileInfo::exists(QDir(path).filePath(lockName))) {
            if (entry.lastModified().secsTo(QDateTime::currentDateTime()) < unlockedAgeSeconds)
                continue;
        } else if (auto lock = lockFor(path); !lock->tryLock(0)) {
            continue;
        } else {
            lock->unlock();
        }
        QDir(path).removeRecursively();
    }
}

} // namespace faifocode
