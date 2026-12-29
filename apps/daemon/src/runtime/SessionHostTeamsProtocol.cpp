// ADR 0114: the team.* requests of the teams/1 feature, for trusted local clients.
#include "runtime/SessionHost.h"
#include "teams/TeamPlanningView.h"
#include "teams/TeamRules.h"
#include "teams/TeamStart.h"

#include "agents/ReviewerPolicy.h"

#include "RetiredProviders.h"
#include "protocol/DaemonProtocol.h"

#include <QSet>
#include <QUuid>

#include <algorithm>

namespace faifocode::daemon {
namespace {

QJsonObject failure(const QString& code, const QString& message, const QString& role = {}) {
    QJsonObject json{{QStringLiteral("ok"), false},
                     {QStringLiteral("error_code"), code},
                     {QStringLiteral("error_message"), message}};
    if (!role.isEmpty())
        json.insert(QStringLiteral("role"), role);
    return json;
}

QJsonObject failure(const teams::TeamError& error) { return failure(error.code, error.message); }

using teams::rules::knownProvider;

QString newReviewerPolicy(const QString& provider, const QString& teamPolicy) {
    return reviewer::teamReviewerPolicy(provider, teamPolicy);
}

// One member to start: its role, name, agent and (for a developer) lane. T-10: a lane is
// only a name; `paths` from an older client is ignored.
struct MemberPlan final {
    QString role;
    QString name;
    QString provider;
    QString model;
    QString effort;
    QString lane;
};

MemberPlan planOf(const QString& role, const QJsonObject& agent, const QString& fallbackName) {
    const QString name = agent.value(QStringLiteral("name")).toString().trimmed();
    return {.role = role,
            .name = name.isEmpty() ? fallbackName : name,
            .provider = agent.value(QStringLiteral("provider")).toString(),
            .model = agent.value(QStringLiteral("model")).toString(),
            .effort = agent.value(QStringLiteral("effort")).toString(),
            .lane = agent.value(QStringLiteral("lane")).toString().trimmed()};
}

// ADR 0115: one page of a team's Updates, newest first, and whether an older one follows.
QJsonArray updatesPage(const teams::TeamCoordinator& teams, const qint64 teamId, const int limit,
                       const qint64 before, bool* more) {
    const QJsonArray page = teams.updatesJson(teamId, limit, before);
    const qint64 oldest =
        page.isEmpty() ? 0 : page.last().toObject().value(QStringLiteral("id")).toInteger();
    *more = oldest > 0 && !teams.updatesJson(teamId, 1, oldest).isEmpty();
    return page;
}

} // namespace

QString SessionHost::createMemberConversation(const QString& worktree, const QString& provider,
                                              const QString& model, const QString& effort,
                                              const QString& title, QString* problem,
                                              const QString& executionPolicy,
                                              const QString& reservedSessionId) {
    const QString directory = normalizedWorktree(worktree);
    if (directory.isEmpty()) {
        *problem = QStringLiteral("The team's repository is not an existing directory.");
        return {};
    }
    if (workspaceWorktreeRemovalPending(directory)) {
        *problem = QStringLiteral("This worktree is being removed. Choose another worktree.");
        return {};
    }
    Session session;
    session.stored.id = reservedSessionId.isEmpty()
                            ? QUuid::createUuid().toString(QUuid::WithoutBraces)
                            : reservedSessionId;
    if (sessions_.contains(session.stored.id) || journal_->sessionExists(session.stored.id)) {
        *problem = "The reserved conversation already exists.";
        return {};
    }
    session.stored.worktreePath = directory;
    session.stored.sidebarRepository = sidebarRepositoryAtCreation(directory);
    session.stored.adapter = provider;
    session.stored.state = QStringLiteral("ready");
    session.stored.generation = 1;
    session.stored.title = title;
    // Codex is told the member name once the thread starts, so its thread reads as it.
    if (provider == QStringLiteral("codex"))
        session.pendingProviderTitle = title;
    session.stored.model = model;
    session.stored.effort = effort;
    if (!executionPolicy.isEmpty())
        session.stored.executionPolicy = executionPolicy;
    if (!journal_->upsertSession(session.stored)) {
        *problem = journal_->errorString();
        return {};
    }
    auto it = sessions_.insert(session.stored.id, session);
    restoreWorkspaceForConversation(it->stored);
    QString numberError;
    if (journal_->assignConversationNumber(it->stored.id, 1, &numberError).isEmpty())
        qWarning("Unable to number conversation %s: %s", qUtf8Printable(it->stored.id),
                 qUtf8Printable(numberError));
    QString createError;
    if (!appendEvent(*it, QStringLiteral("session.created"),
                     {{QStringLiteral("worktree_path"), directory},
                      {QStringLiteral("adapter"), provider},
                      {QStringLiteral("title"), title}},
                     &createError)) {
        *problem = createError;
        discardMemberConversation(it->stored.id);
        return {};
    }
    return session.stored.id;
}

void SessionHost::discardMemberConversation(const QString& sessionId) {
    const QJsonObject result = deleteSession(
        {{QStringLiteral("protocol_version"), protocol::currentVersion},
         {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
         {QStringLiteral("message_type"), QStringLiteral("session.delete")},
         {QStringLiteral("sent_at"), protocol::timestamp()},
         {QStringLiteral("session_id"), sessionId},
         {QStringLiteral("session_generation"), 1},
         {QStringLiteral("payload"), QJsonObject{}}});
    if (!result.value(QStringLiteral("ok")).toBool())
        qWarning("Unable to remove the unused member conversation %s: %s",
                 qUtf8Printable(sessionId),
                 qUtf8Printable(result.value(QStringLiteral("error_message")).toString()));
}

QJsonObject SessionHost::teamCommand(const QString& type, const QJsonObject& request) {
    // A desktop/paired user is not an authenticated leader conversation. Never
    // accept a payload actor/session as a replacement for an agent-token binding.
    if (type == QStringLiteral("team.route.decide") || type == QStringLiteral("team.route.verify"))
        return failure(
            QStringLiteral("role_forbidden"),
            QStringLiteral(
                "Use the authenticated team agent tools; a client cannot impersonate the leader."));
    const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    const auto answer = [this](const teams::TeamResult& result) {
        if (!result.ok())
            return failure(*result.error);
        const teams::Team* team = teams_->team(result.teamId);
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("team"), team ? teams_->teamJson(*team) : QJsonObject{}}};
    };
    // The teams could not be read when the daemon started: read them now, or say so. No team
    // request acts on teams that are not all there.
    if (!teams_->isLoaded())
        loadTeams();
    if (!teams_->isLoaded())
        return failure(QStringLiteral("teams_unavailable"),
                       QStringLiteral("The teams could not be read. Try again."));
    if (const auto closing = teamClosingRefusal(type, payload))
        return *closing;
    if (teams::planning_view::isRead(type))
        return teams::planning_view::read(
            teams_->team(teamId), type, payload,
            [this, teamId](const QString& id) { return teams_->archivedTaskState(teamId, id); });
    // ADR 2026-12-28: an archived task is read only. team.task.get reads it from its round.
    if (type != QStringLiteral("team.task.get")) {
        QStringList named{payload.value(QStringLiteral("task_id")).toString(),
                          payload.value(QStringLiteral("into_task_id")).toString()};
        for (const QJsonValue& id : payload.value(QStringLiteral("depends_on")).toArray())
            named.append(id.toString());
        if (const auto archived = teams_->archivedRefusal(teamId, named))
            return failure(*archived);
    }
    if (type.startsWith(QStringLiteral("team.refresh_handover.")))
        return handoverDraftCommand(type, payload);
    if (type == QStringLiteral("team.leader_handover"))
        return requestLeaderHandover(teamId);
    if (type == QStringLiteral("team.refresh"))
        return refreshTeam(request.value(QStringLiteral("message_id")).toString(), payload);
    if (type == QStringLiteral("team.rounds.list") || type == QStringLiteral("team.round.get"))
        return teamRoundsCommand(type, payload);
    if (type == QStringLiteral("team.planning.sdd.get")) {
        const auto* team = teams_->team(teamId);
        const auto round = payload.value("number").toInteger(-1);
        const auto expected = payload.value("expected_revision");
        const auto version = payload.value(teams::planning::sddVersionKey);
        if (!teams::planning::validSddVersion(teams::planning::specDrivenWorkflow, version))
            return failure("invalid_payload", "Supply a supported Spec-driven format.");
        if (!expected.isUndefined() && expected.toInteger(-1) < 0)
            return failure("invalid_payload", "Supply a valid Spec-driven revision.");
        QJsonObject record;
        if (team && round > 0) {
            if (round == team->planNumber)
                record = team->planSdd;
            else
                for (const auto& item : team->planSddHistory)
                    if (item.toObject().value("number").toInteger() == round) {
                        record = item.toObject();
                        break;
                    }
        }
        if (record.isEmpty())
            return failure("sdd_round_unavailable", "That Spec-driven round is unavailable.");
        if (teams::planning::sddVersion(record) != (version == 2 ? 2 : 1))
            return failure("sdd_version_mismatch",
                           "Use a client that supports this round's format.");
        record = teams::planning::sddRecordAt(record, expected);
        if (record.isEmpty())
            return failure("stale_revision", "That Spec-driven revision is unavailable.");
        auto detail = teams::planning::sddDetails(record, round);
        if (team && round == team->planNumber &&
            record.value("revision") == team->planSdd.value("revision")) {
            if (teams::TeamCoordinator::approvedSddHandoffRequest(*team).isEmpty())
                detail.remove("handoff_request");
            if (const auto queued = teams::TeamCoordinator::sddDispatchQueue(*team);
                !queued.isEmpty())
                detail.insert("dispatch_queue", queued);
        }
        return {{"ok", true}, {"sdd", detail}};
    }

