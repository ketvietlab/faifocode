// ADR 0140: the folders each task gets of its own, and the cleanup of everything its members
// reported on this computer once its work is merged. The host proves each place to be the task's
// and unused before it goes (TaskPlaceRemoval.cpp); a member's word is not enough. A place on
// another machine is only listed.
#include "teams/TeamCoordinator.h"
#include "teams/TeamRounds.h"
#include "teams/TeamWorkplaces.h"

#include "storage/LocalJournal.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::teams {
namespace places {

QString taskName(const QString& label, const qint64 teamId, const QString& taskId) {
    return QStringLiteral("%1-team%2-%3")
        .arg(label)
        .arg(teamId)
        .arg(taskId.toLower().remove(QLatin1Char('-')));
}

} // namespace places

namespace {

const QString errorKey = QStringLiteral("error");
constexpr qint64 logRetentionMs = qint64{places::logRetentionDays} * 24 * 60 * 60 * 1000;

QString text(const QJsonObject& object, const char* key) {
    return object.value(QLatin1String(key)).toString();
}

bool isMadeHere(const QJsonObject& place, const QString& kind) {
    return text(place, "reported_by") == QStringLiteral("daemon") && text(place, "kind") == kind &&
           workplaces::isLeft(place);
}

bool isLeftElsewhere(const QJsonObject& place) {
    return text(place, "machine") != QStringLiteral("local") &&
           place.value(QStringLiteral("cleanup"))[QStringLiteral("state")].toString() !=
               QStringLiteral("removed");
}

// Whether a reported folder is `folder` or in it, by name alone: nobody looks at the other machine.
bool isNamedWithin(QString path, QString folder) {
    // Windows takes either separator, and several in a row for one.
    static const QRegularExpression separators(QStringLiteral("[\\\\/]+"));
    path.replace(separators, QStringLiteral("/"));
    folder.replace(separators, QStringLiteral("/"));
    // A disk that tells "Work" from "work" loses nothing by this: the place only stays.
    return path.compare(folder, Qt::CaseInsensitive) == 0 ||
           path.startsWith(folder + QLatin1Char('/'), Qt::CaseInsensitive);
}

places::Identity identityFrom(const QJsonObject& record) {
    return {.volume = text(record, "volume"), .file = text(record, "file")};
}

// The folder FaifoCode made for the task, without a path when there is none.
places::Place madeHere(const Task& task, const QString& kind) {
    for (const QJsonValue& value : task.workplaces)
        if (const QJsonObject place = value.toObject(); isMadeHere(place, kind)) {
            const QString id = text(place, "id");
            const QJsonObject record = task.workplaceRecords.value(id).toObject();
            return {.id = id,
                    .kind = kind,
                    .path = text(place, "path"),
                    .identity = identityFrom(record),
                    .marker = text(record, "marker"),
                    .trash = {}};
        }
    return {};
}

QJsonObject recordOf(const places::Identity& identity, const QString& marker = {}) {
    QJsonObject record{{QStringLiteral("volume"), identity.volume},
                       {QStringLiteral("file"), identity.file}};
    if (!marker.isEmpty())
        record.insert(QStringLiteral("marker"), marker);
    return record;
}

// What the leader does about a place that stays.
QString nextStep(const QString& reason) {
    struct Step final {
        const char* phrase;
        const char* next;
    };
    static constexpr const char* save =
        "Ask the task's owner or reviewer to push the work or say it can go; then call again.";
    static constexpr const char* again = "Call team_task_cleanup again.";
    static constexpr const char* ended = "Call team_task_cleanup again once it has ended.";
    static constexpr const char* close =
        "Ask the member who started it, or the user, to close it; then call again.";
    static constexpr Step steps[] = {
        {"stay until", "Nothing to do now: call again after that day."},
        {"In use by", close},
        {"background command", close},
        {"did not end", close},
        {"is running", ended},
        {"job has ended", ended},
        {"waits for", ended},
        {"it is idle", ended},
        {"conversation is idle", ended},
        {"uncommitted", save},
        {"no remote branch", save},
        {"stashed", save},
        {"hides files", save},
        {"also works there", "Wait until that task is done, then call again."},
        {"also uses it", "Wait until that task is done, then call again."},
        {"reported as shared",
         "Leave it to the others who use it. Once nobody does, report it with shared false, then "
         "call again."},
        {"not be mounted", "Connect the disk, then call again."},
        {"not mounted", "Connect the disk, then call again."},
        {"not shut down", "Shut the simulator down when nobody uses it, then call again."},
        {"in time", again},
        {"could not be checked", again},
        {"being removed", again},
        {"could not be recorded", again},
        {"does not start with",
         "Find out whose it is. Ask the user before it is removed by hand, then record it with "
         "team_task_places cleaned."},
        {"Reported as shared", "Leave it to the others who use it."},
        {"It is on", "Remove exactly that place there, then record it with team_task_places "
                     "cleaned."},
    };
    for (const Step& step : steps)
        if (reason.contains(QLatin1String(step.phrase)))
            return QString::fromLatin1(step.next);
    return QStringLiteral("Tell the user, who can look at it.");
}

QJsonObject kept(const QString& id, const QString& reason) {
    return {{QStringLiteral("id"), id},
            {QStringLiteral("state"), QStringLiteral("kept")},
            {QStringLiteral("reason"), reason},
            {QStringLiteral("next"), nextStep(reason)}};
}

} // namespace

