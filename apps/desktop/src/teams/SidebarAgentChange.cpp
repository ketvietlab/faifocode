#include "teams/SidebarAgentChange.h"

#include <QJsonArray>

#include <algorithm>

namespace faifocode {

namespace {

QString text(const QJsonObject& object, const char* key) {
    return object.value(QLatin1String(key)).toString();
}

AgentChangeRow memberRow(const QJsonObject& team, const QJsonObject& member) {
    const QJsonObject pending = member.value(QStringLiteral("pending_switch")).toObject();
    return {.key = text(member, "session_id"),
            .path = {},
            .conversationId = {},
            .teamId = text(team, "id"),
            .teamName = text(team, "name"),
            .role = text(member, "role"),
            .name = text(member, "name"),
            .number = text(member, "number"),
            .current = {text(member, "provider"), text(member, "model"), text(member, "effort")},
            .pending = {text(pending, "provider"), text(pending, "model"), text(pending, "effort")},
            .running = !member.value(QStringLiteral("idle")).toBool(true)};
}

// Already on `target`, with nothing it would set differently.
bool onAgent(const TeamAgent& current, const TeamAgent& target) {
    return current.provider == target.provider &&
           (target.model.isEmpty() || current.model == target.model) &&
           (target.effort.isEmpty() || current.effort == target.effort);
}

// The members that review the team's tasks: its reviewers, or its leader when it has none.
QSet<QString> reviewingSessions(const QJsonObject& team) {
    QSet<QString> reviewers;
    QString leader;
    for (const QJsonValue& value : team.value(QStringLiteral("members")).toArray()) {
        const QJsonObject member = value.toObject();
        if (text(member, "role") == QStringLiteral("reviewer"))
            reviewers.insert(text(member, "session_id"));
        else if (text(member, "role") == QStringLiteral("leader"))
            leader = text(member, "session_id");
    }
    if (reviewers.isEmpty() && !leader.isEmpty())
        reviewers.insert(leader);
    return reviewers;
}

} // namespace

AgentChangeSelection agentChangeSelection(const QVariantList& selected, const QStringList& teamIds,
                                          const QList<QJsonObject>& teams,
                                          const QHash<QString, QVariantList>& conversationsByPath) {
    AgentChangeSelection result;
    QHash<QString, QPair<QJsonObject, QJsonObject>> memberships; // session: team, member
    for (const QJsonObject& team : teams)
        for (const QJsonValue& value : team.value(QStringLiteral("members")).toArray())
            memberships.insert(text(value.toObject(), "session_id"), {team, value.toObject()});

    QSet<QString> seen;
    QSet<QString> listedTeams;
    const auto addMember = [&](const QJsonObject& team, const QJsonObject& member) {
        const QString session = text(member, "session_id");
        if (session.isEmpty() || seen.contains(session))
            return;
        seen.insert(session);
        result.rows.append(memberRow(team, member));
        if (const QString id = text(team, "id"); !listedTeams.contains(id)) {
            listedTeams.insert(id);
            result.teams.append(team);
        }
    };
    for (const QJsonObject& team : teams) {
        if (!teamIds.contains(text(team, "id")))
            continue;
        result.wholeTeams.insert(text(team, "id"));
        for (const QJsonValue& value : team.value(QStringLiteral("members")).toArray())
            addMember(team, value.toObject());
    }
    for (const QVariant& value : selected) {
        const QVariantMap row = value.toMap();
        const QString path = row.value(QStringLiteral("path")).toString();
        const QString id = row.value(QStringLiteral("id")).toString();
        const QString session = row.value(QStringLiteral("sessionId")).toString();
        if (const auto found = memberships.constFind(session);
            !session.isEmpty() && found != memberships.cend()) {
            addMember(found->first, found->second);
            continue;
        }
        if (id.isEmpty() || seen.contains(id))
            continue;
        for (const QVariant& listed : conversationsByPath.value(path)) {
            const QVariantMap conversation = listed.toMap();
            if (conversation.value(QStringLiteral("id")).toString() != id)
                continue;
            const auto field = [&conversation](const char* key) {
                return conversation.value(QLatin1String(key)).toString();
            };
            seen.insert(id);
            result.rows.append({.key = id,
                                .path = path,
                                .conversationId = id,
                                .teamId = {},
                                .teamName = {},
                                .role = {},
                                .name = field("title"),
                                .number = field("number"),
                                .current = {field("provider"), field("model"), field("effort")},
                                .pending = {},
                                .running = conversation.value(QStringLiteral("running")).toBool()});
            break;
        }
    }
    return result;
}

AgentChangePlan agentChangePlan(const AgentChangeSelection& selection, const QSet<QString>& checked,
                                const TeamAgent& target) {
    AgentChangePlan plan;
    for (const AgentChangeRow& row : selection.rows) {
        if (row.member())
            continue;
        const bool unchanged = onAgent(row.current, target);
        plan.when.insert(row.key,
                         unchanged ? AgentChangeWhen::Unchanged : AgentChangeWhen::NextMessage);
        if (!unchanged && checked.contains(row.key))
            plan.conversations.append(row.key);
    }
    for (const QJsonObject& team : selection.teams) {
        const QString teamId = text(team, "id");
        const QSet<QString> reviewing = reviewingSessions(team);
        const bool fullAccess = text(team, "execution_policy") == QStringLiteral("full");
        const bool checksBranch = team_agents::reviewsWithFullAccess(target.provider);
        const bool canReview = target.provider == QLatin1String(team_agents::reviewerProvider) ||
                               (checksBranch && fullAccess);
        QStringList picked; // checked members that move
        QStringList all;
        bool anyChecked = false;
        bool everyMember = true; // none unchecked or held back
        bool anyMoves = false;
        for (const AgentChangeRow& row : selection.rows) {
            if (row.teamId != teamId)
                continue;
            all.append(row.key);
            // A switch that waits is replaced or withdrawn, so it is never "unchanged".
            const bool unchanged = row.pending.isEmpty() && onAgent(row.current, target);
            const bool held = reviewing.contains(row.key) && !canReview;
            AgentChangeWhen when =
                row.running ? AgentChangeWhen::AfterThisTurn : AgentChangeWhen::NextTurn;
            if (unchanged)
                when = AgentChangeWhen::Unchanged;
            else if (held)
                when =
                    checksBranch ? AgentChangeWhen::NeedsFullAccess : AgentChangeWhen::CannotReview;
            plan.when.insert(row.key, when);
            const bool isChecked = checked.contains(row.key);
            anyChecked = anyChecked || isChecked;
            // The daemon refuses the whole request for a reviewing member it names.
            everyMember = everyMember && isChecked && !held;
            if (isChecked && !unchanged && !held) {
                picked.append(row.key);
                anyMoves = true;
            }
        }
        if (!anyChecked)
            continue;
        const bool defaultDiffers = text(team, "provider") != target.provider;
        const bool whole = selection.wholeTeams.contains(teamId) && everyMember;
        if (selection.wholeTeams.contains(teamId) && !whole && defaultDiffers)
            plan.defaultKept.append(text(team, "name"));
        if (whole ? !anyMoves && !defaultDiffers : picked.isEmpty())
            continue;
        QJsonObject payload{{QStringLiteral("team_id"), teamId},
                            {QStringLiteral("provider"), target.provider}};
        if (!target.model.isEmpty())
            payload.insert(QStringLiteral("model"), target.model);
        if (!target.effort.isEmpty())
            payload.insert(QStringLiteral("effort"), target.effort);
        // Without "members" the whole team moves and the provider becomes the team's own.
        if (!whole)
            payload.insert(QStringLiteral("members"), QJsonArray::fromStringList(picked));
        else if (defaultDiffers)
            plan.defaultChanges.append(text(team, "name"));
        plan.teams.append({.teamId = teamId, .sessions = whole ? all : picked, .payload = payload});
    }
    return plan;
}

} // namespace faifocode
