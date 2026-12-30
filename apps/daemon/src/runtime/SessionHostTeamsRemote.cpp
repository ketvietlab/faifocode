// ADR 0116: team commands from a paired phone. The cloud layer opens and scopes them; here
// each one is held to the fields the phone may send, then runs through teamCommand, the
// path a local client's request takes, and its answer is projected for the phone.
#include "runtime/SessionHost.h"
#include "teams/TeamPlanningView.h"

#include "teams/TeamRemoteView.h"
#include "teams/TeamRules.h"

#include <QDateTime>
#include <QJsonArray>
#include <QPointer>
#include <QSet>

#include <cmath>

namespace faifocode::daemon {
namespace {

QJsonObject refusal(const QString& code, const QString& message) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), code},
            {QStringLiteral("error_message"), message}};
}

QJsonObject invalid(const QString& message) {
    return refusal(QStringLiteral("invalid_payload"), message);
}

const QHash<QString, QSet<QString>>& allowedFields() {
    static const QHash<QString, QSet<QString>> fields{
        {QStringLiteral("team.list"), {}},
        {"team.planning.overview", {"team_id"}},
        {"team.planning.history", {"team_id", "before", "limit"}},
        {"team.planning.round.get", {"team_id", "round", "revision"}},
        {QStringLiteral("team.get"), {QStringLiteral("team_id"), QStringLiteral("known_revision")}},
        {QStringLiteral("team.task.get"),
         {QStringLiteral("team_id"), QStringLiteral("task_id"), QStringLiteral("history_limit"),
          QStringLiteral("history_before"), QStringLiteral("round")}},
        // ADR 2026-12-28.
        {QStringLiteral("team.refresh"),
         {QStringLiteral("team_id"), QStringLiteral("delete_history"),
          QStringLiteral("confirmation"), QStringLiteral("expected_revision"),
          QStringLiteral("expires_at"), QStringLiteral("handover")}},
        {"team.refresh_handover.prepare", {"team_id", "expected_revision", "expires_at"}},
        {"team.refresh_handover.get", {"team_id"}},
        {"team.refresh_handover.save", {"team_id", "draft_id", "revision", "note", "expires_at"}},
        {"team.refresh_handover.discard", {"team_id", "draft_id", "expires_at"}},
        {QStringLiteral("team.rounds.list"),
         {QStringLiteral("team_id"), QStringLiteral("before"), QStringLiteral("limit")}},
        {QStringLiteral("team.round.get"),
         {QStringLiteral("team_id"), QStringLiteral("round"), QStringLiteral("section"),
          QStringLiteral("before"), QStringLiteral("limit")}},
        {QStringLiteral("team.updates.list"),
         {QStringLiteral("team_id"), QStringLiteral("before_id"), QStringLiteral("limit")}},
        {QStringLiteral("team.decision.list"),
         {QStringLiteral("team_id"), QStringLiteral("state"), QStringLiteral("before_id"),
          QStringLiteral("limit")}},
        {QStringLiteral("team.decision.answer"),
         {QStringLiteral("team_id"), QStringLiteral("decision_id"), QStringLiteral("choice"),
          QStringLiteral("text"), QStringLiteral("expected_revision")}},
        {QStringLiteral("team.update"),
         {QStringLiteral("team_id"), QStringLiteral("paused"), QStringLiteral("merge_policy"),
          QStringLiteral("turn_budget"), QStringLiteral("language"),
          QStringLiteral("expected_revision"), "planning", "planning_workflow",
          "planning_sdd_version"}},
        {QStringLiteral("team.delete"),
         {QStringLiteral("team_id"), QStringLiteral("confirmation"),
          QStringLiteral("expected_revision")}},
        // `repository` is the path the cloud layer resolved from the envelope's repositoryId.
        {QStringLiteral("team.create"),
         {QStringLiteral("repository"), QStringLiteral("name"), QStringLiteral("goal"),
          QStringLiteral("integration_branch"), QStringLiteral("merge_policy"),
          QStringLiteral("leader_writes_requirements"), QStringLiteral("execution_policy"),
          QStringLiteral("risk_acknowledged"), QStringLiteral("plan"),
          QStringLiteral("turn_budget"), QStringLiteral("language"), "planning",
          "planning_workflow", "planning_sdd_version"}},
        // T-10: an older phone may still send a lane's `paths`; it is accepted and ignored.
        // T-18: `developers` adds several at once, as a local client does (T-4).
        {QStringLiteral("team.member.add"),
         {QStringLiteral("team_id"), QStringLiteral("role"), QStringLiteral("name"),
          QStringLiteral("lane"), QStringLiteral("paths"), QStringLiteral("developers"),
          QStringLiteral("provider"), QStringLiteral("model"), QStringLiteral("effort"),
          QStringLiteral("expected_revision")}},
        {QStringLiteral("team.member.remove"),
         {QStringLiteral("team_id"), QStringLiteral("session_id"),
          QStringLiteral("expected_revision")}},
        {QStringLiteral("team.member.join"),
         {QStringLiteral("team_id"), QStringLiteral("session_id"), QStringLiteral("lane"),
          QStringLiteral("paths"), QStringLiteral("expected_revision")}},
        // T-2: the members are session ids, as team.member.remove names them.
        {QStringLiteral("team.provider.set"),
         {QStringLiteral("team_id"), QStringLiteral("provider"), QStringLiteral("model"),
          QStringLiteral("effort"), QStringLiteral("members"), QStringLiteral("execution_policy"),
          QStringLiteral("risk_acknowledged"), QStringLiteral("expected_revision")}},
        {QStringLiteral("team.task.handover"),
         {QStringLiteral("team_id"), QStringLiteral("task_id"), QStringLiteral("owner"),
          QStringLiteral("reason"), QStringLiteral("expected_revision")}},
        {QStringLiteral("team.task.update"),
         {QStringLiteral("team_id"), QStringLiteral("task_id"), QStringLiteral("title"),
          QStringLiteral("description"), QStringLiteral("lane"), QStringLiteral("depends_on"),
          QStringLiteral("branch_type"), QStringLiteral("branch_slug"),
          QStringLiteral("pull_request"), QStringLiteral("note"), QStringLiteral("met"),
          QStringLiteral("expected_revision")}},
        {QStringLiteral("team.task.close"),
         {QStringLiteral("team_id"), QStringLiteral("task_id"), QStringLiteral("note"),
          QStringLiteral("evidence"), QStringLiteral("expected_revision")}},
        {QStringLiteral("team.task.step.add"),
         {QStringLiteral("team_id"), QStringLiteral("task_id"), QStringLiteral("step"),
          QStringLiteral("expected_revision")}},
        {QStringLiteral("team.task.step.remove"),
         {QStringLiteral("team_id"), QStringLiteral("task_id"), QStringLiteral("step"),
          QStringLiteral("expected_revision")}},
        {QStringLiteral("team.review.decide"),
         {QStringLiteral("team_id"), QStringLiteral("task_id"), QStringLiteral("action"),
          QStringLiteral("findings"), QStringLiteral("resolutions"), QStringLiteral("note"),
          QStringLiteral("reason"), QStringLiteral("expected_revision")}}};
    return fields;
}

