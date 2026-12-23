// ADR 0140: the cleanup of the places a merged task leaves on this computer.
#include "runtime/TaskPlaceRemoval.h"
#include "runtime/TaskPlaceContents.h"
#include "runtime/TaskPlaceFolders.h"
#include "runtime/TaskPlaceSimulators.h"

#include "FolderProcesses.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QThread>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>

namespace faifocode::daemon::task_places {
namespace {

using teams::places::Outcome;
using teams::places::Place;
using teams::places::Request;

bool isWithin(const QString& path, const QString& folder) {
    return !folder.isEmpty() && (path == folder || path.startsWith(folder + QLatin1Char('/')));
}

bool related(const QString& one, const QString& other) {
    return isWithin(one, other) || isWithin(other, one);
}

QString canonical(const QString& path) {
    const QString real = QFileInfo(path).canonicalFilePath();
    return real.isEmpty() ? QDir::cleanPath(path) : real;
}

bool isThere(const QString& path) {
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

bool isLog(const Place& place) { return place.kind == QStringLiteral("log"); }

QString dateOf(const qint64 ms) {
    return QDateTime::fromMSecsSinceEpoch(ms).date().toString(Qt::ISODate);
}

QString usedBy(const QString& path) {
    using faifocode::git::FolderUse;
    auto found = faifocode::git::processesUsing(path, FolderUse::Any);
    if (!found.named.isEmpty()) {
        // The helpers of a process that has just ended follow it within milliseconds.
        QThread::msleep(300);
        found = faifocode::git::processesUsing(path, FolderUse::Any);
    }
    if (!found.checked)
        return QStringLiteral("The processes using it could not be checked.");
    return found.named.isEmpty()
               ? QString{}
               : QStringLiteral("In use by %1.").arg(faifocode::git::namedProcesses(found));
}

class Removal final {
  public:
    Removal(const Request& request, const Machine& machine)
        : request_(request), machine_(machine) {}

    QList<Outcome> run() {
        QList<Place> folders;
        QList<Outcome> outcomes;
        for (const Place& place : request_.places) {
            if (place.kind != QStringLiteral("simulator"))
                folders.append(place);
            else if (const QString reason = request_.keptSimulators.value(place.path.toUpper());
                     !reason.isEmpty())
                outcomes.append({.id = place.id, .removed = false, .reason = reason});
            else
                outcomes.append(removeSimulator(place, request_.name, machine_));
        }
        // What holds others goes first and takes them along.
        std::ranges::stable_sort(folders, {}, [](const Place& place) { return place.path.size(); });
        for (const Place& place : std::as_const(folders))
            outcomes.append(removeFolder(place));
        return outcomes;
    }

  private:
    const Request& request_;
    const Machine& machine_;

    Outcome removeFolder(const Place& place) const {
        const auto keep = [&](const QString& reason, const bool unfinished = false) {
            return Outcome{
                .id = place.id, .removed = false, .reason = reason, .unfinished = unfinished};
        };
#ifndef Q_OS_UNIX
        return keep(QStringLiteral("FaifoCode cannot check who uses a folder on Windows; remove it "
                                   "by hand."));
#else
        const QString trash = QDir(QFileInfo(place.path).path()).filePath(place.trash);
        if (place.resume && isThere(trash)) {
            if (!place.identity.known() || identityOf(trash) != place.identity)
                return keep(
                    QStringLiteral("%1 is not the folder that was being removed.").arg(trash));
            if (const QString busy = usedBy(canonical(trash)); !busy.isEmpty())
                return keep(busy, true);
            if (const QString error = finish(trash); !error.isEmpty())
                return keep(error, true);
        }
        if (!isThere(place.path)) {
            // An unmounted disk looks like a folder that is gone.
            const QString above = nearestExisting(place.path);
            if (place.identity.volume.isEmpty() || volumeOf(above) != place.identity.volume)
                return keep(QStringLiteral("It is not there, but the disk that held it may not be "
                                           "mounted."));
            return {.id = place.id, .removed = true};
        }
        const QString path = canonical(place.path);
        if (const QString refusal = placeRefusal(place, path); !refusal.isEmpty())
            return keep(refusal);
        const Contents contents = contentsOf(path);
        if (!contents.error.isEmpty())
            return keep(contents.error);
        for (const QString& bare : contents.bare)
            if (const QString refusal = repositoryRefusal(bare, true, path, request_.mergedHead);
                !refusal.isEmpty())
                return keep(refusal);
        QStringList linked;
        for (const QString& checkout : contents.checkouts) {
            if (const QString refusal =
                    repositoryRefusal(checkout, false, path, request_.mergedHead);
                !refusal.isEmpty())
                return keep(refusal);
            if (isLinkedOutside(checkout, path))
                linked.append(checkout);
        }
        if (const QString busy = usedBy(path); !busy.isEmpty())
            return keep(busy);
        // Again, as the checks above can take long.
        if (identityOf(place.path) != place.identity)
            return keep(replaced());
        for (const QString& checkout : std::as_const(linked))
            if (const QString error = removeLinked(checkout); !error.isEmpty())
                return keep(error);
        if (!isThere(place.path)) // It was itself such a worktree.
            return {.id = place.id, .removed = true};
        if (place.trash.isEmpty() || isThere(trash))
            return keep(QStringLiteral("%1 already exists.").arg(trash));
        if (::rename(QFile::encodeName(place.path).constData(),
                     QFile::encodeName(trash).constData()) != 0)
            return keep(QStringLiteral("It could not be renamed for the removal."));
        // One that started meanwhile has the folder by its new name.
        QString busy = usedBy(canonical(trash));
        if (busy.isEmpty())
            busy = usedBy(path);
        if (!busy.isEmpty()) {
            const bool back =
                !isThere(place.path) && ::rename(QFile::encodeName(trash).constData(),
                                                 QFile::encodeName(place.path).constData()) == 0;
            return keep(busy, !back);
        }
        if (const QString error = finish(trash); !error.isEmpty())
            return keep(error, true);
        return {.id = place.id, .removed = true};
#endif
    }

#ifdef Q_OS_UNIX
    static QString replaced() {
        return QStringLiteral("The folder is not the one that was recorded.");
    }

    static QString finish(const QString& trash) {
        const QString error = deleteTree(trash);
        if (!isThere(trash)) {
            // Gone with its last task; it stays while it holds anything.
            const QString above = QFileInfo(trash).path();
            if (QFileInfo(above).fileName() == QStringLiteral(".faifocode-tasks"))
                (void)::rmdir(QFile::encodeName(above).constData());
            return {};
        }
        return QStringLiteral("Part of it could not be deleted and is left in %1 (%2).")
            .arg(trash, error);
    }

    // Why this is not a folder that may go at all, whatever it holds.
    QString placeRefusal(const Place& place, const QString& path) const {
        struct stat facts{};
        struct stat above{};
        const QString parent = QFileInfo(path).path();
        if (::lstat(QFile::encodeName(place.path).constData(), &facts) != 0 ||
            !S_ISDIR(facts.st_mode))
            return QStringLiteral("It is not a folder.");
        if (facts.st_uid != ::geteuid())
            return QStringLiteral("It belongs to another account.");
        if (::lstat(QFile::encodeName(parent).constData(), &above) != 0 ||
            above.st_dev != facts.st_dev)
            return QStringLiteral("Another disk is mounted there.");
        if (!place.identity.known())
            return QStringLiteral("Its disk has no id to recognize it by.");
        if (identityOf(place.path) != place.identity)
            return replaced();
        const bool proven = !place.marker.isEmpty() ||
                            QFileInfo(path).fileName().startsWith(request_.name + QLatin1Char('-'));
        if (!place.marker.isEmpty()) {
            if (markerIn(place.path) != place.marker)
                return QStringLiteral("Its marker is missing or not the one FaifoCode wrote.");
        } else if (!proven) {
            const bool inside = std::ranges::any_of(request_.places, [&](const Place& other) {
                return isMade(other.path, other.identity, other.marker) &&
                       isWithin(path, canonical(other.path));
            });
            if (!inside)
                return QStringLiteral("Its name does not start with %1-, so FaifoCode cannot tell "
                                      "that it belongs to this task.")
                    .arg(request_.name);
        }
        if (isWithin(canonical(machine_.home), path))
            return QStringLiteral("It holds the home folder.");
        if (!machine_.data.isEmpty() && related(path, canonical(machine_.data)))
            return QStringLiteral("It holds FaifoCode's own data or is part of it.");
        for (const QString& apps : {QStringLiteral("/Applications"),
                                    QDir(machine_.home).filePath(QStringLiteral("Applications"))})
            if (related(path, canonical(apps)))
                return QStringLiteral("Installed apps are not removed.");
        if (related(path, canonical(request_.repository)))
            return QStringLiteral("It holds the repository or is part of it.");
        if (const QString around = repositoryAround(parent); !around.isEmpty())
            return QStringLiteral("It is inside the repository %1.").arg(around);
        for (auto it = request_.inUse.cbegin(); it != request_.inUse.cend(); ++it)
            if (related(path, canonical(it.key())))
                return QStringLiteral("%1 also works there and is not done.").arg(it.value());
        for (auto it = request_.shared.cbegin(); it != request_.shared.cend(); ++it)
            // By either path: the place can be a link in the folder, or be reached by one. A
            // folder in a shared one goes only by a proof of its own.
            if (isThere(it.key()) &&
                (isWithin(canonical(it.key()), path) || isWithin(it.key(), place.path) ||
                 (!proven && isWithin(path, canonical(it.key())))))
                return QStringLiteral("%1 is there, which is reported as shared with other work.")
                    .arg(it.value());
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        for (const Place& log : request_.places) {
            if (!isLog(log) || log.keepUntilMs <= now || !isThere(log.path) ||
                !isWithin(canonical(log.path), path))
                continue;
            if (log.id != place.id)
                return QStringLiteral("It holds the logs %1, which stay until %2.")
                    .arg(log.id, dateOf(log.keepUntilMs));
            const QStringList files = QDir(path).entryList(QDir::AllEntries | QDir::Hidden |
                                                           QDir::System | QDir::NoDotAndDotDot);
            if (!files.isEmpty() && files != QStringList{markerFile})
                return QStringLiteral("Logs stay until %1.").arg(dateOf(log.keepUntilMs));
        }
        return {};
    }
#endif
};

} // namespace

Machine thisMachine(const QString& data) {
    Machine machine{.home = QDir::homePath(), .data = data, .simctl = {}, .simulators = {}};
#ifdef Q_OS_MACOS
    machine.simctl = {QStringLiteral("/usr/bin/xcrun"), QStringLiteral("simctl")};
    machine.simulators =
        QDir(machine.home).filePath(QStringLiteral("Library/Developer/CoreSimulator/Devices"));
#endif
    return machine;
}

QList<Outcome> remove(const Request& request, const Machine& machine) {
    return Removal(request, machine).run();
}

} // namespace faifocode::daemon::task_places
