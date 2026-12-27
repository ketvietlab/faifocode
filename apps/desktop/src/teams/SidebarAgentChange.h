#pragma once

// Change Agent for N Conversations… (T-53): what moving several conversations selected in the
// sidebar to one agent does to each of them, worked out apart from the dialog so it can be tested.
// - A conversation off a team keeps the choice in the desktop; its next message takes it through
//   the provider handoff. A turn a schedule, a job or another agent starts before that still runs
//   on the old agent.
// - A team member moves through team.provider.set, one request per team. A team selected as a whole
//   with every member left checked also moves the team's default agent; members selected one by
//   one never do.
// - A reviewing member that could not review on the new agent is left out, never given Full access.

#include "teams/TeamAgentDialog.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>

namespace faifocode {

struct AgentChangeRow {
    QString key; // the member's session, or the conversation's id off a team
    QString path;
    QString conversationId;
    QString teamId; // empty off a team
    QString teamName;
    QString role;
    QString name;
    QString number;
    TeamAgent current;
    TeamAgent pending; // a member's switch that waits for its next turn
    bool running = false;

    [[nodiscard]] bool member() const { return !teamId.isEmpty(); }
};

struct AgentChangeSelection {
    QList<AgentChangeRow> rows; // each conversation once
    QList<QJsonObject> teams;   // those with a row
    QSet<QString> wholeTeams;   // selected by their own row
};

// `selected` are the sidebar's selection maps ("path", "id", "sessionId"), `teamIds` its selected
// team rows, `teams` every team of this computer and `conversationsByPath` every listed
// conversation by worktree.
[[nodiscard]] AgentChangeSelection
agentChangeSelection(const QVariantList& selected, const QStringList& teamIds,
                     const QList<QJsonObject>& teams,
                     const QHash<QString, QVariantList>& conversationsByPath);

enum class AgentChangeWhen {
    NextMessage,     // off a team
    NextTurn,        // member
    AfterThisTurn,   // member running a turn
    Unchanged,       // already there
    NeedsFullAccess, // reviewing member the team's permissions keep where it is
    CannotReview,    // reviewing member, agent that never reviews
};

struct AgentChangeTeamRequest {
    QString teamId;
    QStringList sessions; // the members it asks to move
    QJsonObject payload;  // team.provider.set
};

struct AgentChangePlan {
    QHash<QString, AgentChangeWhen> when; // every row, checked or not
    QList<AgentChangeTeamRequest> teams;
    QStringList conversations;  // keys of the rows off a team to configure
    QStringList defaultChanges; // names of the teams whose default agent moves too
    QStringList defaultKept;    // names of whole teams whose default stays: not every member moves
};

// `checked` are the keys of the rows left checked.
[[nodiscard]] AgentChangePlan agentChangePlan(const AgentChangeSelection& selection,
                                              const QSet<QString>& checked,
                                              const TeamAgent& target);

} // namespace faifocode