// T-18: the shape of `developers` the contract allows: one to ten {name, lane?}, and never
// beside a single `name`, `lane` or `paths`. Names, lanes and room are checked as for a local
// client, before any conversation starts.
std::optional<QJsonObject> developersRefusal(const QJsonObject& payload) {
    if (!payload.contains(QStringLiteral("developers")))
        return std::nullopt;
    if (payload.contains(QStringLiteral("name")) || payload.contains(QStringLiteral("lane")) ||
        payload.contains(QStringLiteral("paths")))
        return invalid(QStringLiteral("Name the developers to add in developers, or one "
                                      "developer with name."));
    const QJsonValue value = payload.value(QStringLiteral("developers"));
    const QJsonArray developers = value.toArray();
    if (!value.isArray() || developers.isEmpty() || developers.size() > teams::maximumDevelopers)
        return invalid(QStringLiteral("Name one to ten developers to add."));
    for (const QJsonValue& entry : developers) {
        const QJsonObject developer = entry.toObject();
        const QJsonValue lane = developer.value(QStringLiteral("lane"));
        if (!entry.isObject() || !developer.value(QStringLiteral("name")).isString() ||
            (!lane.isUndefined() && !lane.isString()))
            return invalid(QStringLiteral("Each developer to add has a name and may have a lane."));
        for (auto it = developer.constBegin(); it != developer.constEnd(); ++it)
            if (it.key() != QStringLiteral("name") && it.key() != QStringLiteral("lane"))
                return invalid(QStringLiteral("A paired device cannot send a developer with %1.")
                                   .arg(it.key()));
        if (!lane.toString().trimmed().isEmpty())
            if (const auto refused =
                    teams::rules::validName(lane.toString(), QStringLiteral("a lane")))
                return refusal(refused->code, refused->message);
    }
    return std::nullopt;
}

bool wholeNumber(const QJsonValue& value) {
    const double number = value.toDouble(-1);
    return value.isDouble() && std::isfinite(number) && number == std::floor(number);
}

bool validTaskId(const QJsonObject& payload) {
    const QJsonValue taskId = payload.value(QStringLiteral("task_id"));
    return taskId.isString() && !taskId.toString().trimmed().isEmpty() &&
           taskId.toString().size() <= 32;
}

