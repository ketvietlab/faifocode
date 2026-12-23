// ADR 0140: the folders of a team task on this computer, in the session runtime. Making them and
// reading what they are takes a few calls to the disk; removing them runs off the event loop, on
// the thread that removes worktrees, one after another.
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"
#include "runtime/TaskPlaceFolders.h"
#include "runtime/TaskPlaceRemoval.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QStorageInfo>

#include <memory>

namespace faifocode::daemon {

struct SessionHost::PlacesRemoval final {
    teams::places::Request request;
    QList<teams::places::Outcome> kept;
    // No turn and no job starts in these until the end.
    QStringList reserved;
    qsizetype next{0};
    teams::places::Removed done;

    void keepNext(const QString& reason) {
        const auto place = request.places.takeAt(next);
        kept.append({.id = place.id, .removed = false, .reason = reason});
    }
};

teams::places::Made SessionHost::makeTaskPlaces(const QString& repository, const QString& name,
                                                const QString& marker) {
    return task_places::make(repository, name, marker);
}

teams::places::Identity SessionHost::placeIdentity(const QString& path) const {
    if (const auto identity = task_places::identityOf(path); identity.known())
        return identity;
    const QString above = task_places::nearestExisting(path);
    return {.volume = above.isEmpty() ? QString{} : task_places::volumeOf(above), .file = {}};
}

bool SessionHost::isTaskPlace(const QString& path, const teams::places::Identity& identity,
                              const QString& marker) const {
    return task_places::isMade(path, identity, marker);
}

void SessionHost::askRemovePlaces(const teams::places::Request& request,
                                  teams::places::Removed done) {
    auto removal = std::make_shared<PlacesRemoval>();
    removal->done = std::move(done);
    removal->request = request;
    removal->request.places.clear();
    // Before any of them is reserved: one can be inside another.
    for (const auto& place : request.places) {
        if (place.kind != QStringLiteral("simulator") &&
            workspaceWorktreeRemovalPending(place.path))
            removal->kept.append({.id = place.id,
                                  .removed = false,
                                  .reason = QStringLiteral("It is being removed already.")});
        else
            removal->request.places.append(place);
    }
    clearNextPlace(removal);
}

// One folder after another: a busy one stays, an idle provider process in it is closed.
void SessionHost::clearNextPlace(const std::shared_ptr<PlacesRemoval>& removal) {
    const auto& places = removal->request.places;
    while (removal->next < places.size()) {
        const auto& place = places.at(removal->next);
        const QFileInfo folder(place.path);
        if (place.kind == QStringLiteral("simulator") || !folder.isDir()) {
            ++removal->next;
            continue;
        }
        const QString key = folder.canonicalFilePath();
        QString busy = conversationRunningIn(key);
        if (!busy.isEmpty())
            busy = QStringLiteral("The conversation %1.").arg(busy);
        else if (managedTasks_)
            busy = managedTasks_->jobRunningIn([key](const QString& where) {
                const QString real = QFileInfo(where).canonicalFilePath();
                return real == key || real.startsWith(key + QLatin1Char('/'));
            });
        if (!busy.isEmpty()) {
            removal->keepNext(busy);
            continue;
        }
        workspaceWorktreesBeingRemoved_.insert(key);
        removal->reserved.append(key);
        closeIdleTransportsIn(key, [this, removal](const QString& reason) {
            if (reason.isEmpty())
                ++removal->next;
            else
                removal->keepNext(reason);
            clearNextPlace(removal);
        });
        return;
    }
    const QString data = QFileInfo(journal_->databasePath()).absolutePath();
    teamWorktreeRemovals_.start(
        [guard = QPointer<SessionHost>(this), removal, machine = task_places::thisMachine(data)] {
            const auto outcomes = task_places::remove(removal->request, machine);
            if (!guard)
                return;
            QMetaObject::invokeMethod(
                guard,
                [guard, removal, outcomes] {
                    if (!guard)
                        return;
                    for (const QString& key : std::as_const(removal->reserved))
                        guard->workspaceWorktreesBeingRemoved_.remove(key);
                    removal->done(removal->kept + outcomes);
                },
                Qt::QueuedConnection);
        });
}

void SessionHost::askFreeSpace(const QStringList& paths, const bool simulators,
                               teams::places::FreeSpace done) {
    QThreadPool::globalInstance()->start([guard = QPointer<SessionHost>(this), paths, simulators,
                                          done = std::move(done)]() mutable {
        QStringList places = paths;
        // Where they really are: their folder can be a link to another disk.
        if (simulators)
            places.append(QFileInfo(task_places::thisMachine({}).simulators).canonicalFilePath());
        QMap<QString, qint64> free;
        for (const QString& path : std::as_const(places)) {
            const QString place = task_places::nearestExisting(path);
            const QStorageInfo volume(place);
            if (!path.isEmpty() && !place.isEmpty() && volume.isValid() && volume.isReady())
                free.insert(volume.rootPath(), volume.bytesAvailable());
        }
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard, [done = std::move(done), free] { done(free); }, Qt::QueuedConnection);
    });
}

} // namespace faifocode::daemon
