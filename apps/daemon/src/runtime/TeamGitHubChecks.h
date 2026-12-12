#pragma once

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <atomic>

namespace faifocode::daemon::teams {
struct PullRequestFact;
}

namespace faifocode::daemon::team_pull_requests {

[[nodiscard]] QJsonDocument readGitHub(const QString& program, const QString& host,
                                       const QString& endpoint, int timeoutMs,
                                       const std::atomic_bool* cancelled);
[[nodiscard]] QJsonObject summarizeChecks(const QJsonValue& value);
[[nodiscard]] bool checkRequirements(const QString& program, const QString& host,
                                     const QString& slug, qint64 pullRequest,
                                     const teams::PullRequestFact& fact, const QJsonArray& checks,
                                     QElapsedTimer& budget, const std::atomic_bool* cancelled,
                                     QJsonObject& counts);

} // namespace faifocode::daemon::team_pull_requests