// Before the caller saves the task: the folders are there when it tells anybody about them.
void TeamCoordinator::ensurePlaces(const Team& team, Task& task) {
    if (task.worktree.isEmpty())
        return;
    // A folder that was replaced is not taken for the task's; making them again says why.
    const auto isThere = [&](const QString& kind) {
        const places::Place place = madeHere(task, kind);
        return !place.path.isEmpty() &&
               host_->isTaskPlace(place.path, place.identity, place.marker);
    };
    if (isThere(QStringLiteral("temp")) && isThere(QStringLiteral("log"))) {
        task.workplaceRecords.remove(errorKey);
        return;
    }
    const QString label = journal_->daemonLabel();
    places::Made made;
    if (label.isEmpty()) {
        made.error = QStringLiteral("The journal could not keep this daemon's label.");
    } else {
        // The log folder can still be there, with the marker it was made with.
        QString marker;
        for (const QJsonValue& record : std::as_const(task.workplaceRecords))
            if (const QString known = record[QStringLiteral("marker")].toString(); !known.isEmpty())
                marker = known;
        made = host_->makeTaskPlaces(taskScope(team, task).repository,
                                     places::taskName(label, team.id, task.id), marker);
    }
    if (!made.path.isEmpty()) {
        task.workplaceRecords.remove(errorKey);
        task.workplaceRecords.insert(
            workplaces::daemonPlace(task, made.path, QStringLiteral("temp")),
            recordOf(made.pathIdentity, made.marker));
        task.workplaceRecords.insert(
            workplaces::daemonPlace(task, made.logs, QStringLiteral("log")),
            recordOf(made.logsIdentity, made.marker));
        return;
    }
    if (made.error.isEmpty() || text(task.workplaceRecords, "error") == made.error)
        return;
    // The task goes on without them.
    task.workplaceRecords.insert(errorKey, made.error);
    addHistory(task, QStringLiteral("daemon"), QStringLiteral("workplaces"),
               say(team.language,
                   QT_TRANSLATE_NOOP("Team", "The task has no temporary folder of its own: %1"))
                   .arg(made.error));
}

QStringList TeamCoordinator::placeLines(const Task& task) {
    const QString path = madeHere(task, QStringLiteral("temp")).path;
    if (const QString error = text(task.workplaceRecords, "error");
        path.isEmpty() || !error.isEmpty()) {
        return error.isEmpty()
                   ? QStringList{}
                   : QStringList{QStringLiteral("Temporary folder: none. %1").arg(error)};
    }
    QStringList lines{QStringLiteral("Temporary folder: %1 (builds, clones, downloads; FaifoCode "
                                     "removes it after the merge)")
                          .arg(path)};
    if (const QString logs = madeHere(task, QStringLiteral("log")).path; !logs.isEmpty())
        lines << QStringLiteral("Log folder: %1 (stays %2 days after the merge)")
                     .arg(logs)
                     .arg(places::logRetentionDays);
    lines << QStringLiteral("Start the name of anything you make elsewhere, simulators too, with "
                            "%1-")
                 .arg(QFileInfo(path).fileName());
    return lines;
}