std::optional<QJsonObject> taskUpdateRefusal(const QJsonObject& payload) {
    bool anyChange = false;
    for (const QString& key :
         {QStringLiteral("title"), QStringLiteral("description"), QStringLiteral("lane"),
          QStringLiteral("depends_on"), QStringLiteral("branch_type"),
          QStringLiteral("branch_slug"), QStringLiteral("pull_request"), QStringLiteral("note"),
          QStringLiteral("met")})
        anyChange = anyChange || payload.contains(key);
    if (!anyChange)
        return invalid(QStringLiteral("Name at least one task field to update."));
    for (const QString& key :
         {QStringLiteral("title"), QStringLiteral("description"), QStringLiteral("lane"),
          QStringLiteral("branch_type"), QStringLiteral("branch_slug"),
          QStringLiteral("pull_request"), QStringLiteral("note")}) {
        if (payload.contains(key) && !payload.value(key).isString())
            return invalid(QStringLiteral("%1 must be text.").arg(key));
    }
    if (payload.value(QStringLiteral("pull_request")).toString().size() > 500)
        return invalid(QStringLiteral("Pull request URL is too long."));
    if (payload.value(QStringLiteral("note")).toString().size() > 16000)
        return invalid(QStringLiteral("The note is longer than 16,000 characters."));
    if (payload.value(QStringLiteral("lane")).toString().trimmed().size() > 120)
        return invalid(QStringLiteral("The lane is longer than 120 characters."));
    if (payload.contains(QStringLiteral("depends_on"))) {
        const QJsonValue value = payload.value(QStringLiteral("depends_on"));
        const QJsonArray dependencies = value.toArray();
        if (!value.isArray() || dependencies.size() > 50)
            return invalid(QStringLiteral("Task dependencies must be an array of at most 50."));
        for (const QJsonValue& item : dependencies)
            if (!item.isString() || item.toString().trimmed().isEmpty() ||
                item.toString().size() > 32)
                return invalid(QStringLiteral("Each dependency must name a task id."));
    }
    if (payload.contains(QStringLiteral("met"))) {
        const QJsonValue value = payload.value(QStringLiteral("met"));
        const QJsonArray marks = value.toArray();
        if (!value.isArray() || marks.size() > teams::maximumCriteria)
            return invalid(QStringLiteral("Criteria marks must be a bounded list."));
        for (const QJsonValue& entry : marks) {
            const QJsonObject mark = entry.toObject();
            const QJsonValue index = mark.value(QStringLiteral("index"));
            const QJsonValue met = mark.value(QStringLiteral("met"));
            if (!entry.isObject() || mark.size() != 2 || !wholeNumber(index) ||
                index.toInteger() < 0 || index.toInteger() >= teams::maximumCriteria ||
                !met.isBool())
                return invalid(QStringLiteral("Each criterion mark needs index and met."));
        }
    }
    return std::nullopt;
}

std::optional<QJsonObject> taskCloseRefusal(const QJsonObject& payload) {
    const QJsonValue note = payload.value(QStringLiteral("note"));
    if (!note.isString() || note.toString().trimmed().isEmpty() || note.toString().size() > 2000)
        return invalid(QStringLiteral("Say in a note of 1 to 2,000 characters why the task is "
                                      "closed."));
    if (payload.contains(QStringLiteral("evidence"))) {
        const QJsonValue evidence = payload.value(QStringLiteral("evidence"));
        if (!evidence.isString() || evidence.toString().trimmed().size() > 500)
            return invalid(QStringLiteral("Evidence must be text of at most 500 characters."));
    }
    return std::nullopt;
}

std::optional<QJsonObject> taskStepAddRefusal(const QJsonObject& payload) {
    const QJsonValue stepValue = payload.value(QStringLiteral("step"));
    if (!stepValue.isObject())
        return invalid(QStringLiteral("Describe the step to add."));
    const QJsonObject step = stepValue.toObject();
    for (auto it = step.constBegin(); it != step.constEnd(); ++it)
        if (it.key() != QStringLiteral("title") && it.key() != QStringLiteral("kind") &&
            it.key() != QStringLiteral("criteria"))
            return invalid(QStringLiteral("A step accepts title, kind and criteria only."));
    if (!step.value(QStringLiteral("title")).isString() ||
        (step.contains(QStringLiteral("kind")) && !step.value(QStringLiteral("kind")).isString()) ||
        !step.value(QStringLiteral("criteria")).isArray() ||
        step.value(QStringLiteral("criteria")).toArray().size() > teams::maximumCriteria)
        return invalid(QStringLiteral("A step needs a title and bounded criteria list."));
    for (const QJsonValue& item : step.value(QStringLiteral("criteria")).toArray())
        if (!item.isString())
            return invalid(QStringLiteral("Each step criterion must be text."));
    return std::nullopt;
}