    // ADR 0116 §4: a change drawn from an older revision of the part it acts on is refused,
    // with the team as it is now. Local clients that send no expected_revision are unfenced.
    if (const teams::Team* fenced = teams_->team(teamId)) {
        if (const auto stale = teams::rules::fence(*fenced, type, payload)) {
            QJsonObject refusal = failure(*stale);
            refusal.insert(QStringLiteral("team"), teams_->teamJson(*fenced));
            return refusal;
        }
    }
    // ADR 0114, open point 2: what a new team starts from (Settings → Teams).
    if (type == QStringLiteral("team.settings.get"))
        return {{QStringLiteral("ok"), true}, {QStringLiteral("settings"), teams_->teamSettings()}};
    if (type == QStringLiteral("team.settings.update")) {
        if (const auto refused = teams_->updateTeamSettings(payload))
            return failure(*refused);
        return {{QStringLiteral("ok"), true}, {QStringLiteral("settings"), teams_->teamSettings()}};
    }
    if (type == QStringLiteral("team.list")) {
        const QString repository = payload.value(QStringLiteral("repository")).toString();
        QJsonArray list;
        for (const teams::Team* team :
             teams_->teams(repository.isEmpty() ? QString{} : repositoryOf(repository)))
            list.append(teams_->directoryJson(*team));
        return {{QStringLiteral("ok"), true}, {QStringLiteral("teams"), list}};
    }
    if (type == QStringLiteral("team.get")) {
        // ADR 0114, open point 3: reading the team asks git whether a task was merged outside
        // the app. The answer comes after this reply, as a `team.changed` event.
        teams_->checkMerged(teamId);
        const teams::Team* team = teams_->team(teamId);
        if (!team)
            return failure(QStringLiteral("team_not_found"),
                           QStringLiteral("The team no longer exists."));
        // ADR 0115: the newest page of Updates; team.updates.list reads older ones.
        bool more = false;
        const QJsonArray page = updatesPage(*teams_, teamId, teams::defaultPage, 0, &more);
        return {{QStringLiteral("ok"), true},
                {QStringLiteral("team"), teams_->teamJson(*team)},
                {QStringLiteral("refresh"), teams_->refreshState(teamId)},
                {QStringLiteral("updates"), page},
                {QStringLiteral("updates_has_more"), more}};
    }
    if (type == QStringLiteral("team.updates.list")) {
        if (!teams_->team(teamId))
            return failure(QStringLiteral("team_not_found"),
                           QStringLiteral("The team no longer exists."));
        const int limit =
            std::clamp(payload.value(QStringLiteral("limit")).toInt(teams::defaultPage), 1,
                       teams::maximumPage);
        const qint64 before = payload.value(QStringLiteral("before_id")).toInteger();
        bool more = false;
        const QJsonArray updates = updatesPage(*teams_, teamId, limit, before, &more);
        return {{QStringLiteral("ok"), true},
                {QStringLiteral("updates"), updates},
                {QStringLiteral("has_more"), more}};
    }
    if (type == QStringLiteral("team.create"))
        return createTeam(payload);
    if (type == QStringLiteral("team.update"))
        return answer(teams_->update(teamId, payload, QStringLiteral("user")));
    if (type == QStringLiteral("team.rules.update"))
        return answer(teams_->updateSharedRules(teamId, payload, QStringLiteral("user")));
    if (type == QStringLiteral("team.planning.start"))
        return answer(teams_->startPlanning(teamId, payload, QStringLiteral("user")));
    if (type == QStringLiteral("team.planning.scope") ||
        type == QStringLiteral("team.planning.impact")) {
        if (planningOperations_.contains(teamId))
            return failure(QStringLiteral("planning_conflict"),
                           QStringLiteral("Wait for the pending Planning operation."));
        return answer(
            teams_->planningAction(teamId, type.mid(14), payload, QStringLiteral("user")));
    }
    if (type == QStringLiteral("team.planning.release"))
        return answer(teams_->releasePlanningTask(teamId, payload, QStringLiteral("user")));
    if (type == QStringLiteral("team.planning.list") ||
        type == QStringLiteral("team.planning.get")) {
        const auto* team = teams_->team(teamId);
        if (!team)
            return failure(QStringLiteral("team_not_found"),
                           QStringLiteral("The team no longer exists."));
        const bool list = type.endsWith(QStringLiteral(".list"));
        const auto cursor = payload.value(list ? "before_number" : "before_update_id");
        const auto limitValue = payload.value("limit");
        const auto before = cursor.isUndefined() ? 0 : cursor.toInteger(-1);
        const auto limit = limitValue.isUndefined() ? 10 : limitValue.toInteger(-1);
        if (before < 0 || limit < 1 || limit > 20)
            return failure(
                QStringLiteral("invalid_payload"),
                QStringLiteral("Use a positive page size of at most 20 and a nonnegative cursor."));
        if (list) {
            QJsonArray rounds;
            bool more = false;
            for (auto it = team->planningRounds.crbegin(); it != team->planningRounds.crend();
                 ++it) {
                if (before > 0 && it->number >= before)
                    continue;
                if (rounds.size() == limit) {
                    more = true;
                    break;
                }
                rounds.append(teams::planning::summary(*it, teamId));
            }
            return {{"ok", true}, {"rounds", rounds}, {"has_more", more}};
        }
        const auto* round = team->planningRoundById(payload.value("round_id").toString());
        if (!round)
            return failure(QStringLiteral("planning_not_found"),
                           QStringLiteral("The Planning round was not found."));
        auto updates = teams_->updatesJson(teamId, static_cast<int>(limit + 1), before, round->id);
        const bool more = updates.size() > limit;
        if (more)
            updates.removeLast();
        return {{"ok", true},
                {"round", teams::planning::summary(*round, teamId)},
                {"findings", round->findings},
                {"updates", updates},
                {"has_more", more}};
    }
    if (type == QStringLiteral("team.start"))
        return answer(teams_->startNow(teamId, QStringLiteral("user")));
    if (type == QStringLiteral("team.startAt.update"))
        return answer(teams_->updateStartAt(
            teamId, payload.value(QStringLiteral("start_at")).toObject(), QStringLiteral("user")));
    if (type == QStringLiteral("team.startAt.cancel"))
        return answer(teams_->cancelStartAt(teamId, QStringLiteral("user")));
    if (type == QStringLiteral("team.delete")) {
        if (const auto refused = teams_->remove(teamId))
            return failure(*refused);
        return {{QStringLiteral("ok"), true}, {QStringLiteral("team_id"), QString::number(teamId)}};
    }
    if (type == QStringLiteral("team.member.add"))
        return addTeamMembers(teamId, payload);
    if (type == QStringLiteral("team.member.join")) {
        const QString sessionId = payload.value(QStringLiteral("session_id")).toString();
        const auto it = sessions_.constFind(sessionId);
        if (it == sessions_.cend())
            return failure(QStringLiteral("session_not_found"),
                           QStringLiteral("The conversation no longer exists."));
        if (!it->stored.archivedAt.isEmpty())
            return failure(QStringLiteral("invalid_payload"),
                           QStringLiteral("Unarchive the conversation before it joins a team."));
        if (journal_->isConversationReviewer(sessionId))
            return failure(QStringLiteral("invalid_payload"),
                           QStringLiteral("This conversation reviews another conversation. Choose "
                                          "another reviewer there first."));
        const QString lane = payload.value(QStringLiteral("lane")).toString().trimmed();
        return answer(teams_->addMember(
            teamId,
            {.sessionId = sessionId,
             .role = teams::role::developer,
             .name = it->stored.title.isEmpty() ? QStringLiteral("Developer") : it->stored.title,
             .lane = lane.isEmpty() ? it->stored.title : lane},
            QStringLiteral("user")));
    }
    if (type == QStringLiteral("team.member.update")) {
        const teams::Team* team = teams_->team(teamId);
        const QString sessionId = payload.value(QStringLiteral("session_id")).toString();
        const teams::Member* member = team ? team->member(sessionId) : nullptr;
        return answer(teams_->updateMember(teamId, sessionId,
                                           payload.contains(QStringLiteral("lane"))
                                               ? payload.value(QStringLiteral("lane")).toString()
                                               : (member ? member->lane : QString{}),
                                           QStringLiteral("user"),
                                           payload.value(QStringLiteral("reason")).toString()));
    }
    if (type == QStringLiteral("team.provider.set"))
        return setTeamProvider(payload);
    if (type == QStringLiteral("team.member.remove"))
        return answer(teams_->removeMember(teamId,
                                           payload.value(QStringLiteral("session_id")).toString(),
                                           QStringLiteral("user")));
    return teamTaskCommand(type, request);
}

