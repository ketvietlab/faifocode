#include "teams/TeamWorkplaces.h"
#include "teams/TeamCoordinator.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>

namespace faifocode::daemon::teams {
namespace workplaces {
namespace {

const QString local = QStringLiteral("local");
const QString daemonReporter = QStringLiteral("daemon");
constexpr qsizetype maximumPath = 1024;
constexpr qsizetype maximumReason = 500;

QString text(const QJsonObject& object, const char* key) {
    return object.value(QLatin1String(key)).toString();
}

TeamError invalid(const QString& message) { return {QStringLiteral("invalid_payload"), message}; }

qsizetype indexOf(const Task& task, const QString& id) {
    for (qsizetype index = 0; index < task.workplaces.size(); ++index)
        if (text(task.workplaces.at(index).toObject(), "id") == id)
            return index;
    return -1;
}

qsizetype indexOf(const Task& task, const QString& machine, const QString& path) {
    for (qsizetype index = 0; index < task.workplaces.size(); ++index) {
        const QJsonObject place = task.workplaces.at(index).toObject();
        if (text(place, "machine") == machine && text(place, "path") == path)
            return index;
    }
    return -1;
}

// Never an id used before: a withdrawn place's number is not given to another one.
QString nextId(Task& task) { return QStringLiteral("W-%1").arg(++task.workplacesNumbered); }

void append(Task& task, const QString& machine, const QString& path, const QString& kind,
            const bool shared, const QString& actor) {
    task.workplaces.append(QJsonObject{{QStringLiteral("id"), nextId(task)},
                                       {QStringLiteral("machine"), machine},
                                       {QStringLiteral("path"), path},
                                       {QStringLiteral("kind"), kind},
                                       {QStringLiteral("shared"), shared},
                                       {QStringLiteral("reported_by"), actor},
                                       {QStringLiteral("reported_at"), nowIso()}});
}

// The daemon makes no other checkout for a task.
bool isWorktree(const QJsonObject& place) {
    return text(place, "reported_by") == daemonReporter &&
           text(place, "kind") == QStringLiteral("checkout");
}

TeamError unknownPlace(const Task& task, const QString& id) {
    return {QStringLiteral("place_not_found"),
            QStringLiteral("%1 has no place %2.").arg(task.id, id.left(40))};
}

} // namespace

Location location(const QString& machine, const QString& path, const QString& kind) {
    static const QStringList kinds{QStringLiteral("checkout"), QStringLiteral("build"),
                                   QStringLiteral("cache"),    QStringLiteral("log"),
                                   QStringLiteral("temp"),     QStringLiteral("simulator"),
                                   QStringLiteral("app")};
    const auto refuse = [](const QString& error) {
        return Location{.machine = {}, .path = {}, .error = error};
    };
    if (!kinds.contains(kind))
        return refuse(QStringLiteral("kind is one of: %1.").arg(kinds.join(QStringLiteral(", "))));
    // A name, never an option, an account or a command line for ssh.
    static const QRegularExpression name(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._-]{0,63}\\z"));
    const QString where = machine.trimmed().isEmpty() ? local : machine.trimmed();
    if (!name.match(where).hasMatch())
        return refuse(QStringLiteral("machine is \"local\" for the computer FaifoCode runs on, or "
                                     "the short name of another one."));
    const QString host = where.compare(local, Qt::CaseInsensitive) == 0 ? local : where;
    QString place = path.trimmed();
    if (kind == QStringLiteral("simulator")) {
        static const QRegularExpression udid(
            QStringLiteral("\\A[0-9A-F]{8}(-[0-9A-F]{4}){3}-[0-9A-F]{12}\\z"));
        place = place.toUpper();
        if (!udid.match(place).hasMatch())
            return refuse(QStringLiteral("The path of a simulator is its UDID."));
        return {.machine = host, .path = place, .error = {}};
    }
    if (place.size() > maximumPath)
        return refuse(QStringLiteral("A path has at most %1 characters.").arg(maximumPath));
    if (std::ranges::any_of(place, [](const QChar character) {
            return character.category() == QChar::Other_Control || character == QLatin1Char('*') ||
                   character == QLatin1Char('?');
        }))
        return refuse(QStringLiteral("Name one exact folder, without wildcards or line breaks."));
    static const QRegularExpression windows(QStringLiteral("\\A([A-Za-z]:[\\\\/]|\\\\\\\\)"));
    const bool windowsPath = windows.match(place).hasMatch();
    if (!windowsPath && !place.startsWith(QLatin1Char('/')))
        return refuse(QStringLiteral("Give the absolute path on that machine, without ~."));
    if (host == local && !QDir::isAbsolutePath(place))
        return refuse(QStringLiteral("This is not an absolute path on this computer."));
    static const QRegularExpression slashes(QStringLiteral("[\\\\/]+"));
    const QStringList parts = windowsPath ? place.split(slashes, Qt::SkipEmptyParts)
                                          : place.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.contains(QStringLiteral("..")) || parts.contains(QStringLiteral(".")))
        return refuse(QStringLiteral("Give the path without . or .. in it."));
    // A drive's root, or a network share itself.
    if (parts.size() < (!windowsPath ? 1 : place.startsWith(QLatin1Char('\\')) ? 3 : 2))
        return refuse(QStringLiteral("This is the root of a disk, not a task's folder."));
    if (!windowsPath)
        place = QLatin1Char('/') + parts.join(QLatin1Char('/'));
    while (place.endsWith(QLatin1Char('\\')) || place.endsWith(QLatin1Char('/')))
        place.chop(1);
    return {.machine = host, .path = place, .error = {}};
}

std::optional<TeamError> report(Task& task, const QJsonObject& place, const Reporter& by) {
    const QString kind = text(place, "kind");
    const Location at = location(text(place, "machine"), text(place, "path"), kind);
    if (!at.error.isEmpty())
        return invalid(at.error);
    const qsizetype known = indexOf(task, at.machine, at.path);
    if (known < 0) {
        const auto mine = std::ranges::count_if(task.workplaces, [&](const auto& value) {
            return text(value.toObject(), "reported_by") == by.id;
        });
        if (mine >= maximumPerReporter)
            return TeamError{QStringLiteral("too_many_places"),
                             QStringLiteral("One member reports at most %1 places for a task. "
                                            "Report the folder that holds them.")
                                 .arg(maximumPerReporter)};
        append(task, at.machine, at.path, kind, place.value(QStringLiteral("shared")).toBool(),
               by.id);
        return std::nullopt;
    }
    QJsonObject stored = task.workplaces.at(known).toObject();
    const QString reporter = text(stored, "reported_by");
    // FaifoCode keeps its own places; naming one again changes nothing.
    if (reporter == daemonReporter)
        return std::nullopt;
    const bool was = stored.value(QStringLiteral("shared")).toBool();
    const bool shared = place.value(QStringLiteral("shared")).toBool(was);
    if (was && !shared && reporter != by.id && !by.leader)
        return TeamError{QStringLiteral("not_owner"),
                         QStringLiteral("%1 was reported as shared by another member. Only that "
                                        "member or the leader changes it.")
                             .arg(text(stored, "id"))};
    stored.insert(QStringLiteral("kind"), kind);
    stored.insert(QStringLiteral("shared"), shared);
    if (place.value(QStringLiteral("reopen")).toBool() &&
        stored.contains(QStringLiteral("cleanup"))) {
        stored.remove(QStringLiteral("cleanup"));
        stored.insert(QStringLiteral("reported_at"), nowIso());
        task.history.append(
            {.at = nowIso(),
             .actor = by.id,
             .kind = QStringLiteral("workplaces"),
             .text = say(by.language, QT_TRANSLATE_NOOP("Team", "Workplace %1 is in use again."))
                         .arg(text(stored, "id")),
             .data = {}});
    }
    task.workplaces.replace(known, stored);
    return std::nullopt;
}

std::optional<TeamError> withdraw(Task& task, const QString& id, const Reporter& by) {
    const qsizetype index = indexOf(task, id);
    if (index < 0)
        return unknownPlace(task, id);
    const QJsonObject stored = task.workplaces.at(index).toObject();
    const QString reporter = text(stored, "reported_by");
    if (reporter == daemonReporter || (reporter != by.id && !by.leader))
        return TeamError{QStringLiteral("not_owner"),
                         reporter == daemonReporter
                             ? QStringLiteral("FaifoCode made %1 and keeps its record.").arg(id)
                             : QStringLiteral("Only the member who reported %1 or the leader "
                                              "withdraws it.")
                                   .arg(id)};
    task.workplaces.removeAt(index);
    task.history.append(
        {.at = nowIso(),
         .actor = by.id,
         .kind = QStringLiteral("workplaces"),
         .text = say(by.language,
                     QT_TRANSLATE_NOOP("Team",
                                       "Workplace %1 was withdrawn: it was reported by mistake."))
                     .arg(id),
         .data = stored});
    return std::nullopt;
}

std::optional<TeamError> mark(Task& task, const QJsonObject& mark, const Reporter& by) {
    const QString id = text(mark, "id");
    const QString outcome = text(mark, "state");
    const QString reason = text(mark, "reason").trimmed();
    const qsizetype index = indexOf(task, id);
    if (index < 0)
        return unknownPlace(task, id);
    static const QStringList outcomes{QStringLiteral("removed"), QStringLiteral("kept"),
                                      QStringLiteral("unreachable")};
    if (!outcomes.contains(outcome))
        return invalid(QStringLiteral("state is removed, kept or unreachable."));
    if (outcome != QStringLiteral("removed") && reason.isEmpty())
        return invalid(QStringLiteral("Say why %1 is %2.").arg(id, outcome));
    if (reason.size() > maximumReason)
        return invalid(QStringLiteral("A reason has at most %1 characters.").arg(maximumReason));
    QJsonObject stored = task.workplaces.at(index).toObject();
    if (text(stored, "reported_by") == daemonReporter)
        return TeamError{
            QStringLiteral("not_owner"),
            QStringLiteral("FaifoCode records %1 itself. Use team_task_cleanup.").arg(id)};
    if (outcome == QStringLiteral("removed") && text(stored, "machine") == local &&
        text(stored, "kind") != QStringLiteral("simulator")) {
        const QFileInfo folder(text(stored, "path"));
        if (folder.exists() || folder.isSymLink())
            return TeamError{QStringLiteral("place_still_there"),
                             QStringLiteral("%1 is still on this computer.").arg(id)};
    }
    QJsonObject cleanup{{QStringLiteral("state"), outcome},
                        {QStringLiteral("at"), nowIso()},
                        {QStringLiteral("by"), by.id}};
    if (!reason.isEmpty())
        cleanup.insert(QStringLiteral("reason"), reason);
    stored.insert(QStringLiteral("cleanup"), cleanup);
    task.workplaces.replace(index, stored);
    return std::nullopt;
}

QString daemonPlace(Task& task, const QString& path, const QString& kind) {
    const qsizetype known = indexOf(task, local, path);
    if (known >= 0) {
        QJsonObject stored = task.workplaces.at(known).toObject();
        const QString outcome =
            stored.value(QStringLiteral("cleanup"))[QStringLiteral("state")].toString();
        if (text(stored, "reported_by") == daemonReporter && outcome != QStringLiteral("removed")) {
            // One that a cleanup kept is in use again.
            stored.remove(QStringLiteral("cleanup"));
            task.workplaces.replace(known, stored);
            return text(stored, "id");
        }
        // Made again at the same path after a removal, or named by a member before.
        task.workplaces.removeAt(known);
    }
    append(task, local, path, kind, false, daemonReporter);
    return text(task.workplaces.last().toObject(), "id");
}

void cleaned(Task& task, const QString& id, const bool removed, const QString& reason,
             const QString& actor) {
    const qsizetype known = indexOf(task, id);
    if (known < 0)
        return;
    QJsonObject stored = task.workplaces.at(known).toObject();
    QJsonObject cleanup{
        {QStringLiteral("state"), removed ? QStringLiteral("removed") : QStringLiteral("kept")},
        {QStringLiteral("at"), nowIso()},
        {QStringLiteral("by"), actor}};
    if (!removed)
        cleanup.insert(QStringLiteral("reason"), reason.left(maximumReason));
    stored.insert(QStringLiteral("cleanup"), cleanup);
    task.workplaces.replace(known, stored);
}

bool isLeft(const QJsonObject& place) {
    return text(place, "machine") == local && !isWorktree(place) &&
           place.value(QStringLiteral("cleanup"))[QStringLiteral("state")].toString() !=
               QStringLiteral("removed");
}

void worktreeMade(Task& task, const QString& path) {
    if (!path.isEmpty())
        (void)daemonPlace(task, path, QStringLiteral("checkout"));
}

void worktreeRemoved(Task& task, const QString& path, const QString& actor) {
    // A task from before places were recorded has none.
    if (const qsizetype known = indexOf(task, local, path); known >= 0)
        cleaned(task, text(task.workplaces.at(known).toObject(), "id"), true, {}, actor);
}

QStringList unconfirmed(const Task& task) {
    QStringList missing;
    if (task.workplacesNumbered == 0)
        return missing;
    for (const QString& member : {task.owner, task.reviewer})
        if (!member.isEmpty() && !task.workplacesConfirmed.contains(member) &&
            !missing.contains(member))
            missing.append(member);
    return missing;
}

} // namespace workplaces

