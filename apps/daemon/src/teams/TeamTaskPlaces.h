#pragma once

#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <functional>

namespace faifocode::daemon::teams::places {

// ADR 0140: each task gets a folder of its own beside the repository for builds, clones and
// downloads, and one for logs. The cleanup after the merge removes them with the other places
// its members reported on this computer, when each is proven to be the task's and unused.

// How long the logs of merged work stay.
inline constexpr int logRetentionDays = 14;

// `<label>-team<id>-t<n>`: the task's folder, and the start of the name of everything its
// members make elsewhere. The label tells this daemon's from another daemon's.
[[nodiscard]] QString taskName(const QString& label, qint64 teamId, const QString& taskId);

// What stays the same about a folder while it is the same one: its volume, by an id that
// survives unmounting and a restart, and its file number there. Empty when not known.
struct Identity final {
    QString volume;
    QString file;

    [[nodiscard]] bool known() const { return !volume.isEmpty() && !file.isEmpty(); }
    friend bool operator==(const Identity&, const Identity&) = default;
};

// The folders made for a task. `marker` is a random code, written into both as well. `path` is
// empty when none were made, and `error` then says why, or is empty where the host makes none.
struct Made final {
    QString path;
    QString logs;
    Identity pathIdentity;
    Identity logsIdentity;
    QString marker;
    QString error;
};

struct Place final {
    QString id;
    QString kind;
    QString path;
    Identity identity;
    // Only of a folder the daemon made.
    QString marker;
    // The name it gets while it is deleted; `resume` when an earlier call got that far.
    QString trash;
    bool resume{false};
    // Logs are not removed before this time.
    qint64 keepUntilMs{0};
};

struct Request final {
    QString repository;
    QString name;
    // The head of the verified merge: its commits are saved.
    QString mergedHead;
    // Where work goes on: the folders of open tasks, with the task to name.
    QMap<QString, QString> inUse;
    // What any task reported as shared with other work, with the place to name: it stays, and so
    // does the folder that holds it.
    QMap<QString, QString> shared;
    // The simulators that stay, by UDID, each with the reason.
    QMap<QString, QString> keptSimulators;
    QList<Place> places;
};

struct Outcome final {
    QString id;
    bool removed{false};
    QString reason;
    // Renamed and not fully deleted: the next call goes on.
    bool unfinished{false};
};

using Removed = std::function<void(const QList<Outcome>&)>;
// The free bytes of each volume, by its mount point.
using FreeSpace = std::function<void(const QMap<QString, qint64>&)>;

// What the coordinator asks of the computer; a host that makes no folders keeps these answers.
class Host {
  public:
    virtual ~Host() = default;
    // The folders `name` and `name`-logs beside the repository, made or, with the marker of an
    // earlier one, found again.
    virtual Made makeTaskPlaces(const QString& repository, const QString& name,
                                const QString& marker) {
        (void)repository;
        (void)name;
        (void)marker;
        return {};
    }
    // Of the folder at `path`; with only the volume when there is none, that of what is above.
    [[nodiscard]] virtual Identity placeIdentity(const QString& path) const {
        (void)path;
        return {};
    }
    // Whether the folder at `path` still is the one made for a task: no link, the recorded
    // identity, and the marker in it.
    [[nodiscard]] virtual bool isTaskPlace(const QString& path, const Identity& identity,
                                           const QString& marker) const {
        (void)path;
        (void)identity;
        (void)marker;
        return false;
    }
    virtual void askRemovePlaces(const Request& request, Removed done) {
        QList<Outcome> kept;
        for (const Place& place : request.places)
            kept.append({.id = place.id,
                         .removed = false,
                         .reason = QStringLiteral("Places cannot be removed here.")});
        done(kept);
    }
    // Of the volumes that hold these paths and, when asked, the simulators.
    virtual void askFreeSpace(const QStringList& paths, bool simulators, FreeSpace done) {
        (void)paths;
        (void)simulators;
        done({});
    }
};

} // namespace faifocode::daemon::teams::places