std::optional<QJsonObject> reviewDecideRefusal(const QJsonObject& payload) {
    if (payload.contains(QStringLiteral("action"))) {
        const QJsonValue action = payload.value(QStringLiteral("action"));
        if (!action.isString())
            return invalid(QStringLiteral("The review decision action must be text."));
        if (action.toString() == QStringLiteral("resolve_findings"))
            return refusal(QStringLiteral("role_forbidden"),
                           QStringLiteral("Only the team's leader arbitrates with host receipts."));
        if (action.toString() != QStringLiteral("accept_findings"))
            return invalid(
                QStringLiteral("Choose accept_findings to decide open findings as owner."));
    }
    const bool hasFindings = payload.contains(QStringLiteral("findings"));
    const bool hasResolutions = payload.contains(QStringLiteral("resolutions"));
    if (hasFindings == hasResolutions)
        return invalid(QStringLiteral("Name the findings to close."));
    const QJsonValue listValue = hasFindings ? payload.value(QStringLiteral("findings"))
                                             : payload.value(QStringLiteral("resolutions"));
    const QJsonArray list = listValue.toArray();
    if (!listValue.isArray() || list.isEmpty() || list.size() > 32)
        return invalid(QStringLiteral("Name 1 to 32 findings to close."));
    for (const QJsonValue& entry : list) {
        if (!entry.isObject())
            return invalid(QStringLiteral("Each finding resolution must be an object."));
        const QJsonObject item = entry.toObject();
        for (auto it = item.constBegin(); it != item.constEnd(); ++it)
            if (it.key() != QStringLiteral("id") && it.key() != QStringLiteral("status") &&
                it.key() != QStringLiteral("task") && it.key() != QStringLiteral("criterion") &&
                it.key() != QStringLiteral("reason"))
                return invalid(
                    QStringLiteral("Unknown field %1 in finding resolution.").arg(it.key()));
        const QJsonValue id = item.value(QStringLiteral("id"));
        const QString status = item.value(QStringLiteral("status")).toString();
        if (!id.isString() || id.toString().trimmed().isEmpty() || id.toString().size() > 64)
            return invalid(QStringLiteral("Name each finding id."));
        if (status == QStringLiteral("accepted")) {
            if (item.contains(QStringLiteral("task")) || item.contains(QStringLiteral("criterion")))
                return invalid(
                    QStringLiteral("Accepted findings cannot name a handover task or criterion."));
        } else if (status == QStringLiteral("handed_over")) {
            const QJsonValue target = item.value(QStringLiteral("task"));
            const QJsonValue criterion = item.value(QStringLiteral("criterion"));
            if (!target.isString() || target.toString().trimmed().isEmpty() ||
                target.toString().size() > 32 || !criterion.isString() ||
                criterion.toString().trimmed().isEmpty() || criterion.toString().size() > 2000)
                return invalid(
                    QStringLiteral("Handed over findings require a target task and criterion."));
        } else {
            return invalid(QStringLiteral("Each finding status must be accepted or handed_over."));
        }
    }
    const bool hasNote = payload.contains(QStringLiteral("note"));
    const bool hasReason = payload.contains(QStringLiteral("reason"));
    if (hasNote == hasReason)
        return invalid(QStringLiteral("Say in a note why the findings are closed."));
    const QJsonValue noteValue =
        hasNote ? payload.value(QStringLiteral("note")) : payload.value(QStringLiteral("reason"));
    if (!noteValue.isString() || noteValue.toString().trimmed().isEmpty() ||
        noteValue.toString().size() > 2000)
        return invalid(QStringLiteral("Say in a note of 1 to 2,000 characters why the findings "
                                      "are closed."));
    return std::nullopt;
}

bool pageLimit(const QJsonObject& payload, const QString& key) {
    const QJsonValue value = payload.value(key);
    return value.isUndefined() || (value.isDouble() && value.toInteger() >= 1 &&
                                   value.toInteger() <= teams::remote::maximumPage);
}

// ADR 2026-12-28: how long a paired device's refresh may wait to run, and the clock difference
// tolerated either way.
constexpr qint64 longestRefreshWaitSeconds = 10 * 60;
constexpr qint64 clockDifferenceSeconds = 2 * 60;

// `expires_at` of a refresh: RFC 3339 in UTC, or invalid.
QDateTime expiryOf(const QJsonObject& payload) {
    const QDateTime expires = QDateTime::fromString(
        payload.value(QStringLiteral("expires_at")).toString(), Qt::ISODateWithMs);
    if (!expires.isValid() || expires.timeSpec() == Qt::LocalTime || expires.offsetFromUtc() != 0)
        return {};
    return expires;
}

// What can be told when the command arrives. Whether it expired is asked when it runs, after
// the answer to a command that already ran.
std::optional<QJsonObject> refreshRefusal(const QJsonObject& payload) {
    const QJsonValue deletes = payload.value(QStringLiteral("delete_history"));
    if (!deletes.isUndefined() && !deletes.isBool())
        return invalid(QStringLiteral("delete_history is true or false."));
    const QDateTime expires = expiryOf(payload);
    if (!expires.isValid() || QDateTime::currentDateTimeUtc().secsTo(expires) >
                                  longestRefreshWaitSeconds + clockDifferenceSeconds)
        return invalid(
            QStringLiteral("Say in expires_at, in UTC, when the refresh stops counting: at most "
                           "10 minutes ahead."));
    if (deletes.toBool() &&
        payload.value(QStringLiteral("confirmation")).toString() != QStringLiteral("DELETE"))
        return refusal(QStringLiteral("confirmation_required"),
                       QStringLiteral("Deleting history needs the confirmation DELETE."));
    return std::nullopt;
}

bool isDraftWrite(const QString& type) {
    return type.startsWith(QStringLiteral("team.refresh_handover.")) &&
           type != QStringLiteral("team.refresh_handover.get");
}

bool expiresInTime(const QJsonObject& payload) {
    const QDateTime expires = expiryOf(payload);
    return expires.isValid() && QDateTime::currentDateTimeUtc().secsTo(expires) <=
                                    longestRefreshWaitSeconds + clockDifferenceSeconds;
}

