#include "teams/TeamCompletionPolicy.h"

#include "teams/TeamRoutingEvidence.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>

namespace faifocode::daemon::teams::completion {
namespace {
bool fullHead(const QString& head) {
    static const QRegularExpression expression(QStringLiteral("\\A[0-9a-f]{40}\\z"));
    return expression.match(head).hasMatch();
}
bool sourceKnown(const QString& source) {
    return source == "leader_policy" || source == "independent_review" ||
           source == "leader_review" || source == "leader_targeted_verification" ||
           source == "developer_verified_fix" || source == "leader_acceptance" ||
           source == "owner_acceptance";
}
} // namespace

std::optional<TaskAcceptance> fromJson(const QJsonValue& value) {
    const auto object = value.toObject();
    TaskAcceptance result{
        object.value("head").toString(),   object.value("context").toString(),
        object.value("source").toString(), object.value("actor").toString(),
        object.value("at").toString(),     object.value("repository_id").toString()};
    if (object.value("version").toInt() != 1 || !fullHead(result.head) ||
        !risk::evidenceId(result.context) || !sourceKnown(result.source) ||
        result.actor.isEmpty() || result.actor.size() > 200 ||
        !QDateTime::fromString(result.at, Qt::ISODateWithMs).isValid() ||
        (!result.repositoryId.isEmpty() && !risk::evidenceId(result.repositoryId)))
        return std::nullopt;
    return result;
}

QJsonObject toJson(const TaskAcceptance& acceptance) {
    return {{"version", 1},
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
} // namespace

QString context(const Team& team, const Task& task) { return boundContext(team, task, false); }

void seal(const Team& team, Task& task, const QString& source, const QString& actor,
          const QString& repository) {
    task.acceptance = TaskAcceptance{task.headCommit,
                                     context(team, task),
                                     source,
                                     actor,
                                     QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),
                                     repository};
}

bool valid(const Team& team, const Task& task) {
    if (!task.acceptance || task.state != state::ready || !fullHead(task.headCommit) ||
        task.headCommit != task.acceptance->head || !task.reviewBlock.isEmpty() ||
        !sourceKnown(task.acceptance->source) ||
        (task.reviewFindings && review_policy::blocks(*task.reviewFindings)))
        return false;
    const Member* actor = team.member(task.acceptance->actor);
    // owner_acceptance: the user closed the findings; the user is never a team member.
    // leader_review: the leader's own review round, on a team with no reviewer. It passed the
    // same review a reviewer's does, so it is checked as one, by the leader's role.
    const bool reviewed = task.acceptance->source == "independent_review" ||
                          task.acceptance->source == "leader_review";
    // developer_verified_fix: a reviewer's findings were all p2/nit, and the task's developer
    // fixed them on a later commit while the team allows it (developer_fixes_minor).
    const bool developerFix = task.acceptance->source == "developer_verified_fix" &&
                              team.developerFixesMinor && actor && actor->sessionId == task.owner &&
                              actor->role == role::developer &&
                              review_policy::fixedByDeveloper(task.reviewFindings, task.headCommit);
    const bool trusted =
        task.acceptance->source == "owner_acceptance" ? task.acceptance->actor == "user"
        : task.acceptance->source == "developer_verified_fix"
            ? developerFix
            : actor && actor->sessionId != task.owner &&
                  (task.acceptance->source == "independent_review" ? actor->role == role::reviewer
                                                                   : actor->role == role::leader);
    if (!trusted)
        return false;
    if (!reviewed &&
        (!std::all_of(task.criteria.cbegin(), task.criteria.cend(),
                      [](const Criterion& c) { return c.met; }) ||
         !std::all_of(task.dependsOn.cbegin(), task.dependsOn.cend(), [&](const QString& id) {
             const Task* dependency = team.task(id);
             return dependency && dependency->state == state::done;
         })))
        return false;
    // Acceptances sealed before team questions were left out keep matching until one changes.
    return task.acceptance->context == context(team, task) ||
           task.acceptance->context == boundContext(team, task, true);
}

bool canFinish(const Team& team, const Task& task) {
    return valid(team, task) && risk::evidenceId(task.acceptance->repositoryId) &&
           std::all_of(task.dependsOn.cbegin(), task.dependsOn.cend(), [&](const QString& id) {
               const Task* dependency = team.task(id);
               return dependency && dependency->state == state::done;
           });
}
} // namespace faifocode::daemon::teams::completion