QStringList TeamCoordinator::writablePlaces(const QString& session,
                                            const QString& directory) const {
    const Team* team = teamOf(session);
    if (!team || directory.isEmpty())
        return {};
    const auto canonical = [](const QString& path) { return QFileInfo(path).canonicalFilePath(); };
    const QString here = canonical(directory);
    for (const Task& task : team->tasks) {
        if (task.state == state::done || task.worktree.isEmpty() || here.isEmpty() ||
            canonical(task.worktree) != here || (task.owner != session && task.reviewer != session))
            continue;
        QStringList folders;
        for (const QString& kind : {QStringLiteral("temp"), QStringLiteral("log")})
            // Not what stands at the path, but the folder that was made: a link put there would
            // open what it points to.
            if (const places::Place place = madeHere(task, kind);
                !place.path.isEmpty() &&
                host_->isTaskPlace(place.path, place.identity, place.marker))
                folders.append(canonical(place.path));
        return folders;
    }
    return {};
}

// Whether somebody has to do something about a place: the daemon here, the leader elsewhere. One
// that is shared stays, so it alone does not bring a task back to every call for all of them.
bool TeamCoordinator::placesLeft(const Task& task) {
    return std::ranges::any_of(task.workplaces, [](const QJsonValue& value) {
        const QJsonObject place = value.toObject();
        return (workplaces::isLeft(place) || isLeftElsewhere(place)) &&
               !place.value(QStringLiteral("shared")).toBool();
    });
}

bool TeamCoordinator::cleansPlaces(const qint64 teamId, const QString& taskId) const {
    return std::ranges::any_of(placeCleanups_, [&](const PlaceCleanup& cleanup) {
        return cleanup.teamId == teamId && cleanup.taskId == taskId;
    });
}

void TeamCoordinator::cleanPlaces(const PlaceCleanup& cleanup) {
    placeCleanups_.append(cleanup);
    if (placeCleanups_.size() == 1)
        pumpPlaces();
}

// Starts the cleanup of the first task that waits. Which places it asks for, and the names they
// get while they are deleted, are saved first: a daemon that stops meanwhile finds them again.
void TeamCoordinator::pumpPlaces() {
    if (placeCleanups_.isEmpty())
        return;
    const PlaceCleanup cleanup = placeCleanups_.constFirst();
    Team* team = mutableTeam(cleanup.teamId);
    // Snapshot before taking a mutable task pointer so QList detaches on lookup.
    const Team before = team ? *team : Team{};
    Task* task = team ? team->task(cleanup.taskId) : nullptr;
    auto archived = team && !task ? archivedTask(team->id, cleanup.taskId) : std::nullopt;
    if (archived)
        task = &archived->first;
    if (!task || task->state != state::done ||
        (!archived && task->mergedWorktreeCleanup.isEmpty())) {
        placesCleaned({}, {});
        return;
    }
    QJsonArray told;
    places::Request request;
    request.repository = taskScope(*team, *task).repository;
    request.name = places::taskName(journal_->daemonLabel(), team->id, task->id);
    request.mergedHead = task->headCommit;
    const qint64 logsUntil =
        logsSinceMs(team->id, *task, archived ? archived->second : 0) + logRetentionMs;
    for (const QJsonValue& value : std::as_const(task->workplaces)) {
        const QJsonObject place = value.toObject();
        const QString id = text(place, "id");
        const QString machine = text(place, "machine");
        const QString kind = text(place, "kind");
        const QString path = text(place, "path");
        if (!workplaces::isLeft(place) && !isLeftElsewhere(place))
            continue;
        // Before the machine: the next step for a place elsewhere is to remove it there.
        if (place.value(QStringLiteral("shared")).toBool()) {
            told.append(kept(id, QStringLiteral("Reported as shared with other work.")));
            continue;
        }
        if (machine != QStringLiteral("local")) {
            const QString others = usedElsewhere(team->id, task->id, place);
            told.append(
                kept(id, others.isEmpty()
                             ? QStringLiteral("It is on %1, not on this computer.").arg(machine)
                             : others));
            continue;
        }
        QJsonObject record = task->workplaceRecords.value(id).toObject();
        const bool resume = record.contains(QStringLiteral("trash"));
        if (kind != QStringLiteral("simulator") && !resume) {
            // What stands there now is what the checks are about.
            if (!record.contains(QStringLiteral("marker")))
                if (const auto identity = host_->placeIdentity(path); identity.known())
                    record = recordOf(identity);
            record.insert(QStringLiteral("trash"),
                          QStringLiteral(".trash-") +
                              QUuid::createUuid().toString(QUuid::WithoutBraces));
            task->workplaceRecords.insert(id, record);
        }
        request.places.append({.id = id,
                               .kind = kind,
                               .path = path,
                               .identity = identityFrom(record),
                               .marker = text(record, "marker"),
                               .trash = text(record, "trash"),
                               .resume = resume,
                               .keepUntilMs = kind == QStringLiteral("log") ? logsUntil : 0});
    }
    if (request.places.isEmpty()) {
        placesCleaned(told, {});
        return;
    }
    protectPlaces(team->id, task->id, request);
    if (archived ? !saveArchivedTask(team->id, *task)
                 : commit(*team, before, QStringLiteral("daemon"), {}).has_value()) {
        for (const places::Place& place : std::as_const(request.places))
            told.append(kept(place.id, QStringLiteral("The cleanup could not be recorded.")));
        placesCleaned(told, {});
        return;
    }
    host_->askRemovePlaces(request, [guard = QPointer<TeamCoordinator>(this),
                                     told](const QList<places::Outcome>& outcomes) {
        if (guard)
            guard->placesCleaned(told, outcomes);
    });
}