// The fields of §4 and their bounds; nothing when the payload may run.
std::optional<QJsonObject> payloadRefusal(const QString& type, const QJsonObject& payload) {
    const QSet<QString>& allowed = allowedFields().value(type);
    for (auto it = payload.constBegin(); it != payload.constEnd(); ++it)
        if (!allowed.contains(it.key()))
            return invalid(
                QStringLiteral("A paired device cannot send %1 with %2.").arg(type, it.key()));
    if (type != QStringLiteral("team.list") && type != QStringLiteral("team.create") &&
        !payload.value(QStringLiteral("team_id")).isString())
        return invalid(QStringLiteral("Name the team."));
    // A saved or discarded draft is named by its own id, not by the team revision.
    const bool namesDraft = type == QStringLiteral("team.refresh_handover.save") ||
                            type == QStringLiteral("team.refresh_handover.discard");
    if (!namesDraft && !SessionHost::isRemoteTeamRead(type) &&
        type != QStringLiteral("team.create") &&
        (!payload.value(QStringLiteral("expected_revision")).isDouble() ||
         payload.value(QStringLiteral("expected_revision")).toInteger() < 1))
        return invalid(QStringLiteral("A change names the team revision it was drawn from."));
    if (!teams::planning_view::isRead(type) &&
        (!pageLimit(payload, QStringLiteral("limit")) ||
         !pageLimit(payload, QStringLiteral("history_limit"))))
        return invalid(QStringLiteral("A page holds 1 to 50 entries."));
    if (type == QStringLiteral("team.member.add") && payload.contains(QStringLiteral("role"))) {
        const QJsonValue role = payload.value(QStringLiteral("role"));
        if (!role.isString() ||
            (role.toString() != teams::role::developer && role.toString() != teams::role::reviewer))
            return invalid(
                QStringLiteral("A member added to a team is a developer or a reviewer."));
    }
    if (type == QStringLiteral("team.decision.answer")) {
        const bool choice = payload.contains(QStringLiteral("choice"));
        const QString text = payload.value(QStringLiteral("text")).toString();
        if (choice == payload.contains(QStringLiteral("text")) ||
            (!choice && (text.trimmed().isEmpty() || text.size() > 4000)))
            return invalid(QStringLiteral("Answer with one of the choices, or 1 to 4,000 "
                                          "characters."));
    }
    if ((type == QStringLiteral("team.create") || type == QStringLiteral("team.update")) &&
        payload.contains(QStringLiteral("language"))) {
        if (const auto refused =
                teams::rules::validLanguage(payload.value(QStringLiteral("language")).toString()))
            return refusal(refused->code, refused->message);
    }
    if (type == "team.create" || type == "team.update") {
        const auto planning = payload.value("planning");
        const auto workflow = payload.value("planning_workflow");
        const auto format = payload.value("planning_sdd_version");
        if ((!planning.isUndefined() && !planning.isBool()) ||
            (planning == true && workflow.isUndefined()) ||
            (!workflow.isUndefined() && planning != true) ||
            !teams::planning::validWorkflow(workflow) ||
            !teams::planning::validSddVersion(workflow, format))
            return invalid("Choose the workflow when opening PR Planning.");
    }
    if (type == QStringLiteral("team.update")) {
        const QJsonValue paused = payload.value(QStringLiteral("paused"));
        const QJsonValue policy = payload.value(QStringLiteral("merge_policy"));
        const QJsonValue budget = payload.value(QStringLiteral("turn_budget"));
        const QJsonValue language = payload.value(QStringLiteral("language"));
        if ((paused.isUndefined() && policy.isUndefined() && budget.isUndefined() &&
             language.isUndefined() && !payload.contains("planning")) ||
            (!paused.isUndefined() && !paused.isBool()) ||
            (!policy.isUndefined() && policy != QStringLiteral("leader") &&
             policy != QStringLiteral("user")))
            return invalid(
                QStringLiteral("A paired device pauses, resumes, chooses who "
                               "merges, sets automatic turns or chooses a content language."));
    }
    if (type == QStringLiteral("team.delete") &&
        payload.value(QStringLiteral("confirmation")).toString() != QStringLiteral("DELETE"))
        return refusal(QStringLiteral("confirmation_required"),
                       QStringLiteral("Confirm the deletion with DELETE."));
    if (type == QStringLiteral("team.refresh"))
        return refreshRefusal(payload);
    if (isDraftWrite(type) && !expiresInTime(payload))
        return invalid(QStringLiteral("Say in expires_at, in UTC, when the request stops "
                                      "counting: at most 10 minutes ahead."));
    if ((type == QStringLiteral("team.round.get") ||
         (type == QStringLiteral("team.task.get") && payload.contains(QStringLiteral("round")))) &&
        (!wholeNumber(payload.value(QStringLiteral("round"))) ||
         payload.value(QStringLiteral("round")).toInteger() < 1))
        return invalid(QStringLiteral("Name the round, a whole number from 1."));
    if (type == QStringLiteral("team.member.add"))
        if (const auto refused = developersRefusal(payload))
            return refused;
    if (type == QStringLiteral("team.task.handover")) {
        const QString reason = payload.value(QStringLiteral("reason")).toString().trimmed();
        if (reason.isEmpty() || reason.size() > 500)
            return invalid(QStringLiteral("Give a reason of 1 to 500 characters."));
    }
    if (type == QStringLiteral("team.task.update") || type == QStringLiteral("team.task.close") ||
        type == QStringLiteral("team.task.step.add") ||
        type == QStringLiteral("team.task.step.remove") ||
        type == QStringLiteral("team.review.decide")) {
        if (!validTaskId(payload))
            return invalid(QStringLiteral("Name the task."));
    }
    if (type == QStringLiteral("team.task.update"))
        return taskUpdateRefusal(payload);
    if (type == QStringLiteral("team.task.close"))
        return taskCloseRefusal(payload);
    if (type == QStringLiteral("team.task.step.add"))
        return taskStepAddRefusal(payload);
    if (type == QStringLiteral("team.task.step.remove")) {
        const QJsonValue step = payload.value(QStringLiteral("step"));
        if (!wholeNumber(step) || step.toInteger() < 0 || step.toInteger() > 1000)
            return invalid(QStringLiteral("Name the step index from 0."));
    }
    if (type == QStringLiteral("team.review.decide"))
        return reviewDecideRefusal(payload);
    return std::nullopt;
}

