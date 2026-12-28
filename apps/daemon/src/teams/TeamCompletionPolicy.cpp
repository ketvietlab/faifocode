#include "teams/TeamCompletionPolicy.h"

#include "teams/TeamRoutingEvidence.h"
#include "teams/TeamSteps.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>

namespace faifocode::daemon::teams::completion {
namespace {
bool fullHead(const QString& head) {
    static const QRegularExpression expression(QStringLiteral("\\A[0-9a-f]{40}\\z"));
    return expression.match(head).hasMatch();
}
const QString developerFix = QStringLiteral("developer_verified_fix");
const QString ownerAcceptance = QStringLiteral("owner_acceptance");

bool sourceKnown(const QString& source) {
    return source == "leader_policy" || source == "independent_review" ||
           source == "leader_review" || source == "leader_targeted_verification" ||
           source == developerFix || source == "leader_acceptance" || source == ownerAcceptance;
}
// A review round passed the work: independent_review by a reviewer, leader_review by the leader
// of a team with no reviewer. The other sources need every criterion met and dependency done.
bool reviewed(const QString& source) {
    return source == "independent_review" || source == "leader_review";
}
bool criteriaMet(const Task& task) {
    return std::all_of(task.criteria.cbegin(), task.criteria.cend(),
                       [](const Criterion& criterion) { return criterion.met; });
}
// A reviewer's findings were all p2/nit, and the task's developer fixed them on a later commit
// while the team allows it (developer_fixes_minor). Nobody else checked the fix, so this one is
// also withdrawn when the user turns the setting off (ADR 0114).
bool developerFixStands(const Team& team, const Task& task, const QString& actor) {
    const Member* member = team.member(actor);
    return team.developerFixesMinor && member && actor == task.owner &&
           member->role == role::developer &&
           review_policy::fixedByDeveloper(task.reviewFindings, task.headCommit);
}
// Whether `actor` may record an acceptance from `source` now.
bool mayAccept(const Team& team, const Task& task, const QString& source, const QString& actor) {
    if (source == ownerAcceptance)
        return actor == "user";
    if (source == developerFix)
        return developerFixStands(team, task, actor);
    const Member* member = team.member(actor);
    return sourceKnown(source) && member && actor != task.owner &&
           member->role == (source == "independent_review" ? role::reviewer : role::leader);
}
QJsonArray criteriaJson(const Task& task) {
    QJsonArray result;
    for (const Criterion& criterion : task.criteria)
        result.append(QJsonObject{{"text", criterion.text}, {"step", criterion.step}});
    return result;
}
} // namespace

bool dependenciesDone(const Team& team, const Task& task) {
    return std::all_of(task.dependsOn.cbegin(), task.dependsOn.cend(), [&](const QString& id) {
        if (const auto* dependency = team.task(id))
            return dependency->state == state::done;
        return team.archivedDoneDependencies.contains(id);
    });
}

std::optional<TaskAcceptance> fromJson(const QJsonValue& value) {
    const auto object = value.toObject();
    TaskAcceptance result{
        object.value("head").toString(),   object.value("context").toString(),
        object.value("source").toString(), object.value("actor").toString(),
        object.value("at").toString(),     object.value("repository_id").toString(),
        object.value("version").toInt()};
    if ((result.version != 1 && result.version != 2) || !fullHead(result.head) ||
        !risk::evidenceId(result.context) || !sourceKnown(result.source) ||
        result.actor.isEmpty() || result.actor.size() > 200 ||
        !QDateTime::fromString(result.at, Qt::ISODateWithMs).isValid() ||
        // Always written, and empty when the origin could not be read: without it, or as another
        // kind of value, the record is not one a daemon wrote.
        !object.value("repository_id").isString() ||
        (!result.repositoryId.isEmpty() && !risk::evidenceId(result.repositoryId)))
        return std::nullopt;
    return result;
}

QJsonObject toJson(const TaskAcceptance& acceptance) {
    return {{"version", acceptance.version},
            {"head", acceptance.head},
            {"context", acceptance.context},
            {"source", acceptance.source},
            {"actor", acceptance.actor},
            {"at", acceptance.at},
            {"repository_id", acceptance.repositoryId}};
}

QString repositoryId(QString url) {
    if (url.startsWith("git@") && !url.contains("://"))
        url = QStringLiteral("ssh://") + url.replace(u':', u'/');
    const QUrl parsed(url);
    const auto pieces = parsed.path().split(u'/', Qt::SkipEmptyParts);
    if (!parsed.isValid() || parsed.host().isEmpty() ||
        (parsed.scheme() != "https" && parsed.scheme() != "ssh") || !parsed.query().isEmpty() ||
        !parsed.fragment().isEmpty() ||
        (parsed.port(-1) != -1 && parsed.port() != (parsed.scheme() == "ssh" ? 22 : 443)) ||
        (pieces.size() != 2 && !(pieces.size() == 4 && pieces[2] == "pull")))
        return {};
    QString repository = pieces[1];
    if (repository.endsWith(".git"))
        repository.chop(4);
    static const QRegularExpression segment(QStringLiteral("\\A[A-Za-z0-9_.-]+\\z"));
    if (!segment.match(pieces[0]).hasMatch() || !segment.match(repository).hasMatch())
        return {};
    const QByteArray canonical =
        (parsed.host().toLower() + u'/' + pieces[0].toLower() + u'/' + repository.toLower())
            .toUtf8();
    return QString::fromLatin1(
        QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex());
}

namespace {
// Version 1 only, and only to judge a stored record once (upgrade): it hashed the whole team.
QString boundContext(const Team& team, const Task& task, const bool teamDecisions) {
    // Deliberately separate from receipt lifetime. Only daemon-generated audit,
    // transport revisions, merge UI bookkeeping and merge decisions are normalized;
    // the accepted delta, findings, route, requirements and policy remain bound.
    Task accepted = task;
    accepted.acceptance.reset();
    accepted.state = state::ready;
    accepted.changedRevision = 0;
    accepted.history.clear();
    accepted.mergeOffered = false;
    accepted.leaderMayMerge = false;
    // Recording the pull request of the accepted head is a report, not a change of the work:
    // the merge is checked against the accepted head, branch, repository and integration.
    accepted.pullRequest.clear();
    // A reviewer assesses the requirement itself, not the submitter's checkbox.
    // Fast-pass checkboxes are independently mandatory in valid()/decideRoute().
    for (auto& criterion : accepted.criteria)
        criterion.met = true;
    Team policy = team;
    for (const QString& id : task.dependsOn)
        if (Task* dependency = policy.task(id)) {
            dependency->state = state::todo;
            dependency->mergeOffered = false;
            dependency->leaderMayMerge = false;
        }
    // A question the leader asks about the team, not this task, does not change the accepted
    // work: raising one must not send a reviewed task back to review. A decision that changes
    // the task reaches it through its own fields, which stay bound.
    policy.decisions.removeIf([&](const Decision& d) {
        return (d.kind == "merge" && d.taskId == task.id) || (!teamDecisions && d.taskId.isEmpty());
    });
    return RoutingEvidence::semanticRevision(policy, accepted, task.headCommit);
}
// The checks that hold for a record of any version.
bool standing(const Team& team, const Task& task) {
    return task.acceptance && task.state == state::ready && fullHead(task.headCommit) &&
           task.headCommit == task.acceptance->head && task.reviewBlock.isEmpty() &&
           sourceKnown(task.acceptance->source) &&
           !(task.reviewFindings && review_policy::blocks(*task.reviewFindings)) &&
           (reviewed(task.acceptance->source) ||
            (criteriaMet(task) && dependenciesDone(team, task)));
}
// The rules version 1 was written under: the actor still has its role in the team, and nothing
// the old digest covered changed. Before team questions were left out it covered those too.
bool validVersion1(const Team& team, const Task& task) {
    return standing(team, task) &&
           mayAccept(team, task, task.acceptance->source, task.acceptance->actor) &&
           (task.acceptance->context == boundContext(team, task, false) ||
            task.acceptance->context == boundContext(team, task, true));
}
} // namespace

QString context(const Team& team, const Task& task, const TaskAcceptance& record) {
    // ADR 0134 has the table of what is in here and what is not. A field added to a task is
    // sorted there and in TeamAcceptanceRecordTest, which fails until it is.
    const Team scope = taskScope(team, task);
    QJsonArray dependencies;
    for (const QString& id : task.dependsOn) {
        // Its code and its requirements; how far it got is checked when the task finishes.
        QJsonObject entry{{"id", id}};
        if (const Task* dependency = team.task(id)) {
            const Team place = taskScope(team, *dependency);
            entry.insert("head", dependency->headCommit);
            entry.insert("branch", dependency->branch);
            entry.insert("repository", place.repository);
            entry.insert("integration", place.integrationBranch);
            entry.insert("title", dependency->title);
            entry.insert("description", dependency->description);
            entry.insert("criteria", criteriaJson(*dependency));
            entry.insert("steps", steps::toJson(*dependency));
            entry.insert("depends_on", QJsonArray::fromStringList(dependency->dependsOn));
        }
        dependencies.append(entry);
    }
    const QJsonObject accepted{
        {"version", 2},
        {"team", QString::number(team.id)},
        {"task", task.id},
        {"title", task.title},
        {"description", task.description},
        {"criteria", criteriaJson(task)},
        {"steps", steps::toJson(task)},
        {"depends_on", QJsonArray::fromStringList(task.dependsOn)},
        {"owner", task.owner},
        {"head", task.headCommit},
        {"branch", task.branch},
        {"base_commit", task.baseCommit},
        {"repository", scope.repository},
        {"integration", scope.integrationBranch},
        {"review_findings",
         task.reviewFindings ? review_policy::toJson(*task.reviewFindings) : QJsonObject{}},
        {"routing_decision",
         task.routingDecision ? risk::toJson(*task.routingDecision) : QJsonObject{}},
        {"dependencies", dependencies},
        {"record", QJsonObject{{"head", record.head},
                               {"source", record.source},
                               {"actor", record.actor},
                               {"at", record.at},
                               {"repository_id", record.repositoryId}}}};
    return QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(accepted).toJson(QJsonDocument::Compact),
                                 QCryptographicHash::Sha256)
            .toHex());
}