namespace {

TeamError notFound() {
    return {QStringLiteral("team_not_found"), QStringLiteral("The team does not exist.")};
}

TeamError taskNotFound(const QString& id) {
    return {QStringLiteral("task_not_found"), QStringLiteral("There is no task %1.").arg(id)};
}

} // namespace

TeamResult TeamCoordinator::reportPlaces(const qint64 teamId, const QString& taskId,
                                         const QJsonObject& changes, const QString& actor) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    const Team before = *team;
    Task* task = team->task(taskId);
    if (!task)
        return {.error = taskNotFound(taskId)};
    const Member* member = team->member(actor);
    const bool leader = member && member->role == role::leader;
    if (!leader && (!member || (task->owner != actor && task->reviewer != actor)))
        return {.error = TeamError{QStringLiteral("not_owner"),
                                   QStringLiteral("Only the owner of %1, its reviewer and the "
                                                  "leader report where they worked on it.")
                                       .arg(taskId)}};
    const QJsonArray marks = changes.value(QStringLiteral("cleaned")).toArray();
    if (!marks.isEmpty() && !leader)
        return {.error = TeamError{QStringLiteral("role_forbidden"),
                                   QStringLiteral("Only the leader records what was cleaned.")}};
    const workplaces::Reporter by{.id = actor, .leader = leader, .language = team->language};
    std::optional<TeamError> refused;
    for (const QJsonValue& id : changes.value(QStringLiteral("withdraw")).toArray())
        if (!refused)
            refused = workplaces::withdraw(*task, id.toString(), by);
    for (const QJsonValue& place : changes.value(QStringLiteral("places")).toArray())
        if (!refused)
            refused = workplaces::report(*task, place.toObject(), by);
    for (const QJsonValue& cleaned : marks)
        if (!refused)
            refused = workplaces::mark(*task, cleaned.toObject(), by);
    // Later, a folder that is gone and a disk that is not mounted look the same.
    for (const QJsonValue& value : std::as_const(task->workplaces)) {
        const QJsonObject place = value.toObject();
        const QString id = place.value(QStringLiteral("id")).toString();
        if (refused || !workplaces::isLeft(place) || task->workplaceRecords.contains(id) ||
            place.value(QStringLiteral("kind")).toString() == QStringLiteral("simulator"))
            continue;
        const QString volume =
            host_->placeIdentity(place.value(QStringLiteral("path")).toString()).volume;
        if (!volume.isEmpty())
            task->workplaceRecords.insert(id, QJsonObject{{QStringLiteral("volume"), volume}});
    }
    if (changes.value(QStringLiteral("confirm")).toBool())
        task->workplacesConfirmed.insert(actor, nowIso());
    // All of it or nothing: a list half written would look complete.
    if (!refused)
        refused = commit(*team, before, actor, {});
    if (refused) {
        *team = before;
        return {.error = refused};
    }
    return {.error = std::nullopt, .teamId = teamId};
}

} // namespace faifocode::daemon::teams