// A failure as the phone receives it: its code, message and role, never local detail.
QJsonObject phoneFailure(const QJsonObject& local) {
    QJsonObject failure{
        {QStringLiteral("ok"), false},
        {QStringLiteral("error_code"), local.value(QStringLiteral("error_code"))},
        {QStringLiteral("error_message"), local.value(QStringLiteral("error_message"))}};
    if (local.contains(QStringLiteral("role")))
        failure.insert(QStringLiteral("role"), local.value(QStringLiteral("role")));
    return failure;
}

QJsonArray firstOf(const QJsonArray& values, const qsizetype count) {
    QJsonArray result;
    for (qsizetype index = 0; index < values.size() && index < count; ++index)
        result.append(values.at(index));
    return result;
}

} // namespace

bool SessionHost::isRemoteTeamCommand(const QString& type) {
    return allowedFields().contains(type) || type == QStringLiteral("team.route.decide") ||
           type == QStringLiteral("team.route.verify");
}

bool SessionHost::isRemoteTeamRead(const QString& type) {
    return type == QStringLiteral("team.list") || type == QStringLiteral("team.get") ||
           type == QStringLiteral("team.task.get") || type == QStringLiteral("team.updates.list") ||
           type == QStringLiteral("team.decision.list") ||
           type == QStringLiteral("team.rounds.list") || type == QStringLiteral("team.round.get") ||
           type == QStringLiteral("team.refresh_handover.get") ||
           teams::planning_view::isRead(type);
}

QHash<QString, QJsonObject> SessionHost::teamMetadata() const {
    QHash<QString, QJsonObject> metadata;
    if (!teams_)
        return metadata;
    for (const teams::Team* team : teams_->teams())
        for (const teams::Member& member : team->members)
            metadata.insert(member.sessionId,
                            {{QStringLiteral("id"), QString::number(team->id)},
                             {QStringLiteral("revision"), team->revision},
                             {QStringLiteral("role"), member.role},
                             {QStringLiteral("activity"), teamActivity_.value(team->id)}});
    return metadata;
}

void SessionHost::remoteTeamCommand(const QJsonObject& request, const teams::remote::Ids& ids,
                                    CommandCallback done) {
    if (const auto refused = remoteRequestRefusal()) {
        done(*refused);
        return;
    }
    const QString type = request.value(QStringLiteral("message_type")).toString();
    // A paired user has no agent-token leader binding. Reject before payload
    // parsing, caching or dispatch, even when it names a real leader session.
    if (type == QStringLiteral("team.route.decide") ||
        type == QStringLiteral("team.route.verify")) {
        done(refusal(QStringLiteral("role_forbidden"),
                     QStringLiteral("Use the authenticated team agent tools; a paired client "
                                    "cannot impersonate the leader.")));
        return;
    }
    const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
    if (!isRemoteTeamCommand(type)) {
        done(refusal(QStringLiteral("unknown_operation"),
                     QStringLiteral("The requested FaifoEngine operation is not supported.")));
        return;
    }
    if (const auto refused = payloadRefusal(type, payload)) {
        done(*refused);
        return;
    }
    // A change delivered again after its acknowledgement was lost answers as it did first.
    const QString messageId = request.value(QStringLiteral("message_id")).toString();
    if (isMutating(type)) {
        if (const QJsonObject cached = journal_->commandResult(messageId); !cached.isEmpty()) {
            done(cached);
            return;
        }
    }
    // What the command asks git is read off the event loop first, as for a local client.
    auto run = [this, guard = QPointer<SessionHost>(this), type, request, ids, messageId,
                done = std::move(done)] {
        prepareTeamTask(request, [this, guard, type, request, ids, messageId, done] {
            if (!guard)
                return;
            // An update may have taken hold while Git was read. Not kept: it works later.
            if (updateHeld_ && isMutating(type)) {
                done(heldForUpdateError());
                return;
            }
            const QJsonObject result = remoteTeamAnswer(type, request, ids);
            // A result that cannot be kept still answers; a delivery after a lost
            // acknowledgement would then run the change again, so say so.
            if (isMutating(type) && !journal_->storeCommandResult(messageId, result))
                qWarning("Unable to keep the result of %s for message %s: %s", qUtf8Printable(type),
                         qUtf8Printable(messageId), qUtf8Printable(journal_->errorString()));
            done(result);
        });
    };
    learnRepositories(teamCommandPaths(payload), std::move(run));
}