bool seal(const Team& team, Task& task, const QString& source, const QString& actor,
          const QString& repository) {
    task.acceptance.reset();
    if (!mayAccept(team, task, source, actor))
        return false;
    TaskAcceptance record{.head = task.headCommit,
                          .context = {},
                          .source = source,
                          .actor = actor,
                          .at = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),
                          .repositoryId = repository};
    record.context = context(team, task, record);
    task.acceptance = record;
    return true;
}

bool upgrade(Team& team) {
    // A record is judged against the team as it was stored: another task's record is part of
    // what version 1 covered.
    const Team stored = team;
    bool changed = false;
    for (qsizetype i = 0; i < team.tasks.size(); ++i) {
        const Task& was = stored.tasks.at(i);
        // A done task keeps its record as history; nothing reads it as an acceptance again.
        if (was.state != state::ready || !was.acceptance || was.acceptance->version != 1)
            continue;
        changed = true;
        Task& task = team.tasks[i];
        if (!validVersion1(stored, was)) {
            task.acceptance.reset();
            continue;
        }
        task.acceptance->version = 2;
        task.acceptance->context = context(team, task, *task.acceptance);
    }
    return changed;
}

bool valid(const Team& team, const Task& task) {
    if (!standing(team, task) || task.acceptance->version != 2)
        return false;
    // Who accepted was checked when the record was made and is sealed in it: a reviewer or a
    // leader who left or changed since does not undo a finished review. The leader voids a
    // verdict that is no longer trusted.
    const TaskAcceptance& record = *task.acceptance;
    const bool trusted = record.source == ownerAcceptance ? record.actor == "user"
                         : record.source == developerFix
                             ? developerFixStands(team, task, record.actor)
                             : !record.actor.isEmpty() && record.actor != task.owner;
    return trusted && record.context == context(team, task, record);
}

bool canFinish(const Team& team, const Task& task) {
    return valid(team, task) && risk::evidenceId(task.acceptance->repositoryId) &&
           dependenciesDone(team, task);
}
} // namespace faifocode::daemon::teams::completion
