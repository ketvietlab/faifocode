#pragma once

#include "teams/TeamAgentDialog.h"

#include <QSet>

// Which agent each role of a team starts on (ADR 0114): a middle model for the leader and the
// reviewer, one tier below for a developer, chosen from the app's model list alone. The phone
// apps follow the same rules; tests/fixtures/team-role-agents-v1.json holds the cases.
namespace faifocode::team_agents {

// The provider's models a member may run: not hidden, and with a permission to run under.
[[nodiscard]] QVariantList usableModels(const QVariantList& models, const QString& provider);

// The role's model of `provider` and the effort it takes; empty when the provider has none.
// Without a model of the role's lines it is the provider's default model.
[[nodiscard]] TeamAgent forRole(const QVariantList& models, const QString& provider,
                                TeamAgentRole role);

// Claude leads and reviews; another ready provider develops. With one provider, all of it.
// Without Claude only a team with Full access gets a reviewer.
struct Defaults final {
    TeamAgent leader;
    TeamAgent developer;
    TeamAgent reviewer;
    bool singleProvider{false};
};
[[nodiscard]] Defaults defaults(const QVariantList& models, bool fullAccess);

// The members' agents by role after the model list or the permissions changed. A role in
// `chosen` keeps the user's agent while the list has its model; the others take the default.
void follow(QHash<QString, TeamAgent>& agents, const QSet<QString>& chosen,
            const QVariantList& models, bool fullAccess);

} // namespace faifocode::team_agents