// What stays for the sake of others: the places of open tasks, and what any task, this one too,
// reported as shared. A folder that holds such a place stays with it.
void TeamCoordinator::protectPlaces(const qint64 teamId, const QString& taskId,
                                    places::Request& request) const {
    const auto protect = [&request](const Task& other, const bool open) {
        if (open && !other.worktree.isEmpty())
            request.inUse.insert(other.worktree, other.id);
        for (const QJsonValue& value : other.workplaces) {
            const QJsonObject place = value.toObject();
            const bool shared = place.value(QStringLiteral("shared")).toBool();
            if ((!open && !shared) || !workplaces::isLeft(place))
                continue;
            const QString path = text(place, "path");
            const QString name = QStringLiteral("%1 of %2").arg(text(place, "id"), other.id);
            if (text(place, "kind") == QStringLiteral("simulator"))
                request.keptSimulators.insert(
                    path.toUpper(),
                    open ? QStringLiteral("%1 also uses it and is not done.").arg(other.id)
                         : QStringLiteral("It is %1, reported as shared with other work.")
                               .arg(name));
            else if (shared)
                request.shared.insert(path, name);
            else
                request.inUse.insert(path, other.id);
        }
    };
    for (const Team& board : std::as_const(teams_))
        for (const Task& other : board.tasks)
            protect(other,
                    other.state != state::done && (board.id != teamId || other.id != taskId));
    for (const TeamRoundItem& item : journal_->teamRoundItemsWithPlaces())
        protect(archivedTaskFromJson(item.document), false);
}

// Why a place on another machine stays for the sake of others, as protectPlaces has it here; empty
// when no task reported anything against it.
QString TeamCoordinator::usedElsewhere(const qint64 teamId, const QString& taskId,
                                       const QJsonObject& place) const {
    const QString machine = text(place, "machine");
    const QString path = text(place, "path");
    const auto against = [&](const Task& other, const bool open) {
        for (const QJsonValue& value : other.workplaces) {
            const QJsonObject theirs = value.toObject();
            if (!isLeftElsewhere(theirs) ||
                text(theirs, "machine").compare(machine, Qt::CaseInsensitive) != 0)
                continue;
            const QString there = text(theirs, "path");
            const bool holds = isNamedWithin(there, path);
            if (theirs.value(QStringLiteral("shared")).toBool()) {
                if (holds)
                    return QStringLiteral("%1 of %2 is there, which is reported as shared with "
                                          "other work.")
                        .arg(text(theirs, "id"), other.id);
            } else if (open && (holds || isNamedWithin(path, there))) {
                return QStringLiteral("%1 also works there and is not done.").arg(other.id);
            }
        }
        return QString{};
    };
    for (const Team& board : std::as_const(teams_))
        for (const Task& other : board.tasks) {
            const bool open =
                other.state != state::done && (board.id != teamId || other.id != taskId);
            if (const QString reason = against(other, open); !reason.isEmpty())
                return reason;
        }
    for (const TeamRoundItem& item : journal_->teamRoundItemsWithPlaces())
        if (const QString reason = against(archivedTaskFromJson(item.document), false);
            !reason.isEmpty())
            return reason;
    return {};
}

