#pragma once

#include <QJsonArray>
#include <QJsonObject>

#include <atomic>

namespace faifocode::daemon::team_pull_requests {

// The most failed jobs a result names; the rest are only counted.
inline constexpr int maxFailedJobs = 10;

// What failed, so whoever waited can open the right log without looking the run up again. Both
// add `failed_jobs` to `result`: for each its name and conclusion and, for a GitHub Actions job,
// its run_id, job_id and the first step that failed; `failed_jobs_omitted` counts those left out.
// Names are GitHub's, on one line and cut. They only describe an outcome that is already known:
// what GitHub does not answer in time is left out and changes nothing else.

// The failed jobs of a workflow run whose latest attempt is `attempt`; nothing for an older one.
void addFailedRunJobs(QJsonObject& result, const QString& program, const QString& host,
                      const QString& slug, const QString& runId, int attempt,
                      const std::atomic_bool* cancelled);
// The failed ones of a pull request's `statusCheckRollup`, as `gh pr view` gives it.
void addFailedChecks(QJsonObject& result, const QString& program, const QString& host,
                     const QString& slug, const QJsonArray& checks,
                     const std::atomic_bool* cancelled);

} // namespace faifocode::daemon::team_pull_requests
