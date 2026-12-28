#pragma once

#include "teams/Team.h"

namespace faifocode::daemon::teams::completion {
[[nodiscard]] std::optional<TaskAcceptance> fromJson(const QJsonValue& value);
[[nodiscard]] QJsonObject toJson(const TaskAcceptance& acceptance);
// What `record` accepted: the exact work and requirements of `task`, those of its dependencies,
// and the record itself. Every field is listed here and nothing else of the team is in it, so
// members, providers, settings, decisions and pauses never change it (ADR 0134).
[[nodiscard]] QString context(const Team& team, const Task& task, const TaskAcceptance& record);
[[nodiscard]] QString repositoryId(QString url);
// Records the acceptance of the task's head, replacing any earlier one. This is the one place
// that checks who may accept: a reviewer for `independent_review`, the leader for `leader_*`
// (neither of them the task's owner), its owner, a developer, for `developer_verified_fix`, and
// the user for `owner_acceptance`. Anyone else records nothing and gets false; the task then
// has no acceptance and cannot stay Ready.
[[nodiscard]] bool seal(const Team& team, Task& task, const QString& source, const QString& actor,
                        const QString& repository = {});
// The version 1 acceptances of a team as it was stored, judged by the rules they were written
// under: one that holds becomes a version 2 record, one that does not is dropped. Call it on the
// team as read, before anything in it changes. True when a record changed.
bool upgrade(Team& team);
[[nodiscard]] bool valid(const Team& team, const Task& task);
[[nodiscard]] bool dependenciesDone(const Team& team, const Task& task);
[[nodiscard]] bool canFinish(const Team& team, const Task& task);
} // namespace faifocode::daemon::teams::completion