// A log stays its days from the merge; without one, from when its task left the board.
qint64 TeamCoordinator::logsSinceMs(const qint64 teamId, const Task& task,
                                    const qint64 round) const {
    qint64 closed = 0;
    if (const auto record = round > 0 ? journal_->teamRound(teamId, round) : std::nullopt)
        closed = QDateTime::fromString(record->closedAt, Qt::ISODateWithMs).toMSecsSinceEpoch();
    return mergedAtMs(task, closed);
}

// The archived tasks whose log folder here has had its days: nothing else brings them back to a
// cleanup of everything.
QStringList TeamCoordinator::archivedExpiredLogs(const qint64 teamId) const {
    QStringList ids;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const TeamRoundItem& item : journal_->teamRoundItemsWithPlaces()) {
        if (item.teamId != teamId)
            continue;
        const Task task = archivedTaskFromJson(item.document);
        const bool log = std::ranges::any_of(task.workplaces, [](const QJsonValue& value) {
            const QJsonObject place = value.toObject();
            return workplaces::isLeft(place) && text(place, "kind") == QStringLiteral("log") &&
                   !place.value(QStringLiteral("shared")).toBool();
        });
        if (log && logsSinceMs(teamId, task, item.round) + logRetentionMs <= now)
            ids.append(task.id);
    }
    return ids;
}

bool TeamCoordinator::saveArchivedTask(const qint64 teamId, const Task& task) {
    auto item = journal_->teamRoundItem(teamId, QStringLiteral("task"), task.id);
    if (!item)
        return false;
    item->document = toJson(task);
    item->placesLeft = rounds::placesLeft(task);
    QString error;
    return journal_->saveTeamRoundItem(*item, &error);
}

// The first cleanup that waits has its outcome: `told` of what the host was not asked about.
void TeamCoordinator::placesCleaned(const QJsonArray& told,
                                    const QList<places::Outcome>& outcomes) {
    PlaceCleanup cleanup = placeCleanups_.constFirst();
    QJsonArray answer = told;
    Team* team = mutableTeam(cleanup.teamId);
    const Team before = team ? *team : Team{};
    Task* task = team ? team->task(cleanup.taskId) : nullptr;
    auto archived = team && !task ? archivedTask(team->id, cleanup.taskId) : std::nullopt;
    if (archived)
        task = &archived->first;
    QStringList removed;
    for (const places::Outcome& outcome : outcomes) {
        if (outcome.removed) {
            answer.append(QJsonObject{{QStringLiteral("id"), outcome.id},
                                      {QStringLiteral("state"), QStringLiteral("removed")}});
            removed.append(outcome.id);
        } else {
            answer.append(kept(outcome.id, outcome.reason));
        }
        if (!task)
            continue;
        workplaces::cleaned(*task, outcome.id, outcome.removed, outcome.reason, cleanup.actor);
        QJsonObject record = task->workplaceRecords.value(outcome.id).toObject();
        if (!outcome.unfinished)
            record.remove(QStringLiteral("trash"));
        if (outcome.removed || record.isEmpty())
            task->workplaceRecords.remove(outcome.id);
        else
            task->workplaceRecords.insert(outcome.id, record);
    }
    if (task && !outcomes.isEmpty()) {
        if (!removed.isEmpty())
            addHistory(*task, cleanup.actor, QStringLiteral("workplaces"),
                       say(team->language,
                           QT_TRANSLATE_NOOP("Team", "The leader cleaned up what the task made on "
                                                     "this computer: %1."))
                           .arg(removed.join(QStringLiteral(", "))));
        // Unsaved, the next call finds the places gone and records that.
        if (archived)
            (void)saveArchivedTask(team->id, *task);
        else
            (void)commit(*team, before, QStringLiteral("daemon"), {});
    }
    if (!answer.isEmpty())
        cleanup.outcome.insert(QStringLiteral("places"), answer);
    noteCleanupOutcome(cleanup.teamId, cleanup.taskId, true, cleanup.outcome);
    placeCleanups_.removeFirst();
    // Not from here: hundreds of tasks without places would each nest in the one before.
    if (!placeCleanups_.isEmpty())
        QMetaObject::invokeMethod(this, &TeamCoordinator::pumpPlaces, Qt::QueuedConnection);
}

} // namespace faifocode::daemon::teams