QJsonObject SessionHost::createTeam(const QJsonObject& payload) {
    QJsonObject startAt;
    if (payload.contains(QStringLiteral("start_at"))) {
        const QJsonValue value = payload.value(QStringLiteral("start_at"));
        if (!value.isObject())
            return failure(QStringLiteral("start_at_invalid"),
                           QStringLiteral("start_at must be an object."));
        startAt = value.toObject();
        teams::TeamStartRequest request;
        if (const auto invalid = teams::parseTeamStart(startAt, &request))
            return failure(invalid->code, invalid->message);
        teams::TeamStartPlan plan;
        if (const auto invalid =
                teams::planTeamStart(request, QDateTime::currentDateTimeUtc(), &plan))
            return failure(invalid->code, invalid->message);
    }
    const QString repository =
        repositoryOf(normalizedWorktree(payload.value(QStringLiteral("repository")).toString()));
    if (repository.isEmpty())
        return failure(QStringLiteral("invalid_repository"),
                       QStringLiteral("Select a repository."));
    const QString teamName = payload.value(QStringLiteral("name")).toString().trimmed();
    if (const auto invalid = teams::rules::validName(teamName, QStringLiteral("The team")))
        return failure(*invalid);
    const QJsonObject plan = payload.value(QStringLiteral("plan")).toObject();
    const QJsonObject developers = plan.value(QStringLiteral("developers")).toObject();
    const QJsonArray named = developers.value(QStringLiteral("members")).toArray();
    const int count = developers.value(QStringLiteral("count")).toInt(qMax(1, int(named.size())));
    if (count < 1)
        return failure(QStringLiteral("last_developer"),
                       QStringLiteral("A team needs at least one developer."),
                       teams::role::developer);
    if (count > teams::maximumDevelopers)
        return failure(QStringLiteral("team_full"),
                       QStringLiteral("A team has at most ten developers."),
                       teams::role::developer);
    QList<MemberPlan> members{planOf(teams::role::leader,
                                     plan.value(QStringLiteral("leader")).toObject(),
                                     QStringLiteral("Lead ") + teamName)};
    for (int index = 0; index < count; ++index) {
        QJsonObject agent = developers;
        agent.remove(QStringLiteral("name"));
        const QJsonObject own = named.at(index).toObject();
        for (auto it = own.constBegin(); it != own.constEnd(); ++it)
            agent.insert(it.key(), it.value());
        MemberPlan member =
            planOf(teams::role::developer, agent, QStringLiteral("Developer %1").arg(index + 1));
        if (member.lane.isEmpty())
            member.lane = member.name;
        members.append(member);
    }
    // T-23: "reviewers" names up to three; a plan without it names one as "reviewer". An empty
    // list is a team without a reviewer, whose leader reviews.
    const QJsonArray reviewers =
        plan.contains(QStringLiteral("reviewers"))
            ? plan.value(QStringLiteral("reviewers")).toArray()
            : QJsonArray{plan.value(QStringLiteral("reviewer")).toObject()};
    if (reviewers.size() > teams::maximumReviewers)
        return failure(QStringLiteral("invalid_payload"),
                       QStringLiteral("A team has at most three reviewers."),
                       teams::role::reviewer);
    for (qsizetype index = 0; index < reviewers.size(); ++index)
        members.append(planOf(teams::role::reviewer, reviewers.at(index).toObject(),
                              reviewers.size() == 1
                                  ? QStringLiteral("Reviewer")
                                  : QStringLiteral("Reviewer %1").arg(index + 1)));
    // Every member is checked before any conversation starts: all or nothing.
    for (const MemberPlan& member : std::as_const(members)) {
        if (const auto invalid = teams::rules::validName(member.name, QStringLiteral("a member")))
            return failure(invalid->code, invalid->message, member.role);
        if (!knownProvider(member.provider))
            return failure(QStringLiteral("provider_unavailable"),
                           QStringLiteral("Choose the agent of the %1.").arg(member.role),
                           member.role);
        if (retired_providers::contains(member.provider))
            return failure(retired_providers::errorCode(),
                           retired_providers::message(member.provider, false), member.role);
        // Without a reviewer the leader reviews, under the team's own policy.
        if (member.role == teams::role::leader && reviewers.isEmpty() &&
            !reviewer::supported(member.provider,
                                 payload.value(QStringLiteral("execution_policy")).toString()))
            return failure(QStringLiteral("reviewer_unsupported"),
                           QStringLiteral("With no reviewer the leader reviews the tasks. %1")
                               .arg(reviewer::unsupportedMessage(member.provider)),
                           member.role);
        // The team's policy is validated below; a Codex reviewer needs it to be Full access.
        if (member.role == teams::role::reviewer &&
            !reviewer::supported(
                member.provider,
                newReviewerPolicy(member.provider,
                                  payload.value(QStringLiteral("execution_policy")).toString())))
            return failure(QStringLiteral("reviewer_unsupported"),
                           reviewer::unsupportedMessage(member.provider), member.role);
        if (member.provider != QStringLiteral("codex") && !availableProvider(member.provider))
            return failure(QStringLiteral("provider_unavailable"),
                           missingProviderMessage(member.provider), member.role);
    }
    teams::Team draft;
    draft.repository = repository;
    draft.name = teamName;
    // Refused before any member's conversation starts; never cut.
    draft.goal = payload.value(QStringLiteral("goal")).toString().trimmed();
    if (const auto invalid = teams::rules::validGoal(draft.goal))
        return failure(invalid->code, invalid->message);
    draft.integrationBranch =
        payload.value(QStringLiteral("integration_branch")).toString().trimmed();
    if (const auto invalid = teams::rules::validBranch(draft.integrationBranch))
        return failure(invalid->code, invalid->message);
    draft.mergePolicy = payload.value(QStringLiteral("merge_policy")).toString(teams::role::leader);
    draft.executionPolicy =
        payload.value(QStringLiteral("execution_policy")).toString(QStringLiteral("ask"));
    if (!QSet<QString>{QStringLiteral("read-only"), QStringLiteral("ask"), QStringLiteral("full")}
             .contains(draft.executionPolicy))
        return failure(QStringLiteral("invalid_payload"),
                       QStringLiteral("Choose the team's permissions."));
    // Full access needs the same acknowledgement as choosing it for one conversation.
    if (draft.executionPolicy == QStringLiteral("full") &&
        !payload.value(QStringLiteral("risk_acknowledged")).toBool())
        return failure(QStringLiteral("execution_policy_denied"),
                       QStringLiteral("The requested permission was not authorized."));
    draft.leaderWritesRequirements =
        payload.value(QStringLiteral("leader_writes_requirements")).toBool(true);
    const auto planning = payload.value(QStringLiteral("planning"));
    const auto planningMode = payload.value(QStringLiteral("planning_mode"));
    if ((!planning.isUndefined() && !planning.isBool()) ||
        (!planningMode.isUndefined() && planningMode.toString() != QStringLiteral("rounds") &&
         planningMode.toString() != QStringLiteral("document") &&
         planningMode.toString() != QStringLiteral("pull_request")))
        return failure(QStringLiteral("invalid_payload"),
                       QStringLiteral("Invalid Planning option."));
    // A missing mode is the older unversioned contract. New Desktop explicitly asks for
    // a document even when it goes straight to implementation.
    // Planning by pull request (ADR 2026-12-14) replaces the shared Markdown document: a client
    // that still asks for a document gets it too, and no team starts a new document.
    const bool explicitPullRequest = planningMode == QStringLiteral("pull_request");
    const auto workflow = payload.value(teams::planning::workflowKey);
    const auto sddVersion = payload.value(teams::planning::sddVersionKey);
    if (!teams::planning::validWorkflow(workflow) ||
        !teams::planning::validSddVersion(workflow, sddVersion) ||
        (!workflow.isUndefined() && (!planning.toBool() || !explicitPullRequest)))
        return failure(QStringLiteral("invalid_payload"),
                       QStringLiteral("Choose a workflow when opening PR Planning."));
    if (!teams::planning::canStartSddVersion(sddVersion))
        return failure("sdd_version_unavailable", "This daemon cannot open a V2 Planning round.");
    draft.planningWorkflowPreference = workflow.toString();
    if (workflow == teams::planning::specDrivenWorkflow)
        draft.planSdd = teams::planning::newSpecDrivenRound(sddVersion);
    draft.planningByPullRequest = explicitPullRequest || planningMode == QStringLiteral("document");
    draft.planningDocument = draft.planningByPullRequest;
    draft.planApproved = draft.planningDocument;
    draft.planning = planning.toBool();
    if (draft.planning && draft.planningByPullRequest) {
        if (draft.repository.isEmpty() || draft.integrationBranch.isEmpty()) {
            if (explicitPullRequest)
                return failure(
                    QStringLiteral("planning_conflict"),
                    QStringLiteral("Planning requires a repository and an integration branch."));
            draft.planning = false;
        } else {
            draft.planNumber = 1;
            draft.tracksStandardPlan = draft.planSdd.isEmpty();
        }
    }
    if (draft.planning && planningMode.toString() == QStringLiteral("rounds")) {
        if (draft.repository.isEmpty() || draft.integrationBranch.isEmpty())
            return failure(
                QStringLiteral("planning_conflict"),
                QStringLiteral("Planning requires a repository and an integration branch."));
        auto round = teams::planning::create(1, draft.integrationBranch);
        round.repository = draft.repository;
        draft.planningRounds.append(round);
    }
    // Missing preference follows the prompt, including older clients; never consult OS locale.
    if (payload.contains(QStringLiteral("language"))) {
        draft.language = payload.value(QStringLiteral("language")).toString();
        if (const auto invalid = teams::rules::validLanguage(draft.language))
            return failure(invalid->code, invalid->message);
    }
    // A team's own budget, or the global one for a client that sends none (an older phone).
    draft.turnBudget = teams_->turnBudgetSetting();
    if (payload.contains(QStringLiteral("turn_budget")))
        if (const auto invalid = teams::rules::validTurnBudget(
                payload.value(QStringLiteral("turn_budget")), &draft.turnBudget))
            return failure(invalid->code, invalid->message);
    // T-40: a client that sends none of these (an older phone) gets two rounds on the board,
    // with developers closing minor findings themselves.
    if (payload.contains(QStringLiteral("max_rounds")))
        if (const auto invalid = teams::rules::validReviewRounds(
                payload.value(QStringLiteral("max_rounds")), &draft.maxRounds))
            return failure(invalid->code, invalid->message);
    if (payload.contains(QStringLiteral("review_place")))
        if (const auto invalid = teams::rules::validReviewPlace(
                payload.value(QStringLiteral("review_place")), &draft.reviewPlace))
            return failure(invalid->code, invalid->message);
    // A client that sends none of these (an older app, a phone) gets a new team's defaults.
    if (const auto invalid = teams::rules::readContextLimits(payload, draft))
        return failure(invalid->code, invalid->message);
    if (payload.contains(QStringLiteral("developer_fixes_minor")))
        if (const auto invalid = teams::rules::validDeveloperFixesMinor(
                payload.value(QStringLiteral("developer_fixes_minor")), &draft.developerFixesMinor))
            return failure(invalid->code, invalid->message);
    // T-2: a team whose members all run on one provider has that provider as its own.
    draft.provider = members.first().provider;
    for (const MemberPlan& member : std::as_const(members))
        if (member.provider != draft.provider)
            draft.provider.clear();
    // T-10: `shared_paths` from an older client is ignored. Placeholder ids until each
    // member's conversation is started.
    for (int index = 0; index < members.size(); ++index)
        draft.members.append({.sessionId = QStringLiteral("planned-%1").arg(index),
                              .role = members.at(index).role,
                              .name = members.at(index).name,
                              .lane = members.at(index).lane});
    QStringList started;
    for (int index = 0; index < members.size(); ++index) {
        const MemberPlan& member = members.at(index);
        QString problem;
        const QString sessionId = createMemberConversation(
            repository, member.provider, member.model, member.effort, member.name, &problem,
            // A Claude reviewer keeps a conversation's default; its review turns are read-only.
            member.role == teams::role::reviewer
                ? newReviewerPolicy(member.provider, draft.executionPolicy)
                : draft.executionPolicy);
        if (sessionId.isEmpty()) {
            for (const QString& id : std::as_const(started))
                discardMemberConversation(id);
            return failure(QStringLiteral("member_unavailable"), problem, member.role);
        }
        started.append(sessionId);
        draft.members[index].sessionId = sessionId;
    }
    const auto result = teams_->create(draft, QStringLiteral("user"), startAt);
    if (!result.ok()) {
        for (const QString& id : std::as_const(started))
            discardMemberConversation(id);
        return failure(*result.error);
    }
    const teams::Team* team = teams_->team(result.teamId);
    return {{QStringLiteral("ok"), true}, {QStringLiteral("team"), teams_->teamJson(*team)}};
}

} // namespace faifocode::daemon