QJsonObject SessionHost::remoteTeamAnswer(const QString& type, const QJsonObject& request,
                                          const teams::remote::Ids& ids) {
    namespace remote = teams::remote;
    QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    const teams::Team* before = teams_ && teams_->isLoaded() ? teams_->team(teamId) : nullptr;
    if (type == QStringLiteral("team.get") && before &&
        payload.value(QStringLiteral("known_revision")).isDouble() &&
        payload.value(QStringLiteral("known_revision")).toInteger() == before->revision)
        return {{QStringLiteral("ok"), true},
                {QStringLiteral("unchanged"), true},
                {QStringLiteral("revision"), before->revision},
                // A team becomes busy or idle without a new revision.
                {QStringLiteral("refresh"), teams_->refreshState(before->id)}};
    if (type == QStringLiteral("team.decision.answer") && before &&
        payload.contains(QStringLiteral("choice"))) {
        const teams::Decision* decision =
            before->decision(payload.value(QStringLiteral("decision_id")).toString());
        if (decision &&
            !decision->choices.contains(payload.value(QStringLiteral("choice")).toString()))
            return invalid(QStringLiteral("Answer with one of the decision's choices."));
    }
    // The phone's page sizes, within the local protocol's.
    if (type == QStringLiteral("team.task.get") &&
        !payload.contains(QStringLiteral("history_limit")))
        payload.insert(QStringLiteral("history_limit"), remote::summaryUpdates);
    if ((type == QStringLiteral("team.updates.list") ||
         type == QStringLiteral("team.decision.list")) &&
        !payload.contains(QStringLiteral("limit")))
        payload.insert(QStringLiteral("limit"), remote::summaryUpdates);
    if (type == "team.update" && before && payload.contains("planning") &&
        !before->planningDocument)
        return invalid("This team does not use PR Planning.");
    if ((type == "team.create" || type == "team.update") && payload.value("planning") == true)
        payload.insert("planning_mode", "pull_request");
    QJsonObject local = request;
    local.insert(QStringLiteral("payload"), payload);
    QJsonObject answer;
    if (isDraftWrite(type) &&
        expiryOf(payload).secsTo(QDateTime::currentDateTimeUtc()) > clockDifferenceSeconds)
        return refusal(QStringLiteral("request_expired"),
                       QStringLiteral("This request is too old to run."));
    if (type == QStringLiteral("team.refresh")) {
        // Asked here, just before the refresh: a command can wait long before it runs.
        if (expiryOf(payload).secsTo(QDateTime::currentDateTimeUtc()) > clockDifferenceSeconds)
            return refusal(QStringLiteral("request_expired"),
                           QStringLiteral("This request is too old to run."));
        if (!teams_->isLoaded())
            loadTeams();
        if (teams_->isLoaded()) {
            answer =
                refreshTeam(request.value(QStringLiteral("message_id")).toString(), payload,
                            [this, &ids](const teams::Team& next, const QJsonObject& refreshed) {
                                QJsonObject presented = refreshed;
                                presented.insert(QStringLiteral("team"),
                                                 remote::summary(teams_->teamJson(next), ids));
                                return remote::bounded(presented).value_or(presented);
                            });
            if (answer.value(QStringLiteral("ok")).toBool())
                return answer;
        }
    }
    if (answer.isEmpty())
        answer = teamCommand(type, local);

    const teams::Team* team = teams_ ? teams_->team(teamId) : nullptr;
    const QJsonObject teamJson = team ? teams_->teamJson(*team) : QJsonObject{};
    QJsonObject result;
    if (!answer.value(QStringLiteral("ok")).toBool()) {
        result = phoneFailure(answer);
        // A stale_team refusal carries the team as it is, so the phone redraws it.
        if (answer.contains(QStringLiteral("team")))
            result.insert(QStringLiteral("team"),
                          remote::summary(answer.value(QStringLiteral("team")).toObject(), ids));
        if (answer.contains(QStringLiteral("blockers")))
            result.insert(QStringLiteral("blockers"), answer.value(QStringLiteral("blockers")));
    } else if (type.startsWith(QStringLiteral("team.refresh_handover."))) {
        // The draft and its note are already in the form a client reads.
        result = answer;
        if (answer.contains(QStringLiteral("team")))
            result.insert(QStringLiteral("team"),
                          remote::summary(answer.value(QStringLiteral("team")).toObject(), ids));
    } else if (type == QStringLiteral("team.rounds.list")) {
        result = answer;
    } else if (type == QStringLiteral("team.round.get")) {
        result = answer;
        const QString section = answer.value(QStringLiteral("section")).toString();
        const QJsonArray rows = answer.value(section).toArray();
        result.insert(section,
                      section == QStringLiteral("tasks")       ? remote::tasks(rows, teamJson, ids)
                      : section == QStringLiteral("decisions") ? remote::decisions(rows, teamJson)
                                                               : remote::updates(rows, teamJson));
    } else if (teams::planning_view::isRead(type)) {
        result = answer;
    } else if (type == QStringLiteral("team.list")) {
        const QJsonArray teams = answer.value(QStringLiteral("teams")).toArray();
        QJsonArray entries;
        for (const QJsonValue& value : teams) {
            if (entries.size() >= remote::maximumDirectoryEntries)
                break;
            // T-8: a member's state reads its tasks, which the directory form leaves out.
            const teams::Team* listed =
                teams_ ? teams_->team(
                             value.toObject().value(QStringLiteral("id")).toString().toLongLong())
                       : nullptr;
            entries.append(
                remote::directoryEntry(listed ? teams_->teamJson(*listed) : value.toObject(), ids));
        }
        result = {{QStringLiteral("ok"), true},
                  {QStringLiteral("teams"), entries},
                  {QStringLiteral("teams_total"), teams.size()}};
        // ADR 0116: the global automatic-turn budget, read-only, so New team on the phone
        // can say what an empty field means. No remote kind changes it.
        if (teams_) {
            QJsonObject settings = remote::withPhoneBudget(teams_->teamSettings());
            // The leader's updates are the desktop's to show and change.
            settings.remove(QStringLiteral("leader_updates"));
            settings.remove(QStringLiteral("leader_updates_default"));
            result.insert(QStringLiteral("settings"), settings);
        }
    } else if (type == QStringLiteral("team.get")) {
        const QJsonArray updates = answer.value(QStringLiteral("updates")).toArray();
        result = {{QStringLiteral("ok"), true},
                  {QStringLiteral("team"), remote::summary(teamJson, ids)},
                  {QStringLiteral("refresh"), answer.value(QStringLiteral("refresh"))},
                  {QStringLiteral("updates"),
                   remote::updates(firstOf(updates, remote::summaryUpdates), teamJson)},
                  {QStringLiteral("updates_has_more"),
                   updates.size() > remote::summaryUpdates ||
                       answer.value(QStringLiteral("updates_has_more")).toBool()}};
    } else if (type == QStringLiteral("team.task.get")) {
        QJsonObject task = answer.value(QStringLiteral("task")).toObject();
        // The note of the newest change to the criteria, from the task's whole history.
        if (const teams::Task* stored =
                team ? team->task(payload.value(QStringLiteral("task_id")).toString()) : nullptr) {
            QString note;
            for (auto it = stored->history.crbegin(); it != stored->history.crend(); ++it)
                if (it->kind == QStringLiteral("criteria")) {
                    note = QStringLiteral("Changed %1: %2").arg(it->at, it->text).left(500);
                    break;
                }
            task.insert(QStringLiteral("criteria_note"), note);
        }
        result = {{QStringLiteral("ok"), true},
                  {QStringLiteral("task"), remote::taskDetail(task, teamJson, ids)},
                  {QStringLiteral("history_total"), task.value(QStringLiteral("history_total"))},
                  {QStringLiteral("history_start"), task.value(QStringLiteral("history_start"))}};
    } else if (type == QStringLiteral("team.updates.list")) {
        result = {{QStringLiteral("ok"), true},
                  {QStringLiteral("updates"),
                   remote::updates(answer.value(QStringLiteral("updates")).toArray(), teamJson)},
                  {QStringLiteral("has_more"), answer.value(QStringLiteral("has_more")).toBool()}};
    } else if (type == QStringLiteral("team.decision.list")) {
        result = {
            {QStringLiteral("ok"), true},
            {QStringLiteral("decisions"),
             remote::decisions(answer.value(QStringLiteral("decisions")).toArray(), teamJson)},
            {QStringLiteral("has_more"), answer.value(QStringLiteral("has_more")).toBool()}};
    } else if (type == QStringLiteral("team.delete")) {
        result = {{QStringLiteral("ok"), true},
                  {QStringLiteral("team_id"), answer.value(QStringLiteral("team_id"))}};
    } else if (type == QStringLiteral("team.provider.set")) {
        // What happened to each chosen member, as the local client reads it.
        result = {{QStringLiteral("ok"), true},
                  {QStringLiteral("team"),
                   remote::summary(answer.value(QStringLiteral("team")).toObject(), ids)},
                  {QStringLiteral("results"), answer.value(QStringLiteral("results"))}};
    } else {
        // A change: the team as it is after it.
        result = {{QStringLiteral("ok"), true},
                  {QStringLiteral("team"),
                   remote::summary(answer.value(QStringLiteral("team")).toObject(), ids)}};
    }
    if (const auto fits = remote::bounded(result))
        return *fits;
    return refusal(QStringLiteral("response_too_large"),
                   QStringLiteral("The team is too large to show on this device."));
}

} // namespace faifocode::daemon
